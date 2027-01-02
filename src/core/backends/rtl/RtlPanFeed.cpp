#include "core/backends/rtl/RtlPanFeed.h"

#include <QLoggingCategory>

#ifdef AETHER_BACKEND_RTL
#include "core/backends/rtl/RtlPanCapture.h"
#include "core/backends/rtl/RtlSdrUsbDevice.h"
#include "core/backends/rtl/RtlTcpDevice.h"

#include <rtl-sdr.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstring>

namespace AetherSDR::rtl {

Q_LOGGING_CATEGORY(lcRtlPan, "aether.rtl.pan", QtInfoMsg)

#ifdef AETHER_BACKEND_RTL
// Destroyed from inside its own signals otherwise.
class RtlPanFeed::Dial {
public:
    explicit Dial(QObject* parent) : m_dial(new RtlTcpDial(parent)) {}
    ~Dial()
    {
        m_dial->disconnect();
        m_dial->cancel();
        m_dial->deleteLater();
    }
    RtlTcpDial* operator->() const { return m_dial; }
    RtlTcpDial* get() const { return m_dial; }

private:
    RtlTcpDial* m_dial;
};

namespace {

int nearestGain(const std::vector<int>& gainsTenths, int wantedDb)
{
    if (gainsTenths.empty()) { return wantedDb * 10; }
    return *std::ranges::min_element(gainsTenths, {}, [wantedDb](int g) { return std::abs(g - wantedDb * 10); });
}

int usbIndex(const QString& serial)
{
    const int count = static_cast<int>(rtlsdr_get_device_count());
    for (int i = 0; i < count; ++i) {
        char vendor[256] = {}, product[256] = {}, text[256] = {};
        if (rtlsdr_get_device_usb_strings(static_cast<std::uint32_t>(i), vendor, product, text) == 0
            && QString::fromUtf8(text).trimmed() == serial) { return i; }
    }
    // A dongle without a serial number is listed by its place.
    bool ok = false;
    const int index = serial.startsWith(QLatin1String("rtl:")) ? serial.mid(4).toInt(&ok) : -1;
    return ok && index >= 0 && index < count ? index : -1;
}

}  // namespace
#else
class RtlPanFeed::Capture {
public:
    void tune(std::uint32_t) {}
};
class RtlPanFeed::Dial {};
#endif

bool RtlPanFeed::available()
{
#ifdef AETHER_BACKEND_RTL
    return true;
#else
    return false;
#endif
}

RtlPanFeed::RtlPanFeed(QObject* parent) : QObject(parent)
{
    m_retryTimer.setSingleShot(true);
    m_retryTimer.setInterval(kRetryMs);
    connect(&m_retryTimer, &QTimer::timeout, this, [this] { open(); });
}

RtlPanFeed::~RtlPanFeed() { release(); }

void RtlPanFeed::start(const RtlPanSetup& setup)
{
    release();
    m_setup = setup;
    m_chosen = true;
    m_wasLive = false;
    m_retries = 0;
    m_name = setup.host.isEmpty() ? tr("USB") : QStringLiteral("%1:%2").arg(setup.host).arg(setup.port);
    if (!setup.valid()) {
        set(false, tr("not set up, choose it again"));
        return;
    }
    set(false, tr("connecting..."));
    open();
}

void RtlPanFeed::stop()
{
    if (!m_chosen) { return; }
    release();
    m_chosen = false;
    set(false, {});
}

void RtlPanFeed::release()
{
    ++m_session;
    m_retryTimer.stop();
    m_dial.reset();
    m_capture.reset();                         // joins its thread
    m_centerHz.reset();
}

void RtlPanFeed::set(bool live, const QString& status, const QString& detail)
{
    if (m_live == live && m_status == status && m_detail == detail && !status.isEmpty()) { return; }
    m_live = live;
    m_status = status;
    m_detail = detail;
    emit changed();
}

void RtlPanFeed::open()
{
    if (m_setup.host.isEmpty()) {
        openUsb();
    } else {
        openServer();
    }
}

void RtlPanFeed::onEnded(const QString& why)
{
    qCInfo(lcRtlPan) << "the dongle's picture ended:" << why;
    const bool again = m_wasLive && m_retries < kMaxRetries;
    release();
    if (again) {
        ++m_retries;
        m_retryTimer.start();
        set(false, tr("lost, trying again..."), why);
    } else {
        set(false, tr("no picture, choose it again"), why);
    }
}

#ifdef AETHER_BACKEND_RTL

void RtlPanFeed::openUsb()
{
    const int index = usbIndex(m_setup.serial);
    rtlsdr_dev_t* handle = nullptr;
    const int rc = index < 0 ? -1 : rtlsdr_open(&handle, static_cast<std::uint32_t>(index));
    if (rc < 0 || !handle) {
        onEnded(index < 0 ? tr("That dongle is not plugged in.")
                          : tr("The dongle could not be opened (%1). Another program, or a radio tab in AetherSDR, may "
                               "be using it.").arg(rc));
        return;
    }
    char manufacturer[256] = {}, product[256] = {}, text[256] = {};
    rtlsdr_get_usb_strings(handle, manufacturer, product, text);
    m_samplesHfDirectly = m_setup.samplesHfDirectly(QString::fromUtf8(manufacturer).trimmed(),
                                                    QString::fromUtf8(product).trimmed(),
                                                    rtlsdr_get_tuner_type(handle) == RTLSDR_TUNER_R828D);
    qCInfo(lcRtlPan) << "dongle" << manufacturer << product
                     << (m_samplesHfDirectly ? "samples HF directly" : "takes HF through its tuner");
    std::vector<int> gains;
    if (const int count = rtlsdr_get_tuner_gains(handle, nullptr); count > 0 && count <= 256) {
        gains.resize(static_cast<std::size_t>(count));
        rtlsdr_get_tuner_gains(handle, gains.data());
    }
    RtlCaptureTransaction::Hardware first;
    first.gainTenths = nearestGain(gains, m_setup.gainDb);
    begin(std::make_unique<Capture>(std::make_unique<RtlSdrUsbDevice>(handle), first));
}

void RtlPanFeed::openServer()
{
    m_dial = std::make_unique<Dial>(this);
    connect(m_dial->get(), &RtlTcpDial::failed, this, [this](const QString& message) { onEnded(message); });
    connect(m_dial->get(), &RtlTcpDial::ready, this, [this] {
        const auto dial = std::move(m_dial);
        const tcp::Greeting greeting = (*dial)->greeting();
        m_samplesHfDirectly = m_setup.samplesHfDirectly({}, {}, greeting.tuner == std::uint32_t(tcp::Tuner::R828D));
        RtlCaptureTransaction::Hardware first;
        first.gainTenths = nearestGain(tcp::tunerGainsTenths(greeting), m_setup.gainDb);
        begin(std::make_unique<Capture>(
            std::make_unique<RtlTcpDevice>((*dial)->takeLink(), greeting, (*dial)->commandDelayMs()), first));
    });
    (*m_dial)->start(m_setup.host, m_setup.port, false, {});
}

// The first frequency goes in with the rest, so the dongle is set up once.
void RtlPanFeed::begin(std::unique_ptr<Capture> capture)
{
    m_capture = std::move(capture);
    m_centerHz.reset();
    const quint64 session = ++m_session;
    m_capture->onFrame = [this, session](const QByteArray& frame, double centerHz, double rateHz) {
        QMetaObject::invokeMethod(this, [this, session, frame, centerHz, rateHz] {
            if (session == m_session) { onFrame(frame, centerHz, rateHz); }
        }, Qt::QueuedConnection);
    };
    m_capture->onEnded = [this, session](const QString& why) {
        QMetaObject::invokeMethod(this, [this, session, why] {
            if (session == m_session) { onEnded(why); }
        }, Qt::QueuedConnection);
    };
    retune();
}

void RtlPanFeed::retune()
{
    if (!m_capture) { return; }
    const auto center = RtlPanGeometry::tune(m_setup, m_view, m_centerHz);
    if (!center) {
        set(false, tr("no picture on this frequency"), tr("An RTL-SDR tunes up to 1766 MHz."));
        return;
    }
    if (center == m_centerHz) { return; }
    const bool first = !m_centerHz;
    m_centerHz = center;
    if (first) {
        m_capture->setUp(m_setup.rateHz, m_setup.ppm, *center, m_samplesHfDirectly);
        m_capture->begin();
    } else {
        m_capture->tune(*center);
    }
}

#else

void RtlPanFeed::openUsb() { onEnded(tr("This build has no RTL-SDR support.")); }
void RtlPanFeed::openServer() { openUsb(); }
void RtlPanFeed::begin(std::unique_ptr<Capture>) {}
void RtlPanFeed::retune() {}

#endif

void RtlPanFeed::setView(const RtlPanView& view)
{
    m_view = view;
    retune();
}

void RtlPanFeed::onFrame(const QByteArray& frame, double centerHz, double rateHz)
{
    SpectrumCoverage whole;
    const QByteArray bins = acrossView(m_setup, m_view, frame, centerHz, rateHz, &whole);
    if (bins.isEmpty()) { return; }            // on its way to the new frequency
    m_wasLive = true;
    m_retries = 0;
    if (!m_live) { set(true, {}); }
    emit frameReady(bins, whole);
}

QByteArray RtlPanFeed::acrossView(const RtlPanSetup& setup, const RtlPanView& view, const QByteArray& frame,
                                  double centerHz, double rateHz, SpectrumCoverage* whole)
{
    const auto count = static_cast<qint64>(frame.size() / static_cast<qsizetype>(sizeof(float)));
    if (count < 16 || !(rateHz > 0.0) || !(view.widthHz > 0.0)) { return {}; }
    const double step = rateHz / static_cast<double>(count);

    // What is usable of it, in rising order on the air.
    const auto skip = static_cast<qint64>(std::ceil((0.5 - RtlPanGeometry::kUsable) * static_cast<double>(count)));
    std::vector<float> row(static_cast<std::size_t>(count - 2 * skip));
    std::memcpy(row.data(), frame.constData() + skip * static_cast<qint64>(sizeof(float)), row.size() * sizeof(float));
    if (const auto add = static_cast<float>(setup.levelDb()); add != 0.0f) {
        for (float& level : row) { level += add; }
    }
    // The edges of the first and last bin; the middle of bin count/2 is the centre.
    double low = RtlPanGeometry::toAir(setup, view, centerHz + (static_cast<double>(skip - count / 2) - 0.5) * step);
    double high = RtlPanGeometry::toAir(setup, view, centerHz + (static_cast<double>(count - skip - count / 2) - 0.5) * step);
    if (low > high) {
        std::swap(low, high);
        std::ranges::reverse(row);
    }
    const double viewLow = view.centerHz - view.widthHz / 2.0;
    const double viewHigh = view.centerHz + view.widthHz / 2.0;
    if (viewHigh <= low || viewLow >= high) { return {}; }

    const auto bins = static_cast<qint64>(std::clamp(std::round(view.widthHz / step), 16.0, 1048576.0));
    std::vector<float> out(static_cast<std::size_t>(bins), kNoDataDb);
    const auto first = static_cast<qint64>(std::llround((viewLow - low) / step));
    const qint64 from = std::max<qint64>(0, first);
    const qint64 to = std::min<qint64>(static_cast<qint64>(row.size()), first + bins);
    if (from >= to) { return {}; }
    std::copy(row.begin() + from, row.begin() + to, out.begin() + (from - first));

    if (whole) {
        // A row may not begin below 0 Hz.
        const qint64 drop = low < 0.0 ? static_cast<qint64>(std::ceil(-low / step)) : 0;
        if (drop < static_cast<qint64>(row.size())) {
            whole->bins = QByteArray(reinterpret_cast<const char*>(row.data() + drop),
                                     (static_cast<qsizetype>(row.size()) - drop) * static_cast<qsizetype>(sizeof(float)));
            whole->lowMhz = (low + static_cast<double>(drop) * step) / 1.0e6;
            whole->highMhz = high / 1.0e6;
            if (!whole->valid()) { *whole = {}; }
        }
    }
    return QByteArray(reinterpret_cast<const char*>(out.data()), bins * static_cast<qsizetype>(sizeof(float)));
}

}  // namespace AetherSDR::rtl

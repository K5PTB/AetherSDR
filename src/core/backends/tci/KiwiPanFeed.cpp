#include "core/backends/tci/KiwiPanFeed.h"

#include <QLoggingCategory>

#include <algorithm>
#include <cmath>
#include <utility>

namespace AetherSDR::tci {

Q_DECLARE_LOGGING_CATEGORY(lcTci)

KiwiPanFeed::KiwiPanFeed(QString panId, QObject* parent)
    : QObject(parent),
      m_panId(std::move(panId))
{
    const auto once = [this](QTimer& timer, int ms, auto slot) {
        timer.setSingleShot(true);
        timer.setInterval(ms);
        connect(&timer, &QTimer::timeout, this, slot);
    };
    once(m_viewTimer, kViewIntervalMs, [this] { sendView(); });
    once(m_staleTimer, kStaleMs, [this] {
        set(false, tr("no picture on this frequency"), tr("Most KiwiSDRs cover up to 30 MHz."));
    });
    once(m_retryTimer, kRetryMs, [this] {
        if (m_client) { m_client->connectToEndpoint(m_receiver.endpoint, m_receiver.password); }
    });
}

void KiwiPanFeed::start(const Receiver& receiver)
{
    release();
    m_receiver = receiver;
    m_wasLive = false;
    m_retries = 0;

    m_client = new KiwiSdrClient(this);
    m_client->setWaterfallOnly(true);
    m_client->setDecodeAudioWhenInactive(false);
    m_client->setReceiverFamily(receiver.family);
    m_client->setOperatorCallsign(receiver.callsign);
    connect(m_client, &KiwiSdrClient::stateChanged, this, &KiwiPanFeed::onState);
    connect(m_client, &KiwiSdrClient::waterfallRowReady, this,
            [this](const QString&, const QVector<float>& row, double low, double high, quint32) { onRow(row, low, high); });
    connect(m_client, &KiwiSdrClient::waterfallAvailabilityChanged, this, [this](bool available) {
        if (!available) { endFull(); }
    });
    qCInfo(lcTci) << "panadapter from KiwiSDR" << receiver.name;
    set(false, tr("connecting..."));
    sendView();
    m_client->connectToEndpoint(receiver.endpoint, receiver.password);
}

void KiwiPanFeed::stop()
{
    release();
    set(false, {});
}

void KiwiPanFeed::release()
{
    m_viewTimer.stop();
    m_staleTimer.stop();
    m_retryTimer.stop();
    if (m_client) {
        m_client->disconnect(this);
        m_client->deleteLater();               // closes its sockets; it may be the sender
        m_client.clear();
    }
}

void KiwiPanFeed::giveUp(const QString& why)
{
    qCInfo(lcTci) << "KiwiSDR panadapter ended:" << why;
    release();
    set(false, tr("stopped, choose another"), why);
}

void KiwiPanFeed::endFull()
{
    release();
    set(false, tr("full, choose another"), tr("All its places with a waterfall are taken."));
}

void KiwiPanFeed::set(bool live, const QString& status, const QString& detail)
{
    if (m_live == live && m_status == status && m_detail == detail) { return; }
    m_live = live;
    m_status = status;
    m_detail = detail;
    emit changed();
}

void KiwiPanFeed::setView(double centerHz, double widthHz)
{
    m_centerMhz = centerHz / 1.0e6;
    m_widthMhz = widthHz / 1.0e6;
    if (m_client && !m_viewTimer.isActive()) { m_viewTimer.start(); }
}

void KiwiPanFeed::sendView()
{
    if (!m_client || m_centerMhz <= 0.0 || m_widthMhz <= 0.0) { return; }
    // The client needs a tuned frequency to set up; nobody listens to it.
    m_client->setTrackedSlice(0, m_centerMhz, QStringLiteral("USB"), 300, 2700, m_panId, {}, 0);
    m_client->setWaterfallView(m_panId, m_centerMhz, m_widthMhz);
}

void KiwiPanFeed::onState(KiwiSdrClient::State state, const QString& detail)
{
    using State = KiwiSdrClient::State;
    switch (state) {
    case State::Connected:
        m_staleTimer.start();
        break;
    case State::Waiting:
    case State::Busy:
    case State::Camping:                       // another user's view, not ours to move
    case State::CampDisconnected:
        endFull();
        break;
    case State::Error:
        m_staleTimer.stop();
        if (m_wasLive && m_retries < kMaxRetries) {
            ++m_retries;
            set(false, tr("lost, trying again..."));
            m_retryTimer.start();
        } else {
            giveUp(detail);
        }
        break;
    case State::Connecting:
    case State::Disconnected:
        break;
    }
}

void KiwiPanFeed::onRow(const QVector<float>& row, double lowMhz, double highMhz)
{
    const QVector<float> bins = acrossView(row, lowMhz, highMhz, m_centerMhz - m_widthMhz / 2.0,
                                           m_centerMhz + m_widthMhz / 2.0,
                                           std::max(kPoints, static_cast<int>(row.size())));
    if (bins.isEmpty()) { return; }
    m_staleTimer.start();
    m_wasLive = true;
    m_retries = 0;
    set(true, {});
    if (!m_client) { return; }                 // changed() may have ended it

    // The whole row as well: the waterfall keeps what lies beside the view.
    SpectrumCoverage coverage;
    coverage.bins = QByteArray(reinterpret_cast<const char*>(row.constData()),
                               row.size() * static_cast<qsizetype>(sizeof(float)));
    coverage.lowMhz = lowMhz;
    coverage.highMhz = highMhz;
    emit frameReady(QByteArray(reinterpret_cast<const char*>(bins.constData()),
                               bins.size() * static_cast<qsizetype>(sizeof(float))),
                    coverage.valid() ? coverage : SpectrumCoverage{});
}

QVector<float> KiwiPanFeed::acrossView(const QVector<float>& row, double lowMhz, double highMhz,
                                       double viewLowMhz, double viewHighMhz, int points)
{
    if (row.isEmpty() || points <= 0 || !(highMhz > lowMhz) || !(viewHighMhz > viewLowMhz)
        || viewHighMhz <= lowMhz || viewLowMhz >= highMhz) {
        return {};
    }
    QVector<float> out(points, kNoDataDbm);
    const double perMhz = static_cast<double>(row.size()) / (highMhz - lowMhz);
    const double step = (viewHighMhz - viewLowMhz) / points;
    for (int i = 0; i < points; ++i) {
        const double mhz = viewLowMhz + (i + 0.5) * step;
        if (mhz < lowMhz || mhz > highMhz) { continue; }
        // A row is never narrower than the view (the client asks for one that covers it), so
        // this only ever reads between two bins and cannot step over a carrier.
        const double at = std::clamp((mhz - lowMhz) * perMhz - 0.5, 0.0, static_cast<double>(row.size() - 1));
        const auto left = static_cast<qsizetype>(at);
        const qsizetype right = std::min(left + 1, row.size() - 1);
        const auto part = static_cast<float>(at - static_cast<double>(left));
        out[i] = row[left] + (row[right] - row[left]) * part;
    }
    return out;
}

}  // namespace AetherSDR::tci

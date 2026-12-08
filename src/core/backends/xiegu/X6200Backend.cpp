#include "core/backends/xiegu/X6200Backend.h"

#include "core/backends/xiegu/X6200PanelLink.h"
#include "core/backends/xiegu/X6200TciLink.h"

#include <QLoggingCategory>
#include <QUrl>

#include <cmath>

namespace AetherSDR::xiegu {

Q_LOGGING_CATEGORY(lcX6200, "aether.backend.x6200")

namespace {

// The Panel's spectrum is 100 kHz at zoom 1 and narrows with it (command table 1.4).
constexpr double kBaseSpanMhz = 0.1;
// Display range for the pan axis. The baseband never reports below -126 dBm and the
// preamp correction can take a bin a little under that.
constexpr double kPanFloorDbm = -130.0;
constexpr double kPanCeilingDbm = -30.0;

constexpr int kSMeterIndex = 0;

// Same packing as the Icom backend's floatBytes().
QByteArray floatBytes(const std::vector<float>& v)
{
    return {reinterpret_cast<const char*>(v.data()),
            static_cast<qsizetype>(v.size() * sizeof(float))};
}

QUrl socketUrl(const QString& host, quint16 port)
{
    QUrl url;
    url.setScheme(QStringLiteral("ws"));
    url.setHost(host);
    url.setPort(port);
    url.setPath(QStringLiteral("/"));
    return url;
}

quint16 portParam(const QVariantMap& params, const char* key, quint16 fallback)
{
    bool ok = false;
    const int p = params.value(QLatin1String(key)).toInt(&ok);
    return ok && p > 0 && p <= 65535 ? static_cast<quint16>(p) : fallback;
}

}  // namespace

X6200Backend::X6200Backend(QObject* parent)
    : IRadioBackend(parent)
{
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(kConnectTimeoutMs);
    connect(&m_connectTimer, &QTimer::timeout, this, &X6200Backend::onConnectTimeout);
}

X6200Backend::~X6200Backend()
{
    // Same drain as disconnectRadio(), silently: nothing is emitted from a destructor.
    m_connected = false;
    m_phase = Phase::Idle;
    m_connectTimer.stop();
    for (QObject* link : {static_cast<QObject*>(m_panel.data()), static_cast<QObject*>(m_tci.data())}) {
        if (link) {
            link->disconnect(this);
            delete link;
        }
    }
}

RadioCapabilities X6200Backend::capabilities() const
{
    RadioCapabilities c;
    c.family = QStringLiteral("x6200");
    c.manufacturer = QStringLiteral("Xiegu");
    c.model = QStringLiteral("X6200");

    c.canCreateSlices = false;
    c.maxSlices = 1;
    c.maxPanadapters = 1;

    // VIEW-ONLY (M1). No receive*Control, sliceFrequencyControl or panDisplayControl
    // record is declared, so no headless verb can claim support for a setter that
    // sends nothing. Control arrives in M2.
    c.canTransmit = false;
    c.receiveOnlyModes = neutralReceiveOnlyModes();
    c.agcModes = {QStringLiteral("off"), QStringLiteral("slow"), QStringLiteral("med"),
                  QStringLiteral("fast")};
    c.hasAgcThreshold = false;

    // The scope scale is ours (bins plus a measured preamp constant), not
    // something the radio echoes; and it is one measured point, not a calibration.
    c.radioOwnsDbmScale = false;
    c.panAmplitude = PanAmplitudeModel{/*calibratedDbm*/ false, /*binsAbsolute*/ false,
                                       /*clientPersistsDbmRange*/ false};
    c.hostModulates = false;
    c.takesTxAudioOverSeam = false;
    c.hasDaxStreams = false;
    c.usesVita49Transport = false;
    c.boardIdentity = std::nullopt;
    // Nothing to restore: the radio owns every setting (Constitution II/III).
    c.clientSettingsDomains = {};
    // No radio-side spot publication; SpotHub entries stay in the passive SpotModel.
    c.alwaysUseClientSideSpots = true;
    return c;
}

void X6200Backend::connectRadio(const RadioConnectRequest& request)
{
    if (m_phase != Phase::Idle) { teardown({}); }
    if (request.host.trimmed().isEmpty()) {
        emit connectionError(tr("No host was given for the X6200."));
        return;
    }
    m_phase = Phase::Connecting;
    m_boot.reset();
    m_refreshNext = false;
    m_helloSeen = false;
    m_pending.reset();
    m_last.reset();
    m_viewOnlyLogged = false;

    const quint16 panelPort = portParam(request.params, "x6200.panelPort", kDefaultPanelPort);
    const quint16 tciPort = portParam(request.params, "x6200.tciPort", kDefaultTciPort);

    m_panel = new X6200PanelLink(this);
    m_tci = new X6200TciLink(this);
    connect(m_panel, &X6200PanelLink::hello, this, &X6200Backend::onHello);
    connect(m_panel, &X6200PanelLink::stateReceived, this, &X6200Backend::onState);
    connect(m_panel, &X6200PanelLink::sMeter, this, &X6200Backend::onSMeter);
    connect(m_panel, &X6200PanelLink::spectrum, this, &X6200Backend::onSpectrum);
    connect(m_panel, &X6200PanelLink::linkLost, this, &X6200Backend::onLinkLost);
    connect(m_tci, &X6200TciLink::rxAudio, this, &X6200Backend::onRxAudio);
    connect(m_tci, &X6200TciLink::linkLost, this, &X6200Backend::onLinkLost);

    m_connectTimer.start();
    m_panel->open(socketUrl(request.host.trimmed(), panelPort));
    m_tci->open(socketUrl(request.host.trimmed(), tciPort));
}

void X6200Backend::disconnectRadio()
{
    if (m_phase == Phase::Idle) { return; }
    teardown({});
}

void X6200Backend::teardown(const QString& reason)
{
    const bool was = m_connected;
    // Mark idle first: every handler below the seam is gated on these, so nothing
    // a link still has queued can reach a seam signal after this point (rules 5, 6).
    m_connected = false;
    m_phase = Phase::Idle;
    m_connectTimer.stop();
    for (QObject* link : {static_cast<QObject*>(m_panel.data()), static_cast<QObject*>(m_tci.data())}) {
        if (!link) { continue; }
        link->disconnect(this);
        if (auto* p = qobject_cast<X6200PanelLink*>(link)) { p->close(); }
        if (auto* t = qobject_cast<X6200TciLink*>(link)) { t->close(); }
        // Not deleted here: a link can be the sender of the signal that got us here.
        link->deleteLater();
    }
    m_panel.clear();
    m_tci.clear();
    m_pending.reset();
    m_last.reset();
    m_helloSeen = false;
    retirePcmStreams();

    if (was) { emit disconnected(); }
    if (!reason.isEmpty()) { emit connectionError(reason); }
}

void X6200Backend::onConnectTimeout()
{
    if (m_phase != Phase::Connecting) { return; }
    teardown(tr("The X6200 did not answer: no Panel hello and state within %1 s.")
                 .arg(kConnectTimeoutMs / 1000));
}

void X6200Backend::onLinkLost(const QString& reason)
{
    if (m_phase == Phase::Idle) { return; }
    teardown(reason);
}

void X6200Backend::onHello(const QString& version, const QString& boot)
{
    if (m_phase == Phase::Idle) { return; }
    qCInfo(lcX6200) << "radio" << version << "boot" << boot;
    // A new boot number is a restarted radio: nothing we knew survives, so the next
    // state is a full refresh rather than a delta.
    if (m_boot && *m_boot != boot) { m_refreshNext = true; }
    m_boot = boot;
    m_helloSeen = true;
    if (m_phase == Phase::Connecting && m_pending) { completeConnect(); }
}

void X6200Backend::onState(const PanelState& state)
{
    if (m_phase == Phase::Idle) { return; }
    if (m_phase == Phase::Connecting) {
        m_pending = state;
        if (m_helloSeen) { completeConnect(); }
        return;
    }
    publishChanges(state, m_refreshNext);
    m_refreshNext = false;
}

void X6200Backend::completeConnect()
{
    m_connectTimer.stop();
    const PanelState state = *m_pending;
    m_pending.reset();
    m_phase = Phase::Connected;
    m_connected = true;

    // The Icom order: connected() first (RadioModel clears its slices on that edge),
    // then capabilities, then the pan before the slice that names it.
    emit connected();
    emit capabilitiesChanged();

    emit panCenterBandwidthChanged(panId(), static_cast<double>(state.freq) / 1.0e6,
                                   kBaseSpanMhz / state.zoom);
    emit panRangeChanged(panId(), kPanFloorDbm, kPanCeilingDbm);

    MeterDef d;
    d.index = kSMeterIndex;
    d.source = QStringLiteral("SLC");
    d.name = QStringLiteral("LEVEL");
    d.unit = QStringLiteral("dBm");
    d.low = -140.0;
    d.high = -10.0;
    emit meterDefined(d);

    publishChanges(state, true);
}

void X6200Backend::publishChanges(const PanelState& state, bool full)
{
    const std::optional<PanelState>& prev = m_last;
    const bool refresh = full || !prev;
    const bool panMoved = refresh || prev->freq != state.freq || prev->zoom != state.zoom;

    if (panMoved) {
        emit panCenterBandwidthChanged(panId(), static_cast<double>(state.freq) / 1.0e6,
                                       kBaseSpanMhz / state.zoom);
    }

    SliceDelta s;
    bool any = false;
    if (refresh) {
        s.panId = panId();
        s.inUse = true;
        s.active = true;
        s.txSlice = false;
        s.modeList = neutralModeList();
        any = true;
    }
    if (refresh || prev->freq != state.freq) {
        s.frequency = static_cast<double>(state.freq) / 1.0e6;
        any = true;
    }
    const bool modeMoved = refresh || prev->mode != state.mode;
    if (modeMoved) {
        s.mode = neutralModeForRadio(state.mode);
        any = true;
    }
    if (modeMoved || prev->flo != state.flo || prev->fhi != state.fhi) {
        const FilterEdges e = sliceFilterEdges(state.mode, state.flo, state.fhi);
        s.filterLow = e.lowHz;
        s.filterHigh = e.highHz;
        any = true;
    }
    m_last = state;
    if (any) { emit sliceChanged(sliceId(), s); }
}

void X6200Backend::onSMeter(double dbm)
{
    if (!m_connected) { return; }
    emit meterUpdate(QStringLiteral("SLC:LEVEL"), dbm);
}

void X6200Backend::onSpectrum(const SpectrumFrame& frame)
{
    if (!m_connected || !m_last || m_last->tx) { return; }
    emit spectrumFrameReady(0, floatBytes(spectrumToDbm(frame, m_last->zoom, m_last->pre)));
}

void X6200Backend::onRxAudio(const std::vector<float>& mono)
{
    if (!m_connected) { return; }
    if (mono.empty() || mono.size() > static_cast<std::size_t>(PcmFrame::kMaxFrames)) { return; }
    for (const float sample : mono) {
        if (!std::isfinite(sample)) { return; }
    }
    // 24 kHz mono from the radio -> 24 kHz interleaved stereo for the engine: the
    // same duplication the Icom backend does after its resampler.
    QByteArray stereo(static_cast<qsizetype>(mono.size() * 2 * sizeof(float)), Qt::Uninitialized);
    auto* out = reinterpret_cast<float*>(stereo.data());
    for (std::size_t i = 0; i < mono.size(); ++i) {
        out[2 * i] = mono[i];
        out[2 * i + 1] = mono[i];
    }
    // The speaker feed, and the per-slice feed (TCI receivers are routed by slice;
    // emitted pre-mute and pre-gain by contract).
    publishLegacyAudio(stereo);
    publishLegacySliceAudio(sliceId(), stereo);
}

void X6200Backend::noteViewOnly()
{
    if (m_viewOnlyLogged) { return; }
    m_viewOnlyLogged = true;
    qCInfo(lcX6200) << "X6200: view-only in M1, control arrives in M2";
}

// Send nothing; tell the UI the radio's own values again so a control that moved
// optimistically snaps back.
void X6200Backend::republishCurrent()
{
    if (!m_connected || !m_last) { return; }
    const PanelState& s = *m_last;
    emit panCenterBandwidthChanged(panId(), static_cast<double>(s.freq) / 1.0e6,
                                   kBaseSpanMhz / s.zoom);
    SliceDelta d;
    d.frequency = static_cast<double>(s.freq) / 1.0e6;
    d.mode = neutralModeForRadio(s.mode);
    const FilterEdges e = sliceFilterEdges(s.mode, s.flo, s.fhi);
    d.filterLow = e.lowHz;
    d.filterHigh = e.highHz;
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::setSliceFrequency(int, double)
{
    noteViewOnly();
    republishCurrent();
}

void X6200Backend::setSliceMode(int, const QString&)
{
    noteViewOnly();
    republishCurrent();
}

void X6200Backend::setSliceFilter(int, int, int)
{
    noteViewOnly();
    republishCurrent();
}

void X6200Backend::setSliceAgc(int, const QString&, int)
{
    noteViewOnly();
    republishCurrent();
}

void X6200Backend::setPanCenter(const QString&, double, PanCenterIntent)
{
    noteViewOnly();
    republishCurrent();
}

void X6200Backend::setKeying(bool key, const AetherSDR::TxCoordinator::Operation& operation,
                             const AetherSDR::TxCoordinator::Completion& completion)
{
    Q_UNUSED(operation);
    Q_UNUSED(completion);
    // Fails closed (Constitution VI): canTransmit is false and the links cannot send
    // a key. Unkeying is harmless because nothing was ever keyed. A key-on reaching
    // here means the guard above the seam was bypassed, which is the bug to chase.
    if (key) {
        qCWarning(lcX6200) << "setKeying(true) on the view-only X6200 backend (canTransmit=false); refused";
    }
}

void X6200Backend::invokeExtension(const QString& ns, const QString& verb,
                                   quint64 requestId, const QVariant& arg)
{
    Q_UNUSED(arg);
    if (requestId != 0) {
        emit extensionError(requestId, QStringLiteral("x6200: no extension '%1.%2'").arg(ns, verb));
    }
}

}  // namespace AetherSDR::xiegu

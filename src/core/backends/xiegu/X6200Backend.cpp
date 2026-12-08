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

// The radio's own dial ranges (board.h BOARD_HF_MIN_HZ/MAX_HZ, and VHF RX 87.5-137 MHz).
constexpr qint64 kHfMinHz = 100000;
constexpr qint64 kHfMaxHz = 55000000;
constexpr qint64 kVhfMinHz = 87500000;
constexpr qint64 kVhfMaxHz = 137000000;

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
    initTimer(m_freqSettle, kSettleMs, &X6200Backend::expireFrequency);
    initTimer(m_modeSettle, kSettleMs, &X6200Backend::expireMode);
    initTimer(m_filterSettle, kSettleMs, &X6200Backend::expireFilter);
    initTimer(m_agcSettle, kSettleMs, &X6200Backend::expireAgc);
    initTimer(m_freqWindow, kCoalesceMs, &X6200Backend::flushFrequency);
    initTimer(m_filterWindow, kCoalesceMs, &X6200Backend::flushFilter);
}

void X6200Backend::initTimer(QTimer& timer, int intervalMs, void (X6200Backend::*slot)())
{
    timer.setSingleShot(true);
    timer.setInterval(intervalMs);
    connect(&timer, &QTimer::timeout, this, slot);
}

X6200Backend::~X6200Backend()
{
    // Same drain as disconnectRadio(), silently: nothing is emitted from a destructor.
    m_connected = false;
    m_phase = Phase::Idle;
    m_connectTimer.stop();
    clearRequests();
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

    // Frequency is requested over TCI and confirmed by the Panel's state (radio
    // authority). receiveModeControl / receiveFilterControl stay absent, as Icom's do:
    // the setters work, but no headless verb is offered for them without a
    // profile-specific contract. No panDisplayControl: the pan centre IS the dial and
    // setPanCenter sends nothing. Receive-only: no TX until M3.
    c.tuningMinHz = static_cast<double>(kHfMinHz);
    c.tuningMaxHz = static_cast<double>(kVhfMaxHz);
    c.sliceFrequencyControl = {SliceFrequencyControl::Authority::Radio, kHfMinHz, kVhfMaxHz};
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
    clearRequests();
    bool settleOk = false;
    const int settle = request.params.value(QStringLiteral("x6200.settleMs")).toInt(&settleOk);
    m_settleMs = settleOk && settle > 0 ? settle : kSettleMs;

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
    clearRequests();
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
    settleRequests(state);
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
    if (refresh || prev->agc != state.agc) {
        if (const auto agc = neutralAgcForRadio(state.agc)) {
            s.agcMode = *agc;
            any = true;
        }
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
    qCInfo(lcX6200) << "X6200: the pan centre is the dial; setPanCenter sends nothing";
}

bool X6200Backend::tunable(qint64 hz)
{
    return (hz >= kHfMinHz && hz <= kHfMaxHz) || (hz >= kVhfMinHz && hz <= kVhfMaxHz);
}

void X6200Backend::clearRequests()
{
    for (QTimer* t : {&m_freqSettle, &m_modeSettle, &m_filterSettle, &m_agcSettle,
                      &m_freqWindow, &m_filterWindow}) {
        t->stop();
    }
    m_freqReq.reset();
    m_freqQueued.reset();
    m_modeReq.reset();
    m_filterReq.reset();
    m_filterQueued.reset();
    m_agcReq.reset();
}

// A Panel state confirms a request when its field equals what was asked for. The
// request is then done; nothing is re-published for it, the state already was.
void X6200Backend::settleRequests(const PanelState& s)
{
    if (m_freqReq && s.freq == *m_freqReq) {
        m_freqReq.reset();
        m_freqSettle.stop();
    }
    if (m_modeReq && s.mode == *m_modeReq) {
        m_modeReq.reset();
        m_modeSettle.stop();
    } else if (m_modeReq && s.mode != m_modeReqFrom) {
        // Neither the mode asked for nor the one it had: changed at the radio, which
        // supersedes the request (Constitution II). The state already published it.
        qCInfo(lcX6200) << "X6200: mode request" << *m_modeReq << "superseded by the radio's"
                        << s.mode;
        m_modeReq.reset();
        m_modeSettle.stop();
    }
    if (m_filterReq && s.flo == m_filterReq->flo && s.fhi == m_filterReq->fhi) {
        m_filterReq.reset();
        m_filterSettle.stop();
    }
    if (m_agcReq && s.agc == *m_agcReq) {
        m_agcReq.reset();
        m_agcSettle.stop();
    }
}

// The snap-back: tell the UI the radio's own value again. Each control skips itself
// while its own request is still settling, so a stale value never flickers back.
void X6200Backend::republishFrequency()
{
    if (!m_connected || !m_last || m_freqReq) { return; }
    const PanelState& s = *m_last;
    emit panCenterBandwidthChanged(panId(), static_cast<double>(s.freq) / 1.0e6,
                                   kBaseSpanMhz / s.zoom);
    SliceDelta d;
    d.frequency = static_cast<double>(s.freq) / 1.0e6;
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::republishMode()
{
    if (!m_connected || !m_last || m_modeReq) { return; }
    SliceDelta d;
    d.mode = neutralModeForRadio(m_last->mode);
    // A mode change moves the slice's filter edges with it.
    const FilterEdges e = sliceFilterEdges(m_last->mode, m_last->flo, m_last->fhi);
    d.filterLow = e.lowHz;
    d.filterHigh = e.highHz;
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::republishFilter()
{
    if (!m_connected || !m_last || m_filterReq) { return; }
    SliceDelta d;
    const FilterEdges e = sliceFilterEdges(m_last->mode, m_last->flo, m_last->fhi);
    d.filterLow = e.lowHz;
    d.filterHigh = e.highHz;
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::republishAgc()
{
    if (!m_connected || !m_last || m_agcReq) { return; }
    SliceDelta d;
    d.agcMode = neutralAgcForRadio(m_last->agc);
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::expireFrequency()
{
    if (!m_freqReq) { return; }
    qCInfo(lcX6200) << "X6200: frequency request" << *m_freqReq << "Hz not confirmed within"
                    << m_settleMs << "ms; showing the radio's"
                    << (m_last ? m_last->freq : 0) << "Hz";
    m_freqReq.reset();
    m_freqQueued.reset();
    republishFrequency();
}

void X6200Backend::expireMode()
{
    if (!m_modeReq) { return; }
    qCInfo(lcX6200) << "X6200: mode request" << *m_modeReq << "not confirmed within"
                    << m_settleMs << "ms; showing the radio's" << (m_last ? m_last->mode : -1);
    m_modeReq.reset();
    republishMode();
}

void X6200Backend::expireFilter()
{
    if (!m_filterReq) { return; }
    qCInfo(lcX6200) << "X6200: filter request" << m_filterReq->flo << m_filterReq->fhi
                    << "not confirmed within" << m_settleMs << "ms; showing the radio's"
                    << (m_last ? m_last->flo : -1) << (m_last ? m_last->fhi : -1);
    m_filterReq.reset();
    m_filterQueued.reset();
    republishFilter();
}

void X6200Backend::expireAgc()
{
    if (!m_agcReq) { return; }
    qCInfo(lcX6200) << "X6200: AGC request" << *m_agcReq << "not confirmed within"
                    << m_settleMs << "ms; showing the radio's" << (m_last ? m_last->agc : -1);
    m_agcReq.reset();
    republishAgc();
}

void X6200Backend::flushFrequency()
{
    if (!m_freqQueued || !m_connected || !m_tci) { return; }
    const qint64 hz = *m_freqQueued;
    m_freqQueued.reset();
    m_tci->requestFrequency(hz);
    m_freqWindow.start();    // the next one waits out a fresh window
}

void X6200Backend::flushFilter()
{
    if (!m_filterQueued || !m_connected || !m_tci) { return; }
    const RadioFilter f = *m_filterQueued;
    m_filterQueued.reset();
    m_tci->requestFilter(f.flo, f.fhi);
    m_filterWindow.start();
}

void X6200Backend::setSliceFrequency(int, double hz)
{
    // A request, not a change: refused here when the radio would refuse it, so the
    // UI snaps back at once instead of waiting out the settle time.
    if (!m_connected || !m_last || !m_tci || !std::isfinite(hz) || hz < 0.0 || hz > 1.0e10
        || m_last->lock) {
        republishFrequency();
        return;
    }
    const qint64 want = std::llround(hz);
    if (!tunable(want)) {
        republishFrequency();
        return;
    }
    m_freqReq = want;
    m_freqSettle.start(m_settleMs);
    if (m_freqWindow.isActive()) {
        m_freqQueued = want;     // only the latest survives the window
        return;
    }
    m_tci->requestFrequency(want);
    m_freqWindow.start();
}

void X6200Backend::setSliceMode(int, const QString& mode)
{
    const auto idx = radioModeForNeutral(mode);
    if (!m_connected || !m_last || !m_tci || !idx || m_last->lock) {
        republishMode();
        return;
    }
    m_modeReq = *idx;
    m_modeReqFrom = m_last->mode;
    m_modeSettle.start(m_settleMs);
    m_tci->requestMode(*idx);
}

void X6200Backend::setSliceFilter(int, int lowHz, int highHz)
{
    if (!m_connected || !m_last || !m_tci) {
        republishFilter();
        return;
    }
    // A mode change still settling is the mode these edges were chosen for: the UI
    // sends the new mode's filter right after the mode, before the radio confirms it.
    const int mode = m_modeReq.value_or(m_last->mode);
    const auto f = radioFilterForSlice(mode, lowHz, highHz, m_last->kt, m_last->flo);
    if (!f) {
        republishFilter();
        return;
    }
    m_filterReq = *f;
    m_filterSettle.start(m_settleMs);
    if (m_filterWindow.isActive()) {
        m_filterQueued = *f;
        return;
    }
    m_tci->requestFilter(f->flo, f->fhi);
    m_filterWindow.start();
}

// The threshold has nowhere to go (hasAgcThreshold is false); only the mode is sent.
void X6200Backend::setSliceAgc(int, const QString& mode, int)
{
    const auto idx = radioAgcForNeutral(mode);
    if (!m_connected || !m_last || !m_tci || !idx) {
        republishAgc();
        return;
    }
    m_agcReq = *idx;
    m_agcSettle.start(m_settleMs);
    m_tci->requestAgc(*idx);
}

void X6200Backend::setPanCenter(const QString&, double, PanCenterIntent)
{
    // The pan centre is the dial on this radio; a pan drag must not retune it.
    // Click-to-tune arrives through setSliceFrequency.
    noteViewOnly();
    republishFrequency();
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
        qCWarning(lcX6200) << "setKeying(true) on the receive-only X6200 backend (canTransmit=false); refused";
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

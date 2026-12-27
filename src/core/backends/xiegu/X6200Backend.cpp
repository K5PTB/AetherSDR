#include "core/backends/xiegu/X6200Backend.h"

#include "core/backends/xiegu/X6200Credentials.h"
#include "core/backends/xiegu/X6200PanelLink.h"
#include "core/backends/xiegu/X6200TciLink.h"

#include <QDateTime>
#include <QSysInfo>
#include <QLoggingCategory>
#include <QUrl>

#include <algorithm>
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
constexpr int kTxPowerIndex = 1;
// Raw spectrum frames older than this give way to the Panel's processed ones again.
constexpr qint64 kRawStaleMs = 1000;

// The P3 controls that belong to the slice (the rest are the pan's).
bool isSliceRxControl(PanelRxControl control)
{
    return control == PanelRxControl::NoiseBlanker || control == PanelRxControl::NoiseReduction
        || control == PanelRxControl::Squelch;
}

// A slice control's value as the model reads it. Squelch: the radio's one number, no
// enable of its own, 0 = open. A 0 is off unless it is the echo of AetherSDR's own
// on-at-0 (squelchOnAtZero, as the Icom backend's m_squelchOnAtZero); a level above 0
// from anywhere ends that, so a later 0 reads as off again. An off carries no level, so
// the slice keeps the operator's last one.
void fillSliceRx(PanelRxControl control, int value, bool& squelchOnAtZero, SliceDelta& d)
{
    if (control == PanelRxControl::NoiseBlanker) {
        d.nb = value != 0;
    } else if (control == PanelRxControl::NoiseReduction) {
        d.nr = value != 0;
    } else if (control == PanelRxControl::Squelch) {
        if (value > 0) { squelchOnAtZero = false; }
        d.squelchOn = value > 0 || squelchOnAtZero;
        if (*d.squelchOn) { d.squelchLevel = value; }
    }
}
constexpr int kTxSwrIndex = 2;
constexpr int kTxMicPeakIndex = 3;
// TX:MICPEAK: the peak of the audio sent to the modulator, one reading per this many
// TX_CHRONOs (4 x 21.3 ms = ~85 ms, ~12/s). Silence reads as the HL2's floor.
constexpr int kMicPeakChronos = 4;
constexpr float kMicPeakFloorDbfs = -140.0f;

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
    initTimer(m_filterSettle, kSettleMs, &X6200Backend::expireFilter);
    initTimer(m_freqSettle, kSettleMs, &X6200Backend::onFrequencyUnconfirmed);
    initTimer(m_modeSettle, kSettleMs, &X6200Backend::onModeUnconfirmed);
    initTimer(m_agcSettle, kSettleMs, &X6200Backend::onAgcUnconfirmed);
    initTimer(m_powerSettle, kSettleMs, &X6200Backend::onPowerUnconfirmed);
    initTimer(m_lockSettle, kSettleMs, &X6200Backend::expireLock);
    initTimer(m_freqWindow, kCoalesceMs, &X6200Backend::flushFrequency);
    initTimer(m_filterWindow, kCoalesceMs, &X6200Backend::flushFilter);
    initTimer(m_keyConfirm, kKeyConfirmMs, &X6200Backend::onKeyConfirmTimeout);
    initTimer(m_txLagCheck, 100, &X6200Backend::checkTxLag);
    m_txLagCheck.setSingleShot(false);
    initTimer(m_linkProbe, kLinkProbeMs, &X6200Backend::onLinkProbe);
    m_linkProbe.setSingleShot(false);
    initTimer(m_ritWindow, kCoalesceMs, &X6200Backend::flushRit);
    initTimer(m_ritSettle, kSettleMs, &X6200Backend::expireRit);
    initTimer(m_tuneRenew, kTuneRenewMs, &X6200Backend::renewTune);
    m_tuneRenew.setSingleShot(false);
    initTimer(m_tuneConfirm, kTuneConfirmMs, &X6200Backend::onTuneConfirmTimeout);
    initTimer(m_atuRelease, kAtuHoldMs, &X6200Backend::releaseAtuKey);
    initTimer(m_cwRefusalWait, kCwRefusalWaitMs, &X6200Backend::onCwRefusalWait);
    initTimer(m_cwIdleEnd, kSettleMs * 2, &X6200Backend::onCwIdleEnd);
    // A coarse timer may fire 5% early; the hold is what makes the press a long one.
    m_atuRelease.setTimerType(Qt::PreciseTimer);
    initTimer(m_atuStart, kAtuStartMs, &X6200Backend::onAtuStartTimeout);
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        m_rxSettle[i].setSingleShot(true);
        connect(&m_rxSettle[i], &QTimer::timeout, this, [this, control] { expireRx(control); });
        m_rxWindow[i].setSingleShot(true);
        m_rxWindow[i].setInterval(kCoalesceMs);
        connect(&m_rxWindow[i], &QTimer::timeout, this, [this, control] { flushRx(control); });
    }
    // The raw-spectrum question clock (kRawAskEveryMs once the firmware has answered).
    m_rawPoll.setTimerType(Qt::PreciseTimer);
    connect(&m_rawPoll, &QTimer::timeout, this, &X6200Backend::askRawSpectrum);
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
    // profile-specific contract. The pan centre IS the dial and setPanCenter sends
    // nothing; the pan display record carries RF gain (P3) and the view's width (zoom B,
    // docs/x6200-zoom.md): the -/+ zoom cuts the view out of the radio's frames and sets
    // the radio's own zoom behind it.
    c.tuningMinHz = static_cast<double>(kHfMinHz);
    c.tuningMaxHz = static_cast<double>(kVhfMaxHz);
    c.sliceFrequencyControl = {SliceFrequencyControl::Authority::Radio, kHfMinHz, kVhfMaxHz};
    // Transmit (M3): keyed over TCI, confirmed by the Panel's own `tx` readback, TX
    // audio over the seam at 24 kHz, power as TCI's `drive` (the radio stores it).
    // Paired only: unpaired, AetherSDR listens and tunes (frequency, mode, filter, AGC
    // over TCI) but keys nothing, sends no CW text and sets no power or RIT; those are
    // greyed with receiveControlsLockedReason (Paul, 2026-12-18).
    c.canTransmit = true;
    // CW text with the radio's own keyer (TCI cw_macros, docs section 11): the CWX
    // panel and macros. Its speed is the radio's KEY Speed; cwTextControl stays empty.
    c.hasRadioSideCwKeyer = true;
    c.txPowerMaxWatts = kX6200PowerMaxW;
    c.transmitDriveControl = RadioCapabilities::TransmitDriveControl{SliceFrequencyControl::Authority::Radio,
                                                                     /*tunePowerAppliesLive*/ false};
    c.hasRadioPttReadback = true;
    // The radio's own ATU, whose matching cycle the Panel's ATU key starts (stage 3).
    // No memories AetherSDR can reach.
    c.hasTuner = true;
    c.hasRadioDialLock = true;               // LOCK, `set lock` / `ulock` (requestSliceLock)
    c.hasTunerMemories = false;
    c.hasSelectableMicInputs = false;
    c.receiveOnlyModes = neutralReceiveOnlyModes();
    // Pairing verbs (pair.request, pair.complete, unpair, status): the GUI's pairing
    // dialog drives them; the token never leaves the backend.
    c.extensionNamespaces << QStringLiteral("x6200");
    // TCI receive audio arrives in ~42.7 ms frames over the network, and over a
    // tailnet a frame was measured up to 108 ms late (p99 46 ms, 2026-12-08). The
    // engine banks this much before playing, and again after any gap, so a late frame
    // draws the bank down instead of stuttering; the cap stops delay piling up after
    // a catch-up burst. Costs ~150 ms of receive latency (Icom declares 200/400).
    c.receiveAudioPlayout = ReceiveAudioPlayout{/*prefillMs*/ 150, /*bufferCapMs*/ 400};
    c.agcModes = {QStringLiteral("off"), QStringLiteral("slow"), QStringLiteral("med"),
                  QStringLiteral("fast")};
    c.hasAgcThreshold = false;

    // The scope scale is ours (bins plus a measured preamp constant), not
    // something the radio echoes; and it is one measured point, not a calibration.
    c.radioOwnsDbmScale = false;
    c.panAmplitude = PanAmplitudeModel{/*calibratedDbm*/ false, /*binsAbsolute*/ false,
                                       /*clientPersistsDbmRange*/ false};
    c.hostModulates = false;
    c.takesTxAudioOverSeam = true;
    c.hasDaxStreams = false;
    c.usesVita49Transport = false;
    c.boardIdentity = std::nullopt;
    // Nothing to restore: the radio owns every setting (Constitution II/III).
    c.clientSettingsDomains = {};
    // No radio-side spot publication; SpotHub entries stay in the passive SpotModel.
    c.alwaysUseClientSideSpots = true;

    // P3: the receive front end over the Panel (docs/x6200-panel-controls.md section 8).
    PanDisplayControl display;
    display.fields = {PanDisplayField::RfGain, PanDisplayField::Geometry};
    // Zoom B: the view's width (requestPanDisplay). Center stays undeclared: the
    // override also takes a centre, but as a place for the view inside the radio's
    // span around the dial, never as a retune.
    display.geometry = {PanGeometryComponent::Bandwidth};
    display.localSpan = true;
    c.panDisplayControl = display;
    // The radio's own NB and NR (on/off, global), beside AetherSDR's NR modules, which
    // never gate on this. The record shows NB, NR and AGC and hides what the Panel
    // cannot do: ANF, the manual notch and APF (Paul: a hidden ANF cannot be read
    // as "ANF is off"). Authority Unknown keeps it GUI-only (no headless verb).
    c.hasRadioSideDsp = true;
    ReceiveDspControl dsp;
    dsp.modes = neutralModeList();
    dsp.features = {ReceiveDspControl::Feature::Agc, ReceiveDspControl::Feature::Nb,
                    ReceiveDspControl::Feature::Nr,
                    // RIT over TCI (section 10), +-1500 Hz; XIT has no path (TCI's are stubs).
                    ReceiveDspControl::Feature::Rit};
    // On/off only over the Panel: the level stays on the radio (Paul: grey the slider).
    dsp.switchOnly = {ReceiveDspControl::Feature::Nb, ReceiveDspControl::Feature::Nr};
    c.receiveDspControl = dsp;
    // No repeater offset over TCI or the Panel: the FM offset controls are greyed.
    c.hasFmRepeaterOffset = false;
    // The controls sweep: XIT, the speech processor, the CW transmit settings and
    // transverters are not offered on this radio. TUNE is the radio's own, at the TUNE
    // power set on the radio (not from AetherSDR); a retune stops it, so no SWR sweep.
    c.unofferedControls = {RadioCapabilities::OptionalControl::Xit,
                           RadioCapabilities::OptionalControl::TunePower, RadioCapabilities::OptionalControl::SwrSweep,
                           RadioCapabilities::OptionalControl::SpeechProcessor, RadioCapabilities::OptionalControl::CwTransmit,
                           RadioCapabilities::OptionalControl::TransverterSetup,
                           // One receiver: +RX, split and TX-slice selection; no radio profiles.
                           RadioCapabilities::OptionalControl::ReceiveSlices,
                           RadioCapabilities::OptionalControl::TxSliceSelection,
                           RadioCapabilities::OptionalControl::Profiles,
                           // One antenna connector, so no RX or TX antenna choice.
                           RadioCapabilities::OptionalControl::AntennaSelection};
    // Unpaired, the Panel refuses every `set`: the controls are greyed, not hidden.
    // TUNE needs it too (the Panel takes `tune` only from a paired session).
    if (m_rxLocked) {
        c.receiveControlsLockedReason = tr("Pair with the radio to enable %1");
        c.unofferedControls.insert(RadioCapabilities::OptionalControl::ClientTune);
    }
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
    bool lagOk = false;
    const int lag = request.params.value(QStringLiteral("x6200.txLagLimitMs")).toInt(&lagOk);
    m_txLagLimitMs = lagOk && lag > 0 ? lag : kTxLinkLagMs;

    const quint16 panelPort = portParam(request.params, "x6200.panelPort", kDefaultPanelPort);
    const quint16 tciPort = portParam(request.params, "x6200.tciPort", kDefaultTciPort);

    m_panel = new X6200PanelLink(this);
    m_tci = new X6200TciLink(this);
    connect(m_panel, &X6200PanelLink::hello, this, &X6200Backend::onHello);
    connect(m_panel, &X6200PanelLink::roundTrip, this, &X6200Backend::onRoundTrip);
    connect(m_panel, &X6200PanelLink::stateReceived, this, &X6200Backend::onState);
    connect(m_panel, &X6200PanelLink::sMeter, this, &X6200Backend::onSMeter);
    connect(m_panel, &X6200PanelLink::spectrum, this, &X6200Backend::onSpectrum);
    connect(m_panel, &X6200PanelLink::info, this, &X6200Backend::onPanelInfo);
    connect(m_panel, &X6200PanelLink::rawSpectrum, this, &X6200Backend::onRawSpectrum);
    connect(m_panel, &X6200PanelLink::linkLost, this, &X6200Backend::onLinkLost);
    connect(m_tci, &X6200TciLink::rxAudio, this, &X6200Backend::onRxAudio);
    connect(m_tci, &X6200TciLink::linkLost, this, &X6200Backend::onLinkLost);
    connect(m_panel, &X6200PanelLink::txState, this, &X6200Backend::onTxState);
    connect(m_panel, &X6200PanelLink::txMeters, this, &X6200Backend::onTxMeters);
    connect(m_tci, &X6200TciLink::txChrono, this, &X6200Backend::onTxChrono);
    connect(m_tci, &X6200TciLink::trxReply, this, &X6200Backend::onTrxReply);
    connect(m_tci, &X6200TciLink::ritOffset, this, &X6200Backend::onRitOffset);
    connect(m_tci, &X6200TciLink::cwTextDone, this, &X6200Backend::onCwTextDone);
    connect(m_tci, &X6200TciLink::cwSpeed, this, &X6200Backend::onCwSpeed);

    // The pairing token for this radio, if one was saved: read once (the cache answers a
    // reconnect) and sent as `auth` once the Panel has greeted us.
    ++m_session;
    m_credentialId = x6200CredentialId(request.host, panelPort);
    m_token.reset();
    m_authSent = false;
    m_role.reset();
    m_control.reset();
    m_unpairing = false;
    m_revokedWarned = false;
    m_raw = RawSpectrum::Unknown;
    m_rawInFlight = 0;
    m_rawLastAskMs = m_rawLastReplyMs = m_rawHoldUntilMs = 0;
    m_rawSeq = 0;
    m_rawPoll.stop();
    m_lastRawMs = 0;
    m_rawSpanHz = 0;
    m_viewHz = 0.0;
    m_viewCentreHz.reset();
    m_panPublishQueued = false;
    X6200Credentials::load(m_credentialId, this, [this, session = m_session](std::optional<QString> token) {
        if (session != m_session || m_phase == Phase::Idle) { return; }
        m_token = std::move(token);
        sendAuthIfReady();
    });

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
    failPairingRequests(m_unpairing ? tr("Unpaired.") : tr("The X6200 connection closed."));
    ++m_session;
    m_token.reset();
    m_authSent = false;
    m_role.reset();
    m_control.reset();
    m_rawPoll.stop();
    m_rawInFlight = 0;
    m_rxLocked = false;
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
    // The TCI link's close() already sent trx:0,false; for an outstanding key, and a
    // closed TCI socket ends the transmission on the radio. Nothing is emitted here.
    endTxIntent();
    // A closed Panel socket ends its TUNE and releases its held keys on the radio.
    stopTune(false);
    m_radioTune = false;
    m_ritRadio.reset();
    m_ritReq.reset();
    m_ritQueued.reset();
    m_ritWindow.stop();
    m_ritSettle.stop();
    m_ritOn = false;
    m_ritHz = 0;
    m_ritLastHz = 0;
    m_squelchOnAtZero = false;
    m_lockReq.reset();
    m_lockSettle.stop();
    m_lockRefusalSaid = false;
    m_unkeyAtMs = 0;
    m_linkSlow = false;
    m_lastRttMs = -1;
    m_linkProbe.stop();
    m_txLagCheck.stop();
    m_swrRun = 0;
    m_ownTciSetMs = 0;
    m_tciTook = false;
    m_tciIgnoredSaid = false;
    // A closed TCI socket stops this client's CW text on the radio.
    endCwText();
    m_cwPendingSpace = false;
    m_atuRelease.stop();
    m_atuStart.stop();
    m_atuKeyHeld = false;
    m_atuCycle = false;
    m_atuCycleTx = false;
    m_txFailReported = false;
    m_radioTx = false;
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
    sendAuthIfReady();
    // A modified firmware answers "psd?" with a raw frame; a stock one with "err unknown
    // command psd?", and nothing changes. One question until the first answer.
    if (m_rawWanted) {
        m_rawPoll.start(kRawRetryMs);
        askRawSpectrum();
    }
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
    m_rxLocked = !panelControlPath();       // the first capabilities say it already
    emit capabilitiesChanged();

    publishPan(state.freq, state.zoom);
    emit panRangeChanged(panId(), kPanFloorDbm, kPanCeilingDbm);
    publishPanLimits();

    MeterDef d;
    d.index = kSMeterIndex;
    d.source = QStringLiteral("SLC");
    d.name = QStringLiteral("LEVEL");
    d.unit = QStringLiteral("dBm");
    d.low = -140.0;
    d.high = -10.0;
    emit meterDefined(d);

    // TX meters from the Panel's `t W SWR ALC` (design note D6). ALC is not defined:
    // it is the radio's 0..10 bar, which on the X6200 reads about 0 whatever the
    // drive (the firmware's own levelling ignores it), and AetherSDR's TX:ALC is a
    // host ALC peak in dBFS (docs/x6200-backend-design.md, "ALC, settled").
    MeterDef fwd;
    fwd.index = kTxPowerIndex;
    fwd.source = QStringLiteral("TX");
    fwd.name = QStringLiteral("FWDPWR");
    fwd.unit = QStringLiteral("Watts");
    fwd.low = 0.0;
    fwd.high = kX6200PowerMaxW;
    emit meterDefined(fwd);
    // TX:MICPEAK: the peak of the audio this backend sends, pre-modulation (as the
    // HL2's): the level a mic-gain control acts on.
    MeterDef mic;
    mic.index = kTxMicPeakIndex;
    mic.source = QStringLiteral("TX");
    mic.name = QStringLiteral("MICPEAK");
    mic.unit = QStringLiteral("dBFS");
    mic.low = -100.0;
    mic.high = 0.0;
    emit meterDefined(mic);
    MeterDef swr;
    swr.index = kTxSwrIndex;
    swr.source = QStringLiteral("TX");
    swr.name = QStringLiteral("SWR");
    swr.unit = QStringLiteral("SWR");
    swr.low = 1.0;
    swr.high = 10.0;
    emit meterDefined(swr);

    // The receive front end (P3): RF gain in percent as the radio has it; preamp and
    // attenuator are one step each. The values follow from the state below.
    emit panRfGainInfoChanged(panId(), 0, 100, 1, QStringLiteral("%"));
    emit panPreampInfoChanged(panId(), {QStringLiteral("OFF"), QStringLiteral("PRE")});
    emit panAttenuatorInfoChanged(panId(), {QStringLiteral("OFF"), QStringLiteral("ATT")});

    publishChanges(state, true);
    publishRxLock();
}

void X6200Backend::publishChanges(const PanelState& state, bool full)
{
    const std::optional<PanelState>& prev = m_last;
    const bool refresh = full || !prev;
    const bool panMoved = refresh || prev->freq != state.freq || prev->zoom != state.zoom;

    if (panMoved) {
        publishPan(state.freq, state.zoom, prev && prev->freq != state.freq);
    }

    SliceDelta s;
    bool any = false;
    if (refresh) {
        s.panId = panId();
        s.inUse = true;
        s.active = true;
        s.txSlice = true;   // the one slice is the transmitter
        s.modeList = neutralModeList();
        // RIT as the TCI greeting reported it (off until it does): in the first delta,
        // not one of its own.
        s.ritOn = m_ritOn;
        s.ritFreq = m_ritHz;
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
    // LOCK: the operator's own (`ulock`), shown on every slice by RadioModel. A request
    // in flight holds it until the radio shows what was asked.
    if (!state.lock) { m_lockRefusalSaid = false; }
    if ((refresh || prev->ulock != state.ulock) && (!m_lockReq || *m_lockReq == state.ulock)) {
        m_lockReq.reset();
        m_lockSettle.stop();
        emit radioDialLockChanged(state.ulock);
    }
    const bool powerMoved = refresh || prev->pwr != state.pwr;
    const bool freqMoved = refresh || prev->freq != state.freq;
    const bool tuneMoved = refresh || prev->tune != state.tune;
    const bool atuMoved = refresh || prev->atu != state.atu;
    std::array<bool, kPanelRxControlCount> rxMoved{};
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        // A request in flight holds its control (a slider drag must not jump back to a
        // value the radio passed through); settleRequests publishes the confirmed one.
        rxMoved[i] = !m_rxReq[i] && (refresh || panelRxValue(control, *prev) != panelRxValue(control, state));
    }
    m_last = state;
    // NB, NR and squelch ride in the slice's own delta; RF gain, preamp and attenuator
    // are the pan's.
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        if (rxMoved[i] && isSliceRxControl(control)) {
            fillSliceRx(control, panelRxValue(control, state), m_squelchOnAtZero, s);
            any = true;
        }
    }
    if (any) { emit sliceChanged(sliceId(), s); }
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        if (rxMoved[i] && !isSliceRxControl(control)) { publishRx(control, panelRxValue(control, state)); }
    }

    if (refresh) {
        // The radio's TX state as it stands, keyed by whoever: the connect edge, or a
        // restarted radio, starts from it.
        m_radioTx = state.tx;
        TransmitDelta t;
        t.mox = state.tx;
        t.rfPower = driveForWatts(state.pwr);
        emit transmitChanged(t);
    } else {
        if (powerMoved && !m_powerReq) {
            TransmitDelta t;
            t.rfPower = driveForWatts(state.pwr);
            emit transmitChanged(t);
        }
        onTxState(state.tx);
    }
    if (freqMoved) {
        // The transmit frequency (one VFO: the dial): the ATU button bypasses a match
        // made on this frequency and tunes anywhere else. Before the ATU status below.
        TransmitDelta t;
        t.transmitFreq = static_cast<double>(state.freq) / 1.0e6;
        emit transmitChanged(t);
    }
    onTuneAtuState(state, tuneMoved, atuMoved);
}

void X6200Backend::onSMeter(double dbm)
{
    if (!m_connected) { return; }
    emit meterUpdate(QStringLiteral("SLC:LEVEL"), dbm);
}

void X6200Backend::onSpectrum(const SpectrumFrame& frame)
{
    if (!m_connected || !m_last || m_last->tx) { return; }
    if (rawFresh()) { return; }              // the raw frames are the spectrum while they flow
    if (m_rawSpanHz != 0) {
        // Raw frames stopped: back to the Panel's span before its frames are drawn.
        m_rawSpanHz = 0;
        qCInfo(lcX6200) << "raw spectrum stopped; using the Panel's processed spectrum";
        m_viewHz = std::min(m_viewHz, x6200RadioSpanHz(1, false));
        publishPanLimits();
        publishPan(m_last->freq, m_last->zoom);
    }
    emit spectrumFrameReady(0, floatBytes(toView(spectrumToDbm(frame, m_last->zoom, m_last->pre),
                                                 static_cast<double>(m_last->freq),
                                                 panSpanMhz(m_last->zoom) * 1.0e6)));
}

double X6200Backend::shownSpanMhz(int zoom) const
{
    return m_viewHz > 0.0 ? m_viewHz / 1.0e6 : panSpanMhz(zoom);
}

std::vector<float> X6200Backend::toView(std::vector<float> dbm, double centreHz, double spanHz) const
{
    if (m_viewHz <= 0.0 || !m_last) { return dbm; }
    std::vector<float> view = cropSpectrumToView(dbm, centreHz, spanHz, viewCentreHz(),
                                                 m_viewHz, static_cast<float>(kPanFloorDbm));
    return view.empty() ? dbm : view;
}

double X6200Backend::viewCentreHz() const
{
    if (!m_last) { return 0.0; }
    const auto dial = static_cast<double>(m_last->freq);
    if (!m_viewCentreHz || m_viewHz <= 0.0) { return dial; }
    return x6200ClampViewCentreHz(*m_viewCentreHz, dial, m_viewHz, panSpanMhz(m_last->zoom) * 1.0e6);
}

void X6200Backend::publishPan(qint64 dialHz, int zoom, bool retuned)
{
    const auto dial = static_cast<double>(dialHz);
    if (m_viewHz <= 0.0) {
        m_viewCentreHz.reset();              // the radio's whole span: no room to move
    } else if (m_viewCentreHz) {
        // A tune that leaves the view takes it back to the dial (a band change, a knob
        // past the edge); a tune inside it, a click on a signal, leaves the view still.
        if (retuned && std::abs(dial - *m_viewCentreHz) > m_viewHz / 2.0) {
            m_viewCentreHz.reset();
        } else {
            m_viewCentreHz = x6200ClampViewCentreHz(*m_viewCentreHz, dial, m_viewHz,
                                                    panSpanMhz(zoom) * 1.0e6);
        }
    }
    // Always published, the same values included: RadioModel republishes an unchanged
    // geometry for a non-Flex backend, which pulls back a widget that moved on its own.
    emit panCenterBandwidthChanged(panId(), m_viewCentreHz.value_or(dial) / 1.0e6, shownSpanMhz(zoom));
}

void X6200Backend::publishPanSoon()
{
    if (m_panPublishQueued) { return; }
    m_panPublishQueued = true;
    QMetaObject::invokeMethod(this, [this, session = m_session] {
        if (session != m_session) { return; }
        m_panPublishQueued = false;
        if (m_connected && m_last) { publishPan(m_last->freq, m_last->zoom); }
    }, Qt::QueuedConnection);
}

void X6200Backend::publishPanLimits()
{
    if (!m_connected) { return; }
    emit panBandwidthLimitsChanged(panId(), kX6200MinViewHz / 1.0e6,
                                   x6200RadioSpanHz(1, m_rawSpanHz != 0) / 1.0e6);
}

ReceiveDispatch X6200Backend::requestPanDisplay(const QString& panId, const QString& clientHandle,
                                                const PanDisplayRequest& request,
                                                const RadioControlCompletion& completion,
                                                const RadioControlFence& current)
{
    if (request.field != PanDisplayField::Geometry) {
        return IRadioBackend::requestPanDisplay(panId, clientHandle, request, completion, current);
    }
    if (panId != this->panId() || !request.valid() || (current && !current())) {
        return ReceiveDispatch::Unsupported;
    }
    const PanGeometryRequest geometry = std::get<PanGeometryRequest>(request.value);
    if (!m_connected || !m_last || (!geometry.bandwidthMhz && !geometry.centerMhz)) {
        return ReceiveDispatch::Unsupported;
    }
    // A width zooms; a centre (a drag, a zoom anchored at the pointer) moves the view
    // inside the radio's span, clamped at the publish. Neither retunes.
    if (geometry.bandwidthMhz) { applyViewWidth(*geometry.bandwidthMhz * 1.0e6); }
    if (geometry.centerMhz && std::isfinite(*geometry.centerMhz)) {
        m_viewCentreHz = *geometry.centerMhz * 1.0e6;
    }
    publishPanSoon();
    return ReceiveDispatch::Dispatched;
}

void X6200Backend::setPanBandwidth(const QString& id, double hz)
{
    if (!m_connected || !m_last || id != panId()) { return; }
    applyViewWidth(hz);
    publishPanSoon();
}

void X6200Backend::applyViewWidth(double hz)
{
    if (!m_last || !std::isfinite(hz) || hz <= 0.0) { return; }
    const bool raw = m_rawSpanHz != 0;
    m_viewHz = std::clamp(hz, kX6200MinViewHz, x6200RadioSpanHz(1, raw));
    // The radio's zoom behind the view: paired only, never on the air, and only when
    // it would change the radio's span (raw zoom 4 and 8 are the same 48 kHz).
    const int zoom = x6200ZoomForView(m_viewHz, raw);
    if (panelControlPath() && !m_radioTx
        && x6200RadioSpanHz(zoom, raw) != x6200RadioSpanHz(m_last->zoom, raw)) {
        if (panelSet(panelSetZoomCommand(zoom))) {
            qCInfo(lcX6200) << "zoom: view" << m_viewHz << "Hz, radio zoom" << m_last->zoom << "->" << zoom;
        }
    }
}

double X6200Backend::panSpanMhz(int zoom) const
{
    return m_rawSpanHz != 0 ? static_cast<double>(m_rawSpanHz) / 1.0e6 : kBaseSpanMhz / std::max(1, zoom);
}

bool X6200Backend::rawFresh() const
{
    return m_rawSpanHz != 0 && QDateTime::currentMSecsSinceEpoch() - m_lastRawMs < kRawStaleMs;
}

void X6200Backend::askRawSpectrum()
{
    if (!m_rawWanted || m_raw == RawSpectrum::Unsupported || !m_panel || m_phase == Phase::Idle) {
        m_rawPoll.stop();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_radioTx || now < m_rawHoldUntilMs) { return; }   // no receive spectrum on the air
    if (m_rawInFlight > 0 && now - std::max(m_rawLastReplyMs, m_rawLastAskMs) >= kRawRetryMs) {
        m_rawInFlight = 0;                   // answers that never came: free their places
    }
    const int places = m_raw == RawSpectrum::On ? kRawMaxInFlight : 1;
    if (m_rawInFlight >= places) { return; }
    if (m_panel->request(panelPsdQueryCommand())) {
        ++m_rawInFlight;
        m_rawLastAskMs = now;
    }
}

void X6200Backend::setRawWanted(bool wanted)
{
    if (wanted == m_rawWanted) { return; }
    m_rawWanted = wanted;
    qCInfo(lcX6200) << "raw spectrum" << (wanted ? "enabled" : "disabled") << "from the Display panel";
    if (!wanted) {
        m_rawPoll.stop();
        // Not fresh from now: the next processed frame takes over (onSpectrum), span and all.
        m_lastRawMs = 0;
        return;
    }
    if (m_raw == RawSpectrum::Unsupported || !m_panel || m_phase == Phase::Idle || !m_helloSeen) { return; }
    m_rawInFlight = 0;
    m_rawHoldUntilMs = 0;
    m_rawSeq = 0;                            // the radio's last frame is drawn again, not skipped
    m_rawPoll.start(m_raw == RawSpectrum::On ? kRawAskEveryMs : kRawRetryMs);
    askRawSpectrum();
}

void X6200Backend::onRawSpectrum(const RawSpectrumFrame& frame)
{
    if (m_phase == Phase::Idle || m_raw == RawSpectrum::Unsupported) { return; }
    // An answer: the next question follows shortly, whatever this frame turns out to be.
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (m_raw == RawSpectrum::Unknown) {
        m_raw = RawSpectrum::On;
        qCInfo(lcX6200) << "the firmware answers psd?: using its raw spectrum";
        if (m_rawWanted) { m_rawPoll.start(kRawAskEveryMs); }   // from now on, the question clock
    }
    m_rawInFlight = std::max(0, m_rawInFlight - 1);
    m_rawLastReplyMs = now;
    if (!m_rawWanted) { return; }            // an answer still on its way when the box was cleared
    const bool repeat = frame.seq == m_rawSeq;
    if (!m_connected || !m_last || m_last->tx) { return; }
    if (repeat && m_rawSpanHz != 0) {
        m_lastRawMs = QDateTime::currentMSecsSinceEpoch();   // nothing new, but the feed is alive
        return;
    }
    m_rawSeq = frame.seq;
    // The X6200 base's own PSD only (kind 1); a frame from just before a retune, or one
    // not around the dial, is skipped as the radio's own screen skips it.
    if (frame.kind != kRawKindBaseDbm || (frame.flags & kRawFlagSettling)) { return; }
    const qint64 off = std::llabs(static_cast<qint64>(frame.centreHz) - m_last->freq);
    if (off > static_cast<qint64>(frame.spanHz) / 4) { return; }
    std::vector<float> dbm(frame.db.size());
    const float preamp = m_last->pre ? kPreampGainDb : 0.0f;
    for (std::size_t i = 0; i < dbm.size(); ++i) {
        const float v = frame.db[i];
        dbm[i] = std::isfinite(v) ? v - preamp : static_cast<float>(kPanFloorDbm);
    }
    m_lastRawMs = QDateTime::currentMSecsSinceEpoch();
    if (frame.spanHz != m_rawSpanHz) {
        const bool started = m_rawSpanHz == 0;
        if (started) { qCInfo(lcX6200) << "raw spectrum in use:" << frame.db.size() << "bins over" << frame.spanHz << "Hz"; }
        m_rawSpanHz = frame.spanHz;
        if (started) { publishPanLimits(); }
        publishPan(m_last->freq, m_last->zoom);
    }
    emit spectrumFrameReady(0, floatBytes(toView(std::move(dbm), static_cast<double>(frame.centreHz),
                                                 static_cast<double>(frame.spanHz))));
}

void X6200Backend::onRxAudio(const std::vector<float>& mono)
{
    if (!m_connected) { return; }
    // Receive is muted while this client keys and while the radio transmits: the
    // radio keeps streaming receive audio over TCI during TX, which a Flex never
    // sends. From the key request (the radio's `tx 1` lags the RF by ~90 ms) to the
    // radio's own `tx 0`.
    if (m_txIntent || m_radioTx) { return; }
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
    m_powerSettle.stop();
    m_powerReq.reset();
    m_powerReqTenths.reset();
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        m_rxSettle[i].stop();
        m_rxWindow[i].stop();
        m_rxReq[i].reset();
        m_rxQueued[i].reset();
    }
}

// A Panel state confirms a request when its field equals what was asked for. The
// request is then done; nothing is re-published for it, the state already was.
void X6200Backend::settleRequests(const PanelState& s)
{
    if (m_freqReq && s.freq == *m_freqReq) {
        m_tciIgnoredSaid = false;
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
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        if (m_rxReq[i] && panelRxValue(control, s) == *m_rxReq[i]) {
            m_rxReq[i].reset();
            m_rxQueued[i].reset();
            m_rxSettle[i].stop();
            publishRx(control, panelRxValue(control, s));   // held while it was asked
        }
    }
    // Power: TCI carries a percent, which the radio turns into tenths of a watt by its own
    // rounding, so a tenth either side is what was asked, once it has moved at all.
    const auto tenths = std::lround(s.pwr * 10.0);
    if (m_powerReq && m_powerReqTenths
        && (tenths == *m_powerReqTenths
            || (std::abs(tenths - *m_powerReqTenths) == 1 && tenths != m_powerFromTenths))) {
        m_powerReqTenths.reset();
        // Confirmed: publish it now (publishChanges held it while the request was out).
        m_powerReq.reset();
        m_powerSettle.stop();
        TransmitDelta t;
        t.rfPower = driveForWatts(s.pwr);
        emit transmitChanged(t);
    }
}

// The snap-back: tell the UI the radio's own value again. Each control skips itself
// while its own request is still settling, so a stale value never flickers back.
void X6200Backend::republishFrequency()
{
    if (!m_connected || !m_last || m_freqReq) { return; }
    const PanelState& s = *m_last;
    publishPan(s.freq, s.zoom);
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

// The settle time passed: the radio's value again, and why it may not have moved. Not said
// of the filter (the radio bounds its edges) nor of more power (on battery it stops at 5 W).
void X6200Backend::onFrequencyUnconfirmed()
{
    const bool asked = m_freqReq.has_value();
    expireFrequency();
    if (asked) { warnTciIgnored(); }
}

void X6200Backend::onModeUnconfirmed()
{
    const bool asked = m_modeReq.has_value();
    expireMode();
    if (asked) { warnTciIgnored(); }
}

void X6200Backend::onAgcUnconfirmed()
{
    const bool asked = m_agcReq.has_value();
    expireAgc();
    if (asked) { warnTciIgnored(); }
}

void X6200Backend::onPowerUnconfirmed()
{
    const bool less = m_powerReqTenths && m_last && *m_powerReqTenths + 1 < std::lround(m_last->pwr * 10.0);
    expirePower();
    if (less) { warnTciIgnored(); }
}

void X6200Backend::flushFrequency()
{
    if (!m_freqQueued || !m_connected || !m_tci) { return; }
    const qint64 hz = *m_freqQueued;
    m_freqQueued.reset();
    if (!sendFrequency(hz)) {
        expireFrequency();
        return;
    }
    m_freqWindow.start();    // the next one waits out a fresh window
}

void X6200Backend::flushFilter()
{
    if (!m_filterQueued || !m_connected || !m_tci) { return; }
    const RadioFilter f = *m_filterQueued;
    m_filterQueued.reset();
    if (!sendFilter(f)) {
        expireFilter();
        return;
    }
    m_filterWindow.start();
}

void X6200Backend::setSliceFrequency(int, double hz)
{
    // A request, not a change: refused here when the radio would refuse it, so the
    // UI snaps back at once instead of waiting out the settle time.
    if (!m_connected || !m_last || !m_tci || !std::isfinite(hz) || hz < 0.0 || hz > 1.0e10
        || m_last->lock) {
        if (m_connected && m_last && m_last->lock && !m_last->ulock) { warnLockRefusal(); }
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
    if (!sendFrequency(want)) {
        expireFrequency();
        return;
    }
    m_freqWindow.start();
}

void X6200Backend::setSliceMode(int, const QString& mode)
{
    const auto idx = radioModeForNeutral(mode);
    if (!m_connected || !m_last || !m_tci || !idx || m_last->lock) {
        if (m_connected && m_last && m_last->lock && !m_last->ulock) { warnLockRefusal(); }
        republishMode();
        return;
    }
    m_modeReq = *idx;
    m_modeReqFrom = m_last->mode;
    m_modeSettle.start(m_settleMs);
    if (!sendMode(*idx)) { expireMode(); }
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
    if (!sendFilter(*f)) {
        expireFilter();
        return;
    }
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
    if (!sendAgc(*idx)) { expireAgc(); }
}

void X6200Backend::setPanCenter(const QString&, double, PanCenterIntent)
{
    // The pan centre is the dial on this radio; a pan drag must not retune it.
    // Click-to-tune arrives through setSliceFrequency.
    noteViewOnly();
    republishFrequency();
}

// ---- Transmit (M3, Constitution VI) ----

void X6200Backend::setKeying(bool key, const AetherSDR::TxCoordinator::Operation& operation,
                             const AetherSDR::TxCoordinator::Completion& completion)
{
    // The coordinator's fence: a key-on needs a live operation, an unkey only its
    // cleanup permit (a stale unkey must not end a newer transmission).
    if (!TxCoordinator::Command{operation, key}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    if (!key) {
        // NEVER gated by mode, band, lock or state: a guard that could swallow an
        // unkey is a stuck transmitter. Harmless when nothing is keyed.
        qCInfo(lcX6200) << "unkey requested (trx:0,false)";
        endTxIntent();
        if (m_tci) { m_tci->requestUnkey(); }
        completion.finish();
        return;
    }
    if (!m_connected || !m_last || !m_tci) { return; }
    if (m_txIntent) {
        completion.finish();   // already asked; one start per transmission
        return;
    }
    if (!panelControlPath()) {
        // Unpaired, AetherSDR only listens (Paul, 2026-12-18: a shortwave receiver that
        // tunes, never transmits). TCI would key it: a tailnet client reaches it as
        // local, past the radio's pairing and its Ask before TX.
        emit transmitFailed(tr("Not keyed: pair with the X6200 to transmit."));
        return;
    }
    if (m_linkSlow) {
        // What a slow link left queued must reach the radio before a new start, or the
        // start comes late and outlives its unkey (the hotspot run, 2026-12-18).
        emit transmitFailed(tr("Not keyed: the network to the X6200 is still catching up after a "
                               "slow transmission%1. Key again in a moment; a phone hotspot is "
                               "too slow for transmit audio.")
                                .arg(m_lastRttMs >= 0 ? tr(" (last round trip %1 ms)").arg(m_lastRttMs)
                                                      : QString()));
        if (m_panel) { m_panel->pingNow(); }
        return;
    }
    // Backstops for what the radio cannot transmit. RadioModel refuses a
    // receive-only mode first and tells the operator, so that one only logs.
    if (const auto mode = neutralModeForRadio(m_last->mode);
        mode && neutralReceiveOnlyModes().contains(*mode)) {
        qCWarning(lcX6200) << "refusing to key: the X6200 receives only in" << *mode;
        return;
    }
    if (m_last->freq > kHfMaxHz) {
        emit transmitFailed(tr("The X6200 cannot transmit above 55 MHz."));
        return;
    }
    m_txFailReported = false;
    m_txConfirmed = false;
    m_txBuf.clear();
    m_txAudioContext.reset();
    if (!m_tci->requestKey()) {
        reportTxFailure(tr("The key request could not be sent to the X6200."));
        return;
    }
    m_txIntent = true;
    m_txFirstChronoMs = 0;
    m_txChronoSamplesAfterFirst = 0;
    m_swrRun = 0;
    m_txStats = TxStats{};
    m_txStats.startMs = QDateTime::currentMSecsSinceEpoch();
    m_keyConfirm.start();
    qCInfo(lcX6200) << "key requested (trx:0,true,tci); waiting for the radio's tx 1";
    completion.finish();
}

QString X6200Backend::sendCwText(const QString& text,
                                 const AetherSDR::TxCoordinator::Operation& operation,
                                 const AetherSDR::TxCoordinator::Completion& completion)
{
    if (!operation.permitsDispatch(TxCoordinator::monotonicMs())) {
        return tr("transmit operation is no longer admitted");
    }
    if (!m_connected || !m_last || !m_tci) { return tr("radio is not connected"); }
    if (!panelControlPath()) { return tr("pair with the X6200 to send CW text"); }   // unpaired: listens only
    const std::optional<QString> mode = neutralModeForRadio(m_last->mode);
    if (!mode || (*mode != QLatin1String("CW") && *mode != QLatin1String("CWL"))) {
        return tr("the X6200 keys CW text only in CW or CW-R");
    }
    if (m_last->freq > kHfMaxHz) { return tr("the X6200 cannot transmit above 55 MHz"); }
    if (m_txIntent || m_tuneIntent || m_atuCycle) {
        return tr("AetherSDR is already transmitting on the X6200");
    }
    // Live CWX typing sends a character at a time, spaces too. The radio ignores a
    // text that keys nothing, so a lone space is held and goes in front of the next
    // text: the word gap is kept.
    if (!text.isEmpty() && text.trimmed().isEmpty()) {
        m_cwPendingSpace = true;
        completion.finish();
        return {};
    }
    const QString keyed = m_cwPendingSpace ? QStringLiteral(" ") + text : text;
    const TciCwText cw = tciCwMacrosCommand(keyed);
    if (!cw.command) { return cw.rejection; }
    m_cwPendingSpace = false;
    const int chars = static_cast<int>(keyed.size());
    if (m_cwText && m_cwChars + chars > kX6200CwQueueMax) {
        return tr("the X6200's CW buffer is full; send more once it has keyed this");
    }
    if (!m_tci->requestCwText(*cw.command)) {
        return tr("the CW text could not be sent to the X6200");
    }
    if (!m_cwText) {
        m_cwText = true;
        m_cwKeyed = m_radioTx;               // still on the air from the text before (live typing)
        m_cwChars = 0;
        qCInfo(lcX6200) << "CW text started (cw_macros)";
    }
    m_cwChars += chars;
    completion.finish();
    return {};
}

void X6200Backend::abortCwText(const AetherSDR::TxCoordinator::Operation& operation,
                               const AetherSDR::TxCoordinator::Completion& completion)
{
    // A stop needs only the cleanup permit, as an unkey; never gated on m_cwText
    // (harmless when nothing plays).
    if (!TxCoordinator::Command{operation, false}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    if (m_tci) { m_tci->requestCwStop(); }
    if (m_cwText) { qCInfo(lcX6200) << "CW text stopped (cw_macros_stop)"; }
    endCwText();
    m_cwPendingSpace = false;
    completion.finish();
}

void X6200Backend::endCwText()
{
    m_cwText = false;
    m_cwKeyed = false;
    m_cwChars = 0;
    m_cwRefusalWait.stop();
    m_cwIdleEnd.stop();
}

void X6200Backend::onCwRefusalWait()
{
    if (!m_cwText || m_cwKeyed) { return; }
    emit transmitFailed(tr("The X6200 refused the CW text: another client or the radio is on "
                           "the air, TCI is set to view only, or \"Ask before TX\" is waiting "
                           "on the radio's screen (allow it there, then send again)."));
    endCwText();
}

void X6200Backend::onCwIdleEnd()
{
    if (!m_cwText || m_radioTx) { return; }
    qCInfo(lcX6200) << "CW text over (the radio on receive, no cw_macros_empty)";
    endCwText();
}

void X6200Backend::onCwTextDone()
{
    if (!m_cwText) { return; }
    qCInfo(lcX6200) << "CW text over (cw_macros_empty)";
    endCwText();
}

void X6200Backend::onCwSpeed(int wpm)
{
    // The radio's KEY Speed, read only: setting it over TCI would take control of the
    // radio from the Panel session, so the CW speed control stays the radio's.
    if (!m_connected) { return; }
    TransmitDelta t;
    t.cwSpeed = wpm;
    emit transmitChanged(t);
}

void X6200Backend::setTune(bool on, int tunePowerPercent,
                           const AetherSDR::TxCoordinator::Operation& operation,
                           const AetherSDR::TxCoordinator::Completion& completion)
{
    // The radio's TUNE power (Settings > TX Cal): TunePower is not offered.
    Q_UNUSED(tunePowerPercent);
    // The coordinator's fence, as for MOX: a start needs a live operation, a stop only
    // its cleanup permit.
    if (!TxCoordinator::Command{operation, on}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    if (!on) {
        // NEVER gated: a guard that could swallow a stop is a stuck carrier. `tune 0`
        // also stops a TUNE the radio started (its button lit the TUNE button here).
        qCInfo(lcX6200) << "TUNE stop requested (tune 0)";
        stopTune(true);
        completion.finish();
        return;
    }
    if (!m_connected || !m_last || !m_panel) { return; }
    if (m_tuneIntent) {
        completion.finish();   // already asked; one press per tune
        return;
    }
    const auto refuse = [this](const QString& reason) {
        qCWarning(lcX6200) << "TUNE:" << reason;
        emit transmitFailed(reason);
        publishTune(m_radioTune);   // undo the button's optimistic state
    };
    if (!panelControlPath()) {
        refuse(tr("Pair with the X6200 to start TUNE from AetherSDR."));
        return;
    }
    if (m_last->freq > kHfMaxHz) {
        refuse(tr("The X6200 cannot transmit above 55 MHz."));
        return;
    }
    // A new number for each press, above any this radio session has seen (a renewal of
    // an ended tune starts nothing on the radio).
    m_tunePress = std::max<quint32>(m_tunePress + 1,
                                    static_cast<quint32>(QDateTime::currentSecsSinceEpoch()));
    if (!panelSet(panelTuneCommand(true, m_tunePress))) {
        refuse(tr("TUNE could not be sent to the X6200: it is transmitting, or the link is down."));
        return;
    }
    m_tuneIntent = true;
    m_tuneSeen = false;
    m_tuneOperation = operation;
    m_tuneRenew.start();
    m_tuneConfirm.start();
    qCInfo(lcX6200) << "TUNE requested (tune 1" << m_tunePress << "); renewed every"
                    << kTuneRenewMs << "ms while held";
    completion.finish();
}

void X6200Backend::renewTune()
{
    if (!m_tuneIntent) {
        m_tuneRenew.stop();
        return;
    }
    // Renewed only while the coordinator still permits the operation that started it:
    // a cancelled or revoked transmission stops the carrier here, not 3 s later.
    if (!TxCoordinator::Command{m_tuneOperation, true}.permitsDispatch(TxCoordinator::monotonicMs())) {
        qCInfo(lcX6200) << "TUNE: the transmission was withdrawn; stopping";
        stopTune(true);
        publishTune(m_radioTune);
        return;
    }
    if (!m_panel || !m_panel->request(panelTuneCommand(true, m_tunePress))) {
        // Not renewed: the radio ends it within its 3 s lease.
        qCWarning(lcX6200) << "TUNE: renewal could not be sent; the radio's lease will end it";
        stopTune(false);
    }
}

void X6200Backend::onTuneConfirmTimeout()
{
    if (!m_tuneIntent || m_tuneSeen) { return; }
    stopTune(true);
    const QString reason = tr("The X6200 did not start TUNE.");
    qCWarning(lcX6200) << "TUNE:" << reason;
    emit transmitFailed(reason);
    publishTune(m_radioTune);
}

void X6200Backend::stopTune(bool sendStop)
{
    m_tuneIntent = false;
    m_tuneSeen = false;
    m_tuneOperation = {};
    m_tuneRenew.stop();
    m_tuneConfirm.stop();
    if (sendStop && m_panel) { m_panel->request(panelTuneCommand(false, 0)); }
}

void X6200Backend::publishTune(bool on)
{
    if (!m_connected) { return; }
    TransmitDelta t;
    t.tune = on;
    emit transmitChanged(t);
}

// ---- RIT over TCI (section 10) ----

ReceiveDispatch X6200Backend::requestRit(bool on, int hz)
{
    if (!m_connected || !m_tci) { return ReceiveDispatch::Unsupported; }
    if (!panelControlPath()) {
        // Unpaired, AetherSDR only listens: RIT stays the radio's, shown again.
        publishRit();
        return ReceiveDispatch::Unsupported;
    }
    hz = std::clamp(hz, -kX6200RitMaxHz, kX6200RitMaxHz);         // the radio's range
    // AetherSDR sends its on/off and its offset together; the radio has one value.
    int target = hz;                         // an offset: on at it, 0 is off
    if (on && !m_ritOn) {
        target = hz != 0 ? hz : m_ritLastHz; // On: the last offset in use (none: stays off)
    } else if (!on && m_ritOn && hz == m_ritHz) {
        target = 0;                          // Off
    }
    // Off with an offset moved is the offset (on at it), as the radio's RIT knob does.
    adoptRit(target);
    if (m_ritOn != on || m_ritHz != hz) {
        publishRit();                        // at once where it is not what was asked
    }
    if (!m_ritReq && m_ritRadio && *m_ritRadio == target) {
        if (m_ritOn == on && m_ritHz == hz) { publishRit(); }   // already so
        return ReceiveDispatch::Dispatched;
    }
    m_ritReq = target;
    m_ritSettle.start();
    if (m_ritWindow.isActive()) {
        m_ritQueued = target;                // the window's end sends the latest
        return ReceiveDispatch::Dispatched;
    }
    if (!m_tci->requestRitOffset(target)) {
        expireRit();
        return ReceiveDispatch::Dispatched;
    }
    noteTciSet(true);
    m_ritWindow.start();
    return ReceiveDispatch::Dispatched;
}

void X6200Backend::flushRit()
{
    if (!m_ritQueued || !m_connected || !m_tci) { return; }
    const int target = *std::exchange(m_ritQueued, std::nullopt);
    if (!m_tci->requestRitOffset(target)) {
        expireRit();
        return;
    }
    noteTciSet(true);
    m_ritWindow.start();
}

void X6200Backend::expireRit()
{
    if (!m_ritReq) { return; }
    qCInfo(lcX6200) << "RIT request" << *m_ritReq << "Hz not confirmed; showing the radio's"
                    << m_ritRadio.value_or(0);
    m_ritReq.reset();
    m_ritQueued.reset();
    m_ritSettle.stop();
    if (m_ritRadio) { adoptRit(*m_ritRadio); }   // the radio's value is the state
    publishRit();
}

void X6200Backend::adoptRit(int hz)
{
    m_ritOn = hz != 0;
    m_ritHz = hz;
    if (hz != 0) { m_ritLastHz = hz; }
}

// The radio's rit_offset: on connect, on every change (ours, the radio's knob, another
// client's), and as the answer to a refused change.
void X6200Backend::onRitOffset(int hz)
{
    if (!m_connected) {
        m_ritRadio = hz;                     // the greeting can come before the Panel's state
        adoptRit(hz);
        return;
    }
    m_ritRadio = hz;
    if (m_ritReq) {
        if (hz != *m_ritReq) { return; }     // on its way: not yet, or a refusal the settle shows
        if (m_ritQueued) { return; }         // a newer value is waiting for the window
        m_ritReq.reset();
        m_ritSettle.stop();
        publishRit();                        // confirmed: as asked
        return;
    }
    adoptRit(hz);
    publishRit();
}

void X6200Backend::publishRit()
{
    if (!m_connected) { return; }
    SliceDelta s;
    s.ritOn = m_ritOn;
    s.ritFreq = m_ritHz;
    emit sliceChanged(sliceId(), s);
}

void X6200Backend::setAtu(bool start, const AetherSDR::TxCoordinator::Operation& operation,
                          const AetherSDR::TxCoordinator::Completion& completion)
{
    if (!TxCoordinator::Command{operation, start}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    if (!start) {
        // During a cycle: no stop exists (it runs on its own, about 3 s), and releasing
        // the key early would make the press a short one. Idle, bypass is the ATU out
        // of line, a setting: AetherSDR's ATU button bypasses a match made on this
        // frequency (Paul, 2026-12-09: AetherSDR's usual behaviour).
        if (!m_atuCycle && m_connected && m_last && m_last->atu && panelControlPath()
            && !panelSet(panelSetAtuCommand(false))) {
            qCWarning(lcX6200) << "ATU: the bypass could not be sent";
        }
        completion.finish();
        return;
    }
    if (!m_connected || !m_last || !m_panel) { return; }
    if (m_atuCycle) {
        completion.finish();   // one cycle at a time
        return;
    }
    const auto refuse = [this](const QString& reason) {
        qCWarning(lcX6200) << "ATU:" << reason;
        emit transmitFailed(reason);
        publishAtuStatus(QStringLiteral("TUNE_ABORTED"));
    };
    if (!panelControlPath()) {
        refuse(tr("Pair with the X6200 to start its ATU from AetherSDR."));
        return;
    }
    if (m_radioTx) {
        refuse(tr("The X6200 is transmitting; start its ATU from receive."));
        return;
    }
    if (m_last->freq > kHfMaxHz) {
        refuse(tr("The X6200 cannot transmit above 55 MHz."));
        return;
    }
    if (!panelSet(panelAtuKeyCommand(true))) {
        refuse(tr("The ATU key could not be sent to the X6200."));
        return;
    }
    m_atuKeyHeld = true;
    m_atuCycle = true;
    m_atuCycleTx = false;
    m_atuRelease.start();
    m_atuStart.start();
    publishAtuStatus(QStringLiteral("TUNE_IN_PROGRESS"));
    qCInfo(lcX6200) << "ATU cycle requested (key ATU held" << kAtuHoldMs << "ms)";
    completion.finish();
}

void X6200Backend::releaseAtuKey()
{
    if (!m_atuKeyHeld) { return; }
    m_atuKeyHeld = false;
    if (m_panel) { m_panel->request(panelAtuKeyCommand(false)); }
}

void X6200Backend::onAtuStartTimeout()
{
    if (!m_atuCycle || m_atuCycleTx) { return; }
    // The radio refuses an ATU press without a word: no TX on this band, or another
    // client holds control.
    const QString reason = tr("The X6200 did not start its ATU cycle (no transmit on this band, "
                              "or control is elsewhere).");
    qCWarning(lcX6200) << "ATU:" << reason;
    emit transmitFailed(reason);
    finishAtuCycle(QStringLiteral("TUNE_ABORTED"));
}

void X6200Backend::finishAtuCycle(const QString& status)
{
    m_atuCycle = false;
    m_atuCycleTx = false;
    m_atuStart.stop();
    // The key's own release still follows m_atuRelease: never early.
    publishAtuStatus(status);
}

void X6200Backend::publishAtuStatus(const QString& status)
{
    if (!m_connected) { return; }
    TransmitDelta t;
    t.atuStatusRaw = status;
    if (m_last) { t.atuEnabled = m_last->atu; }
    emit transmitChanged(t);
}

// The radio's tune and ATU fields, whoever started them. A TUNE this client holds is
// confirmed by the first tune 1 and over at the next tune 0 (its time limit, an SWR
// cut, a retune). The ATU cycle shows only as TX (onTxState follows it).
void X6200Backend::onTuneAtuState(const PanelState& state, bool tuneMoved, bool atuMoved)
{
    if (tuneMoved) {
        m_radioTune = state.tune;
        if (state.tune && m_tuneIntent && !m_tuneSeen) {
            m_tuneSeen = true;
            m_tuneConfirm.stop();
            qCInfo(lcX6200) << "the radio confirms TUNE";
        } else if (!state.tune && m_tuneIntent && m_tuneSeen) {
            qCInfo(lcX6200) << "the radio ended TUNE (its time limit, an SWR cut, or a retune)";
            stopTune(false);
        }
        publishTune(state.tune);
    }
    if (atuMoved && !m_atuCycle) {
        // In line: the radio's stored match for this band (the Success lamp); out of
        // line: bypassed (the Byp lamp), whoever switched it.
        publishAtuStatus(state.atu ? QStringLiteral("TUNE_OK") : QStringLiteral("TUNE_BYPASS"));
    }
}

void X6200Backend::setTxPower(int percent)
{
    const int want = std::clamp(percent, 0, 100);
    if (!m_connected || !m_last || !m_tci) {
        republishPower();
        return;
    }
    if (panelControlPath()) {
        // Paired: TCI's drive, a percent of the radio's scale. Confirmed by the watts the
        // radio's `pwr` then holds, which the slider shows.
        const int tenths = static_cast<int>(std::lround(wattsForDrive(want) * 10.0));
        const int held = static_cast<int>(std::lround(m_last->pwr * 10.0));
        if (!m_powerReq && held == tenths) { return; }
        if (!tciSettable() || !noteTciSet(m_tci->requestDrive(want))) {
            m_powerReq.reset();
            m_powerReqTenths.reset();
            republishPower();
            return;
        }
        m_powerReq = want;
        m_powerReqTenths = tenths;
        m_powerFromTenths = held;
        m_powerSettle.start(m_settleMs);
        return;
    }
    // Unpaired, AetherSDR only listens: the power stays the radio's, shown again (TCI's
    // drive would set it past the radio's pairing).
    republishPower();
}

ReceiveDispatch X6200Backend::requestSliceControl(int sliceId, const SliceControlRequest& request)
{
    using Field = SliceControlRequest::Field;
    // One receiver: slice 0 is the one selected and the one that transmits. Saying
    // so sends nothing; moving transmit off it is not something this radio can do.
    if (sliceId == 0 && request.valid()
        && (request.field == Field::ActiveSlice
            || (request.field == Field::TxSlice && std::get<bool>(request.value)))) {
        return ReceiveDispatch::LocalOnly;
    }
    if (sliceId == 0 && request.valid() && request.field == Field::Rit) {
        const auto rit = std::get<IncrementalTuning>(request.value);
        return requestRit(rit.enabled, rit.hz);
    }
    return IRadioBackend::requestSliceControl(sliceId, request);
}

ReceiveDispatch X6200Backend::requestTransmitControl(const TransmitControlRequest& request,
                                                     TunePowerContext context)
{
    Q_UNUSED(context);
    if (!request.valid() || request.field != TransmitControlRequest::Field::RfPower) {
        return ReceiveDispatch::Unsupported;
    }
    if (!m_connected) { return ReceiveDispatch::Unsupported; }
    setTxPower(std::get<int>(request.value));
    return ReceiveDispatch::Dispatched;
}

// ---- The receive front end (P3) ----

void X6200Backend::setPanRfGain(const QString&, int gain)
{
    requestRx(PanelRxControl::RfGain, gain);
}

void X6200Backend::setPanPreamp(const QString&, int step)
{
    requestRx(PanelRxControl::Preamp, step);
}

void X6200Backend::setPanAttenuator(const QString&, int step)
{
    requestRx(PanelRxControl::Attenuator, step);
}

ReceiveDispatch X6200Backend::requestSliceDsp(int sliceId, const SliceDspRequest& request)
{
    // The Panel has the radio's NB and NR as on/off switches; no level, no other feature.
    if (sliceId != 0 || request.field != SliceDspRequest::Field::Enabled) {
        return ReceiveDispatch::Unsupported;
    }
    PanelRxControl control;
    if (request.feature == SliceDspRequest::Feature::Nb) {
        control = PanelRxControl::NoiseBlanker;
    } else if (request.feature == SliceDspRequest::Feature::Nr) {
        control = PanelRxControl::NoiseReduction;
    } else {
        return ReceiveDispatch::Unsupported;
    }
    return requestRx(control, request.enabled ? 1 : 0) ? ReceiveDispatch::Dispatched
                                                        : ReceiveDispatch::Unsupported;
}

ReceiveDispatch X6200Backend::requestSliceLock(int sliceId, bool locked)
{
    if (sliceId != 0) { return ReceiveDispatch::Unsupported; }
    if (!m_connected || !m_last || !panelControlPath()) {
        // Unpaired, or not connected: the lock stays the radio's, shown again.
        if (m_connected && m_last) { emit radioDialLockChanged(m_last->ulock); }
        return ReceiveDispatch::Unsupported;
    }
    if (!m_lockReq && m_last->ulock == locked) {
        emit radioDialLockChanged(locked);   // already so: no echo will come
        return ReceiveDispatch::Dispatched;
    }
    if (!panelSet(panelSetLockCommand(locked))) {
        emit radioDialLockChanged(m_last->ulock);
        return ReceiveDispatch::Unsupported;
    }
    m_lockReq = locked;
    m_lockSettle.start(m_settleMs);
    return ReceiveDispatch::Dispatched;
}

void X6200Backend::expireLock()
{
    if (!m_lockReq) { return; }
    qCInfo(lcX6200) << "X6200: lock request" << *m_lockReq << "not confirmed; showing the radio's"
                    << (m_last ? int(m_last->ulock) : -1);
    m_lockReq.reset();
    if (m_connected && m_last) { emit radioDialLockChanged(m_last->ulock); }
}

void X6200Backend::warnLockRefusal()
{
    if (!m_last || m_lockRefusalSaid) { return; }
    m_lockRefusalSaid = true;
    // The operator's own LOCK shows on AetherSDR's VFO lock; this is the hold of a
    // firmware app (FT8, PSK, WSPR ...), which only closing the app ends.
    const QString who = m_last->app.isEmpty() ? tr("An app on the X6200") : tr("The X6200's %1 app").arg(m_last->app);
    emit configurationWarning(tr("%1 holds the frequency: AetherSDR cannot tune or change mode until it is closed.")
                                  .arg(who));
}

ReceiveDispatch X6200Backend::requestSliceSquelch(int sliceId, const SliceSquelchRequest& request)
{
    // One number on the radio, no enable of its own: off is 0, and so is on at 0 (open,
    // as the level says), remembered in m_squelchOnAtZero so its own 0 reads back on
    // (fillSliceRx). Not 1: the radio's SQL 1 closes on a weak band (Paul, 2026-12-17).
    if (sliceId != 0 || request.kind != SliceSquelchRequest::Kind::Manual || !request.valid()) {
        return ReceiveDispatch::Unsupported;
    }
    const int value = request.enabled ? std::clamp(request.level, 0, 100) : 0;
    const bool wasOnAtZero = m_squelchOnAtZero;
    m_squelchOnAtZero = request.enabled && value == 0;
    if (!requestRx(PanelRxControl::Squelch, value)) {
        m_squelchOnAtZero = wasOnAtZero;
        return ReceiveDispatch::Unsupported;
    }
    // Off <-> on at 0 sends the radio nothing new (it is at 0 either way), so no echo
    // will publish it: the enable is shown here.
    constexpr int sq = static_cast<int>(PanelRxControl::Squelch);
    if (!m_rxReq[sq] && m_last && panelRxValue(PanelRxControl::Squelch, *m_last) == 0) {
        republishRx(PanelRxControl::Squelch);
    }
    return ReceiveDispatch::Dispatched;
}

bool X6200Backend::requestRx(PanelRxControl control, int value)
{
    const int i = static_cast<int>(control);
    if (!m_connected || !m_last || !panelControlPath() || value < 0 || value > panelRxMaximum(control)) {
        republishRx(control);                // the control shows the radio's value again
        return false;
    }
    if (!m_rxReq[i] && panelRxValue(control, *m_last) == value) { return true; }   // already so
    m_rxReq[i] = value;
    m_rxSettle[i].start(m_settleMs);
    if (m_rxWindow[i].isActive()) {
        m_rxQueued[i] = value;               // the window's end sends the latest
        return true;
    }
    if (!panelSet(panelSetRxCommand(control, value))) {
        expireRx(control);
        return false;
    }
    m_rxWindow[i].start();
    return true;
}

void X6200Backend::flushRx(PanelRxControl control)
{
    const int i = static_cast<int>(control);
    if (!m_rxQueued[i] || !m_connected) { return; }
    const int value = *std::exchange(m_rxQueued[i], std::nullopt);
    if (!panelSet(panelSetRxCommand(control, value))) {
        expireRx(control);
        return;
    }
    m_rxWindow[i].start();
}

void X6200Backend::expireRx(PanelRxControl control)
{
    const int i = static_cast<int>(control);
    if (!m_rxReq[i]) { return; }
    qCInfo(lcX6200) << "X6200: receive control" << i << "request" << *m_rxReq[i]
                    << "not confirmed; showing the radio's"
                    << (m_last ? panelRxValue(control, *m_last) : -1);
    m_rxReq[i].reset();
    m_rxQueued[i].reset();
    m_rxSettle[i].stop();
    republishRx(control);
}

void X6200Backend::republishRx(PanelRxControl control)
{
    if (!m_connected || !m_last || m_rxReq[static_cast<int>(control)]) { return; }
    publishRx(control, panelRxValue(control, *m_last));
}

void X6200Backend::publishRx(PanelRxControl control, int value)
{
    switch (control) {
    case PanelRxControl::RfGain: emit panRfGainChanged(panId(), value); return;
    case PanelRxControl::Preamp: emit panPreampChanged(panId(), value); return;
    case PanelRxControl::Attenuator: emit panAttenuatorChanged(panId(), value); return;
    case PanelRxControl::NoiseBlanker:
    case PanelRxControl::NoiseReduction:
    case PanelRxControl::Squelch: break;
    }
    SliceDelta d;
    fillSliceRx(control, value, m_squelchOnAtZero, d);
    emit sliceChanged(sliceId(), d);
}

void X6200Backend::republishPower()
{
    if (!m_connected || !m_last || m_powerReq) { return; }
    TransmitDelta t;
    t.rfPower = driveForWatts(m_last->pwr);
    emit transmitChanged(t);
}

void X6200Backend::expirePower()
{
    if (m_powerReq) {
        qCInfo(lcX6200) << "X6200: drive request" << *m_powerReq << "% not confirmed (on battery the radio stops at 5 W)";
    }
    m_powerReq.reset();
    m_powerReqTenths.reset();
    republishPower();
}

void X6200Backend::submitTxAudio(const QByteArray& int16Stereo, int sampleRateHz,
                                 TxAudioSource source, const TxCoordinator::Context& context)
{
    Q_UNUSED(source);
    if (!context.permitsDispatch(TxCoordinator::monotonicMs())) { return; }
    // The PTT gate is the backend's (the engine does not gate this tap): audio flows
    // only while this client's key is requested and not ended.
    if (!m_connected || !m_txIntent) { return; }
    if (sampleRateHz != static_cast<int>(X6200TciLink::kSampleRateHz)) {
        if (!m_txRateWarned) {
            m_txRateWarned = true;
            qCWarning(lcX6200) << "TX audio at" << sampleRateHz << "Hz dropped: the seam rate is 24 kHz";
        }
        return;
    }
    if (!m_txAudioContext || !m_txAudioContext->sameContext(context)) {
        m_txBuf.clear();   // a new producer's audio does not follow the old one's
        m_txAudioContext = context;
    }
    const qsizetype frames = int16Stereo.size() / static_cast<qsizetype>(2 * sizeof(qint16));
    const auto* src = reinterpret_cast<const qint16*>(int16Stereo.constData());
    for (qsizetype i = 0; i < frames; ++i) {
        const float v = (src[2 * i] + src[2 * i + 1]) * 0.5f / 32768.0f;
        m_txStats.peakIn = std::max(m_txStats.peakIn, std::abs(v));
        m_txBuf.push_back(v);
    }
    m_txStats.samplesIn += frames;
    // Bounded: the oldest goes first, so latency never grows past the cap.
    while (m_txBuf.size() > kTxBufferMaxSamples) { m_txBuf.pop_front(); }
}

int X6200Backend::finishTxAudio(const TxCoordinator::Context& context)
{
    if (!m_txIntent || !m_txAudioContext || !m_txAudioContext->sameContext(context)) { return 0; }
    const auto rate = static_cast<std::size_t>(X6200TciLink::kSampleRateHz);
    return static_cast<int>((m_txBuf.size() * 1000 + rate - 1) / rate);
}

void X6200Backend::onTxChrono(int samples)
{
    // Asked only while this client is keyed with ,tci. Exactly what was asked for;
    // silence for what the buffer lacks, never a repeat (Constitution VI: nothing
    // stale on the air). Not answered once our intent ended: the radio then stops.
    if (!m_connected || !m_txIntent || !m_tci || samples <= 0) { return; }
    const auto n = static_cast<std::size_t>(samples);
    std::vector<float> out(n, 0.0f);
    const std::size_t take = std::min(n, m_txBuf.size());
    std::copy_n(m_txBuf.begin(), take, out.begin());
    m_txBuf.erase(m_txBuf.begin(), m_txBuf.begin() + static_cast<std::ptrdiff_t>(take));
    for (const float v : out) { m_micPeakWindow = std::max(m_micPeakWindow, std::abs(v)); }
    if (++m_micPeakChronos >= kMicPeakChronos) {
        emit meterUpdate(QStringLiteral("TX:MICPEAK"),
                         m_micPeakWindow > 0.0f ? 20.0f * std::log10(m_micPeakWindow) : kMicPeakFloorDbfs);
        m_micPeakWindow = 0.0f;
        m_micPeakChronos = 0;
    }
    ++m_txStats.chronos;
    // The radio asks on its own clock: the first ask is the reference, each later one
    // is n samples more of real time (checkTxLag).
    if (m_txFirstChronoMs == 0) {
        m_txFirstChronoMs = QDateTime::currentMSecsSinceEpoch();
        m_txLagCheck.start();
    } else {
        m_txChronoSamplesAfterFirst += static_cast<qint64>(n);
    }
    m_txStats.samplesOut += static_cast<qint64>(n);
    m_txStats.silencePadded += static_cast<qint64>(n - take);
    m_tci->sendTxAudio(out);
}

void X6200Backend::onTxState(bool tx)
{
    if (!m_connected || tx == m_radioTx) { return; }
    m_radioTx = tx;
    TransmitDelta t;
    t.mox = tx;
    emit transmitChanged(t);
    emit keyingStateConfirmed(tx);
    // The ATU cycle shows only as TX: over when TX ends, matched if the ATU is in line.
    if (m_atuCycle) {
        if (tx && !m_atuCycleTx) {
            m_atuCycleTx = true;
            m_atuStart.stop();
            qCInfo(lcX6200) << "the radio's ATU cycle is transmitting";
        } else if (!tx && m_atuCycleTx) {
            const bool inLine = m_last && m_last->atu;
            qCInfo(lcX6200) << "ATU cycle over; ATU in line:" << inLine;
            finishAtuCycle(inLine ? QStringLiteral("TUNE_SUCCESSFUL") : QStringLiteral("TUNE_FAIL_BYPASS"));
        }
    }
    if (tx) {
        if (m_cwText) {
            m_cwKeyed = true;
            m_cwRefusalWait.stop();
            m_cwIdleEnd.stop();
        }
        if (m_txIntent && !m_txConfirmed) {
            m_txConfirmed = true;
            m_keyConfirm.stop();
            qCInfo(lcX6200) << "the radio confirms TX";
        }
        return;
    }
    qCInfo(lcX6200) << "the radio reports RX (tx 0)";
    if (m_unkeyAtMs != 0) {
        const qint64 tail = QDateTime::currentMSecsSinceEpoch() - std::exchange(m_unkeyAtMs, 0);
        if (tail > kTxTailWarnMs) {
            qCWarning(lcX6200) << "the radio was on the air" << tail << "ms after our unkey";
            emit configurationWarning(tr("The X6200 stayed on the air %1 s after AetherSDR unkeyed: the "
                                         "network to it is slow (a phone hotspot?). Keying waits until "
                                         "it has caught up.")
                                          .arg(static_cast<double>(tail) / 1000.0, 0, 'f', 1));
            setLinkSlow(QStringLiteral("on the air %1 ms after the unkey").arg(tail));
        }
    }
    if (m_cwText) { m_cwIdleEnd.start(m_settleMs * 2); }
    // TX meter presentation ends with the transmission.
    emit meterUpdate(QStringLiteral("TX:FWDPWR"), 0.0);
    if (m_txIntent && m_txConfirmed) {
        // The radio's SWR stop is said only on its own screen: told here when the SWR
        // stayed high up to the end (kSwrStopMin).
        if (m_swrRun >= kSwrStopReadings) {
            qCWarning(lcX6200) << "the radio ended our TX with the SWR at" << m_swrLast;
            reportTxFailure(tr("The X6200 stopped the transmission with the SWR at %1:1, most "
                               "likely its SWR protection (set on the radio). Check the antenna "
                               "and its cable.").arg(m_swrLast, 0, 'f', 1));
        } else {
            reportTxFailure(tr("The X6200 ended the transmission (no TX audio for 0.5 s, its "
                               "3-minute limit, its SWR protection, or a stop at the radio)."));
        }
        endTxIntent();
    }
}

void X6200Backend::onTxMeters(double watts, double swr, double alc)
{
    Q_UNUSED(alc);   // the radio's 0..10 bar, not TX:ALC's dBFS: not published
    if (!m_connected || !m_radioTx) { return; }
    if (m_txIntent) {
        m_txStats.peakWatts = std::max(m_txStats.peakWatts, watts);
        m_txStats.peakSwr = std::max(m_txStats.peakSwr, swr);
    }
    emit meterUpdate(QStringLiteral("TX:FWDPWR"), watts);
    if (swr >= 1.0) { emit meterUpdate(QStringLiteral("TX:SWR"), swr); }
    // The SWR run of our own voice/data transmission, which tells why the radio ended it
    // (onTxState). Not the radio's TUNE or ATU cycle, whose SWR is high by nature; not CW
    // text, which the radio's break-in takes off the air between words anyway.
    if (!(m_txIntent && m_txConfirmed)) {
        m_swrRun = 0;
        return;
    }
    m_swrRun = swr >= kSwrStopMin ? m_swrRun + 1 : 0;
    m_swrLast = swr;
}

void X6200Backend::stopOwnTx(const QString& reason)
{
    m_swrRun = 0;
    if (m_txIntent) {
        reportTxFailure(reason);
        endTxIntent();
        if (m_tci) { m_tci->requestUnkey(); }
    }
    if (m_cwText) {
        qCWarning(lcX6200) << "CW text stopped:" << reason;
        if (m_tci) { m_tci->requestCwStop(); }
        endCwText();
        emit transmitFailed(reason);
    }
}

void X6200Backend::checkTxLag()
{
    if (!m_txIntent || m_txFirstChronoMs == 0) {
        m_txLagCheck.stop();
        return;
    }
    // Real time since the first ask, less the audio asked for since: how far behind the
    // radio's asks reach us. Asks that stop altogether count too (this runs on a timer).
    const qint64 elapsed = QDateTime::currentMSecsSinceEpoch() - m_txFirstChronoMs;
    const qint64 asked = m_txChronoSamplesAfterFirst * 1000 / static_cast<qint64>(X6200TciLink::kSampleRateHz);
    const qint64 lag = elapsed - asked;
    if (lag <= m_txLagLimitMs) { return; }
    qCWarning(lcX6200) << "TX audio asks" << lag << "ms behind real time: unkeying";
    stopOwnTx(tr("Transmission stopped: the network to the X6200 is %1 ms behind with the transmit "
                 "audio, so the radio would stay on the air after you let go. Transmit over home "
                 "Wi-Fi or Ethernet; a phone hotspot is too slow.").arg(lag));
    setLinkSlow(QStringLiteral("TX audio %1 ms behind").arg(lag));
}

void X6200Backend::setLinkSlow(const QString& why)
{
    if (!m_linkSlow) { qCInfo(lcX6200) << "link slow (" << why << "): keying waits until it catches up"; }
    m_linkSlow = true;
    m_linkProbe.start();
    if (m_panel) { m_panel->pingNow(); }
}

void X6200Backend::onLinkProbe()
{
    if (!m_linkSlow || !m_panel || !m_connected) {
        m_linkProbe.stop();
        return;
    }
    m_panel->pingNow();
}

void X6200Backend::onRoundTrip(int ms)
{
    m_lastRttMs = ms;
    if (m_linkSlow && ms <= kLinkOkRttMs && !m_radioTx) {
        m_linkSlow = false;
        m_linkProbe.stop();
        qCInfo(lcX6200) << "link caught up (round trip" << ms << "ms): keying allowed again";
    }
}

void X6200Backend::onTrxReply(bool keyed)
{
    // Not a truth path for the TX state (the Panel's tx is). A false while our key
    // is out is the radio refusing it, or ending it: either way the request is over
    // and is NOT retried; the operator keys again.
    if (!m_connected || keyed) { return; }
    if (m_cwText && !m_txIntent) {
        // The same line is the radio's refusal (before it keys, no cw_macros_empty), its
        // cut (cw_macros_empty follows) and its every back-to-receive, which can come
        // before the cw_macros_empty of a text that went whole (Paul's live test,
        // 2026-12-17: live typing read as "stopped" on almost every character). Keyed,
        // the session waits for its end; not yet keyed, TX or the end may still follow.
        if (!m_cwKeyed) { m_cwRefusalWait.start(); }
        return;
    }
    if (!m_txIntent) { return; }
    if (!m_txConfirmed) {
        reportTxFailure(tr("The X6200 refused to transmit: another client or the radio is on "
                           "the air, TCI is set to view only, or \"Ask before TX\" is waiting on "
                           "the radio's screen (allow it there, then key again)."));
    } else {
        reportTxFailure(tr("The X6200 ended the transmission (no TX audio for 0.5 s, its "
                           "3-minute limit, or a stop at the radio)."));
    }
    endTxIntent();
}

void X6200Backend::onKeyConfirmTimeout()
{
    if (!m_txIntent || m_txConfirmed) { return; }
    reportTxFailure(tr("The X6200 did not start transmitting within %1 s; the key request "
                       "was withdrawn.").arg(kKeyConfirmMs / 1000));
    endTxIntent();
    if (m_tci) { m_tci->requestUnkey(); }   // in case it keys late
    // Late, or never: either way what is queued must drain before a new start.
    setLinkSlow(QStringLiteral("key not confirmed in %1 ms").arg(kKeyConfirmMs));
}

void X6200Backend::endTxIntent()
{
    if (m_txIntent) {
        const qint64 ms = QDateTime::currentMSecsSinceEpoch() - m_txStats.startMs;
        qCInfo(lcX6200).nospace()
            << "TX summary: " << ms << " ms from key request, confirmed " << m_txConfirmed
            << ", " << m_txStats.chronos << " chronos answered (" << m_txStats.samplesOut
            << " samples, " << m_txStats.silencePadded << " silence-padded), audio in "
            << m_txStats.samplesIn << " samples peak " << m_txStats.peakIn << ", peak "
            << m_txStats.peakWatts << " W, peak SWR " << m_txStats.peakSwr;
        // The mic meter's presentation ends with this client's transmission.
        if (m_connected) { emit meterUpdate(QStringLiteral("TX:MICPEAK"), kMicPeakFloorDbfs); }
    }
    if (m_txIntent && m_radioTx) { m_unkeyAtMs = QDateTime::currentMSecsSinceEpoch(); }
    m_txLagCheck.stop();
    m_txFirstChronoMs = 0;
    m_txChronoSamplesAfterFirst = 0;
    m_swrRun = 0;
    m_micPeakWindow = 0.0f;
    m_micPeakChronos = 0;
    m_txIntent = false;
    m_txConfirmed = false;
    m_keyConfirm.stop();
    m_txBuf.clear();
    m_txAudioContext.reset();
}

void X6200Backend::reportTxFailure(const QString& reason)
{
    if (m_txFailReported || !m_connected) { return; }
    m_txFailReported = true;
    qCWarning(lcX6200) << "TX:" << reason;
    emit transmitFailed(reason);
}

void X6200Backend::invokeExtension(const QString& ns, const QString& verb,
                                   quint64 requestId, const QVariant& arg)
{
    const auto fail = [&](const QString& reason) {
        if (requestId != 0) { emit extensionError(requestId, reason); }
    };
    if (ns != QLatin1String("x6200")) {
        fail(QStringLiteral("x6200: no extension '%1.%2'").arg(ns, verb));
        return;
    }
    if (verb == QLatin1String("raw.set")) {        // TEMPORARY: see m_rawWanted
        setRawWanted(arg.toBool());
        if (requestId != 0) { emit extensionResult(requestId, QVariantMap{{QStringLiteral("raw"), m_rawWanted}}); }
        return;
    }
    if (verb == QLatin1String("status")) {
        if (requestId != 0) { emit extensionResult(requestId, pairingStatus()); }
        return;
    }
    if (!m_connected || !m_panel) {
        fail(tr("Connect to the X6200 first."));
        return;
    }
    if (verb == QLatin1String("pair.request")) {
        if (m_pairRequestId != 0 || m_pairCompleteId != 0) {
            fail(tr("A pairing step is already waiting for the radio."));
            return;
        }
        if (!m_panel->request(panelPairRequestCommand())) {
            fail(tr("The pairing request could not be sent."));
            return;
        }
        m_pairRequestId = requestId != 0 ? requestId : 1;
        qCInfo(lcX6200) << "pairing: asked the radio to show a code";
        return;
    }
    if (verb == QLatin1String("pair.complete")) {
        if (m_pairRequestId != 0 || m_pairCompleteId != 0) {
            fail(tr("A pairing step is already waiting for the radio."));
            return;
        }
        const auto cmd = panelPairCommand(arg.toString().trimmed(),
                                          QStringLiteral("AetherSDR ") + QSysInfo::machineHostName());
        if (!cmd) {
            fail(tr("The code is the six digits shown on the radio."));
            return;
        }
        if (!m_panel->request(cmd)) {
            fail(tr("The code could not be sent."));
            return;
        }
        m_pairCompleteId = requestId != 0 ? requestId : 1;
        qCInfo(lcX6200) << "pairing: code sent";
        return;
    }
    if (verb == QLatin1String("unpair")) {
        // The radio forgets this session and closes the socket; AetherSDR then
        // reconnects view-only. Forgotten here whatever the radio says.
        X6200Credentials::forget(m_credentialId);
        m_token.reset();
        const bool sent = (m_role && m_role->role != PanelRole::View) && m_panel->request(panelUnpairCommand());
        m_unpairing = sent;
        qCInfo(lcX6200) << "pairing: unpaired" << (sent ? "(the radio was told)" : "(this machine only)");
        if (requestId != 0) { emit extensionResult(requestId, QVariantMap{{QStringLiteral("radioTold"), sent}}); }
        return;
    }
    fail(QStringLiteral("x6200: no extension '%1.%2'").arg(ns, verb));
}

bool X6200Backend::panelControlPath() const
{
    return m_panel && m_role && m_role->role != PanelRole::View;
}

bool X6200Backend::panelSet(const std::optional<QString>& command)
{
    if (!command || !m_panel) { return false; }
    // m_tciTook: a TCI setting of ours went out since the last `ctl` line, so control is
    // with our own TCI link whatever that line said.
    if (m_tciTook || !(m_control && m_control->mine)) {
        // P2: an operator action here takes control as the radio's knob would, but
        // never from a transmission (the radio refuses that too).
        if (m_radioTx) {
            qCInfo(lcX6200) << "control: not taken while the radio transmits; request refused";
            return false;
        }
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        if ((m_tciTook || now - m_lastTakeMs > 1000) && m_panel->request(panelControlTakeCommand())) {
            m_lastTakeMs = now;
            m_tciTook = false;
        }
    }
    return m_panel->request(command);
}

bool X6200Backend::tciSettable() const
{
    // On the air the radio would take a setting from the TCI client that keyed, and a
    // tune would move the transmitter mid-over. Refused here, as the Panel refuses it.
    if (m_tci && (m_radioTx || m_txIntent)) {
        qCInfo(lcX6200) << "TCI: no setting while transmitting; request refused";
        return false;
    }
    return m_tci;
}

bool X6200Backend::noteTciSet(bool sent)
{
    if (sent) {
        m_ownTciSetMs = QDateTime::currentMSecsSinceEpoch();
        m_tciTook = true;
    }
    return sent;
}

bool X6200Backend::sendFrequency(qint64 hz)
{
    return tciSettable() && noteTciSet(m_tci->requestFrequency(hz));
}

bool X6200Backend::sendMode(int radioMode)
{
    return tciSettable() && noteTciSet(m_tci->requestMode(radioMode));
}

bool X6200Backend::sendFilter(const RadioFilter& f)
{
    return tciSettable() && noteTciSet(m_tci->requestFilter(f.flo, f.fhi));
}

bool X6200Backend::sendAgc(int radioAgc)
{
    return tciSettable() && noteTciSet(m_tci->requestAgc(radioAgc));
}

void X6200Backend::warnTciIgnored()
{
    // The radio answers a refused TCI setting with its own value and no reason, and does
    // not tell its "Clients" setting. Said once, until a setting is taken again.
    if (m_tciIgnoredSaid || !m_connected || !m_last || m_last->lock || m_radioTx || m_txIntent) { return; }
    m_tciIgnoredSaid = true;
    emit configurationWarning(tr("The X6200 did not take the change. If this keeps happening, check that it lets "
                                 "TCI programs operate it: on the radio, Settings > General > TCI SERVER, "
                                 "Clients: Operate."));
}

void X6200Backend::snapBackPending()
{
    // A Panel refusal: nothing asked over the Panel will come; show the radio's values
    // now rather than after the settle time. What went over TCI is not the Panel's to refuse.
    for (int i = 0; i < kPanelRxControlCount; ++i) { expireRx(static_cast<PanelRxControl>(i)); }
}

void X6200Backend::sendAuthIfReady()
{
    if (m_authSent || !m_token || !m_helloSeen || !m_panel || m_phase == Phase::Idle) { return; }
    if (m_panel->request(panelAuthCommand(*m_token))) {
        m_authSent = true;
        qCInfo(lcX6200) << "pairing: sent the saved token";
    }
}

QVariantMap X6200Backend::pairingStatus() const
{
    QVariantMap m;
    const bool paired = m_role && m_role->role != PanelRole::View;
    m.insert(QStringLiteral("connected"), m_connected);
    m.insert(QStringLiteral("paired"), paired);
    m.insert(QStringLiteral("tokenSaved"), m_token.has_value());
    if (m_role) {
        m.insert(QStringLiteral("role"), m_role->role == PanelRole::Admin ? QStringLiteral("admin")
                 : m_role->role == PanelRole::Operate ? QStringLiteral("operate") : QStringLiteral("view"));
        m.insert(QStringLiteral("transmit"), m_role->tx);
        m.insert(QStringLiteral("name"), m_role->name);
    }
    if (m_control) {
        const PanelControl& c = *m_control;
        m.insert(QStringLiteral("control"),
                 c.holder == PanelControlHolder::Local ? QStringLiteral("the radio's front panel")
                 : c.holder == PanelControlHolder::Tci ? QStringLiteral("a TCI program")
                 : c.holder == PanelControlHolder::Browser ? c.name : QStringLiteral("nobody"));
        m.insert(QStringLiteral("mine"), c.mine);
    }
    return m;
}

void X6200Backend::publishPairing()
{
    if (m_connected) { emit extensionStatus(QStringLiteral("x6200"), QStringLiteral("pairing"), pairingStatus()); }
    publishRxLock();
}

void X6200Backend::publishRxLock()
{
    const bool locked = m_connected && !panelControlPath();
    if (locked == m_rxLocked) { return; }
    m_rxLocked = locked;
    if (m_connected) { emit capabilitiesChanged(); }
}

void X6200Backend::failPairingRequests(const QString& reason)
{
    for (quint64* id : {&m_pairRequestId, &m_pairCompleteId}) {
        if (*id != 0) {
            emit extensionError(*id, reason);
            *id = 0;
        }
    }
}

void X6200Backend::onPanelInfo(const PanelLine& line)
{
    if (m_phase == Phase::Idle) { return; }
    switch (line.kind) {
    case PanelLineKind::Role:
        if (const auto role = parsePanelRole(line.text)) {
            m_role = role;
            qCInfo(lcX6200) << "pairing: role" << int(role->role) << "transmit" << role->tx;
            publishPairing();
        }
        return;
    case PanelLineKind::Ctl:
        if (const auto ctl = parsePanelCtl(line.text)) {
            const bool wasMine = m_control && m_control->mine;
            m_control = ctl;
            if (ctl->holder == PanelControlHolder::Tci) { m_tciTook = false; }   // this line says it
            // Not ours: the next Panel setting takes control at once, whenever the last
            // `control take` was (our own TCI setting may have moved it since).
            if (!ctl->mine) { m_lastTakeMs = 0; }
            // Told once when control leaves us, except to our own keying: a TCI start
            // borrows control and the radio gives it back when the over ends.
            // Our own TCI settings (frequency, mode, RIT ...) move control to TCI the same way, and our CW
            // text borrows it as a key does.
            const bool ownKeying = ctl->holder == PanelControlHolder::Tci
                && (m_txIntent || m_radioTx || m_cwText
                    || QDateTime::currentMSecsSinceEpoch() - m_ownTciSetMs < 3000);
            if (wasMine && !ctl->mine && !ownKeying) {
                emit configurationWarning(tr("Control of the X6200 went to %1. Changing something in "
                                             "AetherSDR takes it back.").arg(pairingStatus()
                                             .value(QStringLiteral("control")).toString()));
            }
            publishPairing();
        }
        return;
    case PanelLineKind::PairingShown:
        if (m_pairRequestId != 0) {
            emit extensionResult(m_pairRequestId, QVariantMap{{QStringLiteral("message"),
                tr("The radio is showing a 6-digit code for 2 minutes.")}});
            m_pairRequestId = 0;
        }
        return;
    case PanelLineKind::Paired: {
        const auto paired = parsePanelPaired(line.text);
        if (!paired || m_pairCompleteId == 0) { return; }
        const quint64 id = std::exchange(m_pairCompleteId, 0);
        m_token = paired->token;
        m_authSent = true;                 // this socket is already the paired session
        m_revokedWarned = false;
        qCInfo(lcX6200) << "pairing: paired";
        X6200Credentials::save(m_credentialId, paired->token, this,
                               [this, id, role = paired->role, tx = paired->tx](bool persisted) {
            emit extensionResult(id, QVariantMap{
                {QStringLiteral("role"), role == PanelRole::Admin ? QStringLiteral("admin") : QStringLiteral("operate")},
                {QStringLiteral("transmit"), tx},
                {QStringLiteral("persisted"), persisted}});
        });
        return;
    }
    case PanelLineKind::Err: {
        const QString& t = line.text;
        if (t.startsWith(QLatin1String("pairing paused")) && m_pairRequestId != 0) {
            emit extensionError(std::exchange(m_pairRequestId, 0), tr("The radio says: %1").arg(t));
        } else if ((t.startsWith(QLatin1String("pairing refused")) || t.startsWith(QLatin1String("pair ")))
                   && m_pairCompleteId != 0) {
            emit extensionError(std::exchange(m_pairCompleteId, 0),
                                tr("The radio refused the code: it was wrong or has expired. Ask for a new one."));
        } else if (t == QLatin1String("unknown command psd?")) {
            m_raw = RawSpectrum::Unsupported;
            m_rawPoll.stop();
            m_rawInFlight = 0;
            qCInfo(lcX6200) << "stock firmware (no raw spectrum): using the Panel's processed spectrum";
        } else if (t.startsWith(QLatin1String("psd:"))) {
            // "no spectrum yet" or "busy": that question is answered; hold the rest a while.
            const qint64 now = QDateTime::currentMSecsSinceEpoch();
            m_rawInFlight = std::max(0, m_rawInFlight - 1);
            m_rawLastReplyMs = now;
            m_rawHoldUntilMs = now + kRawRetryMs;
        } else if (t.startsWith(QLatin1String("tune")) || t == QLatin1String("this session may not transmit")) {
            // "tune: <why>", "tune stopped: no renewal from the page", or a session the
            // pairing did not allow to transmit.
            if (m_tuneIntent) {
                stopTune(false);
                qCWarning(lcX6200) << "TUNE: the radio says" << t.left(80);
                emit transmitFailed(tr("The X6200 refused TUNE: %1").arg(t.left(80)));
                publishTune(m_radioTune);
            }
        } else if (t.startsWith(QLatin1String("controlled by")) || t.startsWith(QLatin1String("busy"))
                   || t.startsWith(QLatin1String("view only"))) {
            qCInfo(lcX6200) << "control: the radio refused a setting:" << t.left(80);
            snapBackPending();
            if (m_tuneIntent && !m_tuneSeen) {
                stopTune(false);
                emit transmitFailed(tr("The X6200 refused TUNE: %1").arg(t.left(80)));
                publishTune(m_radioTune);
            }
        } else if (t.startsWith(QLatin1String("unknown session")) || t.startsWith(QLatin1String("session revoked"))) {
            m_role.reset();
            publishPairing();
            if (!m_revokedWarned) {
                m_revokedWarned = true;
                emit configurationWarning(tr("The X6200 no longer accepts this machine's pairing. RF gain, "
                                             "preamp and the other Panel controls need it: pair again."));
            }
        }
        return;
    }
    default:
        return;
    }
}

}  // namespace AetherSDR::xiegu

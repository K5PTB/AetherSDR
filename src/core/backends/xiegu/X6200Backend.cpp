#include "core/backends/xiegu/X6200Backend.h"

#include "core/backends/xiegu/X6200Credentials.h"
#include "core/backends/xiegu/X6200PanelLink.h"

#include <QDateTime>
#include <QLoggingCategory>
#include <QSysInfo>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace AetherSDR::xiegu {

Q_LOGGING_CATEGORY(lcX6200, "aether.backend.x6200")

namespace {

// The Panel's spectrum is 100 kHz at zoom 1 and narrows with it (command table 1.4).
constexpr double kBaseSpanMhz = 0.1;
// What a bin outside the radio's data is drawn as. The baseband never reports below -126
// dBm and the preamp correction can take a bin a little under that.
constexpr double kPanFloorDbm = -130.0;
// Raw spectrum frames older than this give way to the Panel's processed ones again.
constexpr qint64 kRawStaleMs = 1000;

// The radio's own dial ranges (board.h BOARD_HF_MIN_HZ/MAX_HZ, and VHF RX 87.5-137 MHz).
// Its TCI greeting gives only the first.
constexpr qint64 kHfMinHz = 100000;
constexpr qint64 kHfMaxHz = 55000000;
constexpr qint64 kVhfMinHz = 87500000;
constexpr qint64 kVhfMaxHz = 137000000;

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
    : TciClientBackend(parent)
{
    initTimer(m_lockSettle, kSettleMs, &X6200Backend::expireLock);
    initTimer(m_tuneRenew, kTuneRenewMs, &X6200Backend::renewTune);
    m_tuneRenew.setSingleShot(false);
    initTimer(m_tuneConfirm, kTuneConfirmMs, &X6200Backend::onTuneConfirmTimeout);
    initTimer(m_atuRelease, kAtuHoldMs, &X6200Backend::releaseAtuKey);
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
    // The radio's TX, whoever keyed it, as TCI reports it.
    connect(this, &IRadioBackend::keyingStateConfirmed, this, &X6200Backend::onRadioTx);
}

void X6200Backend::initTimer(QTimer& timer, int intervalMs, void (X6200Backend::*slot)())
{
    timer.setSingleShot(true);
    timer.setInterval(intervalMs);
    connect(&timer, &QTimer::timeout, this, slot);
}

X6200Backend::~X6200Backend()
{
    // Nothing is emitted from a destructor. A closed Panel socket ends its TUNE and
    // releases its held keys on the radio; the TCI side is the base's.
    if (m_panel) {
        m_panel->disconnect(this);
        delete m_panel;
    }
}

RadioCapabilities X6200Backend::capabilities() const
{
    // Everything TCI offers, then what this radio adds or is known not to have.
    RadioCapabilities c = TciClientBackend::capabilities();
    c.family = QString::fromLatin1(kFamily);
    c.manufacturer = QStringLiteral("Xiegu");
    c.model = QStringLiteral("X6200");
    c.tuningMinHz = static_cast<double>(kHfMinHz);
    c.tuningMaxHz = static_cast<double>(kVhfMaxHz);
    c.sliceFrequencyControl = {SliceFrequencyControl::Authority::Radio, kHfMinHz, kVhfMaxHz};
    c.receiveOnlyModes = QStringList{QStringLiteral("WFM")};
    c.agcModes = {QStringLiteral("off"), QStringLiteral("slow"), QStringLiteral("med"), QStringLiteral("fast")};
    // Known of this radio before it has said so.
    c.hasRadioSideCwKeyer = true;
    c.transmitDriveControl = RadioCapabilities::TransmitDriveControl{SliceFrequencyControl::Authority::Radio,
                                                                     /*tunePowerAppliesLive*/ false,
                                                                     /*tunePowerSettable*/ false};
    c.squelchControl.reset();                // on, off and level, over the Panel
    c.txPowerMaxWatts = maxPowerWatts();
    // The radio's own ATU, whose matching cycle the Panel's ATU key starts.
    c.hasTuner = true;
    c.hasRadioDialLock = true;               // LOCK, `set lock` / `ulock` (requestSliceLock)
    // Pairing verbs (pair.request, pair.complete, unpair, status): the GUI's pairing
    // dialog drives them; the token never leaves the backend.
    c.extensionNamespaces << QStringLiteral("x6200");

    c.panWithoutSpectrum.reset();            // it comes over the Panel, paired or not
    PanDisplayControl display;
    display.fields = {PanDisplayField::RfGain, PanDisplayField::Geometry};
    // Zoom B: the view's width (requestPanDisplay). Center stays undeclared: the
    // override also takes a centre, but as a place for the view inside the radio's
    // span around the dial, never as a retune.
    display.geometry = {PanGeometryComponent::Bandwidth};
    display.localSpan = true;
    c.panDisplayControl = display;
    // The radio's own NB and NR, on and off over the Panel; their levels stay on the radio
    // (Paul: grey the slider). ANF, the manual notch and APF are not reachable, so hidden.
    ReceiveDspControl dsp = c.receiveDspControl.value_or(ReceiveDspControl{});
    dsp.features << ReceiveDspControl::Feature::Nb << ReceiveDspControl::Feature::Nr;
    dsp.switchOnly = {ReceiveDspControl::Feature::Nb, ReceiveDspControl::Feature::Nr};
    c.receiveDspControl = dsp;
    // The controls sweep: XIT, the speech processor, the CW transmit settings and
    // transverters are not offered on this radio. TUNE is the radio's own, at the TUNE
    // power set on the radio (not from AetherSDR); a retune stops it, so no SWR sweep.
    c.unofferedControls = {RadioCapabilities::OptionalControl::Xit,
                           RadioCapabilities::OptionalControl::SwrSweep,
                           RadioCapabilities::OptionalControl::SpeechProcessor, RadioCapabilities::OptionalControl::CwTransmit,
                           RadioCapabilities::OptionalControl::TransverterSetup,
                           // One receiver: +RX; no radio profiles. The TX button is
                           // AetherSDR's transmit switch (operatorTxSwitch, from the TCI layer).
                           RadioCapabilities::OptionalControl::ReceiveSlices,
                           RadioCapabilities::OptionalControl::Profiles,
                           // One antenna connector, so no RX or TX antenna choice.
                           RadioCapabilities::OptionalControl::AntennaSelection};
    // Unpaired, the Panel refuses every `set`: the controls are greyed, not hidden.
    // TUNE needs it too (the Panel takes `tune` only from a paired session).
    if (isConnected() && !panelControlPath()) {
        c.receiveControlsLockedReason = tr("Pair with the radio to enable %1");
        c.unofferedControls.insert(RadioCapabilities::OptionalControl::ClientTune);
    }
    return c;
}

// ---- The session: TCI's, with the Panel beside it ----

void X6200Backend::connectRadio(const RadioConnectRequest& request)
{
    endSession({});
    const quint16 panelPort = portParam(request.params, "x6200.panelPort", kDefaultPanelPort);
    RadioConnectRequest tci = request;       // request.port is the Panel's
    tci.port = portParam(request.params, "x6200.tciPort", kDefaultTciPort);
    TciClientBackend::connectRadio(tci);
    if (!sessionOpen()) { return; }          // no address: already told

    m_panel = new X6200PanelLink(this);
    connect(m_panel, &X6200PanelLink::hello, this, &X6200Backend::onHello);
    connect(m_panel, &X6200PanelLink::stateReceived, this, &X6200Backend::onState);
    connect(m_panel, &X6200PanelLink::spectrum, this, &X6200Backend::onSpectrum);
    connect(m_panel, &X6200PanelLink::rawSpectrum, this, &X6200Backend::onRawSpectrum);
    connect(m_panel, &X6200PanelLink::info, this, &X6200Backend::onPanelInfo);
    connect(m_panel, &X6200PanelLink::linkLost, this, [this](const QString& reason) { endSession(reason); });

    // The pairing token for this radio, if one was saved: read once (the cache answers a
    // reconnect) and sent as `auth` once the Panel has greeted us.
    ++m_session;
    m_credentialId = x6200CredentialId(request.host, panelPort);
    X6200Credentials::load(m_credentialId, this, [this, session = m_session](std::optional<QString> token) {
        if (session != m_session || !sessionOpen()) { return; }
        m_token = std::move(token);
        sendAuthIfReady();
    });
    m_panel->open(socketUrl(request.host.trimmed(), panelPort));
}

void X6200Backend::onSessionStarted()
{
    m_rxLocked = !panelControlPath();        // the first capabilities said it already
    publishPanLimits();
    // RF gain in percent as the radio has it; preamp and attenuator are one step each.
    emit panRfGainInfoChanged(panId(), 0, 100, 1, QStringLiteral("%"));
    emit panPreampInfoChanged(panId(), {QStringLiteral("OFF"), QStringLiteral("PRE")});
    emit panAttenuatorInfoChanged(panId(), {QStringLiteral("OFF"), QStringLiteral("ATT")});
    publishChanges(std::nullopt, *m_last);
}

void X6200Backend::onSessionEnded()
{
    failPairingRequests(m_unpairing ? tr("Unpaired.") : tr("The X6200 connection closed."));
    ++m_session;
    if (m_panel) {
        m_panel->disconnect(this);
        m_panel->close();
        m_panel->deleteLater();              // it may be the sender that got us here
        m_panel.clear();
    }
    // A closed Panel socket ends its TUNE and releases its held keys on the radio.
    stopTune(false);
    m_radioTune = false;
    m_atuRelease.stop();
    m_atuStart.stop();
    m_atuKeyHeld = false;
    m_atuCycle = false;
    m_atuCycleTx = false;
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        m_rxSettle[i].stop();
        m_rxWindow[i].stop();
        m_rxReq[i].reset();
        m_rxQueued[i].reset();
    }
    m_rxLocked = false;
    m_squelchOnAtZero = false;
    m_lockReq.reset();
    m_lockSettle.stop();
    m_lockRefusalSaid = false;
    m_boot.reset();
    m_refreshNext = false;
    m_helloSeen = false;
    m_last.reset();
    m_token.reset();
    m_authSent = false;
    m_role.reset();
    m_control.reset();
    m_unpairing = false;
    m_revokedWarned = false;
    m_lastTakeMs = 0;
    m_ownTciSetMs = 0;
    m_tciTook = false;
    m_raw = RawSpectrum::Unknown;
    m_rawPoll.stop();
    m_rawInFlight = 0;
    m_rawLastAskMs = m_rawLastReplyMs = m_rawHoldUntilMs = 0;
    m_rawSeq = 0;
    m_lastRawMs = 0;
    m_rawSpanHz = 0;
    m_viewHz = 0.0;
    m_viewCentreHz.reset();
    m_panDialHz = 0;
    m_panPublishQueued = false;
}

QString X6200Backend::connectTimeoutReason() const
{
    if (!layerReady()) {
        return tr("The X6200 did not answer: no Panel hello and state within %1 s.").arg(kConnectTimeoutMs / 1000);
    }
    return TciClientBackend::connectTimeoutReason();
}

void X6200Backend::onHello(const QString& version, const QString& boot)
{
    if (!sessionOpen()) { return; }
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
    completeConnectWhenReady();
}

void X6200Backend::onState(const PanelState& state)
{
    if (!sessionOpen()) { return; }
    const std::optional<PanelState> prev = std::exchange(m_last, state);
    if (!isConnected()) {
        completeConnectWhenReady();
        return;
    }
    publishChanges(std::exchange(m_refreshNext, false) ? std::nullopt : prev, state);
}

void X6200Backend::publishChanges(const std::optional<PanelState>& prev, const PanelState& state)
{
    if (!prev || prev->zoom != state.zoom) { publishPan(); }
    if (!state.lock) { m_lockRefusalSaid = false; }
    // LOCK: the operator's own (`ulock`), shown on every slice by RadioModel. A request
    // in flight holds it until the radio shows what was asked.
    if (m_lockReq ? *m_lockReq == state.ulock : (!prev || prev->ulock != state.ulock)) {
        m_lockReq.reset();
        m_lockSettle.stop();
        emit radioDialLockChanged(state.ulock);
    }
    for (int i = 0; i < kPanelRxControlCount; ++i) {
        const auto control = static_cast<PanelRxControl>(i);
        const int value = panelRxValue(control, state);
        if (m_rxReq[i]) {
            // A request in flight holds its control: a dragged slider must not jump back to
            // a value the radio passed through.
            if (*m_rxReq[i] != value) { continue; }
            m_rxReq[i].reset();
            m_rxQueued[i].reset();
            m_rxSettle[i].stop();
            publishRx(control, value);
        } else if (!prev || panelRxValue(control, *prev) != value) {
            publishRx(control, value);
        }
    }
    onTuneAtuState(state, !prev || prev->tune != state.tune, !prev || prev->atu != state.atu);
}

// ---- TCI's controls, where this radio needs a word first ----

void X6200Backend::onTransmitSwitchedOff()
{
    // Only a TUNE started here. An ATU cycle has no stop and ends by itself in about 3 s.
    if (m_tuneIntent) {
        stopTune(true);
        emit transmitFailed(tr("TUNE stopped: transmit was turned off in AetherSDR."));
        publishTune(false);
    }
}

QString X6200Backend::transmitRefusal() const
{
    // Unpaired, AetherSDR only listens (Paul, 2026-12-18: a shortwave receiver that tunes,
    // never transmits). TCI would key it: a tailnet client reaches it as local, past the
    // radio's pairing and its Ask before TX.
    if (!panelControlPath()) { return tr("pair with the X6200 to transmit."); }
    if (dialHz() > kHfMaxHz) { return tr("the X6200 cannot transmit above 55 MHz."); }
    if (modeName() == QLatin1String("WFM")) { return tr("the X6200 receives only in WFM."); }
    if (m_tuneIntent || m_atuCycle) { return tr("the X6200 is tuning."); }
    return TciClientBackend::transmitRefusal();
}

QString X6200Backend::sendCwText(const QString& text, const TxCoordinator::Operation& operation,
                                 const TxCoordinator::Completion& completion)
{
    // Characters the firmware's keyer has no code for (morse_code.c): it drops them unsaid.
    for (qsizetype i = 0; i < text.size(); ++i) {
        if (QStringLiteral("()+&").contains(text.at(i))) {
            return tr("the X6200 cannot key the character at position %1").arg(i + 1);
        }
    }
    return TciClientBackend::sendCwText(text, operation, completion);
}

bool X6200Backend::tunable(qint64 hz)
{
    return (hz >= kHfMinHz && hz <= kHfMaxHz) || (hz >= kVhfMinHz && hz <= kVhfMaxHz);
}

void X6200Backend::setSliceFrequency(int sliceId, double hz)
{
    // Refused here when the radio would refuse it, so the UI snaps back at once.
    if (refusedByLock() || !std::isfinite(hz) || std::abs(hz) > 1.0e10 || !tunable(std::llround(hz))) {
        publishFrequency();
        return;
    }
    TciClientBackend::setSliceFrequency(sliceId, hz);
}

void X6200Backend::setSliceMode(int sliceId, const QString& mode)
{
    if (refusedByLock()) {
        publishMode();
        return;
    }
    TciClientBackend::setSliceMode(sliceId, mode);
}

bool X6200Backend::refusedByLock()
{
    if (!m_last || !m_last->lock) { return false; }
    // The operator's own LOCK shows on AetherSDR's VFO lock; this is the hold of a
    // firmware app (FT8, PSK, WSPR ...), which only closing the app ends.
    if (!m_last->ulock && !std::exchange(m_lockRefusalSaid, true)) {
        const QString who = m_last->app.isEmpty() ? tr("An app on the X6200") : tr("The X6200's %1 app").arg(m_last->app);
        emit configurationWarning(tr("%1 holds the frequency: AetherSDR cannot tune or change mode until it is closed.")
                                      .arg(who));
    }
    return true;
}

bool X6200Backend::sendAgcMode(const QString& neutral)
{
    // The firmware's TCI has no `normal` and TCI 2.1 has no `slow`: the Panel sets both.
    if (panelControlPath() && (neutral == QLatin1String("slow") || neutral == QLatin1String("med"))) {
        return panelSet(panelSetAgcCommand(neutral == QLatin1String("slow") ? 1 : 3));
    }
    return TciClientBackend::sendAgcMode(neutral);
}

void X6200Backend::setTxPower(int percent)
{
    // Unpaired, the power stays the radio's, shown again.
    if (panelControlPath()) {
        TciClientBackend::setTxPower(percent);
    } else {
        publishPower();
    }
}

ReceiveDispatch X6200Backend::requestSliceControl(int sliceId, const SliceControlRequest& request)
{
    using Field = SliceControlRequest::Field;
    if (request.field == Field::Rit && request.valid()) {
        if (!panelControlPath()) {
            publishOffset(tci::Offset::Rit);
            return ReceiveDispatch::Unsupported;
        }
        // The radio has one RIT value, 0 = off, and AetherSDR shows exactly that (Paul,
        // 2026-12-17). An offset moved while off turns RIT on at it, as the radio's knob does.
        const auto asked = std::get<IncrementalTuning>(request.value);
        const OffsetValue now = offsetValue(tci::Offset::Rit);
        int hz = std::clamp(asked.hz, -kX6200RitMaxHz, kX6200RitMaxHz);
        if (asked.enabled && !now.on && hz == 0) {
            hz = now.lastHz;                 // On: the last offset in use (none: stays off)
        } else if (!asked.enabled && now.on && hz == now.hz) {
            hz = 0;                          // Off
        }
        SliceControlRequest one = request;
        one.value = IncrementalTuning{hz != 0, hz};
        return TciClientBackend::requestSliceControl(sliceId, one);
    }
    if (request.field == Field::Xit) { return ReceiveDispatch::Unsupported; }
    return TciClientBackend::requestSliceControl(sliceId, request);
}

void X6200Backend::onSettingSent()
{
    m_ownTciSetMs = QDateTime::currentMSecsSinceEpoch();
    m_tciTook = true;
}

// "Ask before TX", on by default: the first start of a connection is refused while the radio asks
// on its own screen, and an unanswered question (20 s) is a No until the next connection.
QString X6200Backend::refusedStartHint() const
{
    return tr("look at the radio's screen. If it asks whether AetherSDR may transmit, choose Allow once or Always, "
              "then key again. If the question has gone, disconnect and connect again first. If it never asked, the "
              "radio is on the air already or its settings do not allow it.");
}

QString X6200Backend::ignoredSettingHint() const
{
    return tr("check that it lets TCI programs operate it: on the radio, Settings > General > TCI SERVER, "
              "Clients: Operate.");
}

// ---- Spectrum and zoom ----

void X6200Backend::publishPan()
{
    if (!isConnected() || !m_last) { return; }
    const auto dial = static_cast<double>(dialHz());
    const bool retuned = std::exchange(m_panDialHz, dialHz()) != dialHz();
    if (m_viewHz <= 0.0) {
        m_viewCentreHz.reset();              // the radio's whole span: no room to move
    } else if (m_viewCentreHz) {
        // A tune that leaves the view takes it back to the dial (a band change, a knob
        // past the edge); a tune inside it, a click on a signal, leaves the view still.
        if (retuned && std::abs(dial - *m_viewCentreHz) > m_viewHz / 2.0) {
            m_viewCentreHz.reset();
        } else {
            m_viewCentreHz = x6200ClampViewCentreHz(*m_viewCentreHz, dial, m_viewHz,
                                                    panSpanMhz(m_last->zoom) * 1.0e6);
        }
    }
    // Always published, the same values included: RadioModel republishes an unchanged
    // geometry for a non-Flex backend, which pulls back a widget that moved on its own.
    emit panCenterBandwidthChanged(panId(), m_viewCentreHz.value_or(dial) / 1.0e6, shownSpanMhz(m_last->zoom));
}

void X6200Backend::onSpectrum(const SpectrumFrame& frame)
{
    if (!isConnected() || !m_last || radioTransmitting()) { return; }
    if (rawFresh()) { return; }              // the raw frames are the spectrum while they flow
    if (m_rawSpanHz != 0) {
        // Raw frames stopped: back to the Panel's span before its frames are drawn.
        m_rawSpanHz = 0;
        qCInfo(lcX6200) << "raw spectrum stopped; using the Panel's processed spectrum";
        m_viewHz = std::min(m_viewHz, x6200RadioSpanHz(1, false));
        publishPanLimits();
        publishPan();
    }
    emit spectrumFrameReady(0, floatBytes(toView(spectrumToDbm(frame, m_last->zoom, m_last->pre),
                                                 static_cast<double>(dialHz()),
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
    const auto dial = static_cast<double>(dialHz());
    if (!m_viewCentreHz || m_viewHz <= 0.0) { return dial; }
    return x6200ClampViewCentreHz(*m_viewCentreHz, dial, m_viewHz, panSpanMhz(m_last->zoom) * 1.0e6);
}

void X6200Backend::publishPanSoon()
{
    if (m_panPublishQueued) { return; }
    m_panPublishQueued = true;
    QMetaObject::invokeMethod(this, [this, session = m_session] {
        if (session != m_session) { return; }
        m_panPublishQueued = false;
        if (isConnected() && m_last) { publishPan(); }
    }, Qt::QueuedConnection);
}

void X6200Backend::publishPanLimits()
{
    if (!isConnected()) { return; }
    emit panBandwidthLimitsChanged(panId(), kX6200MinViewHz / 1.0e6,
                                   x6200RadioSpanHz(1, m_rawSpanHz != 0) / 1.0e6);
}

ReceiveDispatch X6200Backend::requestPanDisplay(const QString& panId, const QString& clientHandle,
                                                const PanDisplayRequest& request,
                                                const RadioControlCompletion& completion,
                                                const RadioControlFence& current)
{
    if (request.field != PanDisplayField::Geometry) {
        return TciClientBackend::requestPanDisplay(panId, clientHandle, request, completion, current);
    }
    if (panId != TciClientBackend::panId() || !request.valid() || (current && !current())) {
        return ReceiveDispatch::Unsupported;
    }
    const PanGeometryRequest geometry = std::get<PanGeometryRequest>(request.value);
    if (!isConnected() || !m_last || (!geometry.bandwidthMhz && !geometry.centerMhz)) {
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
    if (!isConnected() || !m_last || id != panId()) { return; }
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
    if (panelControlPath() && !radioTransmitting()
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
    if (!m_rawWanted || m_raw == RawSpectrum::Unsupported || !m_panel || !sessionOpen()) {
        m_rawPoll.stop();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    if (radioTransmitting() || now < m_rawHoldUntilMs) { return; }   // no receive spectrum on the air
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
    if (m_raw == RawSpectrum::Unsupported || !m_panel || !sessionOpen() || !m_helloSeen) { return; }
    m_rawInFlight = 0;
    m_rawHoldUntilMs = 0;
    m_rawSeq = 0;                            // the radio's last frame is drawn again, not skipped
    m_rawPoll.start(m_raw == RawSpectrum::On ? kRawAskEveryMs : kRawRetryMs);
    askRawSpectrum();
}

void X6200Backend::onRawSpectrum(const RawSpectrumFrame& frame)
{
    if (!sessionOpen() || m_raw == RawSpectrum::Unsupported) { return; }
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
    if (!isConnected() || !m_last || radioTransmitting()) { return; }
    if (repeat && m_rawSpanHz != 0) {
        m_lastRawMs = QDateTime::currentMSecsSinceEpoch();   // nothing new, but the feed is alive
        return;
    }
    m_rawSeq = frame.seq;
    // The X6200 base's own PSD only (kind 1); a frame from just before a retune, or one
    // not around the dial, is skipped as the radio's own screen skips it.
    if (frame.kind != kRawKindBaseDbm || (frame.flags & kRawFlagSettling)) { return; }
    const qint64 off = std::llabs(static_cast<qint64>(frame.centreHz) - dialHz());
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
        publishPan();
    }
    emit spectrumFrameReady(0, floatBytes(toView(std::move(dbm), static_cast<double>(frame.centreHz),
                                                 static_cast<double>(frame.spanHz))));
}

// ---- TUNE and the ATU ----

void X6200Backend::setTune(bool on, int tunePowerPercent,
                           const TxCoordinator::Operation& operation,
                           const TxCoordinator::Completion& completion)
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
    if (!isConnected() || !m_last || !m_panel) { return; }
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
    if (transmitSwitchedOff()) {
        refuse(transmitOffReason());
        return;
    }
    if (dialHz() > kHfMaxHz) {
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
    if (!isConnected()) { return; }
    TransmitDelta t;
    t.tune = on;
    emit transmitChanged(t);
}

void X6200Backend::setAtu(bool start, const TxCoordinator::Operation& operation,
                          const TxCoordinator::Completion& completion)
{
    if (!TxCoordinator::Command{operation, start}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    if (!start) {
        // During a cycle: no stop exists (it runs on its own, about 3 s), and releasing
        // the key early would make the press a short one. Idle, bypass is the ATU out
        // of line, a setting: AetherSDR's ATU button bypasses a match made on this
        // frequency (Paul, 2026-12-09: AetherSDR's usual behaviour).
        if (!m_atuCycle && isConnected() && m_last && m_last->atu && panelControlPath()
            && !panelSet(panelSetAtuCommand(false))) {
            qCWarning(lcX6200) << "ATU: the bypass could not be sent";
        }
        completion.finish();
        return;
    }
    if (!isConnected() || !m_last || !m_panel) { return; }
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
    if (transmitSwitchedOff()) {
        refuse(transmitOffReason());
        return;
    }
    if (radioTransmitting()) {
        refuse(tr("The X6200 is transmitting; start its ATU from receive."));
        return;
    }
    if (dialHz() > kHfMaxHz) {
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
    if (!isConnected()) { return; }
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

// The ATU cycle shows only as TX: over when TX ends, matched if the ATU is in line.
void X6200Backend::onRadioTx(bool tx)
{
    if (!m_atuCycle) { return; }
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

// ---- The receive front end ----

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
    if (!isConnected() || !m_last || !panelControlPath()) {
        // Unpaired, or not connected: the lock stays the radio's, shown again.
        if (isConnected() && m_last) { emit radioDialLockChanged(m_last->ulock); }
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
    m_lockSettle.start(settleMs());
    return ReceiveDispatch::Dispatched;
}

void X6200Backend::expireLock()
{
    if (!m_lockReq) { return; }
    qCInfo(lcX6200) << "X6200: lock request" << *m_lockReq << "not confirmed; showing the radio's"
                    << (m_last ? int(m_last->ulock) : -1);
    m_lockReq.reset();
    if (isConnected() && m_last) { emit radioDialLockChanged(m_last->ulock); }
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
    if (!isConnected() || !m_last || !panelControlPath() || value < 0 || value > panelRxMaximum(control)) {
        republishRx(control);                // the control shows the radio's value again
        return false;
    }
    if (!m_rxReq[i] && panelRxValue(control, *m_last) == value) { return true; }   // already so
    m_rxReq[i] = value;
    m_rxSettle[i].start(settleMs());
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
    if (!m_rxQueued[i] || !isConnected()) { return; }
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
    if (!isConnected() || !m_last || m_rxReq[static_cast<int>(control)]) { return; }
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
    emit sliceChanged(kSlice, d);
}

// ---- Pairing and control ----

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
    if (!isConnected() || !m_panel) {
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
        if (radioTransmitting()) {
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

void X6200Backend::snapBackPending()
{
    // A Panel refusal: nothing asked over the Panel will come; show the radio's values
    // now rather than after the settle time. What went over TCI is not the Panel's to refuse.
    for (int i = 0; i < kPanelRxControlCount; ++i) { expireRx(static_cast<PanelRxControl>(i)); }
}

void X6200Backend::sendAuthIfReady()
{
    if (m_authSent || !m_token || !m_helloSeen || !m_panel || !sessionOpen()) { return; }
    if (m_panel->request(panelAuthCommand(*m_token))) {
        m_authSent = true;
        qCInfo(lcX6200) << "pairing: sent the saved token";
    }
}

QVariantMap X6200Backend::pairingStatus() const
{
    QVariantMap m;
    const bool paired = m_role && m_role->role != PanelRole::View;
    m.insert(QStringLiteral("connected"), isConnected());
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
    if (isConnected()) { emit extensionStatus(QStringLiteral("x6200"), QStringLiteral("pairing"), pairingStatus()); }
    publishRxLock();
}

void X6200Backend::publishRxLock()
{
    const bool locked = isConnected() && !panelControlPath();
    if (locked == m_rxLocked) { return; }
    m_rxLocked = locked;
    if (isConnected()) { emit capabilitiesChanged(); }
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
    if (!sessionOpen()) { return; }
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
                && (keyRequested() || radioTransmitting() || cwTextRunning()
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

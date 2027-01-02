#include "core/backends/tci/TciClientBackend.h"

#include "core/TciOwnListeners.h"
#include "core/backends/tci/TciClientLink.h"

#include <QDateTime>
#include <QJsonObject>
#include <QLoggingCategory>
#include <QUrl>

#include <algorithm>
#include <cmath>
#include <utility>

namespace AetherSDR::tci {

Q_LOGGING_CATEGORY(lcTci, "aether.backend.tci")

namespace {

// TCI 2.1 has a spectrum only as raw IQ, which neither known server sends. The pan is the
// slice's place on screen, this wide, and stays empty.
// A view with nothing behind it can be any width: from a few signals to the whole of a band.
constexpr double kViewMinHz = 5000.0;
constexpr double kViewMaxHz = 4.0e6;
constexpr double kViewHighestHz = 1.0e12;      // a transverter's dial, and then some
constexpr double kPanFloorDbm = -130.0;
constexpr double kPanCeilingDbm = -30.0;

const QString kTxSwitchFeature = QStringLiteral("TransmitSwitch");
constexpr int kTxSwitchSchema = 1;

constexpr int kSMeterIndex = 0;
constexpr int kTxPowerIndex = 1;
constexpr int kTxSwrIndex = 2;
constexpr int kTxMicPeakIndex = 3;
// One TX:MICPEAK reading per this many audio requests; silence reads as the HL2's floor.
constexpr int kMicPeakAsks = 4;
constexpr float kMicPeakFloorDbfs = -140.0f;
// The power meter's range, not a rating: TCI never says how many watts a radio has.
constexpr double kPowerMeterRangeWatts = 100.0;

constexpr quint32 kHasAgc = 1U << 0;
constexpr quint32 kHasRit = 1U << 1;
constexpr quint32 kHasDrive = 1U << 2;
constexpr quint32 kHasCwKeyer = 1U << 3;
constexpr quint32 kHasNoiseBase = 1U << 4;     // and the three bits above it, by NoiseControl
constexpr quint32 kHasLock = 1U << 8;
constexpr quint32 kHasSquelch = 1U << 9;
constexpr quint32 kHasSquelchLevel = 1U << 10;
constexpr quint32 kHasVolume = 1U << 11;
constexpr quint32 kHasTunePower = 1U << 12;
constexpr quint32 kHasMute = 1U << 13;

struct NoiseMap {
    NoiseControl control;
    ReceiveDspControl::Feature feature;
    SliceDspRequest::Feature request;
    std::optional<bool> SliceDelta::*field;
};
constexpr NoiseMap kNoise[kNoiseControls] = {
    {NoiseControl::Nb, ReceiveDspControl::Feature::Nb, SliceDspRequest::Feature::Nb, &SliceDelta::nb},
    {NoiseControl::Nr, ReceiveDspControl::Feature::Nr, SliceDspRequest::Feature::Nr, &SliceDelta::nr},
    {NoiseControl::Anf, ReceiveDspControl::Feature::Anf, SliceDspRequest::Feature::Anf, &SliceDelta::anf},
    {NoiseControl::Notch, ReceiveDspControl::Feature::ManualNotch, SliceDspRequest::Feature::Mn, &SliceDelta::mn},
};

// AetherSDR's 0..100 to and from TCI's dB: the squelch in even steps, the volume as an
// amplitude, where -60 is silence.
int squelchDbFrom(int percent) { return kSquelchMinDb + qRound(std::clamp(percent, 0, 100) * -kSquelchMinDb / 100.0); }
int squelchPercentFrom(int db) { return qRound((db - kSquelchMinDb) * 100.0 / -kSquelchMinDb); }
int volumeDbFrom(int percent)
{
    return percent <= 0 ? kVolumeMinDb : std::max(kVolumeMinDb, qRound(20.0 * std::log10(std::min(percent, 100) / 100.0)));
}
int volumePercentFrom(int db) { return db <= kVolumeMinDb ? 0 : qRound(100.0 * std::pow(10.0, db / 20.0)); }

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QByteArray stereoBytes(const std::vector<float>& mono)
{
    QByteArray out(static_cast<qsizetype>(mono.size() * 2 * sizeof(float)), Qt::Uninitialized);
    auto* p = reinterpret_cast<float*>(out.data());
    for (const float s : mono) {
        *p++ = s;
        *p++ = s;
    }
    return out;
}

int positiveParam(const QVariantMap& params, const char* key, int fallback)
{
    bool ok = false;
    const int v = params.value(QLatin1String(key)).toInt(&ok);
    return ok && v > 0 ? v : fallback;
}

}  // namespace

TciClientBackend::TciClientBackend(QObject* parent, TciTransportFactory transports)
    : IRadioBackend(parent),
      m_transports(std::move(transports))
{
    const auto once = [this](QTimer& timer, int ms, void (TciClientBackend::*slot)()) {
        timer.setSingleShot(true);
        timer.setInterval(ms);
        connect(&timer, &QTimer::timeout, this, slot);
    };
    once(m_connectTimer, kConnectTimeoutMs, &TciClientBackend::onConnectTimeout);
    connect(&m_rtl, &rtl::RtlPanFeed::changed, this, [this] {
        if (m_connected) { emit capabilitiesChanged(); }
    });
    connect(&m_rtl, &rtl::RtlPanFeed::frameReady, this, [this](const QByteArray& bins, const SpectrumCoverage& coverage) {
        if (m_connected) { emit spectrumFrameReady(0, bins, coverage); }
    });
    connect(&m_kiwi, &KiwiPanFeed::changed, this, [this] {
        if (m_connected) { emit capabilitiesChanged(); }
    });
    connect(&m_kiwi, &KiwiPanFeed::frameReady, this, [this](const QByteArray& bins, const SpectrumCoverage& coverage) {
        if (m_connected) { emit spectrumFrameReady(0, bins, coverage); }
    });
    once(m_filterFormWait, kFilterFormWaitMs, &TciClientBackend::flushFilterForNewMode);
    once(m_keyConfirm, kKeyConfirmMs, &TciClientBackend::onKeyConfirmTimeout);
    once(m_cwRefusalWait, kCwRefusalWaitMs, &TciClientBackend::onCwRefusalWait);
    m_txLagCheck.setInterval(100);
    connect(&m_txLagCheck, &QTimer::timeout, this, &TciClientBackend::checkTxLag);
    m_tuneWatch.setInterval(kTuneWatchMs);
    connect(&m_tuneWatch, &QTimer::timeout, this, &TciClientBackend::watchTune);
    m_linkProbe.setInterval(kLinkProbeMs);
    connect(&m_linkProbe, &QTimer::timeout, this, [this] {
        if (m_link) { m_link->pingNow(); }
    });
    // The radio on receive and no cw_macros_empty: the text is over all the same.
    m_cwIdleEnd.setSingleShot(true);
    connect(&m_cwIdleEnd, &QTimer::timeout, this, [this] {
        if (!m_radioTx) { endCwText(); }
    });

    m_freqReq.init(this, kCoalesceMs,
        [this](qint64 hz) { return settable() && m_link->send(vfoCommand(kReceiver, hz)); },
        [this](bool timedOut) {
            publishFrequency();
            onUnanswered(timedOut, "frequency");
        });
    m_modeReq.init(this, kCoalesceMs,
        [this](const QString& name) { return settable() && m_link->send(modulationCommand(kReceiver, name)); },
        [this](bool timedOut) {
            m_filterForNewMode.reset();
            publishMode();
            onUnanswered(timedOut, "mode");
        });
    // A radio may take the nearest filter it has, or less power on battery: the value it
    // took is shown without a word.
    m_filterReq.init(this, kCoalesceMs,
        [this](const FilterEdges& e) { return settable() && m_link->send(filterCommand(kReceiver, e.lowHz, e.highHz)); },
        [this](bool) { publishFilter(); });
    m_powerReq.init(this, kCoalesceMs,
        [this](int percent) { return settable() && m_link->send(driveCommand(kReceiver, percent)); },
        [this](bool) { publishPower(); });
    m_lockReq.init(this, kCoalesceMs,
        [this](bool on) { return settable() && m_link->send(lockCommand(kReceiver, on)); },
        [this](bool) { publishLock(); });
    m_squelchReq.init(this, kCoalesceMs,
        [this](bool on) { return settable() && m_link->send(squelchCommand(kReceiver, on)); },
        [this](bool) { publishSquelch(); });
    m_squelchDbReq.init(this, kCoalesceMs,
        [this](int db) { return settable() && m_link->send(squelchLevelCommand(kReceiver, db)); },
        [this](bool) { publishSquelch(); });
    m_volumeReq.init(this, kCoalesceMs,
        [this](int db) { return settable() && m_link->send(volumeCommand(db)); },
        [this](bool) { publishVolume(); });
    m_muteReq.init(this, kCoalesceMs,
        [this](bool on) { return settable() && m_link->send(muteCommand(on)); },
        [this](bool) { publishMute(); });
    m_tunePowerReq.init(this, kCoalesceMs,
        [this](int percent) { return settable() && m_link->send(tuneDriveCommand(kReceiver, percent)); },
        [this](bool) { publishTunePower(); });
    m_agcReq.init(this, kCoalesceMs,
        [this](const QString& neutral) {
            const auto word = agcWordFor(neutral);
            return settable() && word && m_link->send(agcCommand(kReceiver, *word));
        },
        [this](bool timedOut) {
            publishAgc();
            onUnanswered(timedOut, "AGC");
        });
    for (int i = 0; i < kNoiseControls; ++i) {
        m_noiseReq[static_cast<std::size_t>(i)].init(this, kCoalesceMs,
            [this, i](bool on) { return settable() && m_link->send(noiseCommand(kNoise[i].control, kReceiver, on)); },
            [this, i](bool) { publishNoise(i); });
    }
    for (const Offset which : {Offset::Rit, Offset::Xit}) {
        offset(which).request.init(this, kCoalesceMs,
            [this, which](const IncrementalTuning& wanted) {
                if (!settable()) { return false; }
                const OffsetState& now = offset(which);
                // Only what differs: OpenX6X00's one value makes an offset switch RIT on.
                if (now.hz != wanted.hz && !m_link->send(offsetCommand(which, kReceiver, wanted.hz))) { return false; }
                return now.on == wanted.enabled
                    || m_link->send(offsetEnableCommand(which, kReceiver, wanted.enabled));
            },
            [this, which](bool) { publishOffset(which); });
    }
}

TciClientBackend::~TciClientBackend()
{
    // As disconnectRadio(), but nothing is emitted from a destructor.
    m_connected = false;
    m_phase = Phase::Idle;
    if (m_link) {
        m_link->disconnect(this);
        m_link->close();
        delete m_link;
    }
}

// ---- Capabilities ----

quint32 TciClientBackend::offeredControls() const
{
    quint32 noise = 0;
    for (int i = 0; i < kNoiseControls; ++i) {
        if (m_server.noise[static_cast<std::size_t>(i)]) { noise |= kHasNoiseBase << i; }
    }
    return noise | (m_server.agc ? kHasAgc : 0U) | (m_rit.known() ? kHasRit : 0U) | (m_server.drive ? kHasDrive : 0U)
        | (m_server.cwSpeed ? kHasCwKeyer : 0U) | (m_server.lock ? kHasLock : 0U)
        | (m_server.squelch ? kHasSquelch : 0U) | (m_server.squelchDb ? kHasSquelchLevel : 0U)
        | (m_server.volumeDb ? kHasVolume : 0U) | (m_server.tuneDrive ? kHasTunePower : 0U)
        | (m_server.mute ? kHasMute : 0U);
}

void TciClientBackend::announceControls()
{
    const quint32 now = offeredControls();
    if (now == m_offered) { return; }
    m_offered = now;
    if (m_connected) { emit capabilitiesChanged(); }
}

RadioCapabilities TciClientBackend::capabilities() const
{
    RadioCapabilities c;
    c.family = QString::fromLatin1(kFamily);
    c.model = m_server.device.isEmpty() ? QStringLiteral("TCI") : m_server.device;

    c.canCreateSlices = false;
    c.maxSlices = 1;
    c.maxPanadapters = 1;
    if (m_server.minHz && m_server.maxHz) {
        c.tuningMinHz = static_cast<double>(*m_server.minHz);
        c.tuningMaxHz = static_cast<double>(*m_server.maxHz);
        c.sliceFrequencyControl = {SliceFrequencyControl::Authority::Radio, *m_server.minHz, *m_server.maxHz};
    }

    c.canTransmit = !m_server.receiveOnly;
    c.takesTxAudioOverSeam = c.canTransmit;
    c.hasRadioPttReadback = c.canTransmit;
    if (c.canTransmit) { c.operatorTxSwitch = OperatorTxSwitch{transmitOffReason()}; }
    if (c.canTransmit) {
        c.hasRadioSideCwKeyer = (m_offered & kHasCwKeyer) != 0;
        if (m_offered & kHasDrive) {
            c.transmitDriveControl = RadioCapabilities::TransmitDriveControl{SliceFrequencyControl::Authority::Radio,
                                                                             /*tunePowerAppliesLive*/ false,
                                                                             (m_offered & kHasTunePower) != 0};
        }
    }
    c.hostModulates = false;
    c.hasSelectableMicInputs = false;
    c.hasTuner = false;
    c.hasTunerMemories = false;
    c.hasFmRepeaterOffset = false;
    c.hasDaxStreams = false;
    c.usesVita49Transport = false;

    // Audio comes in frames of about 43 ms over a network; the engine banks this much
    // before playing and again after a gap (the values measured for the X6200).
    c.receiveAudioPlayout = ReceiveAudioPlayout{/*prefillMs*/ 150, /*bufferCapMs*/ 400};
    c.agcModes = {QStringLiteral("off"), QStringLiteral("med"), QStringLiteral("fast")};
    c.hasAgcThreshold = false;
    c.sliceAudioControl = SliceAudioControl{};  // requestSliceAudio() is not implemented

    c.extensionNamespaces << QStringLiteral("tci");
    if (!m_rtl.name().isEmpty()) {
        QString detail = m_rtl.detail();
        if (m_rtl.live()) {
            detail = m_rtl.setup().tap == rtl::RtlPanSetup::Tap::IfOutput
                ? tr("It is connected to this radio's IF output.")
                : m_rtl.setup().tap == rtl::RtlPanSetup::Tap::Coupler
                ? tr("It is connected to this radio's antenna through a directional coupler.")
                : tr("It has its own antenna, and shows what that one hears.");
        }
        c.panSpectrumSource = PanSpectrumSource{QStringLiteral("RTL-SDR"), m_rtl.name(), m_rtl.live(),
                                                m_rtl.status(), detail};
    } else if (m_kiwi.live() || !m_kiwi.status().isEmpty()) {
        c.panSpectrumSource = PanSpectrumSource{QStringLiteral("KiwiSDR"), m_kiwi.name(), m_kiwi.live(), m_kiwi.status(),
                                                m_kiwi.live() ? tr("It shows what that receiver hears, not your antenna.")
                                                              : m_kiwi.detail()};
    } else {
        c.panSpectrumSource = PanSpectrumSource{rtl::RtlPanFeed::available() ? tr("spectrum") : QStringLiteral("KiwiSDR"),
                                                {}, false, {}, {}};
    }
    if (!m_rtl.live() && !m_kiwi.live()) {
        c.panWithoutSpectrum = PanWithoutSpectrum{
            tr("The TCI server sends audio and settings only. Tuning, mode and audio work as usual.")};
    }
    c.squelchControl = RadioCapabilities::SquelchControl{(m_offered & kHasSquelch) != 0, (m_offered & kHasSquelchLevel) != 0};
    c.hasRadioDialLock = (m_offered & kHasLock) != 0;
    if (m_offered & kHasVolume) {
        const bool mute = (m_offered & kHasMute) != 0;
        c.lineoutControl = RadioCapabilities::LineoutControl{mute};
        // RadioModel asks this one.
        c.radioSetupControl = mute ? RadioSetupControl{{RadioSetupField::LineoutGain, RadioSetupField::LineoutMute}}
                                   : RadioSetupControl{{RadioSetupField::LineoutGain}};
    }
    // Only the client's own view (requestPanDisplay); nothing about it reaches the server.
    PanDisplayControl display;
    display.fields = {PanDisplayField::Geometry};
    display.geometry = {PanGeometryComponent::Center, PanGeometryComponent::Bandwidth};
    c.panDisplayControl = display;
    // No server keeps it, and a second receiver can go on while the radio transmits.
    c.txWaterfallClientFlag = RadioCapabilities::TxWaterfallClientFlag{/*clientPersistsFlag*/ true};
    c.panViewHold = RadioCapabilities::PanViewHold{1.0};
    c.radioOwnsDbmScale = false;
    c.panAmplitude = PanAmplitudeModel{/*calibratedDbm*/ false, /*binsAbsolute*/ m_rtl.live() || m_kiwi.live(),
                                       /*clientPersistsDbmRange*/ false};
    ReceiveDspControl dsp;
    dsp.modes = offeredModes();
    if (m_offered & kHasAgc) { dsp.features << ReceiveDspControl::Feature::Agc; }
    if (m_offered & kHasRit) { dsp.features << ReceiveDspControl::Feature::Rit; }
    for (int i = 0; i < kNoiseControls; ++i) {
        if (m_offered & (kHasNoiseBase << i)) {
            dsp.features << kNoise[i].feature;
            dsp.switchOnly << kNoise[i].feature;
        }
    }
    c.receiveDspControl = dsp;
    c.hasRadioSideDsp = true;                  // it can be; the record above says what is offered

    c.clientSettingsDomains = {};              // the radio owns every setting
    c.alwaysUseClientSideSpots = true;
    return c;
}

// ---- Connection ----

void TciClientBackend::connectRadio(const RadioConnectRequest& request)
{
    if (m_phase != Phase::Idle) { teardown({}); }
    const QString host = request.host.trimmed();
    if (host.isEmpty()) {
        emit connectionError(tr("No address was given for the TCI server."));
        return;
    }
    m_phase = Phase::Connecting;
    m_settleMs = positiveParam(request.params, "tci.settleMs", kSettleMs);
    m_tuneLimitMs = positiveParam(request.params, "tci.tuneLimitMs", kTuneLimitMs);
    m_txLagLimitMs = positiveParam(request.params, "tci.txLagLimitMs", kTxLinkLagMs);

    QUrl url;
    url.setScheme(QStringLiteral("ws"));
    url.setHost(host);
    url.setPort(request.port != 0 ? request.port : kDefaultPort);
    url.setPath(QStringLiteral("/"));

    m_link = new TciClientLink(this, m_transports ? m_transports() : nullptr);
    connect(m_link, &TciClientLink::opened, this, [this, port = static_cast<quint16>(url.port())] {
        // The address a name stands for is known only now. Nothing has been sent yet.
        if (TciOwnListeners::contains(m_link->peerAddress(), port)) {
            teardown(ownServerReason());
            return;
        }
        m_linkOpen = true;
    });
    connect(m_link, &TciClientLink::commandReceived, this, &TciClientBackend::onCommand);
    connect(m_link, &TciClientLink::rxAudio, this, &TciClientBackend::onRxAudio);
    connect(m_link, &TciClientLink::txRequested, this, &TciClientBackend::onTxRequested);
    connect(m_link, &TciClientLink::roundTrip, this, &TciClientBackend::onRoundTrip);
    connect(m_link, &TciClientLink::linkLost, this, &TciClientBackend::onLinkLost);
    m_connectTimer.start(positiveParam(request.params, "tci.connectTimeoutMs", kConnectTimeoutMs));
    m_link->open(url);
}

QString TciClientBackend::ownServerReason()
{
    return tr("That is AetherSDR's own TCI server, not a radio. If the TCI server you want runs on this computer, "
              "give its port after a colon.");
}

void TciClientBackend::disconnectRadio()
{
    if (m_phase != Phase::Idle) { teardown({}); }
}

void TciClientBackend::onConnectTimeout()
{
    if (m_phase == Phase::Connecting) { teardown(connectTimeoutReason()); }
}

QString TciClientBackend::connectTimeoutReason() const
{
    if (!m_linkOpen) { return tr("Nothing answered at the TCI server's address."); }
    if (!m_server.ready) { return tr("The server answered, but did not greet AetherSDR as a TCI server does."); }
    return tr("The TCI server is running, but it reports no frequency and mode. Check that it can "
              "reach its radio, and that the radio is switched on.");
}

void TciClientBackend::completeConnectWhenReady()
{
    if (m_phase == Phase::Connecting && m_server.ready && m_server.freq && m_server.mode) {
        completeConnect();
    }
}

void TciClientBackend::onLinkLost(const QString& reason)
{
    if (m_phase == Phase::Idle) { return; }
    // No unkey can reach the radio any more: from here only the server can stop it.
    // Also when it has not confirmed an unkey that was sent.
    const bool onAir = m_txIntent || m_tuneIntent || m_cwText || (m_radioTx && m_unkeyAtMs != 0);
    if (onAir) { qCWarning(lcTci) << "link lost while transmitting:" << reason; }
    teardown(onAir ? tr("%1 The radio was transmitting for AetherSDR, which can no longer stop it. Check that it is "
                        "back on receive.").arg(reason)
                   : reason);
}

void TciClientBackend::clearRequests()
{
    m_freqReq.clear();
    m_modeReq.clear();
    m_filterReq.clear();
    m_agcReq.clear();
    for (auto& request : m_noiseReq) { request.clear(); }
    m_powerReq.clear();
    m_lockReq.clear();
    m_squelchReq.clear();
    m_squelchDbReq.clear();
    m_volumeReq.clear();
    m_muteReq.clear();
    m_tunePowerReq.clear();
    m_filterForNewMode.reset();
    m_filterFormWait.stop();
}

void TciClientBackend::teardown(const QString& reason)
{
    const bool was = m_connected;
    // Idle first: everything below the seam is gated on it, so nothing still queued can
    // reach a seam signal from here on (contract rules 5 and 6).
    m_connected = false;
    m_phase = Phase::Idle;
    m_connectTimer.stop();
    m_rtl.stop();
    m_kiwi.stop();
    clearRequests();
    if (m_link) {
        m_link->disconnect(this);
        m_link->close();                       // sends the unkey for an outstanding key
        m_link->deleteLater();                 // it may be the sender that got us here
        m_link.clear();
    }
    endTxIntent();
    m_tuneIntent = false;                      // the link's close() sent the stop
    m_tuneSeen = false;
    m_tuneAwaitEarlierEnd = false;
    m_tuneOperation = {};
    m_tuneWatch.stop();
    endCwText();
    m_cwPendingSpace = false;
    m_server = {};
    m_viewCenterHz = m_viewDialHz = 0.0;       // the next session starts on its dial
    for (const Offset which : {Offset::Rit, Offset::Xit}) {
        OffsetState& o = offset(which);
        o.request.clear();
        o.on.reset();
        o.hz.reset();
        o.lastHz = 0;
    }
    m_offered = 0;
    m_linkOpen = false;
    m_ignoredSaid = false;
    m_txFailReported = false;
    m_radioTx = false;
    m_awaitEarlierRx = false;
    m_unkeyAtMs = 0;
    m_linkSlow = false;
    m_lastRttMs = -1;
    m_linkProbe.stop();
    retirePcmStreams();

    if (was) { emit disconnected(); }
    if (!reason.isEmpty()) { emit connectionError(reason); }
}

void TciClientBackend::onReady()
{
    if (m_server.ready) { return; }
    m_server.ready = true;
    m_link->send(rxSensorsCommand(kSensorMs));
    if (!m_server.receiveOnly) { m_link->send(txSensorsCommand(kSensorMs)); }
    if (m_server.audio) {
        m_link->startAudio(kReceiver);
    } else {
        qCInfo(lcTci) << "the server describes no audio stream: control only";
    }
}

void TciClientBackend::completeConnect()
{
    m_connectTimer.stop();
    m_phase = Phase::Connected;
    m_connected = true;
    m_offered = offeredControls();
    qCInfo(lcTci) << "connected to" << m_server.device << "modes" << m_server.modes << "audio" << m_server.audio;

    // connected() first (RadioModel clears its slices on it), then the capabilities, then
    // the pan before the slice that names it.
    emit connected();
    emit capabilitiesChanged();
    publishPan();
    // A layer that brings a spectrum has its own limits.
    if (capabilities().panWithoutSpectrum) {
        emit panBandwidthLimitsChanged(panId(), kViewMinHz / 1.0e6, kViewMaxHz / 1.0e6);
    }
    emit panRangeChanged(panId(), kPanFloorDbm, kPanCeilingDbm);

    const auto define = [this](int index, const char* source, const char* name, const char* unit,
                               double low, double high) {
        MeterDef d;
        d.index = index;
        d.source = QString::fromLatin1(source);
        d.name = QString::fromLatin1(name);
        d.unit = QString::fromLatin1(unit);
        d.low = low;
        d.high = high;
        emit meterDefined(d);
    };
    define(kSMeterIndex, "SLC", "LEVEL", "dBm", -140.0, -10.0);
    if (!m_server.receiveOnly) {
        define(kTxPowerIndex, "TX", "FWDPWR", "Watts", 0.0, kPowerMeterRangeWatts);
        define(kTxSwrIndex, "TX", "SWR", "SWR", 1.0, 10.0);
        define(kTxMicPeakIndex, "TX", "MICPEAK", "dBFS", -100.0, 0.0);
    }

    SliceDelta s;
    s.panId = panId();
    s.inUse = true;
    s.active = true;
    s.txSlice = !m_server.receiveOnly && !m_txSwitchedOff;
    s.modeList = offeredModes();
    s.frequency = static_cast<double>(*m_server.freq) / 1.0e6;
    s.mode = modeName();
    fillFilter(s);
    if (m_server.agc) {
        if (const auto agc = neutralAgc(*m_server.agc)) { s.agcMode = *agc; }
    }
    for (int i = 0; i < kNoiseControls; ++i) { s.*(kNoise[i].field) = m_server.noise[static_cast<std::size_t>(i)]; }
    if (m_rit.known()) {
        s.ritOn = *m_rit.on;
        s.ritFreq = *m_rit.hz;
    }
    if (m_xit.known()) {
        s.xitOn = *m_xit.on;
        s.xitFreq = *m_xit.hz;
    }
    emit sliceChanged(kSlice, s);
    publishLock();
    publishSquelch();
    publishVolume();
    publishMute();

    if (!m_server.receiveOnly) {
        TransmitDelta t;
        t.mox = m_radioTx;
        if (m_server.tuneDrive) { t.tunePower = *m_server.tuneDrive; }
        if (m_server.tune) { t.tune = *m_server.tune; }
        t.transmitFreq = static_cast<double>(*m_server.freq) / 1.0e6;
        if (m_server.drive) { t.rfPower = *m_server.drive; }
        if (m_server.cwSpeed) { t.cwSpeed = *m_server.cwSpeed; }
        emit transmitChanged(t);
    }
}

// ---- What the server says ----

void TciClientBackend::onCommand(const Command& c)
{
    if (m_phase == Phase::Idle) { return; }
    if (c.name == QLatin1String("ready")) {
        onReady();
    } else if (c.name == QLatin1String("device")) {
        m_server.device = c.args.value(0).left(64);
    } else if (c.name == QLatin1String("receive_only")) {
        m_server.receiveOnly = argBool(c, 0).value_or(false);
    } else if (c.name == QLatin1String("vfo_limits")) {
        const auto low = argInt(c, 0);
        const auto high = argInt(c, 1);
        if (low && high && *low >= 0 && *low < *high) {
            m_server.minHz = low;
            m_server.maxHz = high;
        }
    } else if (c.name == QLatin1String("modulations_list")) {
        // Before `ready`, so before anything was published from it.
        if (m_phase == Phase::Connecting) { m_server.modes = c.args.mid(0, 64); }
    } else if (c.name == QLatin1String("audio_samplerate")) {
        if (!m_server.ready) { m_server.audio = true; }
    } else if (c.name == QLatin1String("cw_macros_speed") || c.name == QLatin1String("cw_keyer_speed")) {
        const auto wpm = argInt(c, 0);
        if (wpm && *wpm >= 1 && *wpm <= 100 && m_server.cwSpeed != static_cast<int>(*wpm)) {
            m_server.cwSpeed = static_cast<int>(*wpm);
            announceControls();
            if (m_connected) {
                TransmitDelta t;
                t.cwSpeed = *m_server.cwSpeed;
                emit transmitChanged(t);
            }
        }
    } else if (c.name == QLatin1String("volume")) {
        const auto db = argInt(c, 0);
        if (db && *db >= kVolumeMinDb && *db <= 0) {
            m_server.volumeDb = static_cast<int>(*db);
            announceControls();
            if (m_volumeReq.asked() == *m_server.volumeDb) {
                m_volumeReq.confirm();
            } else {
                m_volumeReq.settleWithin(kAdjustedMs);
            }
            publishVolume();
        }
    } else if (c.name == QLatin1String("mute")) {
        // The main volume's: one argument, no receiver.
        const auto on = c.args.size() == 1 ? argBool(c, 0) : std::nullopt;
        if (on) {
            m_server.mute = on;
            announceControls();
            if (m_muteReq.asked() == *on) {
                m_muteReq.confirm();
            } else {
                m_muteReq.settleWithin(kAdjustedMs);
            }
            publishMute();
        }
    } else if (argInt(c, 0) == kReceiver) {
        onReceiverCommand(c);
    }
    completeConnectWhenReady();
}

bool TciClientBackend::onNoiseCommand(const Command& c)
{
    for (int i = 0; i < kNoiseControls; ++i) {
        if (c.name != noiseCommandName(kNoise[i].control)) { continue; }
        const auto on = argBool(c, 1);
        if (!on) { return true; }
        auto& request = m_noiseReq[static_cast<std::size_t>(i)];
        m_server.noise[static_cast<std::size_t>(i)] = on;
        announceControls();
        if (request.asked() == *on) {
            request.confirm();
        } else {
            // A radio that refuses is answered for with its real state.
            request.settleWithin(kAdjustedMs);
        }
        if (!request.pending()) { publishNoise(i); }
        return true;
    }
    return false;
}

bool TciClientBackend::onOperatingCommand(const Command& c)
{
    const bool lock = c.name == QLatin1String("lock");
    const bool squelch = c.name == QLatin1String("sql_enable");
    if (lock || squelch) {
        const auto on = argBool(c, 1);
        if (!on) { return true; }
        (lock ? m_server.lock : m_server.squelch) = on;
        announceControls();
        auto& request = lock ? m_lockReq : m_squelchReq;
        if (request.asked() == *on) {
            request.confirm();
        } else {
            request.settleWithin(kAdjustedMs);
        }
        if (lock) { publishLock(); } else { publishSquelch(); }
        return true;
    }
    if (c.name == QLatin1String("sql_level")) {
        const auto db = argInt(c, 1);
        if (!db || *db < kSquelchMinDb || *db > 0) { return true; }
        m_server.squelchDb = static_cast<int>(*db);
        announceControls();
        if (m_squelchDbReq.asked() == *m_server.squelchDb) {
            m_squelchDbReq.confirm();
        } else {
            m_squelchDbReq.settleWithin(kAdjustedMs);
        }
        publishSquelch();
        return true;
    }
    if (c.name == QLatin1String("tune_drive")) {
        const auto percent = argInt(c, 1);
        if (!percent || *percent < 0 || *percent > 100) { return true; }
        m_server.tuneDrive = static_cast<int>(*percent);
        announceControls();
        if (m_tunePowerReq.asked() == *m_server.tuneDrive) {
            m_tunePowerReq.confirm();
        } else {
            m_tunePowerReq.settleWithin(kAdjustedMs);
        }
        publishTunePower();
        return true;
    }
    if (c.name == QLatin1String("tune")) {
        const auto on = argBool(c, 1);
        if (on) { onTuneReported(*on); }
        return true;
    }
    return false;
}

void TciClientBackend::onReceiverCommand(const Command& c)
{
    if (onNoiseCommand(c) || onOperatingCommand(c)) { return; }
    if (c.name == QLatin1String("vfo")) {
        const auto hz = argInt(c, 2);
        if (argInt(c, 1) != 0 || !hz || *hz < 0) { return; }      // channel B is not the slice
        m_server.freq = hz;
        if (m_freqReq.asked() == *hz && m_freqReq.confirm()) { m_ignoredSaid = false; }
        if (!m_freqReq.pending()) { publishFrequency(); }
    } else if (c.name == QLatin1String("modulation")) {
        const QString name = c.args.value(1).toLower();
        if (name.isEmpty() || name.size() > 16) { return; }
        m_server.mode = name;
        if (m_modeReq.asked() && m_modeReq.asked()->toLower() == name) { m_modeReq.confirm(); }
        showWhereTheRadioIs();                 // in an IF, the dial's place depends on the mode
        if (m_modeReq.pending()) { return; }
        publishMode();
        if (m_filterForNewMode) {
            // CW and the two-sided modes: the server's own edges first, to see its form.
            if (sliceFilter(modeName(), {300, 1100}) == FilterEdges{300, 1100}) {
                flushFilterForNewMode();
            } else {
                m_filterFormWait.start();
            }
        }
    } else if (c.name == QLatin1String("rx_filter_band")) {
        const auto low = argInt(c, 1);
        const auto high = argInt(c, 2);
        if (!low || !high || *low >= *high || std::llabs(*low) > 999999 || std::llabs(*high) > 999999) { return; }
        const FilterEdges edges{static_cast<int>(*low), static_cast<int>(*high)};
        const bool moved = std::exchange(m_server.filter, edges) != edges;
        if (m_filterFormWait.isActive()) { flushFilterForNewMode(); }
        if (m_filterReq.asked() == *m_server.filter) { m_filterReq.confirm(); }
        if (!m_filterReq.pending()) {
            publishFilter();
        } else if (moved) {
            m_filterReq.settleWithin(kAdjustedMs);
        }
    } else if (c.name == QLatin1String("agc_mode")) {
        const QString word = c.args.value(1).toLower();
        if (!neutralAgc(word)) { return; }
        m_server.agc = word;
        announceControls();
        if (m_agcReq.asked() == neutralAgc(word)) { m_agcReq.confirm(); }
        if (!m_agcReq.pending()) { publishAgc(); }
    } else if (c.name == QLatin1String("drive")) {
        const auto percent = argInt(c, 1);
        if (!percent || *percent < 0 || *percent > 100) { return; }
        const bool moved = std::exchange(m_server.drive, static_cast<int>(*percent)) != static_cast<int>(*percent);
        announceControls();
        if (m_powerReq.asked() == *m_server.drive) { m_powerReq.confirm(); }
        if (!m_powerReq.pending()) {
            publishPower();
        } else if (moved) {
            m_powerReq.settleWithin(kAdjustedMs);
        }
    } else if (c.name == QLatin1String("rit_enable") || c.name == QLatin1String("xit_enable")) {
        const Offset which = c.name.startsWith(QLatin1Char('r')) ? Offset::Rit : Offset::Xit;
        if (const auto on = argBool(c, 1)) {
            offset(which).on = on;
            onOffsetReported(which);
        }
    } else if (c.name == QLatin1String("rit_offset") || c.name == QLatin1String("xit_offset")) {
        const Offset which = c.name.startsWith(QLatin1Char('r')) ? Offset::Rit : Offset::Xit;
        const auto hz = argInt(c, 1);
        if (hz && std::llabs(*hz) <= kIncrementalTuningMaxHz) {
            offset(which).hz = static_cast<int>(*hz);
            onOffsetReported(which);
        }
    } else if (c.name == QLatin1String("split_enable")) {
        m_server.split = argBool(c, 1).value_or(m_server.split);
    } else if (c.name == QLatin1String("tx_enable")) {
        m_server.txEnabled = argBool(c, 1);
    } else if (c.name == QLatin1String("trx")) {
        if (const auto on = argBool(c, 1)) { onTrx(*on); }
    } else if (c.name == QLatin1String("rx_channel_sensors")) {
        const auto dbm = argDouble(c, 2);
        if (m_connected && argInt(c, 1) == 0 && dbm) { emit meterUpdate(QStringLiteral("SLC:LEVEL"), *dbm); }
    } else if (c.name == QLatin1String("tx_sensors")) {
        onTxSensors(c);
    } else if (c.name == QLatin1String("cw_macros_empty")) {
        if (m_cwText) { qCInfo(lcTci) << "CW text over (cw_macros_empty)"; }
        endCwText();
    }
}

QString TciClientBackend::modeName() const
{
    const QString name = m_server.mode.value_or(QString());
    return neutralMode(name).value_or(name.toUpper());
}

QStringList TciClientBackend::offeredModes() const
{
    QStringList out;
    for (const QString& name : m_server.modes) {
        const auto mode = neutralMode(name);
        if (mode && !out.contains(*mode)) { out << *mode; }
    }
    return out;
}

void TciClientBackend::showWhereTheRadioIs()
{
    if (!m_connected || !m_server.freq) { return; }
    const auto dial = static_cast<double>(*m_server.freq);
    m_rtl.setView({dial, m_viewCenterHz, viewWidthHz(), modeName()});
    m_kiwi.setView(m_viewCenterHz, viewWidthHz());
}

void TciClientBackend::publishPan()
{
    if (!m_connected || !m_server.freq) { return; }
    const auto dial = static_cast<double>(*m_server.freq);
    // The view is the operator's. It moves by itself only when the radio is tuned to where it
    // does not reach, so that the dial can always be found again.
    if (dial != m_viewDialHz) {
        m_viewDialHz = dial;
        if (std::abs(dial - m_viewCenterHz) > viewWidthHz() / 2.0) { m_viewCenterHz = dial; }
    }
    showWhereTheRadioIs();
    emit panCenterBandwidthChanged(panId(), m_viewCenterHz / 1.0e6, viewWidthHz() / 1.0e6);
}

double TciClientBackend::viewWidthHz() const
{
    // Never below 0 Hz: a wide view on a low band is narrower until it moves up.
    return std::min(m_viewHz, 2.0 * m_viewCenterHz);
}

void TciClientBackend::moveView(double hz)
{
    if (std::isfinite(hz) && hz > 0.0) { m_viewCenterHz = std::clamp(hz, kViewMinHz / 2.0, kViewHighestHz); }
}

// Each of these is the undo of what the UI shows, so while a request is still open they say
// nothing: a stale value must not flicker back.
void TciClientBackend::publishFrequency()
{
    if (!m_connected || !m_server.freq || m_freqReq.pending()) { return; }
    publishPan();
    SliceDelta s;
    s.frequency = static_cast<double>(*m_server.freq) / 1.0e6;
    emit sliceChanged(kSlice, s);
    if (!m_server.receiveOnly) {
        TransmitDelta t;
        t.transmitFreq = *s.frequency;
        emit transmitChanged(t);
    }
}

void TciClientBackend::fillFilter(SliceDelta& delta) const
{
    if (!m_server.filter) { return; }
    const FilterEdges e = sliceFilter(modeName(), *m_server.filter);
    delta.filterLow = e.lowHz;
    delta.filterHigh = e.highHz;
}

void TciClientBackend::publishMode()
{
    if (!m_connected || !m_server.mode || m_modeReq.pending()) { return; }
    SliceDelta s;
    s.mode = modeName();
    if (!m_filterReq.pending() && !m_filterForNewMode) { fillFilter(s); }
    emit sliceChanged(kSlice, s);
}

void TciClientBackend::publishFilter()
{
    if (!m_connected || !m_server.filter || m_filterReq.pending()) { return; }
    SliceDelta s;
    fillFilter(s);
    emit sliceChanged(kSlice, s);
}

void TciClientBackend::publishAgc()
{
    if (!m_connected || !m_server.agc || m_agcReq.pending()) { return; }
    SliceDelta s;
    s.agcMode = neutralAgc(*m_server.agc);
    emit sliceChanged(kSlice, s);
}

void TciClientBackend::publishNoise(int index)
{
    const auto at = static_cast<std::size_t>(index);
    if (!m_connected || !m_server.noise[at] || m_noiseReq[at].pending()) { return; }
    SliceDelta s;
    s.*(kNoise[index].field) = m_server.noise[at];
    emit sliceChanged(kSlice, s);
}

void TciClientBackend::publishPower()
{
    if (!m_connected || !m_server.drive || m_powerReq.pending()) { return; }
    TransmitDelta t;
    t.rfPower = *m_server.drive;
    emit transmitChanged(t);
}

void TciClientBackend::publishLock()
{
    if (m_connected && m_server.lock && !m_lockReq.pending()) { emit radioDialLockChanged(*m_server.lock); }
}

void TciClientBackend::publishSquelch()
{
    if (!m_connected) { return; }
    SliceDelta s;
    if (m_server.squelch && !m_squelchReq.pending()) { s.squelchOn = m_server.squelch; }
    if (m_server.squelchDb && !m_squelchDbReq.pending()) {
        s.squelchLevel = squelchPercentFrom(*m_server.squelchDb);
    }
    if (s.squelchOn || s.squelchLevel) { emit sliceChanged(kSlice, s); }
}

void TciClientBackend::publishVolume()
{
    if (!m_connected || !m_server.volumeDb || m_volumeReq.pending()) { return; }
    RadioDelta d;
    d.lineoutGain = volumePercentFrom(*m_server.volumeDb);
    emit radioChanged(d);
}

void TciClientBackend::publishMute()
{
    if (!m_connected || !m_server.mute || m_muteReq.pending()) { return; }
    RadioDelta d;
    d.lineoutMute = m_server.mute;
    emit radioChanged(d);
}

void TciClientBackend::publishTunePower()
{
    if (!m_connected || !m_server.tuneDrive || m_tunePowerReq.pending()) { return; }
    TransmitDelta t;
    t.tunePower = *m_server.tuneDrive;
    emit transmitChanged(t);
}

void TciClientBackend::publishTune(bool on)
{
    if (!m_connected) { return; }
    TransmitDelta t;
    t.tune = on;
    emit transmitChanged(t);
}

void TciClientBackend::publishOffset(Offset which)
{
    const OffsetState& o = offset(which);
    if (!m_connected || !o.known() || o.request.pending()) { return; }
    SliceDelta s;
    if (which == Offset::Rit) {
        s.ritOn = *o.on;
        s.ritFreq = *o.hz;
    } else {
        s.xitOn = *o.on;
        s.xitFreq = *o.hz;
    }
    emit sliceChanged(kSlice, s);
}

void TciClientBackend::onOffsetReported(Offset which)
{
    OffsetState& o = offset(which);
    if (!o.known()) { return; }
    announceControls();
    if (*o.on) { o.lastHz = *o.hz; }
    if (const auto& asked = o.request.asked()) {
        // Off is off, whatever became of the offset.
        if (*o.on == asked->enabled && (!asked->enabled || *o.hz == asked->hz)) { o.request.confirm(); }
    }
    if (!o.request.pending()) { publishOffset(which); }
}

// ---- What AetherSDR asks for ----

bool TciClientBackend::settable() const
{
    if (!m_connected || !m_link) { return false; }
    if (m_radioTx || m_txIntent || m_tuneIntent) {
        qCInfo(lcTci) << "no setting while transmitting; request refused";
        return false;
    }
    return true;
}

void TciClientBackend::onUnanswered(bool timedOut, const char* what)
{
    if (!timedOut || !m_connected) { return; }
    qCInfo(lcTci) << what << "request not taken within" << m_settleMs << "ms; showing the server's value";
    if (m_ignoredSaid || m_radioTx) { return; }
    m_ignoredSaid = true;
    emit configurationWarning(tr("%1 did not take the change. If this keeps happening, check that its settings let TCI "
                                 "programs control the radio, and that the radio is not locked.")
                                  .arg(m_server.device.isEmpty() ? tr("The TCI server") : m_server.device));
}

void TciClientBackend::setSliceFrequency(int, double hz)
{
    if (!m_connected || !std::isfinite(hz) || hz < 0.0 || hz > 9.0e10) {
        publishFrequency();
        return;
    }
    const qint64 want = std::llround(hz);
    if (!m_freqReq.pending() && m_server.freq == want) {
        publishFrequency();                    // already so: a server may not answer
        return;
    }
    m_freqReq.ask(want, m_settleMs);
}

void TciClientBackend::setSliceMode(int, const QString& mode)
{
    const auto name = tciModeFor(mode, m_server.modes);
    if (!m_connected || !name) {
        publishMode();
        return;
    }
    m_filterForNewMode.reset();
    m_filterFormWait.stop();
    if (!m_modeReq.pending() && m_server.mode == name->toLower()) {
        publishMode();
        return;
    }
    m_modeReq.ask(*name, m_settleMs);
}

void TciClientBackend::setSliceFilter(int, int lowHz, int highHz)
{
    if (m_modeReq.pending() || m_filterFormWait.isActive()) {
        // The UI sends the new mode's filter right after the mode.
        m_filterForNewMode = FilterEdges{lowHz, highHz};
        return;
    }
    const auto edges = m_connected && m_server.filter
        ? serverFilter(modeName(), {lowHz, highHz}, *m_server.filter) : std::nullopt;
    if (!edges || (!m_filterReq.pending() && m_server.filter == *edges)) {
        publishFilter();
        return;
    }
    m_filterReq.ask(*edges, m_settleMs);
}

void TciClientBackend::flushFilterForNewMode()
{
    m_filterFormWait.stop();
    const auto edges = std::exchange(m_filterForNewMode, std::nullopt);
    if (edges) { setSliceFilter(kSlice, edges->lowHz, edges->highHz); }
}

// The threshold has no place in TCI (hasAgcThreshold is false); only the mode goes out.
void TciClientBackend::setSliceAgc(int, const QString& mode, int)
{
    if (!m_connected || !m_server.agc || !neutralAgc(mode == QLatin1String("med") ? QStringLiteral("normal") : mode)
        || (!m_agcReq.pending() && neutralAgc(*m_server.agc) == mode)) {
        publishAgc();
        return;
    }
    m_agcReq.ask(mode, m_settleMs);
}

ReceiveDispatch TciClientBackend::requestPanDisplay(const QString& pan, const QString& clientHandle,
                                                    const PanDisplayRequest& request,
                                                    const RadioControlCompletion& completion,
                                                    const RadioControlFence& current)
{
    if (request.field != PanDisplayField::Geometry) {
        return IRadioBackend::requestPanDisplay(pan, clientHandle, request, completion, current);
    }
    if (!m_connected || pan != panId() || !request.valid() || (current && !current())) {
        return ReceiveDispatch::Unsupported;
    }
    const auto& geometry = std::get<PanGeometryRequest>(request.value);
    if (geometry.bandwidthMhz) { m_viewHz = std::clamp(*geometry.bandwidthMhz * 1.0e6, kViewMinHz, kViewMaxHz); }
    if (geometry.centerMhz) { moveView(*geometry.centerMhz * 1.0e6); }
    // After RadioModel's own optimistic write, which has what was asked for, not what it became.
    QMetaObject::invokeMethod(this, [this] { publishPan(); }, Qt::QueuedConnection);
    return ReceiveDispatch::Dispatched;
}

void TciClientBackend::setPanCenter(const QString& pan, double hz, PanCenterIntent)
{
    if (!m_connected || pan != panId()) { return; }
    moveView(hz);                              // the radio stays where it is
    publishPan();
}

ReceiveDispatch TciClientBackend::requestSliceDsp(int sliceId, const SliceDspRequest& request)
{
    if (sliceId != kSlice || request.field != SliceDspRequest::Field::Enabled) { return ReceiveDispatch::Unsupported; }
    for (int i = 0; i < kNoiseControls; ++i) {
        if (kNoise[i].request != request.feature) { continue; }
        const auto at = static_cast<std::size_t>(i);
        if (!m_connected || !m_server.noise[at]) { return ReceiveDispatch::Unsupported; }
        if (!m_noiseReq[at].pending() && m_server.noise[at] == request.enabled) {
            publishNoise(i);                   // already so: a server may not answer
        } else {
            m_noiseReq[at].ask(request.enabled, m_settleMs);
        }
        return ReceiveDispatch::Dispatched;
    }
    return ReceiveDispatch::Unsupported;
}

ReceiveDispatch TciClientBackend::requestSliceControl(int sliceId, const SliceControlRequest& request)
{
    using Field = SliceControlRequest::Field;
    if (sliceId == kSlice && request.valid()) {
        // One receiver: it is the active and the transmitting slice already.
        // A program's request never overrules the operator's switch.
        if (request.field == Field::TxSlice && std::get<bool>(request.value) && !m_txSwitchedOff) {
            return ReceiveDispatch::LocalOnly;
        }
        if (request.field == Field::Rit) { return requestOffset(Offset::Rit, std::get<IncrementalTuning>(request.value)); }
        if (request.field == Field::Xit) { return requestOffset(Offset::Xit, std::get<IncrementalTuning>(request.value)); }
    }
    return IRadioBackend::requestSliceControl(sliceId, request);
}

ReceiveDispatch TciClientBackend::requestOffset(Offset which, const IncrementalTuning& wanted)
{
    OffsetState& o = offset(which);
    if (!m_connected || !o.known()) { return ReceiveDispatch::Unsupported; }
    IncrementalTuning target = wanted;
    // Switched on from an offset the server forgot when it was switched off.
    if (target.enabled && !*o.on && target.hz == 0) { target.hz = o.lastHz; }
    if (!o.request.pending() && *o.on == target.enabled && *o.hz == target.hz) {
        publishOffset(which);                  // already so: nothing will be reported
        return ReceiveDispatch::Dispatched;
    }
    o.request.ask(target, m_settleMs);
    return ReceiveDispatch::Dispatched;
}

ReceiveDispatch TciClientBackend::requestSliceLock(int sliceId, bool locked)
{
    if (sliceId != kSlice || !m_connected || !m_server.lock) { return ReceiveDispatch::Unsupported; }
    if (!m_lockReq.pending() && m_server.lock == locked) {
        publishLock();                         // already so: a server may not answer
    } else {
        m_lockReq.ask(locked, m_settleMs);
    }
    return ReceiveDispatch::Dispatched;
}

ReceiveDispatch TciClientBackend::requestSliceSquelch(int sliceId, const SliceSquelchRequest& request)
{
    if (sliceId != kSlice || !m_connected || !m_server.squelch || !request.valid()
        || request.kind != SliceSquelchRequest::Kind::Manual) {
        return ReceiveDispatch::Unsupported;
    }
    // The level first, so the squelch never opens or closes at the old one.
    if (m_server.squelchDb) {
        const int db = squelchDbFrom(request.level);
        if (m_squelchDbReq.pending() || m_server.squelchDb != db) { m_squelchDbReq.ask(db, m_settleMs); }
    }
    if (m_squelchReq.pending() || m_server.squelch != request.enabled) { m_squelchReq.ask(request.enabled, m_settleMs); }
    publishSquelch();
    return ReceiveDispatch::Dispatched;
}

void TciClientBackend::setLineoutGain(int percent)
{
    if (!m_connected || !m_server.volumeDb) { return; }
    const int db = volumeDbFrom(percent);
    if (!m_volumeReq.pending() && m_server.volumeDb == db) { return; }
    m_volumeReq.ask(db, m_settleMs);
}

void TciClientBackend::setLineoutMute(bool mute)
{
    if (!m_connected || !m_server.mute) { return; }
    if (!m_muteReq.pending() && m_server.mute == mute) {
        publishMute();                         // already so: a server may not answer
        return;
    }
    m_muteReq.ask(mute, m_settleMs);
}

void TciClientBackend::setTxPower(int percent)
{
    if (!m_connected || !m_server.drive) { return; }
    const int want = std::clamp(percent, 0, 100);
    if (!m_powerReq.pending() && *m_server.drive == want) { return; }
    m_powerReq.ask(want, m_settleMs);
}

ReceiveDispatch TciClientBackend::requestTransmitControl(const TransmitControlRequest& request, TunePowerContext)
{
    if (m_connected && m_server.tuneDrive && request.valid()
        && request.field == TransmitControlRequest::Field::TunePower) {
        const int want = std::get<int>(request.value);
        if (m_tunePowerReq.pending() || m_server.tuneDrive != want) { m_tunePowerReq.ask(want, m_settleMs); }
        return ReceiveDispatch::Dispatched;
    }
    if (!m_connected || !m_server.drive || !request.valid()
        || request.field != TransmitControlRequest::Field::RfPower) {
        return ReceiveDispatch::Unsupported;
    }
    setTxPower(std::get<int>(request.value));
    return ReceiveDispatch::Dispatched;
}

// ---- Receive audio ----

void TciClientBackend::onRxAudio(int receiver, const std::vector<float>& mono)
{
    // Muted from our key request to the radio's return to receive: some servers go on
    // sending receive audio while they transmit.
    if (!m_connected || receiver != kReceiver || m_txIntent || m_radioTx) { return; }
    if (mono.size() > static_cast<std::size_t>(PcmFrame::kMaxFrames)) { return; }
    const QByteArray stereo = stereoBytes(mono);
    publishLegacyAudio(stereo);
    publishLegacySliceAudio(kSlice, stereo);
}

// ---- Transmit ----

void TciClientBackend::setKeying(bool key, const TxCoordinator::Operation& operation,
                                 const TxCoordinator::Completion& completion)
{
    // A key-on needs a live operation, an unkey only its cleanup permit: a stale unkey
    // must not end a newer transmission.
    if (!TxCoordinator::Command{operation, key}.permitsDispatch(TxCoordinator::monotonicMs())) {
        qCWarning(lcTci) << (key ? "key" : "unkey") << "request dropped: its transmit operation is no longer admitted";
        return;
    }
    if (!key) {
        // NEVER gated by mode, state or what this client believes: a guard that could
        // swallow an unkey is a stuck transmitter.
        qCInfo(lcTci) << "unkey requested";
        endTxIntent();
        if (m_link) { m_link->requestUnkey(kReceiver); }
        completion.finish();
        return;
    }
    if (!m_connected || !m_link) { return; }
    if (m_txIntent) {
        completion.finish();                   // one start per transmission
        return;
    }
    if (const QString refusal = transmitRefusal(); !refusal.isEmpty()) {
        emit transmitFailed(tr("Not keyed: %1").arg(refusal));
        return;
    }
    if (m_tuneIntent) {
        emit transmitFailed(tr("Not keyed: TUNE is on. Stop it first."));
        return;
    }
    if (m_linkSlow) {
        emit transmitFailed(tr("Not keyed: the network to the TCI server is still catching up after a slow "
                               "transmission%1. Key again in a moment.")
                                .arg(m_lastRttMs >= 0 ? tr(" (last round trip %1 ms)").arg(m_lastRttMs) : QString()));
        m_link->pingNow();
        return;
    }
    m_txFailReported = false;
    m_txConfirmed = false;
    m_txBuf.clear();
    m_txAudioContext.reset();
    m_txFirstAskMs = 0;
    m_txFramesSinceFirst = 0;
    m_awaitEarlierRx = m_radioTx;
    if (!m_link->requestKey(kReceiver, m_server.audio)) {
        reportTxFailure(tr("The key request could not be sent to the TCI server."));
        return;
    }
    m_txIntent = true;
    m_swrRun = 0;
    m_keyConfirm.start();
    qCInfo(lcTci) << "key requested, audio" << m_server.audio;
    completion.finish();
}

QString TciClientBackend::transmitOffReason()
{
    return tr("Transmit is off in AetherSDR. Turn it on with the slice's TX button.");
}

void TciClientBackend::configureSettingsScope(const RadioSettingsScope& scope, const RadioSerialIdentity&)
{
    // Before the connect. Without an identity it stays as the operator last had it.
    m_settingsScope = scope;
    if (m_connected || !scope.isValid() || !scope.hasRadioIdentity()) { return; }
    int version = 0;
    const QJsonObject doc = scope.featureExact(kTxSwitchFeature, &version);
    m_txSwitchedOff = version == kTxSwitchSchema && doc.value(QStringLiteral("off")).toBool();
}

void TciClientBackend::rememberTxSwitch()
{
    const bool kept = m_settingsScope.isValid() && m_settingsScope.hasRadioIdentity()
        && m_settingsScope.setFeature(kTxSwitchFeature, kTxSwitchSchema,
                                      QJsonObject{{QStringLiteral("off"), m_txSwitchedOff}});
    if (kept) { return; }
    qCWarning(lcTci) << "the transmit switch could not be saved";
    if (m_txSwitchedOff) {
        emit configurationWarning(tr("Transmit is off, but this could not be saved: it will be on again after "
                                     "AetherSDR restarts."));
    }
}

ReceiveDispatch TciClientBackend::requestOperatorTxSwitch(bool on)
{
    if (!m_connected || m_server.receiveOnly) { return ReceiveDispatch::Unsupported; }
    if (on == !m_txSwitchedOff) { return ReceiveDispatch::LocalOnly; }
    m_txSwitchedOff = !on;                     // first: nothing below can start a new key
    qCInfo(lcTci) << "transmit switched" << (on ? "on" : "off") << "in AetherSDR";
    if (!on) {
        if (m_txIntent) {
            reportTxFailure(tr("Transmission stopped: transmit was turned off in AetherSDR."));
            endTxIntent();
            if (m_link) { m_link->requestUnkey(kReceiver); }
        }
        if (m_tuneIntent) {
            stopTune();
            publishTune(false);
            emit transmitFailed(tr("TUNE stopped: transmit was turned off in AetherSDR."));
        }
        if (m_cwText) {
            if (m_link) { m_link->send(cwMacrosStopCommand()); }
            endCwText();
            emit transmitFailed(tr("CW stopped: transmit was turned off in AetherSDR."));
        }
        m_cwPendingSpace = false;
    }
    SliceDelta s;
    s.txSlice = on;
    emit sliceChanged(kSlice, s);
    rememberTxSwitch();
    return ReceiveDispatch::LocalOnly;
}

QString TciClientBackend::transmitRefusal() const
{
    if (m_txSwitchedOff) { return transmitOffReason(); }
    if (m_server.receiveOnly) { return tr("the TCI server is receive only."); }
    if (m_server.txEnabled == false) {
        return tr("the TCI server says the radio cannot transmit now. It may have lost the connection to the radio.");
    }
    if (m_server.split) {
        return tr("the radio is in split and would transmit on its other VFO, which AetherSDR does not show. Turn split "
                  "off at the radio.");
    }
    return {};
}

void TciClientBackend::confirmKey()
{
    if (!m_txIntent || m_txConfirmed) { return; }
    m_txConfirmed = true;
    m_awaitEarlierRx = false;
    m_keyConfirm.stop();
    qCInfo(lcTci) << "the server took the key";
}

void TciClientBackend::onTrx(bool on)
{
    if (!m_connected) {
        m_radioTx = on;                        // the greeting
        return;
    }
    const bool changed = on != m_radioTx;
    m_radioTx = on;
    if (changed) {
        TransmitDelta t;
        t.mox = on;
        emit transmitChanged(t);
        emit keyingStateConfirmed(on);
    }
    if (on) {
        if (m_cwText) {
            m_cwKeyed = true;
            m_cwRefusalWait.stop();
            m_cwIdleEnd.stop();
        }
        if (!m_server.audio && !m_awaitEarlierRx) { confirmKey(); }
        return;
    }

    if (changed) {
        emit meterUpdate(QStringLiteral("TX:FWDPWR"), 0.0);
        if (m_unkeyAtMs != 0) {
            const qint64 tail = nowMs() - std::exchange(m_unkeyAtMs, 0);
            if (tail > kTxTailWarnMs) {
                emit configurationWarning(tr("The radio stayed on the air %1 s after AetherSDR unkeyed: the network to "
                                             "the TCI server is slow. Keying waits until it has caught up.")
                                              .arg(static_cast<double>(tail) / 1000.0, 0, 'f', 1));
                setLinkSlow(QStringLiteral("on the air %1 ms after the unkey").arg(tail));
            }
        }
        if (m_cwText) { m_cwIdleEnd.start(m_settleMs * 2); }
    }
    if (m_cwText && !m_txIntent) {
        // A refusal, a cut, or the pause after an earlier text: before the radio keyed,
        // wait a moment to see which.
        if (!m_cwKeyed) { m_cwRefusalWait.start(); }
        return;
    }
    if (!m_txIntent) { return; }
    if (std::exchange(m_awaitEarlierRx, false)) { return; }      // the end of the over before
    if (m_txConfirmed) {
        reportTxFailure(m_swrRun >= kSwrStopReadings
            ? tr("The radio stopped the transmission with the SWR at %1:1, most likely its SWR protection. Check the "
                 "antenna and its cable.").arg(m_swrLast, 0, 'f', 1)
            : tr("The radio ended the transmission (a time limit, its own protection, or a stop at the radio)."));
        endTxIntent();
        return;
    }
    reportTxFailure(tr("The TCI server refused to transmit: the radio or another program is on the air, its "
                       "settings do not allow it, or it has no working transmit audio."));
    endTxIntent();
    if (m_link) { m_link->requestUnkey(kReceiver); }
}

void TciClientBackend::onKeyConfirmTimeout()
{
    if (!m_txIntent || m_txConfirmed) { return; }
    reportTxFailure(tr("The TCI server did not start transmitting within %1 s; the key request was withdrawn.")
                        .arg(kKeyConfirmMs / 1000));
    endTxIntent();
    if (m_link) { m_link->requestUnkey(kReceiver); }            // in case it keys late
    setLinkSlow(QStringLiteral("key not confirmed in %1 ms").arg(kKeyConfirmMs));
}

void TciClientBackend::endTxIntent()
{
    if (m_txIntent) {
        if (m_radioTx) { m_unkeyAtMs = nowMs(); }
        if (m_connected) { emit meterUpdate(QStringLiteral("TX:MICPEAK"), kMicPeakFloorDbfs); }
    }
    m_txIntent = false;
    m_txConfirmed = false;
    m_awaitEarlierRx = false;
    m_keyConfirm.stop();
    m_txLagCheck.stop();
    m_txFirstAskMs = 0;
    m_txFramesSinceFirst = 0;
    m_micPeak = 0.0f;
    m_micPeakAsks = 0;
    m_txBuf.clear();
    m_txAudioContext.reset();
}

void TciClientBackend::reportTxFailure(const QString& reason)
{
    if (m_txFailReported || !m_connected) { return; }
    m_txFailReported = true;
    qCWarning(lcTci) << "TX:" << reason;
    emit transmitFailed(reason);
}

void TciClientBackend::submitTxAudio(const QByteArray& int16Stereo, int sampleRateHz, TxAudioSource,
                                     const TxCoordinator::Context& context)
{
    if (!context.permitsDispatch(TxCoordinator::monotonicMs())) { return; }
    // The PTT gate is here: the engine does not gate this tap.
    if (!m_connected || !m_txIntent || !m_server.audio) { return; }
    if (sampleRateHz != static_cast<int>(kSampleRateHz)) {
        if (!m_txRateWarned) {
            m_txRateWarned = true;
            qCWarning(lcTci) << "TX audio at" << sampleRateHz << "Hz dropped: the seam rate is 24 kHz";
        }
        return;
    }
    if (!m_txAudioContext || !m_txAudioContext->sameContext(context)) {
        m_txBuf.clear();                       // a new producer does not follow the old one's audio
        m_txAudioContext = context;
    }
    const qsizetype frames = int16Stereo.size() / static_cast<qsizetype>(2 * sizeof(qint16));
    const auto* src = reinterpret_cast<const qint16*>(int16Stereo.constData());
    for (qsizetype i = 0; i < frames; ++i) { m_txBuf.push_back((src[2 * i] + src[2 * i + 1]) * 0.5f / 32768.0f); }
    // The oldest goes first, so the delay never grows past the cap.
    while (m_txBuf.size() > kTxBufferMaxSamples) { m_txBuf.pop_front(); }
}

int TciClientBackend::finishTxAudio(const TxCoordinator::Context& context)
{
    if (!m_txIntent || !m_txAudioContext || !m_txAudioContext->sameContext(context)) { return 0; }
    const int queuedMs = static_cast<int>((m_txBuf.size() * 1000 + kSampleRateHz - 1) / kSampleRateHz);
    // Only the normal end of generated audio waits for this; setKeying(false) never does.
    return queuedMs + kTxServerTailMs + std::clamp(m_lastRttMs, 0, kTxNetworkTailMaxMs);
}

void TciClientBackend::onTxRequested(const TxRequest& request)
{
    // Not answered once our intent ended; the server then stops.
    if (!m_connected || !m_txIntent || !m_link || request.receiver != kReceiver) { return; }
    confirmKey();                              // only the client whose key was taken is asked
    // Exactly what was asked for, silence for what is missing, never a repeat.
    const auto n = static_cast<std::size_t>(request.frames);
    std::vector<float> out(n, 0.0f);
    const std::size_t take = std::min(n, m_txBuf.size());
    std::copy_n(m_txBuf.begin(), take, out.begin());
    m_txBuf.erase(m_txBuf.begin(), m_txBuf.begin() + static_cast<std::ptrdiff_t>(take));
    for (const float v : out) { m_micPeak = std::max(m_micPeak, std::abs(v)); }
    if (++m_micPeakAsks >= kMicPeakAsks) {
        emit meterUpdate(QStringLiteral("TX:MICPEAK"),
                         m_micPeak > 0.0f ? 20.0f * std::log10(m_micPeak) : kMicPeakFloorDbfs);
        m_micPeak = 0.0f;
        m_micPeakAsks = 0;
    }
    if (m_txFirstAskMs == 0) {
        m_txFirstAskMs = nowMs();
        m_txLagCheck.start();
    } else {
        m_txFramesSinceFirst += request.frames;
    }
    m_link->sendTxAudio(kReceiver, out, request.channels);
}

void TciClientBackend::checkTxLag()
{
    if (!m_txIntent || m_txFirstAskMs == 0) {
        m_txLagCheck.stop();
        return;
    }
    // Real time since the first ask, less the audio asked for since. Asks that stop
    // altogether count too: this runs on a timer.
    const qint64 lag = nowMs() - m_txFirstAskMs - m_txFramesSinceFirst * 1000 / static_cast<qint64>(kSampleRateHz);
    if (lag <= m_txLagLimitMs) { return; }
    reportTxFailure(tr("Transmission stopped: the network to the TCI server is %1 ms behind with the transmit audio, "
                       "so the radio would stay on the air after you let go.").arg(lag));
    endTxIntent();
    if (m_link) { m_link->requestUnkey(kReceiver); }
    setLinkSlow(QStringLiteral("TX audio %1 ms behind").arg(lag));
}

void TciClientBackend::setLinkSlow(const QString& why)
{
    if (!m_linkSlow) { qCInfo(lcTci) << "link slow (" << why << "): keying waits until it catches up"; }
    m_linkSlow = true;
    m_linkProbe.start();
    if (m_link) { m_link->pingNow(); }
}

void TciClientBackend::onRoundTrip(int ms)
{
    m_lastRttMs = ms;
    if (m_linkSlow && ms <= kLinkOkRttMs && !m_radioTx) {
        m_linkSlow = false;
        m_linkProbe.stop();
        qCInfo(lcTci) << "link caught up (round trip" << ms << "ms)";
    }
}

void TciClientBackend::onTxSensors(const Command& c)
{
    // receiver, microphone dBm, average W, peak W, SWR
    if (!m_connected || !m_radioTx) { return; }
    const auto watts = argDouble(c, 3);
    const auto swr = argDouble(c, 4);
    if (watts && *watts >= 0.0) { emit meterUpdate(QStringLiteral("TX:FWDPWR"), *watts); }
    // tcid sends 0.0 for a radio that reports no SWR.
    if (!swr || *swr < 1.0) { return; }
    emit meterUpdate(QStringLiteral("TX:SWR"), *swr);
    // Only our own over: a TUNE or a tuner's cycle has a high SWR by nature.
    m_swrRun = m_txIntent && m_txConfirmed && *swr >= kSwrStopMin ? m_swrRun + 1 : 0;
    m_swrLast = *swr;
}

// ---- TUNE ----

void TciClientBackend::setTune(bool on, int tunePowerPercent, const TxCoordinator::Operation& operation,
                               const TxCoordinator::Completion& completion)
{
    if (!TxCoordinator::Command{operation, on}.permitsDispatch(TxCoordinator::monotonicMs())) {
        qCWarning(lcTci) << "TUNE" << (on ? "start" : "stop") << "request dropped: its transmit operation is no longer admitted";
        return;
    }
    if (!on) {
        // NEVER gated, as an unkey. It also ends a TUNE that was not started here.
        qCInfo(lcTci) << "TUNE stop requested";
        stopTune();
        completion.finish();
        return;
    }
    if (!m_connected || !m_link) { return; }
    if (m_tuneIntent) {
        completion.finish();                   // one start per press
        return;
    }
    const auto refuse = [this](const QString& reason) {
        qCWarning(lcTci) << "TUNE:" << reason;
        emit transmitFailed(reason);
        publishTune(m_server.tune.value_or(false));              // undo the button
    };
    if (!m_server.tune) {
        refuse(tr("This TCI server does not offer TUNE. Use the radio's own."));
        return;
    }
    if (const QString refusal = transmitRefusal(); !refusal.isEmpty()) {
        refuse(tr("TUNE not started: %1").arg(refusal));
        return;
    }
    const bool earlierEnding = m_unkeyAtMs != 0 && *m_server.tune;
    if (m_linkSlow || m_txIntent || m_cwText || (m_radioTx && !earlierEnding)) {
        refuse(m_linkSlow ? tr("TUNE not started: the network to the TCI server is still catching up. Try again in a moment.")
                          : tr("TUNE not started: the radio is already transmitting."));
        return;
    }
    // Only a server that reported a TUNE power gets one.
    const int percent = std::clamp(tunePowerPercent, 0, 100);
    if (m_server.tuneDrive && (m_tunePowerReq.pending() || m_server.tuneDrive != percent)
        && !m_link->send(tuneDriveCommand(kReceiver, percent))) {
        refuse(tr("The TUNE power could not be sent to the TCI server."));
        return;
    }
    if (!m_link->requestTune(kReceiver, true)) {
        refuse(tr("TUNE could not be sent to the TCI server."));
        return;
    }
    m_tuneIntent = true;
    m_tuneSeen = false;
    m_tuneAwaitEarlierEnd = earlierEnding;
    m_tuneOperation = operation;
    m_tuneClock.start();
    m_tuneWatch.start();
    qCInfo(lcTci) << "TUNE requested, at most" << m_tuneLimitMs << "ms";
    completion.finish();
}

void TciClientBackend::stopTune()
{
    if (std::exchange(m_tuneIntent, false)) {
        if (m_radioTx) { m_unkeyAtMs = nowMs(); }
        // As well as the TUNE stop: whichever of the two the server heeds ends it.
        if (m_link) {
            m_link->requestTune(kReceiver, false);
            m_link->requestUnkey(kReceiver);
        }
    } else if (m_link) {
        m_link->requestTune(kReceiver, false);
    }
    m_tuneSeen = false;
    m_tuneAwaitEarlierEnd = false;
    m_tuneOperation = {};
    m_tuneWatch.stop();
}

void TciClientBackend::watchTune()
{
    if (!m_tuneIntent) {
        m_tuneWatch.stop();
        return;
    }
    QString reason;
    if (m_tuneClock.elapsed() >= m_tuneLimitMs) {
        reason = tr("TUNE stopped after %1 s, AetherSDR's limit for a TCI radio.").arg(m_tuneLimitMs / 1000);
    } else if (!m_tuneSeen && m_tuneClock.elapsed() >= kTuneConfirmMs) {
        reason = tr("The TCI server did not start TUNE within %1 s; it was withdrawn.").arg(kTuneConfirmMs / 1000);
    } else if (TxCoordinator::Command{m_tuneOperation, true}.permitsDispatch(TxCoordinator::monotonicMs())) {
        return;
    }
    qCWarning(lcTci) << "TUNE:" << (reason.isEmpty() ? QStringLiteral("the transmission was withdrawn") : reason);
    stopTune();
    publishTune(false);
    if (!reason.isEmpty()) { emit transmitFailed(reason); }
}

void TciClientBackend::onTuneReported(bool on)
{
    m_server.tune = on;
    if (m_tuneIntent && on) {
        if (m_tuneAwaitEarlierEnd) { return; }                   // still the one before
        m_tuneSeen = true;
    } else if (m_tuneIntent) {
        if (std::exchange(m_tuneAwaitEarlierEnd, false)) { return; }
        const bool started = m_tuneSeen;
        stopTune();
        emit transmitFailed(started
            ? tr("The radio ended TUNE (a time limit, its own protection, or a stop at the radio).")
            : tr("The TCI server refused TUNE: the radio or another program is on the air, the radio is in CW, or "
                 "the server has no working transmit audio."));
    }
    publishTune(on);
}

void TciClientBackend::showRtl(const QVariantMap& setup, quint64 requestId)
{
    const rtl::RtlPanSetup chosen = rtl::RtlPanSetup::fromMap(setup);
    if (!m_connected || !rtl::RtlPanFeed::available() || !chosen.valid()) {
        const QString refusal = tr("The RTL-SDR for the panadapter is not set up.");
        if (requestId != 0) { emit extensionError(requestId, refusal); }
        emit configurationWarning(refusal);
        return;
    }
    m_kiwi.stop();
    m_rtl.start(chosen);
    if (requestId != 0) { emit extensionResult(requestId, true); }
}

void TciClientBackend::showKiwi(const QVariantMap& receiver, quint64 requestId)
{
    KiwiPanFeed::Receiver r;
    r.name = receiver.value(QStringLiteral("name")).toString();
    r.endpoint = receiver.value(QStringLiteral("endpoint")).toString();
    r.password = receiver.value(QStringLiteral("password")).toString();
    r.callsign = receiver.value(QStringLiteral("callsign")).toString();
    if (receiver.value(QStringLiteral("web888")).toBool()) { r.family = KiwiSdrProtocol::KiwiSdrReceiverFamily::Web888; }

    QString refusal;
    if (!m_connected || r.endpoint.isEmpty()) {
        refusal = tr("Connect to a TCI server and choose a KiwiSDR first.");
    }
    if (!refusal.isEmpty()) {
        if (requestId != 0) { emit extensionError(requestId, refusal); }
        emit configurationWarning(refusal);
        return;
    }
    m_rtl.stop();
    m_kiwi.start(r);
    if (requestId != 0) { emit extensionResult(requestId, true); }
}

void TciClientBackend::invokeExtension(const QString& ns, const QString& verb, quint64 requestId, const QVariant& arg)
{
    if (ns == QLatin1String("tci") && verb == QLatin1String("kiwi.show")) {
        showKiwi(arg.toMap(), requestId);
        return;
    }
    if (ns == QLatin1String("tci") && verb == QLatin1String("kiwi.hide")) {
        m_kiwi.stop();
        if (requestId != 0) { emit extensionResult(requestId, true); }
        return;
    }
    if (ns == QLatin1String("tci") && verb == QLatin1String("rtl.show")) {
        showRtl(arg.toMap(), requestId);
        return;
    }
    if (ns == QLatin1String("tci") && verb == QLatin1String("rtl.hide")) {
        m_rtl.stop();
        if (requestId != 0) { emit extensionResult(requestId, true); }
        return;
    }
    if (requestId != 0) { emit extensionError(requestId, QStringLiteral("tci: no extension '%1.%2'").arg(ns, verb)); }
}

// ---- CW text ----

QString TciClientBackend::sendCwText(const QString& text, const TxCoordinator::Operation& operation,
                                     const TxCoordinator::Completion& completion)
{
    if (!operation.permitsDispatch(TxCoordinator::monotonicMs())) {
        return tr("transmit operation is no longer admitted");
    }
    if (!m_connected || !m_link) { return tr("radio is not connected"); }
    if (const QString refusal = transmitRefusal(); !refusal.isEmpty()) { return refusal; }
    if (const QString mode = modeName(); mode != QLatin1String("CW") && mode != QLatin1String("CWL")) {
        return tr("the radio keys CW text only in a CW mode");
    }
    if (m_txIntent || m_tuneIntent) { return tr("AetherSDR is already transmitting"); }
    // Live typing sends a character at a time. A server ignores a text that keys nothing,
    // so a lone space waits and goes in front of the next one.
    if (!text.isEmpty() && text.trimmed().isEmpty()) {
        m_cwPendingSpace = true;
        completion.finish();
        return {};
    }
    const QString keyed = m_cwPendingSpace ? QStringLiteral(" ") + text : text;
    const CwText cw = cwMacrosCommand(kReceiver, keyed);
    if (!cw.command) { return cw.rejection; }
    const int chars = static_cast<int>(keyed.size());
    if (m_cwText && m_cwChars + chars > kCwQueueMax) {
        return tr("the CW buffer is full; send more once the radio has keyed this");
    }
    if (!m_link->send(*cw.command)) { return tr("the CW text could not be sent"); }
    m_cwPendingSpace = false;
    if (!m_cwText) {
        m_cwText = true;
        m_cwKeyed = m_radioTx;                 // still on the air from the text before
        m_cwChars = 0;
    }
    m_cwChars += chars;
    completion.finish();
    return {};
}

void TciClientBackend::abortCwText(const TxCoordinator::Operation& operation,
                                   const TxCoordinator::Completion& completion)
{
    if (!TxCoordinator::Command{operation, false}.permitsDispatch(TxCoordinator::monotonicMs())) { return; }
    if (m_link) { m_link->send(cwMacrosStopCommand()); }        // never gated, as an unkey
    endCwText();
    m_cwPendingSpace = false;
    completion.finish();
}

void TciClientBackend::onCwRefusalWait()
{
    if (!m_cwText || m_cwKeyed) { return; }
    emit transmitFailed(tr("The TCI server refused the CW text: the radio or another program is on the air, or its "
                           "settings do not allow it."));
    endCwText();
}

void TciClientBackend::endCwText()
{
    m_cwText = false;
    m_cwKeyed = false;
    m_cwChars = 0;
    m_cwRefusalWait.stop();
    m_cwIdleEnd.stop();
}

}  // namespace AetherSDR::tci

#include "core/backends/tci/TciClientBackend.h"

#include "core/TciOwnListeners.h"
#include "core/backends/tci/TciClientLink.h"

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

constexpr int kSMeterIndex = 0;

constexpr quint32 kHasAgc = 1U << 0;
constexpr quint32 kHasRit = 1U << 1;
constexpr quint32 kHasNoiseBase = 1U << 4;     // and the three bits above it, by NoiseControl
constexpr quint32 kHasLock = 1U << 8;
constexpr quint32 kHasSquelch = 1U << 9;
constexpr quint32 kHasSquelchLevel = 1U << 10;
constexpr quint32 kHasVolume = 1U << 11;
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
    once(m_filterFormWait, kFilterFormWaitMs, &TciClientBackend::flushFilterForNewMode);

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
    // A radio may take the nearest filter it has: the one it took is shown without a word.
    m_filterReq.init(this, kCoalesceMs,
        [this](const FilterEdges& e) { return settable() && m_link->send(filterCommand(kReceiver, e.lowHz, e.highHz)); },
        [this](bool) { publishFilter(); });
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
    return noise | (m_server.agc ? kHasAgc : 0U) | (m_rit.known() ? kHasRit : 0U)
        | (m_server.lock ? kHasLock : 0U)
        | (m_server.squelch ? kHasSquelch : 0U) | (m_server.squelchDb ? kHasSquelchLevel : 0U)
        | (m_server.volumeDb ? kHasVolume : 0U) | (m_server.mute ? kHasMute : 0U);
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

    c.canTransmit = false;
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

    c.panWithoutSpectrum = PanWithoutSpectrum{
        tr("The TCI server sends audio and settings only. Tuning, mode and audio work as usual.")};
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
    c.panViewHold = RadioCapabilities::PanViewHold{1.0};
    c.radioOwnsDbmScale = false;
    c.panAmplitude = PanAmplitudeModel{/*calibratedDbm*/ false, /*binsAbsolute*/ false,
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
    if (m_phase != Phase::Idle) { teardown(reason); }
}

void TciClientBackend::clearRequests()
{
    m_freqReq.clear();
    m_modeReq.clear();
    m_filterReq.clear();
    m_agcReq.clear();
    for (auto& request : m_noiseReq) { request.clear(); }
    m_lockReq.clear();
    m_squelchReq.clear();
    m_squelchDbReq.clear();
    m_volumeReq.clear();
    m_muteReq.clear();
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
    clearRequests();
    if (m_link) {
        m_link->disconnect(this);
        m_link->close();
        m_link->deleteLater();                 // it may be the sender that got us here
        m_link.clear();
    }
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
    m_radioTx = false;
    retirePcmStreams();

    if (was) { emit disconnected(); }
    if (!reason.isEmpty()) { emit connectionError(reason); }
}

void TciClientBackend::onReady()
{
    if (m_server.ready) { return; }
    m_server.ready = true;
    m_link->send(rxSensorsCommand(kSensorMs));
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

    SliceDelta s;
    s.panId = panId();
    s.inUse = true;
    s.active = true;
    s.txSlice = false;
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
}

// ---- What the server says ----

void TciClientBackend::onCommand(const Command& c)
{
    if (m_phase == Phase::Idle) { return; }
    if (c.name == QLatin1String("ready")) {
        onReady();
    } else if (c.name == QLatin1String("device")) {
        m_server.device = c.args.value(0).left(64);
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
    } else if (c.name == QLatin1String("trx")) {
        // The operator at the radio, or another client of the server.
        m_radioTx = argBool(c, 1).value_or(m_radioTx);
    } else if (c.name == QLatin1String("rx_channel_sensors")) {
        const auto dbm = argDouble(c, 2);
        if (m_connected && argInt(c, 1) == 0 && dbm) { emit meterUpdate(QStringLiteral("SLC:LEVEL"), *dbm); }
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
    if (m_radioTx) {
        qCInfo(lcTci) << "no setting while the radio transmits; request refused";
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

// ---- Receive audio ----

void TciClientBackend::onRxAudio(int receiver, const std::vector<float>& mono)
{
    // Muted while the radio transmits: some servers go on sending receive audio.
    if (!m_connected || receiver != kReceiver || m_radioTx) { return; }
    if (mono.size() > static_cast<std::size_t>(PcmFrame::kMaxFrames)) { return; }
    const QByteArray stereo = stereoBytes(mono);
    publishLegacyAudio(stereo);
    publishLegacySliceAudio(kSlice, stereo);
}

void TciClientBackend::setKeying(bool key, const TxCoordinator::Operation&, const TxCoordinator::Completion&)
{
    // No transmitter is declared, so the guard above the seam refuses a key. Getting here with
    // one means that guard was bypassed.
    if (key) { qCWarning(lcTci) << "key request on the receive-only TCI backend; refused"; }
}

void TciClientBackend::invokeExtension(const QString& ns, const QString& verb, quint64 requestId, const QVariant&)
{
    if (requestId != 0) { emit extensionError(requestId, QStringLiteral("tci: no extension '%1.%2'").arg(ns, verb)); }
}

}  // namespace AetherSDR::tci

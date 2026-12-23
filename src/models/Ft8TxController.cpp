// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxController.h"

#include "EqualizerModel.h"
#include "Ft8FoxSequencer.h"
#include "Ft8QsoSequencer.h"
#include "Ft8TxLevel.h"
#include "Ft8TxWaveform.h"
#include "RadioModel.h"
#include "SliceModel.h"
#include "TxController.h"
#include "TxTimeoutGuard.h"
#include "core/AudioEngine.h"
#include "core/Ft8TxGenerator.h"
#include "core/GeneratedTxSource.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QLoggingCategory>
#include <QMetaObject>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <limits>
#include <utility>

namespace AetherSDR {

namespace {
Q_LOGGING_CATEGORY(lcFt8Tx, "aether.ft8ft4", QtInfoMsg)

// A call is something we will put on the air as ours: one word, with a digit beside a letter
// (Radio::is_callsign). The encoder then checks that it packs.
bool plausibleCall(const QString& call)
{
    return !call.isEmpty() && !call.contains(QLatin1Char(' ')) && Ft8QsoSequencer::isCallsign(call);
}
} // namespace

Ft8TxController::Ft8TxController(RadioModel* radio, AudioEngine* audio, QObject* parent)
    : QObject(parent), m_radio(radio), m_audio(audio), m_timer(this)
{
    m_timer.setInterval(50);     // beacon: m_beaconTimer
    connect(&m_timer, &QTimer::timeout, this, &Ft8TxController::tick);
    m_watchdog.setLimitMinutes(m_settings.watchdogMinutes);
    if (m_radio != nullptr) {
        // beacon: PskReporterMapDialog.cpp:1672, stop on an unexpected unkey.
        connect(&m_radio->transmitModel(), &TransmitModel::transmittingChanged, this, [this](bool tx) {
            if (!tx && m_overActive) {
                stopSession(tr("Stopped: transmitter unkeyed"), StopKind::Fault);
            }
        });
        // Emitted once the time-out has made the armed request invalid; the latch may be clear again by the next tick.
        connect(m_radio, &RadioModel::txTimeoutExpired, this, [this] {
            if (m_enabled && !m_overActive) { m_timedOut = true; }
        });
    }
}

Ft8TxController::~Ft8TxController()
{
    // beacon: ~PskReporterMapDialog
    shutdown();
}

qint64 Ft8TxController::now() const
{
    return m_clock ? m_clock() : QDateTime::currentMSecsSinceEpoch();
}

Ft8TxController::State Ft8TxController::state() const
{
    if (m_tuning) return State::Tuning;
    if (m_overActive) return State::Transmitting;
    return m_enabled ? State::Armed : State::Off;
}

void Ft8TxController::setSettings(const Settings& settings)
{
    const bool modeChanged = settings.mode != m_settings.mode;
    Settings next = settings;
    next.myCall = next.myCall.trimmed().toUpper();
    // The ranges WSJT-X's settings dialog offers: Tx delay 0-0.5 s, Tx watchdog 0 (off) to 99 minutes.
    next.txDelayS = std::clamp(next.txDelayS, 0.0, 0.5);
    next.watchdogMinutes = std::clamp(next.watchdogMinutes, 0, 99);
    const bool callChanged = next.myCall != m_settings.myCall;
    const bool foxChanged = next.fox != m_settings.fox;
    m_settings = next;
    m_watchdog.setLimitMinutes(next.watchdogMinutes);
    // The mode and the call are what the over is. Changing either under a session would send the
    // next over in a mode, or as a station, the operator armed nothing for.
    if ((m_enabled || m_tuning || m_overActive) && (modeChanged || callChanged || foxChanged)) {
        stopSession(callChanged ? tr("Halted: callsign changed") : tr("Halted: mode changed"),
                    StopKind::Halt, Outcome::Canceled);
    }
}

void Ft8TxController::setSlice(SliceModel* slice)
{
    m_slice = slice;
}

bool Ft8TxController::setChannel(double mhz)
{
    if (m_overActive || m_tuning) {
        return false;
    }
    if (m_enabled) {
        m_channelMhz = mhz;
    }
    return true;
}

bool Ft8TxController::windowRetuned(double oldMhz, double newMhz, int waterfallStartHz, int waterfallSpanHz)
{
    if (m_overActive || m_tuning) {
        return false;
    }
    const qint64 oldHz = qint64(std::llround(oldMhz * 1.0e6));
    const qint64 newHz = qint64(std::llround(newMhz * 1.0e6));
    if (ft8BlindQsy(oldHz, newHz, int(std::lround(m_settings.txFreqHz)), waterfallStartHz, waterfallSpanHz)) {
        const bool wasEnabled = m_enabled;
        halt();
        return !wasEnabled;
    }
    return setChannel(newMhz);
}

float Ft8TxController::levelDb() const
{
    return Ft8TxLevel::levelDbFs(m_settings.outAttenuation);
}

void Ft8TxController::setStatus(const QString& text, Level level)
{
    if (text == m_status) return;
    m_status = text;
    emit statusChanged(text, level);
}

void Ft8TxController::setEnabled(bool on)
{
    if (m_enabled == on) return;
    m_enabled = on;
    emit enabledChanged(on);
}

// beacon: PskReporterMapDialog::beaconTimeoutProblem (:2150). The minimum is one over's PTT hold,
// not 120 s. Tune is exempt: a carrier that a time-out cuts short is a carrier that stopped.
QString Ft8TxController::timeoutProblem() const
{
    if (m_radio == nullptr || m_tuning) {
        return {};
    }
    const int radioMs = m_radio->transmitModel().interlockTimeout();
    const TxTimeoutSettings host = m_radio->txTimeoutSettings();
    const int minimumMs = Ft8TxTiming::minimumTimeoutMs(m_settings.mode);
    const int minimumS = minimumMs / 1000;
    switch (generatedtx::timeoutShortfall(radioMs, host.enabled, host.timeoutS, m_radio->txTimeoutLatched(), minimumMs)) {
    case generatedtx::TimeoutShortfall::HostLatched:
        return tr("Transmit is held after a time-out: release every PTT input, then try again");
    case generatedtx::TimeoutShortfall::Radio:
        return tr("Radio TX timeout is %1 s; set Radio Setup → Transmit → Timeout (sec) "
                  "to at least %2 s")
            .arg(radioMs / 1000)
            .arg(minimumS);
    case generatedtx::TimeoutShortfall::Host:
        return tr("Transmit time-out is %1 s; set Radio Setup → Transmit → Transmit "
                  "time-out (this computer) to at least %2 s, or turn it off")
            .arg(host.timeoutS)
            .arg(minimumS);
    case generatedtx::TimeoutShortfall::None:
        break;
    }
    return {};
}

// The preconditions Enable Tx and Tune share, in the order scheduleBeacon checks its own
// (PskReporterMapDialog.cpp:2065-2098), with the callsign first.
QString Ft8TxController::refusal() const
{
    // A reason the owner gave (replaying saved files): the first refusal, so the status says it.
    if (!m_blockReason.isEmpty()) {
        return m_blockReason;
    }
    // The operator's own call, from the settings, and nothing else: the radio's callsign is never
    // borrowed, so a blank or unusable My Call is a refusal, not a fallback.
    if (!plausibleCall(m_settings.myCall)) {
        return tr("Enter your callsign in Settings before transmitting");
    }
    if (m_audio == nullptr || m_radio == nullptr || m_audio->ft8TxGenerator() == nullptr) {
        return tr("TX audio is unavailable");
    }
    if (m_audio->isRadeMode()) {
        return tr("Stop RADE first");
    }
    // An RX-only backend (RFC §6, capabilities().canTransmit == false) has no transmitter to check.
    if (!m_radio->backendCapabilities().canTransmit) {
        return tr("This radio cannot transmit");
    }
    const TransmitModel& tx = m_radio->transmitModel();
    if (tx.isTransmitting() || tx.isTuning()) {
        return tr("Transmitter is already in use");
    }
    SliceModel* slice = m_radio->txSlice();
    if (slice == nullptr) {
        return tr("No TX slice is selected");
    }
    if (m_slice.isNull() || slice != m_slice.data()) {
        return tr("The FT8 tool's slice is not the TX slice");
    }
    if (m_settings.fox) {
        if (const QString why = Ft8FoxSequencer::dialProblem(slice->frequency()); !why.isEmpty()) return why;
    }
    if (slice->isLocked()) {
        return tr("TX slice is locked");
    }
    return timeoutProblem();
}

// beacon: scheduleBeacon() (:2026-2048)
bool Ft8TxController::enableTx()
{
    if (m_enabled) {
        return true;
    }
    if (!m_radio) {
        return false;
    }
    return enableTx(std::make_shared<TxController>(m_radio, TransmitModel::PttSource::Ft8));
}

bool Ft8TxController::enableTx(const std::shared_ptr<TxController>& controller)
{
    if (m_enabled) {
        return true;
    }
    if (!m_radio || !controller) {
        return false;
    }
    // Not noted as a DAX TX input (noteDaxTxInput), unlike the WSPR beacon's request: prepareGeneratedTransmit claims
    // the request as the generated input at the arm, which holds the operator's DAX TX selection off as the note
    // would. A noted input is retired whenever the DAX TX permit changes, and taking the stream for this very request
    // changes it, so on a PC with no DAX TX stream (Windows without DAX) every Enable Tx after a launch or a release
    // stopped with "Transmit request was blocked" or "original TX request is no longer valid".
    const TxCoordinator::Request input =
        controller->captureProgram(TxController::Activity::Mox).request();
    return enableTx(controller, input);
}

bool Ft8TxController::enableTx(const std::shared_ptr<TxController>& controller,
                               TxCoordinator::Request program)
{
    noteOperatorAction();    // the click that got here (mainwindow.cpp:4339)
    if (m_enabled) {
        return true;
    }
    if (m_tuning) {
        setStatus(tr("Stop Tune first"), Level::Warning);
        return false;
    }
    return arm(controller, std::move(program), false);
}

bool Ft8TxController::tune(bool on)
{
    if (!on) {
        return tune(false, nullptr, {});
    }
    if (m_tuning) {
        return true;
    }
    if (!m_radio) {
        return false;
    }
    return tune(true, std::make_shared<TxController>(m_radio, TransmitModel::PttSource::Ft8));
}

bool Ft8TxController::tune(bool on, const std::shared_ptr<TxController>& controller)
{
    if (!on) {
        return tune(false, nullptr, {});
    }
    if (m_tuning) {
        return true;
    }
    if (!m_radio || !controller) {
        return false;
    }
    // Not noted as a DAX TX input (noteDaxTxInput), unlike the WSPR beacon's request: prepareGeneratedTransmit claims
    // the request as the generated input at the arm, which holds the operator's DAX TX selection off as the note
    // would. A noted input is retired whenever the DAX TX permit changes, and taking the stream for this very request
    // changes it, so on a PC with no DAX TX stream (Windows without DAX) every Enable Tx after a launch or a release
    // stopped with "Transmit request was blocked" or "original TX request is no longer valid".
    const TxCoordinator::Request input =
        controller->captureProgram(TxController::Activity::Mox).request();
    return tune(true, controller, input);
}

bool Ft8TxController::tune(bool on, const std::shared_ptr<TxController>& controller,
                           TxCoordinator::Request program)
{
    noteOperatorAction();
    if (!on) {
        if (m_tuning) {
            stopSession(tr("Tune stopped"), StopKind::Halt, Outcome::Canceled);
        }
        return false;
    }
    if (m_tuning) {
        return true;
    }
    // mainwindow.cpp:12219: Tune stops any other transmission first. The route that session held
    // is released with it, and the radio may not have settled that yet when this Tune asks for it
    // again: the second press then goes through.
    const bool hadSession = m_enabled || m_overActive;
    if (hadSession) {
        stopSession(tr("Enable Tx off for Tune"), StopKind::Halt, Outcome::Canceled);
    }
    const bool armed = arm(controller, std::move(program), true);
    if (!armed && hadSession) {
        setStatus(tr("Enable Tx is off. Press Tune again."), Level::Warning);
    }
    return armed;
}

void Ft8TxController::halt(const QString& reason)
{
    noteOperatorAction();
    if (!m_enabled && !m_tuning && !m_overActive && !m_program.valid()) {
        return;
    }
    stopSession(reason.isEmpty() ? tr("Halt Tx") : reason, StopKind::Halt, Outcome::Canceled);
}

void Ft8TxController::shutdown()
{
    if (!m_enabled && !m_tuning && !m_overActive && !m_program.valid()) {
        m_timer.stop();
        return;
    }
    stopSession(tr("Transmit stopped: the FT8 window closed"), StopKind::Shutdown, Outcome::Canceled);
}

void Ft8TxController::disableTx()
{
    noteOperatorAction();
    if (!m_enabled) {
        return;
    }
    if (m_overActive) {
        // The over in progress is sent to its end; monitorOver() releases the session after it.
        setEnabled(false);
        setStatus(tr("Tx disabled · finishing this over"), Level::Transmitting);
        return;
    }
    stopSession(tr("Tx disabled"), StopKind::Halt, Outcome::Canceled);
}

bool Ft8TxController::restartOver()
{
    // Not an operator action by itself (an auto-sequence step restarts too); a new message resets the watchdog below.
    if (!m_overActive || m_tuning || m_tailEndsMs != 0 || m_audio == nullptr || m_settings.fox) {
        return false;   // nothing on the air to restart: the next over reads the message anyway
    }
    Ft8TxGenerator* generator = m_audio->ft8TxGenerator();
    if (generator == nullptr || generator->isComplete()) {
        return false;
    }
    const Message encoding = encodeNext();
    if (!encoding.ok) {
        setStatus(tr("Not restarted: %1").arg(encoding.error), Level::Warning);   // the over goes on as it was
        return false;
    }
    if (encoding.text == m_overMessage) {
        return false;
    }
    const std::vector<float> audio = waveform(encoding);
    const Ft8Mode mode = m_settings.mode;
    const Ft8TxTiming::RestartPlan plan = Ft8TxTiming::planRestart(now(), m_overSlotMs, mode);
    if (!plan.restart) {
        return false;
    }
    const int rate = generator->sampleRate();
    if (!generator->start(mode, audio, levelDb(), int(plan.preRollMs * rate / 1000), int(plan.skipMs * rate / 1000))) {
        return false;   // no waveform: the old message plays on
    }
    m_generation = generator->generation();   // endOver and the stops stop this one
    m_overMessage = encoding.text;
    if (m_overMessage != m_lastSentMessage) {   // a new message is progress (mainwindow.cpp:8187-8191)
        m_watchdog.reset();
        m_lastSentMessage = m_overMessage;
    }
    qCInfo(lcFt8Tx).noquote() << "over restarted with" << m_overMessage << plan.skipMs << "ms into the message";
    setStatus(tr("Transmitting · %1").arg(m_overMessage), Level::Transmitting);
    emit overStarted(m_overMessage, m_overSlotMs);
    return true;
}

// beacon: scheduleBeacon(controller, request) (:2055-2148)
bool Ft8TxController::arm(const std::shared_ptr<TxController>& controller,
                          TxCoordinator::Request program, bool tuning)
{
    if (m_transition || m_enabled || m_tuning || !program.valid() || !controller
        || !controller->belongsTo(m_radio)) {
        return false;
    }
    const QPointer<Ft8TxController> self(this);
    m_transition = true;
    const auto transition = qScopeGuard([self] { if (self) { self->m_transition = false; } });

    (void)m_radio->refreshTxTimeoutLatch();   // an input that is gone no longer holds it
    if (!self) {
        return false;
    }
    const QString problem = refusal();
    if (!problem.isEmpty()) {
        setStatus(problem, Level::Warning);
        return false;
    }
    if (!tuning) {
        // WSJT-X sends nothing when the message is empty (mainwindow.cpp:7803); here the arm
        // itself is refused, and a message the encoder will not pack is shown now, not at the slot.
        const Message encoding = encodeNext();
        if (!encoding.ok) {
            setStatus(encoding.error, Level::Warning);
            return false;
        }
    }

    SliceModel* slice = m_radio->txSlice();
    m_channelMhz = slice->frequency();
    m_controller = controller;
    m_program = program;
    // Reassert the visible channel in case another client changed the TX slice (beacon :2110).
    const bool channelReady = applyChannel();
    if (!self) {
        return false;
    }
    if (!program.valid() || !program.sameRequest(m_program)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return false;
    }
    if (!channelReady) {
        stopSession(tr("FT8 TX channel is unavailable"), StopKind::Fault);
        return false;
    }
    const bool routeReady = m_radio->prepareGeneratedTransmit(program, DaxTxRequestReason::Ft8);
    if (!self) {
        return false;
    }
    if (!program.valid() || !program.sameRequest(m_program)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return false;
    }
    if (!routeReady) {
        stopSession(tr("FT8 TX audio route is unavailable"), StopKind::Fault);
        return false;
    }

    const qint64 nowMs = now();
    m_tuning = tuning;
    m_watchdog.reset();
    m_minuteIndex = nowMs / 60000;
    m_timedOut = false;
    m_deferrals = 0;
    m_deferReason.clear();
    m_slotAttemptMs = 0;
    m_slotKeyed = false;
    m_lastKeyedSlotMs = 0;
    m_overActive = false;
    m_tailEndsMs = 0;
    m_tuneDeadlineMs = tuning && m_settings.tuneWatchdog
        ? nowMs + qint64(std::max(1, m_settings.tuneWatchdogS)) * 1000 : 0;
    if (tuning) {
        emit tuningChanged(true);
        setStatus(tr("Tune · starting"), Level::Armed);
    } else {
        setEnabled(true);
        setStatus(tr("Armed"), Level::Armed);
    }
    // The first look at the slot is the timer's, as the beacon's is (its updateBeaconState() call
    // here returns on m_beaconTransition): a start inside the slot in progress is a late start.
    m_timer.start();
    return true;
}

// beacon: stopBeacon (:2190-2255), for the whole session: the over's PTT and request, the route,
// the borrowed TX state, the generator and the pump, in the beacon's order.
void Ft8TxController::stopSession(const QString& status, StopKind kind, Outcome outcome)
{
    const QPointer<Ft8TxController> self(this);
    const bool wasTransitioning = std::exchange(m_transition, true);
    const auto transition = qScopeGuard([self, wasTransitioning] {
        if (self) { self->m_transition = wasTransitioning; }
    });
    const TxCoordinator::Request request = std::exchange(m_request, {});
    const TxCoordinator::Request program = std::exchange(m_program, {});
    const std::shared_ptr<TxController> controller = std::exchange(m_controller, {});
    const uint64_t generation = std::exchange(m_generation, 0);
    const TxCoordinator::Context context = std::exchange(m_context, {});
    const bool ownedTransmit = m_overActive;
    const bool wasEnabled = m_enabled;
    const bool wasTuning = m_tuning;
    const QString overMessage = m_overMessage;
    m_timer.stop();
    m_overActive = false;
    m_tuning = false;
    m_enabled = false;
    m_slotAttemptMs = 0;
    m_slotKeyed = false;
    m_deferrals = 0;
    m_deferReason.clear();
    m_stopDeadlineMs = 0;
    m_tailEndsMs = 0;
    m_tuneDeadlineMs = 0;
    if (m_radio != nullptr) {
        if (ownedTransmit) {
            m_radio->requestProducerPttOff(request, TransmitModel::PttSource::Ft8);
        } else {
            m_radio->abortProducerPtt(request, TransmitModel::PttSource::Ft8);
        }
    }
    if (!self) {
        return;
    }
    if (m_radio && controller && controller->originalSessionCurrent()) {
        m_radio->releaseGeneratedTransmit(program);
    }
    if (!self) {
        return;
    }
    if (controller && controller->originalSessionCurrent()) {
        restoreBorrowedTxState(program);
    } else {
        m_txFilterSaved = false;
        m_txChainSaved = false;
    }
    if (!self) {
        return;
    }
    // Keep the generator active (and therefore holding silence) through the local unkey command so
    // an external DAX source cannot leak into the tail.
    if (m_audio != nullptr && m_audio->ft8TxGenerator() != nullptr) {
        m_audio->ft8TxGenerator()->stopIfCurrent(generation);
        QMetaObject::invokeMethod(m_audio, [audio = m_audio, context] {
            if (audio) { audio->stopGeneratedPumpIfCurrent(context); }
        }, Qt::QueuedConnection);
    }
    qCInfo(lcFt8Tx).noquote() << "transmit stopped:" << status;
    const Level level = (kind == StopKind::Halt || kind == StopKind::Shutdown) ? Level::Idle
                                                                                : Level::Warning;
    Q_UNUSED(outcome);
    setStatus(status, level);
    if (ownedTransmit) {
        emit overFinished(overMessage, false);
        emit transmittingChanged(false);
    }
    if (wasTuning) {
        emit tuningChanged(false);
    }
    if (wasEnabled) {
        emit enabledChanged(false);
    }
    m_lastStopReason = status;
    m_lastStopKind = kind;
    m_hasStopped = true;
    emit stopped(status, kind);
}

// ---- the 50 ms tick: beacon updateBeaconState (:2272-2440) ----

void Ft8TxController::tick()
{
    if (m_transition || (!m_enabled && !m_tuning && !m_overActive) || m_audio == nullptr
        || m_radio == nullptr) {
        return;
    }
    if (!m_program.valid()) {
        stopInvalidated();
        return;
    }
    const qint64 nowMs = now();

    // WSJT-X's Tx watchdog: a count per UTC minute while Enable Tx is on (mainwindow.cpp:1408-1414),
    // checked every guiUpdate (:7788-7791). It cuts an over short.
    if (m_enabled) {
        const qint64 minute = nowMs / 60000;
        if (minute != m_minuteIndex) {
            m_minuteIndex = minute;
            m_watchdog.minuteElapsed(true);
        }
        if (m_watchdog.expired()) {
            stopSession(tr("Tx watchdog: no operator action for %1 minutes")
                            .arg(m_watchdog.limitMinutes()),
                        StopKind::Watchdog);
            return;
        }
    }
    // The Tune watchdog (tuneATU_Timer, mainwindow.cpp:12226-12227, stopTuneATU)
    if (m_tuning && m_tuneDeadlineMs != 0 && nowMs >= m_tuneDeadlineMs) {
        stopSession(tr("Tune watchdog: stopped after %1 s").arg(m_settings.tuneWatchdogS),
                    StopKind::TuneWatchdog);
        return;
    }

    if (m_overActive) {
        monitorOver(nowMs);
        return;
    }
    if (!m_enabled && !m_tuning) {
        return;   // disableTx() with no over left: nothing to wait for
    }
    if (m_tuning) {
        keyTune(nowMs);
        return;
    }

    const Ft8Mode mode = m_settings.mode;
    const qint64 delayMs = Ft8TxTiming::txDelayMs(mode, m_settings.txDelayS);
    Ft8TxTiming::KeyPlan plan = Ft8TxTiming::planKey(nowMs, mode, m_settings.txFirst, delayMs);
    if (plan.key && plan.slotStartMs == m_lastKeyedSlotMs) {
        plan.key = false;    // this slot's over is done (FT4's 5.5 s is inside the 75% window)
    }

    // A Tx slot we tried and never keyed is a missed slot; two in a row stop transmit, as the
    // beacon's bounded deferrals do (kBeaconMaxDeferrals, :2344, :2369).
    if (m_slotAttemptMs != 0 && (!plan.key || plan.slotStartMs != m_slotAttemptMs) && !m_slotKeyed) {
        ++m_deferrals;
        m_slotAttemptMs = 0;
        if (m_deferrals >= kMaxDeferrals) {
            stopSession(tr("Stopped: %1").arg(m_deferReason.isEmpty() ? tr("slots were missed")
                                                                      : m_deferReason),
                        StopKind::Fault);
            return;
        }
    }

    if (!plan.key) {
        m_slotAttemptMs = 0;
        m_slotKeyed = false;
        const qint64 remainingMs = std::max<qint64>(
            0, Ft8TxTiming::nextTxSlotStartMs(nowMs, mode, m_settings.txFirst) - nowMs);
        setStatus(tr("%1 · starts in %2 s")
                      .arg(m_deferReason.isEmpty() ? tr("Armed") : tr("Re-armed · %1").arg(m_deferReason))
                      .arg((remainingMs + 999) / 1000),
                  Level::Armed);
        return;
    }
    if (m_slotAttemptMs != plan.slotStartMs) {
        m_slotAttemptMs = plan.slotStartMs;
        m_slotKeyed = false;
    }

    const QPointer<Ft8TxController> self(this);

    // The message: the sequencer's next one, now. (mainwindow.cpp:7796-7803, 7899-7906)
    if (const Message encoding = encodeNext(); !encoding.ok) {
        stopSession(tr("Stopped: %1").arg(encoding.error), StopKind::Fault);
        return;
    }

    // Arming a few hundred ms before a slot leaves the radio's `stream create` still in flight at
    // slot time: wait for it inside the slot's window (a late start, as WSJT-X's), and count the slot
    // as missed if it never arrives (beacon :2343-2349).
    if (!m_radio->hasGeneratedTxStream()) {
        m_deferReason = tr("TX audio stream is not ready");
        setStatus(tr("Armed · waiting for the TX audio stream"), Level::Armed);
        return;
    }

    // The transmitter can be taken between arming and the slot (beacon :2356-2381).
    const bool transmitterBusy = m_radio->transmitModel().isTransmitting()
        || m_radio->transmitModel().isTuning();
    const QString timeouts = transmitterBusy ? QString() : timeoutProblem();
    switch (generatedtx::slotDecision(transmitterBusy, m_deferrals < kMaxDeferrals,
                                      timeouts.isEmpty())) {
    case generatedtx::SlotDecision::StopBusy:
        stopSession(tr("Stopped: transmitter is in use"), StopKind::Fault);
        return;
    case generatedtx::SlotDecision::Defer:
        m_deferReason = tr("transmitter is in use");
        setStatus(tr("Armed · transmitter is in use"), Level::Armed);
        return;
    case generatedtx::SlotDecision::StopTimeout:
        stopSession(tr("Stopped: %1").arg(timeouts), StopKind::Fault);
        return;
    case generatedtx::SlotDecision::Key:
        break;
    }

    // Last look at the channel before the key (beacon :2384-2399).
    const TxCoordinator::Request program = m_program;
    QString channelProblem;
    const bool channelReady = reassertChannel(&channelProblem);
    if (!self) {
        return;
    }
    if (!program.valid() || !program.sameRequest(m_program)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }
    if (!channelReady) {
        stopSession(tr("Stopped: %1").arg(channelProblem), StopKind::Fault);
        return;
    }
    keyOver(plan, nowMs);
}

// The key of one over: beacon :2401-2439.
void Ft8TxController::keyOver(const Ft8TxTiming::KeyPlan& planned, qint64)
{
    const QPointer<Ft8TxController> self(this);
    Ft8TxGenerator* generator = m_audio->ft8TxGenerator();
    if (generator == nullptr) {
        stopSession(tr("FT8 audio unavailable"), StopKind::Fault);
        return;
    }
    // Again, because reasserting the channel can run other code; what goes out is what the sequencer says now.
    const Message encoding = encodeNext();
    if (!encoding.ok) {
        stopSession(tr("Stopped: %1").arg(encoding.error), StopKind::Fault);
        return;
    }
    const std::vector<float> audio = waveform(encoding);
    // Reference the lead-in to the SLOT, like the beacon (and WSJT-X's Modulator.cpp:88-104): the
    // silence is computed from the wall clock read HERE, after the encode and the channel
    // re-assert, so whatever they cost is absorbed instead of landing in DT. If the window has
    // closed in the meantime, nothing is sent and the slot counts as missed.
    const qint64 nowMs = now();
    const Ft8Mode mode = m_settings.mode;
    const Ft8TxTiming::KeyPlan plan = Ft8TxTiming::planKey(
        nowMs, mode, m_settings.txFirst, Ft8TxTiming::txDelayMs(mode, m_settings.txDelayS));
    if (!plan.key || plan.slotStartMs != planned.slotStartMs) {
        m_deferReason = tr("the slot's start window was missed");
        restoreTxFilter(m_program);
        return;
    }
    const int rate = generator->sampleRate();
    const int preRollFrames = int(plan.preRollMs * rate / 1000);
    const int skipFrames = int(plan.skipMs * rate / 1000);

    m_request = m_program.derive();
    const TxCoordinator::Request request = m_request;
    if (!request.valid()) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }

    // Arm the independent generator before keying. The generated-silence lead-in also gives the
    // radio's MOX edge, and the mode/filter re-assert, time to settle before the first symbol.
    if (!generator->start(mode, audio, levelDb(), preRollFrames, skipFrames)) {
        stopSession(tr("FT8 audio unavailable"), StopKind::Fault);
        return;
    }
    m_generation = generator->generation();
    m_stopDeadlineMs = plan.pttOffMs + kAudioTimeoutMarginMs;
    const bool keyed = m_radio->requestProducerPttOn(request, TransmitModel::PttSource::Ft8);
    if (!self) {
        return;
    }
    if (!keyed || !request.valid() || !request.sameRequest(m_request)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }
    m_context = m_radio->captureDaxTxMedia(request);
    if (!m_context.permitsDispatch(TxCoordinator::monotonicMs())) {
        // The pump starts only on a context that permits it; without one the key would stand with
        // nothing sending, until the audio time-out. Not worth waiting for.
        stopSession(tr("Stopped: TX audio is not admitted"), StopKind::Fault);
        return;
    }
    startPump();

    m_overActive = true;
    m_slotKeyed = true;
    m_deferrals = 0;
    m_deferReason.clear();
    m_lastKeyedSlotMs = plan.slotStartMs;
    m_overSlotMs = plan.slotStartMs;
    m_tailEndsMs = 0;
    m_overMessage = encoding.text;
    // A new message is progress, not idling (mainwindow.cpp:8187-8191). A Fox's changes by itself: there only the
    // operator counts, or the watchdog would never end it.
    if (!m_settings.fox && m_overMessage != m_lastSentMessage) {
        m_watchdog.reset();
        m_lastSentMessage = m_overMessage;
    }
    setStatus(tr("Transmitting · %1").arg(m_overMessage), Level::Transmitting);
    emit transmittingChanged(true);
    emit overStarted(m_overMessage, plan.slotStartMs);
}

void Ft8TxController::keyTune(qint64 nowMs)
{
    const QPointer<Ft8TxController> self(this);
    Ft8TxGenerator* generator = m_audio->ft8TxGenerator();
    if (generator == nullptr) {
        stopSession(tr("FT8 audio unavailable"), StopKind::Fault);
        return;
    }
    if (!m_radio->hasGeneratedTxStream()) {
        // The same wait as a slot's, bounded: the operator is looking at the button.
        if (++m_deferrals > 100) {      // 5 s of ticks
            stopSession(tr("Stopped: TX audio stream is not ready"), StopKind::Fault);
            return;
        }
        setStatus(tr("Tune · waiting for the TX audio stream"), Level::Armed);
        return;
    }
    const bool busy = m_radio->transmitModel().isTransmitting() || m_radio->transmitModel().isTuning();
    if (busy) {
        stopSession(tr("Stopped: transmitter is in use"), StopKind::Fault);
        return;
    }
    const TxCoordinator::Request program = m_program;
    QString channelProblem;
    const bool channelReady = reassertChannel(&channelProblem);
    if (!self) {
        return;
    }
    if (!program.valid() || !program.sameRequest(m_program)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }
    if (!channelReady) {
        stopSession(tr("Stopped: %1").arg(channelProblem), StopKind::Fault);
        return;
    }
    m_request = m_program.derive();
    const TxCoordinator::Request request = m_request;
    if (!request.valid()) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }
    // PTT first, the carrier after the Tx delay (mainwindow.cpp:12443-12447), as an over's.
    const qint64 delayMs = Ft8TxTiming::txDelayMs(m_settings.mode, m_settings.txDelayS);
    generator->startTune(m_settings.txFreqHz, levelDb(),
                         int(delayMs * generator->sampleRate() / 1000));
    m_generation = generator->generation();
    // With the Tune watchdog off the carrier is bounded only by the radio and host time-outs.
    m_stopDeadlineMs = m_tuneDeadlineMs != 0 ? m_tuneDeadlineMs + kAudioTimeoutMarginMs
                                             : std::numeric_limits<qint64>::max();
    const bool keyed = m_radio->requestProducerPttOn(request, TransmitModel::PttSource::Ft8);
    if (!self) {
        return;
    }
    if (!keyed || !request.valid() || !request.sameRequest(m_request)) {
        stopSession(tr("Transmit request was blocked"), StopKind::Fault);
        return;
    }
    m_context = m_radio->captureDaxTxMedia(request);
    if (!m_context.permitsDispatch(TxCoordinator::monotonicMs())) {
        stopSession(tr("Stopped: TX audio is not admitted"), StopKind::Fault);
        return;
    }
    startPump();
    m_overActive = true;
    m_overMessage.clear();
    setStatus(tr("Tune · transmitting"), Level::Transmitting);
    emit transmittingChanged(true);
    Q_UNUSED(nowMs);
}

void Ft8TxController::startPump()
{
    QMetaObject::invokeMethod(m_audio, [audio = m_audio, context = m_context, self = QPointer<Ft8TxController>(this),
                                        generation = m_generation] {
        if (!audio || audio->startFt8Pump(context)) { return; }
        QMetaObject::invokeMethod(qApp, [self, generation] {
            if (self) { self->onPumpRefused(generation); }
        }, Qt::QueuedConnection);
    }, Qt::QueuedConnection);
}

// Keyed with nothing to send. An over that has ended meanwhile, or another one, is not stopped.
void Ft8TxController::onPumpRefused(uint64_t generation)
{
    if (m_overActive && generation == m_generation) {
        stopSession(tr("Stopped: the transmit audio is in use"), StopKind::Fault);
    }
}

void Ft8TxController::stopInvalidated()
{
    const QPointer<Ft8TxController> self(this);
    const bool latched = m_radio->refreshTxTimeoutLatch();
    if (!self) {
        return;
    }
    const TransmitModel& tx = m_radio->transmitModel();
    switch (generatedtx::invalidatedRequest(m_overActive, tx.isTransmitting() || tx.isTuning(), m_timedOut, latched)) {
    case generatedtx::InvalidatedRequest::WaitForReceive:
        setStatus(m_timedOut ? tr("Transmit time-out · waiting for receive") : tr("Stopping · waiting for receive"),
                  Level::Warning);
        return;
    case generatedtx::InvalidatedRequest::StopLatched:
        stopSession(tr("Stopped: transmit is held after a time-out. Release every PTT input, then press Enable Tx again."),
                    StopKind::Fault);
        return;
    case generatedtx::InvalidatedRequest::StopTimedOut:
        stopSession(tr("Stopped: a transmit time-out ended it. Press Enable Tx again."), StopKind::Fault);
        return;
    case generatedtx::InvalidatedRequest::Stop:
        stopSession(tr("Stopped: original TX request is no longer valid"), StopKind::Fault);
        return;
    }
}

// The over in progress: beacon :2284-2308.
void Ft8TxController::monitorOver(qint64 nowMs)
{
    if (!m_radio->hasGeneratedTxStream()) {
        stopSession(tr("Stopped: TX audio ownership was lost"), StopKind::Fault);
        return;
    }
    if (nowMs > m_stopDeadlineMs) {
        stopSession(tr("Stopped: audio timeout"), StopKind::Fault);
        return;
    }
    Ft8TxGenerator* generator = m_audio->ft8TxGenerator();
    if (generator == nullptr || !generator->isActive()) {
        stopSession(tr("Stopped: audio source unavailable"), StopKind::Fault);
        return;
    }
    if (m_tuning) {
        return;
    }
    if (generator->isComplete() && m_tailEndsMs == 0) {
        // PTT drops 200 ms after the audio ends (stopTx, mainwindow.cpp:8578).
        m_tailEndsMs = nowMs + Ft8TxTiming::tailHoldMs();
    }
    if (m_tailEndsMs != 0 && nowMs >= m_tailEndsMs) {
        endOver(tr("Complete"), Outcome::Completed);
        return;
    }
    if (m_tailEndsMs == 0) {
        const int total = generator->messageFrames();
        const int percent = total > 0 ? std::min(100, int(int64_t(generator->framesDone()) * 100 / total)) : 0;
        setStatus(tr("Transmitting · %1 · %2%").arg(m_overMessage).arg(percent), Level::Transmitting);
    }
}

// One over ended on its own: the PTT and pump half of beacon stopBeacon (:2197-2240). The session
// stays armed for the next Tx slot, or is released if Enable Tx was turned off meanwhile.
void Ft8TxController::endOver(const QString& status, Outcome outcome)
{
    const QPointer<Ft8TxController> self(this);
    const bool wasTransitioning = std::exchange(m_transition, true);
    const auto transition = qScopeGuard([self, wasTransitioning] {
        if (self) { self->m_transition = wasTransitioning; }
    });
    const TxCoordinator::Request request = std::exchange(m_request, {});
    const uint64_t generation = std::exchange(m_generation, 0);
    const TxCoordinator::Context context = std::exchange(m_context, {});
    const QString message = m_overMessage;
    m_overActive = false;
    m_tailEndsMs = 0;
    m_stopDeadlineMs = 0;
    m_slotAttemptMs = 0;
    if (m_radio != nullptr) {
        m_radio->requestProducerPttOff(request, TransmitModel::PttSource::Ft8);
    }
    if (!self) {
        return;
    }
    restoreTxFilter(m_program);
    if (!self) {
        return;
    }
    if (m_audio != nullptr && m_audio->ft8TxGenerator() != nullptr) {
        m_audio->ft8TxGenerator()->stopIfCurrent(generation);
        QMetaObject::invokeMethod(m_audio, [audio = m_audio, context] {
            if (audio) { audio->stopGeneratedPumpIfCurrent(context); }
        }, Qt::QueuedConnection);
    }
    emit overFinished(message, outcome == Outcome::Completed);
    emit transmittingChanged(false);
    if (!m_enabled && !m_tuning) {
        // Enable Tx was turned off during this over (disableTx()): release the route now.
        m_transition = wasTransitioning;
        stopSession(tr("Tx disabled"), StopKind::Halt, Outcome::Canceled);
        return;
    }
    setStatus(status, Level::Armed);
}

// ---- the encoder ----

// The sequencer's next message as it stands now. About 20 us.
Ft8TxController::Message Ft8TxController::encodeNext() const
{
    const QString next = m_provider ? m_provider() : QString();
    Message out;
    const QStringList parts = m_settings.fox ? next.split(QLatin1Char('|'), Qt::SkipEmptyParts) : QStringList{next};
    for (const QString& part : parts) {
        if (Ft8TxEncoder::normalize(part).isEmpty()) continue;
        const Ft8TxEncoding one = Ft8TxEncoder::encode(m_settings.mode, part);
        if (!one.ok) {
            out.error = one.error;
            return out;
        }
        out.signalTones.push_back(one.tones);
        out.text += (out.text.isEmpty() ? QString() : QStringLiteral("|")) + one.message;
    }
    out.ok = !out.signalTones.empty() && out.signalTones.size() <= size_t(kFt8FoxMaxSignals);
    if (!out.ok) out.error = tr("No message to send");
    return out;
}

std::vector<float> Ft8TxController::waveform(const Message& message) const
{
    if (m_settings.fox) return ft8FoxWaveform(message.signalTones, Ft8TxGenerator::kSampleRate, m_settings.txFreqHz);
    return ft8TxWaveform(m_settings.mode, message.signalTones.front(), Ft8TxGenerator::kSampleRate, m_settings.txFreqHz);
}

// ---- the radio's channel: beacon applyBeaconBand, reassertBeaconChannel, borrow/restore ----

// `transmit filter_low/high` is the station's, not this slice's: remembered at the key and handed back when the over
// ends.
void Ft8TxController::borrowTxFilter(TransmitModel& tx)
{
    if (!m_txFilterSaved) {
        m_prevTxFilterLow = tx.txFilterLow();
        m_prevTxFilterHigh = tx.txFilterHigh();
        m_txFilterSaved = true;
    }
    const int low = std::max(0, int(m_settings.txFreqHz) - int(kFilterMarginHz));
    const double foxHz = m_settings.fox ? (kFt8FoxMaxSignals - 1) * kFt8FoxSpacingHz : 0.0;
    const int high = int(m_settings.txFreqHz + foxHz + Ft8ModeInfo::bracketHz(m_settings.mode)) + int(kFilterMarginHz);
    tx.setTxFilter(low, high);
}

void Ft8TxController::restoreTxFilter(const TxCoordinator::Request& original)
{
    if (std::exchange(m_txFilterSaved, false) && m_radio && original.originalSessionCurrent()) {
        m_radio->transmitModel().setTxFilter(m_prevTxFilterLow, m_prevTxFilterHigh);
    }
}

// beacon: applyBeaconBand (:1848-1900), without the tune: the FT8 tool owns the dial.
bool Ft8TxController::applyChannel()
{
    if (m_radio == nullptr) {
        return false;
    }
    TransmitModel& tx = m_radio->transmitModel();
    if (tx.isTransmitting() || tx.isTuning()) {
        return false;
    }
    SliceModel* slice = m_radio->txSlice();
    if (slice == nullptr || slice->isLocked() || m_slice.isNull() || slice != m_slice.data()) {
        return false;
    }
    const QPointer<Ft8TxController> self(this);
    const QPointer<SliceModel> sliceGuard(slice);
    const TxCoordinator::Request original = m_program;
    const auto current = [&] { return self && sliceGuard && original.valid()
        && original.sameRequest(self->m_program); };
    if (slice->mode() != QStringLiteral("DIGU")) {
        slice->setMode(QStringLiteral("DIGU"));
    }
    return current();
}

// beacon: reassertBeaconChannel (:1902-1962)
bool Ft8TxController::reassertChannel(QString* reason)
{
    const auto fail = [reason](const QString& text) {
        if (reason != nullptr) *reason = text;
        return false;
    };
    if (m_radio == nullptr) {
        return fail(tr("No radio"));
    }
    SliceModel* slice = m_radio->txSlice();
    if (slice == nullptr) {
        return fail(tr("TX slice went away"));
    }
    if (m_settings.fox) {
        if (const QString why = Ft8FoxSequencer::dialProblem(slice->frequency()); !why.isEmpty()) return fail(why);
    }
    if (m_slice.isNull() || slice != m_slice.data()) {
        return fail(tr("TX slice is no longer the FT8 slice"));
    }
    if (slice->isLocked()) {
        return fail(tr("TX slice was locked"));
    }
    // Never write station TX state under a live carrier (beacon :1918-1926).
    TransmitModel& tx = m_radio->transmitModel();
    if (tx.isTransmitting() || tx.isTuning()) {
        return fail(tr("transmitter is in use"));
    }
    // A dial that moved is the one thing NOT to paper over (beacon :1928-1937): transmitting on a
    // frequency the operator did not choose is worse than not transmitting at all.
    constexpr double kToleranceMhz = 0.000002;   // 2 Hz
    if (std::abs(slice->frequency() - m_channelMhz) > kToleranceMhz) {
        return fail(tr("TX slice moved to %1 MHz").arg(slice->frequency(), 0, 'f', 6));
    }
    if (slice->mode() != QStringLiteral("DIGU")) {
        qCInfo(lcFt8Tx) << "TX slice was" << slice->mode() << "at key time, not DIGU — re-asserting";
    }
    const QPointer<Ft8TxController> self(this);
    const QPointer<SliceModel> sliceGuard(slice);
    const TxCoordinator::Request original = m_program;
    const auto current = [&] { return self && sliceGuard && original.valid()
        && original.sameRequest(self->m_program); };
    if (slice->mode() != QStringLiteral("DIGU")) {
        slice->setMode(QStringLiteral("DIGU"));
        if (!current()) { return false; }
    }
    borrowTxFilter(tx);
    if (!current()) { return false; }
    borrowSpeechChain(tx);
    return current();
}

// beacon: borrowBeaconSpeechChain (:1965-1991). Done at the key, not at arming, so the saved copy is
// the real state at key time; here it is then held to the end of the session, so VOX (a second thing
// that can key and unkey the transmitter) stays off between overs too.
void Ft8TxController::borrowSpeechChain(TransmitModel& tx)
{
    if (m_txChainSaved || m_radio == nullptr) {
        return;
    }
    // Each part only where the radio declares it (RFC #8044 condition 5: capabilities, not a family check). The TX
    // equalizer has no capability of its own: the model's state says whether one is on.
    const RadioCapabilities caps = m_radio->backendCapabilities();
    EqualizerModel& eq = m_radio->equalizerModel();
    m_prevSpeechProc = caps.speechProcessorControl.has_value() && tx.speechProcessorEnable();
    m_prevCompander = caps.hasDownwardExpander && tx.dexpOn();
    m_prevVox = caps.voxControl.has_value() && tx.voxEnable();
    m_prevTxEq = eq.txEnabled();
    m_txChainSaved = true;
    const QPointer<Ft8TxController> self(this);
    const TxCoordinator::Request original = m_program;
    const auto current = [&] { return self && self->m_radio && original.valid()
        && original.sameRequest(self->m_program); };
    if (m_prevSpeechProc) tx.setSpeechProcessorEnable(false);
    if (!current()) { return; }
    if (m_prevCompander) tx.setDexp(false);
    if (!current()) { return; }
    if (m_prevVox) tx.setVoxEnable(false);
    if (!current()) { return; }
    if (m_prevTxEq) eq.setTxEnabled(false);
}

// beacon: restoreBorrowedTxState (:1998-2024)
void Ft8TxController::restoreBorrowedTxState(const TxCoordinator::Request& original)
{
    const bool chain = std::exchange(m_txChainSaved, false);
    const bool speech = m_prevSpeechProc;
    const bool compander = m_prevCompander;
    const bool vox = m_prevVox;
    const bool eq = m_prevTxEq;
    const QPointer<Ft8TxController> self(this);
    const QPointer<RadioModel> radio = m_radio;
    const auto current = [&] { return self && radio && original.originalSessionCurrent(); };
    restoreTxFilter(original);
    if (!current()) { return; }
    if (chain) {
        // Only what was actually on gets switched back on, so a restore can never enable
        // something the operator had off.
        if (speech) { radio->transmitModel().setSpeechProcessorEnable(true); }
        if (!current()) { return; }
        if (compander) { radio->transmitModel().setDexp(true); }
        if (!current()) { return; }
        if (vox) { radio->transmitModel().setVoxEnable(true); }
        if (!current()) { return; }
        if (eq) { radio->equalizerModel().setTxEnabled(true); }
    }
}

} // namespace AetherSDR

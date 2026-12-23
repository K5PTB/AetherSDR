// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the part that keys the radio.
//
// Principle VI: it transmits on a timer only after an operator action (Enable Tx or Tune), and it stops by itself:
// after each over, on Halt, on the Tx and Tune watchdogs, on any fault, and when its owner closes.
//
// It follows the WSPR beacon (gui/PskReporterMapDialog.cpp), with a slot of 15 s or 7.5 s in place of two minutes:
//   - the same paced pump, fed by core/Ft8TxGenerator;
//   - the same route (RadioModel::prepareGeneratedTransmit) and the same key (requestProducerPttOn);
//   - the same rules about time-outs and a busy transmitter (generatedtx, core/GeneratedTxSource.h).
//
// Unlike the beacon, one arm carries many overs: Enable Tx holds the route from the first slot to the last, and each
// over is a request of its own, derived from the operator's.
//
// Sharing the transmitter with TCI, DAX and the rest (RFC #8044). The route is held, but between overs the transmitter
// is free, and whoever keys first has it until it unkeys:
//   - another source on the air at a Tx slot: FT8 waits, starts late if the slot still allows it, and stops after two
//     Tx slots missed in a row;
//   - another source keying during an FT8 over: TxCoordinator lets it join, as it does for MOX and CAT. Only FT8's audio
//     goes out until the message ends, DAX and TCI audio being dropped (counted as ft8_active). Then the other source
//     has the transmitter, and PTT stays up until it unkeys.
// The TX filter is borrowed for the over only, so another source's over goes out through the operator's own. The speech processor, the compander, VOX and the TX equalizer are off from the first key until
// Enable Tx goes off, because VOX could key the radio between overs.

#include "Ft8BlindQsy.h"
#include "Ft8Mode.h"
#include "Ft8TxEncoder.h"
#include "Ft8TxTiming.h"
#include "core/TxCoordinator.h"
#include "TransmitModel.h"

#include <QObject>
#include <QPointer>
#include <QString>
#include <QTimer>

#include <functional>
#include <memory>
#include <vector>

namespace AetherSDR {

class AudioEngine;
class RadioModel;
class SliceModel;
class TxController;

class Ft8TxController : public QObject {
    Q_OBJECT
public:
    // What the operator and the settings say. All of it is read when an over is planned, so a change
    // takes effect on the next over; the exceptions (mode, call) halt a session, see setSettings().
    struct Settings {
        Ft8Mode mode = Ft8Mode::Ft8;
        QString myCall;                 // the operator's own call. The radio's callsign is NEVER used.
        double txFreqHz = 1500.0;       // Tx audio offset: tone 0 (mainwindow.cpp:7958 FT8, :7993 FT4, f0)
        bool txFirst = false;           // "Tx even/1st"
        double txDelayS = Ft8TxTiming::kDefaultTxDelayS;   // Configuration.cpp:2486
        int watchdogMinutes = Ft8TxTiming::Watchdog::kDefaultMinutes;   // Configuration.cpp:2625; 0 = off
        bool tuneWatchdog = true;       // Configuration.cpp:2626
        int tuneWatchdogS = 90;         // Configuration.cpp:2627
        int outAttenuation = 0;         // the Pwr slider: tenths of a dB below full scale, 0 to 450
        bool fox = false;               // the message is up to five, joined by '|', sent at once (ft8FoxWaveform)
    };

    enum class State { Off, Armed, Transmitting, Tuning };
    enum class Level { Idle, Armed, Transmitting, Warning };
    // Why transmit went off, for the owner (the sequencer, the Enable Tx button, a log).
    enum class StopKind { Halt, Fault, Watchdog, TuneWatchdog, Shutdown };

    Ft8TxController(RadioModel* radio, AudioEngine* audio, QObject* parent = nullptr);
    ~Ft8TxController() override;

    void setSettings(const Settings& settings);
    const Settings& settings() const { return m_settings; }
    // The audio level of the next over or Tune: full scale less the Pwr attenuation, as in WSJT-X
    // (Modulator.cpp:235, mainwindow.cpp:12879).
    float levelDb() const;
    // The FT8 tool's slice. Transmit refuses unless it is the radio's TX slice, and stops if the
    // dial moves under an armed session (reassertChannel, mirroring reassertBeaconChannel).
    void setSlice(SliceModel* slice);
    // The FT8 window itself retuned the slice to `mhz` (band selector, mode switch): re-anchor an armed
    // session to it, so Enable Tx stays on across the QSY (band_changed, mainwindow.cpp:12090-12100).
    // Refused (false, anchor unchanged) while an over or Tune is on the air. A dial move the window did
    // not make is never announced here, and still stops the session at the next key (reassertChannel).
    bool setChannel(double mhz);
    // The whole decision for a retune the FT8 window made, oldMhz to newMhz, with the waterfall's start
    // and span in Hz: a "blind" QSY (the old Tx signal falls outside the new waterfall, Ft8BlindQsy.h)
    // halts and disables Tx; any other re-anchors the session (setChannel). False: the session did not
    // survive it (blind, or refused because an over or Tune is on the air).
    bool windowRetuned(double oldMhz, double newMhz, int waterfallStartHz, int waterfallSpanHz);
    // The sequencer's next message, asked for when an over is planned and again at the key.
    void setMessageProvider(std::function<QString()> provider) { m_provider = std::move(provider); }
    // Wall clock in ms since the epoch; tests drive their own.
    void setClock(std::function<qint64()> clock) { m_clock = std::move(clock); }
    // ---- operator actions: each one resets the Tx watchdog ----
    // Enable Tx. Mirrors scheduleBeacon(): refuses with a status text and returns false, or arms.
    bool enableTx();
    // The same with a TxController the caller owns (the automation bridge supplies the input identity it
    // captured): the program is captured from it here.
    bool enableTx(const std::shared_ptr<TxController>& controller);
    bool enableTx(const std::shared_ptr<TxController>& controller, TxCoordinator::Request program);
    // Halt Tx: stops at once, mid-over, and disables Enable Tx (on_stopTxButton_clicked, mainwindow.cpp:12291).
    void halt(const QString& reason = QString());   // reason: the stop's status (default "Halt Tx")
    // Enable Tx off WITHOUT cutting the over in progress (auto_tx_mode(false), mainwindow.cpp:3827):
    // what "Disable Tx after sending 73" does at the start of the 73. The session is released when
    // the over ends; with no over in progress it is released now.
    void disableTx();
    // The message changed during an over (Ft8SeqUpdate::restartTx, WSJT-X's m_restart): the new message replaces the
    // old one at the same point in the slot, on the same key (PTT stays up), and is reported as a new over
    // (overStarted: ALL.TXT, the Rx Frequency pane, the sequencer), as WSJT-X writes and shows it again. False, and
    // nothing changes, when no over is on the air, the message is the same, or the audio has ended.
    bool restartOver();
    // Tune: a steady carrier at the Tx offset until stopped or the Tune watchdog. Stops Enable Tx first.
    bool tune(bool on);
    bool tune(bool on, const std::shared_ptr<TxController>& controller);
    bool tune(bool on, const std::shared_ptr<TxController>& controller, TxCoordinator::Request program);
    // A key or mouse press anywhere in the FT8 window (the event filter, mainwindow.cpp:4339-4346).
    void noteOperatorAction() { m_watchdog.reset(); }
    // Transmit is refused (Enable Tx and Tune) while a reason is set, as "Replaying files" is while saved
    // files are decoded. Nothing already on the air is touched: Halt still works. Empty: no block.
    void setBlocked(const QString& reason) { m_blockReason = reason; }
    QString blockReason() const { return m_blockReason; }
    // The last time transmit went off by itself or by Halt: why, and how (for the automation snapshot).
    bool hasStopped() const { return m_hasStopped; }
    QString lastStopReason() const { return m_lastStopReason; }
    StopKind lastStopKind() const { return m_lastStopKind; }
    // The slot of the over in progress (0: none), and when the next one will key.
    qint64 overSlotStartMs() const { return m_overActive ? m_overSlotMs : 0; }
    // The FT8 window is closing: halt and disable. Idempotent.
    void shutdown();

    State state() const;
    bool isEnabled() const { return m_enabled; }
    bool isTransmitting() const { return m_overActive; }
    bool isTuning() const { return m_tuning; }
    QString statusText() const { return m_status; }
    int watchdogMinutesLeft() const { return m_watchdog.minutesLeft(); }
    // The message of the over in progress (what was sent, normalized).
    QString currentMessage() const { return m_overMessage; }

    // The 50 ms timer; public so a test steps time itself.
    void tick();

signals:
    void statusChanged(const QString& text, Ft8TxController::Level level);
    // Enable Tx went on or off (the button and the sequencer follow it).
    void enabledChanged(bool on);
    void tuningChanged(bool on);
    // PTT was requested for an over / the over ended: the sequencer's onTxStarted / onTxFinished.
    void overStarted(const QString& message, qint64 slotStartMs);
    void overFinished(const QString& message, bool completed);
    void transmittingChanged(bool on);
    // Transmit went off by itself or by Halt (not by a completed over).
    void stopped(const QString& reason, Ft8TxController::StopKind kind);

private:
    enum class Outcome { Completed, Canceled, Interrupted };

    // beacon: scheduleBeacon
    bool arm(const std::shared_ptr<TxController>& controller, TxCoordinator::Request program,
             bool tuning);
    // beacon: stopBeacon, for the whole session
    void stopSession(const QString& status, StopKind kind, Outcome outcome = Outcome::Interrupted);
    // beacon: the key..complete half of updateBeaconState and the release half of stopBeacon, for one over
    void keyOver(const Ft8TxTiming::KeyPlan& plan, qint64 nowMs);
    void keyTune(qint64 nowMs);
    void endOver(const QString& status, Outcome outcome);
    // Starts the audio of the over just keyed, on the engine's thread. A refusal comes back and drops the key.
    void startPump();
    void onPumpRefused(uint64_t generation);
    void monitorOver(qint64 nowMs);

    // beacon: applyBeaconBand, reassertBeaconChannel, borrowBeaconSpeechChain, restoreBorrowedTxState
    bool applyChannel();
    bool reassertChannel(QString* reason);
    void borrowSpeechChain(TransmitModel& tx);
    void restoreBorrowedTxState(const TxCoordinator::Request& original);
    void borrowTxFilter(TransmitModel& tx);
    void restoreTxFilter(const TxCoordinator::Request& original);
    // beacon: beaconTimeoutProblem
    QString timeoutProblem() const;
    // The operator's request is no longer valid: stop, or wait for another source's over to end first.
    void stopInvalidated();

    QString refusal() const;            // the preconditions shared by Enable Tx and Tune
    // What the next over sends: one message, or a Fox's several.
    struct Message {
        bool ok = false;
        QString text;
        QString error;                               // why not, for the operator
        std::vector<std::vector<int>> signalTones;
    };
    Message encodeNext() const;
    std::vector<float> waveform(const Message& message) const;
    qint64 now() const;
    void setStatus(const QString& text, Level level);
    void setEnabled(bool on);

    QPointer<RadioModel> m_radio;
    QPointer<AudioEngine> m_audio;
    QPointer<SliceModel> m_slice;
    Settings m_settings;
    std::function<QString()> m_provider;
    std::function<qint64()> m_clock;
    QTimer m_timer;

    std::shared_ptr<TxController> m_controller;
    TxCoordinator::Request m_program;    // the operator's input, unbound; every over derives from it
    TxCoordinator::Request m_request;    // this over's
    TxCoordinator::Context m_context;
    uint64_t m_generation = 0;
    bool m_transition = false;           // beacon: m_beaconTransition
    bool m_enabled = false;              // Enable Tx (m_auto)
    bool m_tuning = false;
    bool m_overActive = false;           // beacon: m_beaconTransmitting
    double m_channelMhz = 0.0;           // the dial the session was armed on

    qint64 m_slotAttemptMs = 0;          // the Tx slot being tried (0: none)
    bool m_slotKeyed = false;
    bool m_timedOut = false;             // a transmit time-out ended the arm (txTimeoutExpired)
    int m_deferrals = 0;                 // beacon: m_beaconDeferrals, counted in missed Tx slots
    QString m_deferReason;
    qint64 m_lastKeyedSlotMs = 0;
    qint64 m_stopDeadlineMs = 0;         // beacon: m_beaconStopDeadlineMs
    qint64 m_tailEndsMs = 0;             // PTT drops at this time once the audio is complete
    qint64 m_tuneDeadlineMs = 0;
    qint64 m_overSlotMs = 0;
    QString m_overMessage;
    QString m_lastSentMessage;           // the watchdog resets when this changes (:8187-8191)
    qint64 m_minuteIndex = -1;
    Ft8TxTiming::Watchdog m_watchdog;
    QString m_status;
    QString m_blockReason;
    QString m_lastStopReason;
    StopKind m_lastStopKind = StopKind::Halt;
    bool m_hasStopped = false;

    // beacon: m_beaconTxFilterSaved ... m_beaconPrevTxEq
    bool m_txFilterSaved = false;
    int m_prevTxFilterLow = 0;
    int m_prevTxFilterHigh = 0;
    bool m_txChainSaved = false;
    bool m_prevSpeechProc = false;
    bool m_prevCompander = false;
    bool m_prevVox = false;
    bool m_prevTxEq = false;

    static constexpr int kMaxDeferrals = 2;                 // beacon: kBeaconMaxDeferrals
    static constexpr qint64 kAudioTimeoutMarginMs = 2000;   // beacon: 115 s for a 111.6 s frame
    static constexpr qint64 kFilterMarginHz = 300;
};

} // namespace AetherSDR

#pragma once

#include "core/backends/IRadioBackend.h"
#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QPointer>
#include <QTimer>

#include <array>
#include <deque>
#include <optional>
#include <vector>

namespace AetherSDR::xiegu {

class X6200PanelLink;
class X6200TciLink;

// Family "x6200": a Xiegu X6200 running OpenX6X00 firmware, over its Panel (state,
// S-meter, spectrum) and TCI (RX audio) sockets. A pure seam backend like Icom: it
// owns no RadioConnection and no PanadapterStream, and everything runs on the owner's
// thread (two QWebSockets, no worker).
//
// M2 adds control (docs/x6200-backend-design.md section 10): frequency, mode, filter
// and AGC are REQUESTED over TCI, and the Panel's `state` stays the one truth path
// (Constitution II): the model changes only when a `state` says so, never from a TCI
// reply and never optimistically here. A request is then watched for kSettleMs; if no
// matching `state` arrives (refused, locked, out of range at the radio) the radio's
// current value is re-published so the UI snaps back, and never before. A dragged
// tune or filter is coalesced to one request per kCoalesceMs. setPanCenter sends
// nothing (the pan centre IS the dial).
//
// M3 adds transmit (design note section 7, Constitution VI). setKeying(true) sends ONE
// `trx:0,true,tci;` and never retries: the transmitting state comes only from the
// radio's own readback (Panel `tx` / state.tx), and a refusal (TCI `trx:0,false;`
// before that readback) or no readback within kKeyConfirmMs is reported once on
// transmitFailed and ends the request. An unkey is never gated by mode, band or
// state. TX audio arrives over the seam (24 kHz) into a bounded buffer and leaves
// only in answer to the radio's TX_CHRONO, silence-padded on underrun. Power is
// TCI `drive` (percent, linear in watts), confirmed by the Panel's `pwr`.
class X6200Backend final : public IRadioBackend {
    Q_OBJECT

public:
    static constexpr const char* kFamily = "x6200";
    static constexpr quint16 kDefaultPanelPort = 50002;
    static constexpr quint16 kDefaultTciPort = 50001;
    static constexpr int kConnectTimeoutMs = 10000;
    // At most one vfo / rx_filter_band in flight per window; the latest value follows.
    static constexpr int kCoalesceMs = 50;
    // How long a request may wait for the Panel to confirm it. Production default;
    // the connect param "x6200.settleMs" shortens it for tests.
    static constexpr int kSettleMs = 1500;
    // How long a key request may wait for the radio's own `tx 1` before it is
    // reported and withdrawn. The Panel reports TX state within ~100 ms.
    static constexpr int kKeyConfirmMs = 2000;
    // A link too slow for transmit (Paul's phone hotspot, 2026-12-18: the unkey reached
    // the radio 3.8 s late behind the TX audio). The radio asks for TX audio on its own
    // clock (TX_CHRONO); its asks arriving kTxLinkLagMs behind real time unkey us, with
    // the reason. The connect param "x6200.txLagLimitMs" changes it for tests.
    static constexpr int kTxLinkLagMs = 500;
    // The radio still on the air this long after our unkey: said, and keying waits.
    static constexpr int kTxTailWarnMs = 1000;
    // After either, keying waits until the link has caught up: the radio back on
    // receive and a Panel ping answered within kLinkOkRttMs (asked every kLinkProbeMs).
    static constexpr int kLinkOkRttMs = 250;
    static constexpr int kLinkProbeMs = 1000;
    // The radio's own SWR protection (Settings > SWR protection, 1.5:1 to 5.0:1 or off,
    // 2.0:1 by default) ends any transmission whose SWR stays over its limit for 300 ms,
    // and says so only on its screen. AetherSDR cannot read that limit; a transmission
    // the radio ends after kSwrStopReadings readings in a row at kSwrStopMin or more (the
    // lowest limit it offers; one reading every 100 ms) is told as most likely that stop
    // (Paul, 2026-12-18: an explanation in place of a watchdog of our own).
    static constexpr double kSwrStopMin = 1.5;
    static constexpr int kSwrStopReadings = 3;
    // CW text: how long a trx:0,false before the radio keyed waits for its TX before it
    // reads as a refusal (the radio's back-to-receive for an earlier text can come then).
    static constexpr int kCwRefusalWaitMs = 500;
    // TX audio waiting for a TX_CHRONO: 250 ms at 24 kHz, oldest dropped beyond it.
    static constexpr std::size_t kTxBufferMaxSamples = 6000;
    // Raw spectrum questions. The radio makes a new frame about every 48 ms and answers in
    // ~15 ms (p90 ~45 ms over the tailnet, measured 2026-12-08). Asking only after each
    // answer tied the rate to the GUI thread's latency (painting the waterfall): ~7 frames/s
    // live against the radio's ~20. So once the firmware has answered, questions go on a
    // clock, kRawAskEveryMs apart, with at most kRawMaxInFlight unanswered; a late answer
    // delays a frame instead of losing one, and repeats are dropped by sequence number.
    // Before the first answer (stock firmware may not know the question) only one is out,
    // asked again every kRawRetryMs. "err psd: ..." holds questions for kRawRetryMs; answers
    // missing for kRawRetryMs free their places.
    static constexpr int kRawAskEveryMs = 30;
    static constexpr int kRawMaxInFlight = 3;
    static constexpr int kRawRetryMs = 500;
    // TUNE and the ATU cycle (docs/x6200-panel-controls.md section 9). TUNE is renewed
    // every kTuneRenewMs (the radio drops it after 3 s) and given kTuneConfirmMs to show
    // as tune 1. The ATU key is held kAtuHoldMs (a short press switches the ATU in or out
    // of line); no TX within kAtuStartMs of the press means the radio refused it.
    static constexpr int kTuneRenewMs = 1000;
    static constexpr int kTuneConfirmMs = 3000;
    static constexpr int kAtuHoldMs = 1500;
    static constexpr int kAtuStartMs = 4000;

    explicit X6200Backend(QObject* parent = nullptr);
    ~X6200Backend() override;

    [[nodiscard]] RadioCapabilities capabilities() const override;
    [[nodiscard]] bool ownsRxAudio() const override { return true; }
    void connectRadio(const RadioConnectRequest& request) override;
    void disconnectRadio() override;
    [[nodiscard]] bool isConnected() const override { return m_connected; }

    void setSliceFrequency(int sliceId, double hz) override;
    void setSliceMode(int sliceId, const QString& mode) override;
    void setSliceFilter(int sliceId, int lowHz, int highHz) override;
    void setSliceAgc(int sliceId, const QString& mode, int thresholdDb) override;
    void setPanCenter(const QString& panId, double hz, PanCenterIntent intent) override;
    // Zoom B (docs/x6200-zoom.md): AetherSDR's zoom asks for a view width; a centre (a
    // drag, an anchored zoom) places the view inside the radio's span and never retunes.
    // The view is cut out of the radio's frames, kept across retunes, and the radio's
    // own zoom is set behind it (paired) so the bins on screen are as fine as it makes.
    ReceiveDispatch requestPanDisplay(const QString& panId, const QString& clientHandle,
                                      const PanDisplayRequest& request,
                                      const RadioControlCompletion& completion = {},
                                      const RadioControlFence& current = {}) override;
    void setPanBandwidth(const QString& panId, double hz) override;
    void setKeying(bool key, const AetherSDR::TxCoordinator::Operation& operation,
                   const AetherSDR::TxCoordinator::Completion& completion = {}) override;
    void setTune(bool on, int tunePowerPercent, const AetherSDR::TxCoordinator::Operation& operation,
                 const AetherSDR::TxCoordinator::Completion& completion = {}) override;
    void setTxPower(int percent) override;
    // CW text with the radio's own keyer over TCI (docs section 11), in CW and CW-R, at
    // the radio's KEY Speed. A start like a key; abortCwText sends cw_macros_stop.
    QString sendCwText(const QString& text, const AetherSDR::TxCoordinator::Operation& operation,
                       const AetherSDR::TxCoordinator::Completion& completion = {}) override;
    void abortCwText(const AetherSDR::TxCoordinator::Operation& operation,
                     const AetherSDR::TxCoordinator::Completion& completion = {}) override;
    // The radio's own TUNE and ATU cycle over the Panel (stage 3, docs section 9).
    // Both key the transmitter; both need a paired session that may transmit.
    void setAtu(bool start, const AetherSDR::TxCoordinator::Operation& operation,
                const AetherSDR::TxCoordinator::Completion& completion = {}) override;
    // The receive front end (P3, docs/x6200-panel-controls.md section 8): Panel `set`,
    // paired only, confirmed by `state` like every other request.
    void setPanRfGain(const QString& panId, int gain) override;
    void setPanPreamp(const QString& panId, int step) override;
    void setPanAttenuator(const QString& panId, int step) override;
    ReceiveDispatch requestSliceDsp(int sliceId, const SliceDspRequest& request) override;
    ReceiveDispatch requestSliceSquelch(int sliceId, const SliceSquelchRequest& request) override;
    // AetherSDR's VFO lock is the radio's own LOCK (`set lock`, `ulock`), both ways (Paul,
    // 2026-12-18: "They should match each other").
    ReceiveDispatch requestSliceLock(int sliceId, bool locked) override;
    // The model's typed routes. The power slider arrives here, not at setTxPower();
    // the X6200 has one receiver, so it is the active and the transmit slice.
    ReceiveDispatch requestSliceControl(int sliceId, const SliceControlRequest& request) override;
    ReceiveDispatch requestTransmitControl(const TransmitControlRequest& request,
        TunePowerContext context = TunePowerContext::Deferred) override;
    void submitTxAudio(const QByteArray& int16Stereo, int sampleRateHz, TxAudioSource source,
                       const TxCoordinator::Context& context) override;
    int finishTxAudio(const TxCoordinator::Context& context) override;
    void invokeExtension(const QString& ns, const QString& verb,
                         quint64 requestId, const QVariant& arg = {}) override;

private:
    enum class Phase { Idle, Connecting, Connected };

    [[nodiscard]] int sliceId() const noexcept { return 0; }
    [[nodiscard]] QString panId() const { return QStringLiteral("0"); }

    void onHello(const QString& version, const QString& boot);
    void onState(const PanelState& state);
    void onSMeter(double dbm);
    void onSpectrum(const SpectrumFrame& frame);
    void onRawSpectrum(const RawSpectrumFrame& frame);
    // The pan's span: the raw frames' own span while they flow, else the Panel's 100 kHz / zoom.
    [[nodiscard]] double panSpanMhz(int zoom) const;
    // What the pan shows: the view AetherSDR zoomed to, else the radio's span.
    [[nodiscard]] double shownSpanMhz(int zoom) const;
    // The frame cut to the view around its centre (unchanged while no view is set).
    [[nodiscard]] std::vector<float> toView(std::vector<float> dbm, double centreHz, double spanHz) const;
    // The view's centre, Hz: where a drag or a zoom put it, kept inside the radio's span
    // around the dial; the dial while none is set.
    [[nodiscard]] double viewCentreHz() const;
    // The pan's geometry to the model: the view's centre (clamped and kept) and width.
    // A retune that takes the dial out of the view puts the view back on the dial.
    void publishPan(qint64 dialHz, int zoom, bool retuned = false);
    // publishPan one turn of the event loop later, after RadioModel's own optimistic
    // write of a request, so the backend's clamped centre is the one that stays.
    void publishPanSoon();
    // A zoom's width: kept, clamped, and the radio's zoom chosen behind it.
    void applyViewWidth(double hz);
    // The zoom limits: kX6200MinViewHz up to the radio's widest span (raw or processed).
    void publishPanLimits();
    [[nodiscard]] bool rawFresh() const;
    // One tick of the question clock: asks "psd?" when a place is free (see kRawAskEveryMs).
    void askRawSpectrum();
    // raw.set: start or stop using the raw spectrum (see m_rawWanted).
    void setRawWanted(bool wanted);
    void onRxAudio(const std::vector<float>& mono);
    void onLinkLost(const QString& reason);
    // Pairing and control (v2, docs/x6200-panel-controls.md section 7).
    void onPanelInfo(const PanelLine& line);
    void sendAuthIfReady();
    void publishPairing();
    void failPairingRequests(const QString& reason);
    [[nodiscard]] QVariantMap pairingStatus() const;
    // TCI wherever TCI 2.1 has a command and the radio takes it (frequency, mode, filter,
    // AGC, power, RIT; Paul, 2026-12-27), paired or not; the Panel for the rest, paired
    // only. panelControlPath: paired, so the Panel takes a `set`. False from a sender: not
    // sent, and the caller snaps the control back at once.
    [[nodiscard]] bool panelControlPath() const;
    // A TCI setting may go out now (never on the air); noteTciSet records that one did.
    [[nodiscard]] bool tciSettable() const;
    bool noteTciSet(bool sent);
    void warnTciIgnored();
    bool panelSet(const std::optional<QString>& command);
    bool sendFrequency(qint64 hz);
    bool sendMode(int radioMode);
    bool sendFilter(const RadioFilter& f);
    bool sendAgc(int radioAgc);
    void snapBackPending();
    void onTxState(bool tx);
    void onTxMeters(double watts, double swr, double alc);
    void onTxChrono(int samples);
    void onTrxReply(bool keyed);
    void onKeyConfirmTimeout();
    // Slow link (kTxLinkLagMs).
    void checkTxLag();
    void stopOwnTx(const QString& reason);
    void setLinkSlow(const QString& why);
    void onLinkProbe();
    void onRoundTrip(int ms);
    // Ends this client's transmit request: no more TX audio, the buffer dropped.
    // Sends nothing; the caller decides whether an unkey goes out.
    void endTxIntent();
    // The operator is told once per transmission.
    void reportTxFailure(const QString& reason);
    void republishPower();
    void expirePower();
    // TUNE: a lease renewed every kTuneRenewMs while this client holds it.
    void renewTune();
    void onTuneConfirmTimeout();
    // Ends this client's TUNE: `tune 0` when sendStop and the link is up. Never gated.
    void stopTune(bool sendStop);
    void publishTune(bool on);
    // The ATU cycle: the key's release after kAtuHoldMs, and its end on the radio's TX.
    // RIT over TCI (docs/x6200-panel-controls.md section 10): coalesced like the receive
    // controls, held until the radio's rit_offset shows it, snapped back otherwise.
    ReceiveDispatch requestRit(bool on, int hz);
    void flushRit();
    void expireRit();
    void expireLock();
    // A tune or mode change the radio's lock refuses: said once per hold, naming why.
    void warnLockRefusal();
    void onRitOffset(int hz);
    // The radio's one RIT value as AetherSDR shows it: on when not 0, the offset as is.
    void adoptRit(int hz);
    void onCwTextDone();
    void onCwSpeed(int wpm);
    void endCwText();
    void onCwRefusalWait();
    void onCwIdleEnd();
    void publishRit();
    void releaseAtuKey();
    void onAtuStartTimeout();
    void finishAtuCycle(const QString& status);
    void publishAtuStatus(const QString& status);
    void onTuneAtuState(const PanelState& state, bool tuneMoved, bool atuMoved);
    void onConnectTimeout();

    void completeConnect();
    void publishChanges(const PanelState& state, bool full);
    void noteViewOnly();
    void settleRequests(const PanelState& state);
    void republishFrequency();
    void republishMode();
    void republishFilter();
    void republishAgc();
    // P3 receive controls: one request per control, coalesced to one `set` per
    // kCoalesceMs (a slider drag), held until a `state` shows it or the settle time ends.
    bool requestRx(PanelRxControl control, int value);
    void flushRx(PanelRxControl control);
    void expireRx(PanelRxControl control);
    void republishRx(PanelRxControl control);
    void publishRx(PanelRxControl control, int value);
    // The receive controls are locked (greyed) while connected and unpaired; a change
    // is announced with capabilitiesChanged.
    void publishRxLock();
    void flushFrequency();
    void flushFilter();
    void expireFrequency();
    void expireMode();
    void expireFilter();
    void expireAgc();
    void onFrequencyUnconfirmed();
    void onModeUnconfirmed();
    void onAgcUnconfirmed();
    void onPowerUnconfirmed();
    void clearRequests();
    // A coalesce / settle timer: single-shot, a child of the backend.
    void initTimer(QTimer& timer, int intervalMs, void (X6200Backend::*slot)());
    // The radio's own range for a dial request (board.h): HF/6 m and the VHF air band RX.
    [[nodiscard]] static bool tunable(qint64 hz);
    // Tears both links down. disconnected() only when a connected() was emitted;
    // a non-empty reason is reported as connectionError after it.
    void teardown(const QString& reason);

    Phase m_phase = Phase::Idle;
    bool m_connected = false;
    QPointer<X6200PanelLink> m_panel;
    QPointer<X6200TciLink> m_tci;
    QTimer m_connectTimer;

    std::optional<QString> m_boot;
    bool m_refreshNext = false;
    bool m_helloSeen = false;
    std::optional<PanelState> m_pending;   // the first state, held until hello arrives
    std::optional<PanelState> m_last;
    bool m_viewOnlyLogged = false;

    // Requests sent and not yet confirmed by a Panel `state`, with their settle
    // timers. m_*Queued is a value held back by the coalescing window.
    int m_settleMs = kSettleMs;
    std::optional<qint64> m_freqReq;
    std::optional<qint64> m_freqQueued;
    std::optional<int> m_modeReq;
    int m_modeReqFrom = -1;               // the radio's mode when m_modeReq was sent
    std::optional<RadioFilter> m_filterReq;
    std::optional<RadioFilter> m_filterQueued;
    std::optional<int> m_agcReq;
    QTimer m_freqSettle, m_modeSettle, m_filterSettle, m_agcSettle;
    QTimer m_freqWindow, m_filterWindow;
    std::array<std::optional<int>, kPanelRxControlCount> m_rxReq;      // asked, not yet in a state
    std::array<std::optional<int>, kPanelRxControlCount> m_rxQueued;   // waiting for its window
    std::array<QTimer, kPanelRxControlCount> m_rxSettle;
    std::array<QTimer, kPanelRxControlCount> m_rxWindow;
    bool m_rxLocked = false;               // what the last capabilitiesChanged said

    // Transmit. m_txIntent: this client sent a start and has not ended it; only then
    // does TX audio flow. m_txConfirmed: the radio reported TX during that intent.
    // m_radioTx: the radio's own TX state, whoever keyed it (its PTT, its FT8 app).
    bool m_txIntent = false;
    bool m_txConfirmed = false;
    bool m_txFailReported = false;
    bool m_radioTx = false;
    QTimer m_keyConfirm;
    // Slow link: see kTxLinkLagMs. The lag counts from the first TX_CHRONO of a key.
    int m_txLagLimitMs = kTxLinkLagMs;
    QTimer m_txLagCheck;                      // every 100 ms while our TX audio flows
    qint64 m_txFirstChronoMs = 0;             // 0: none yet this key
    qint64 m_txChronoSamplesAfterFirst = 0;
    qint64 m_unkeyAtMs = 0;                   // our unkey while the radio was on the air
    bool m_linkSlow = false;                  // keying waits for the link to catch up
    int m_lastRttMs = -1;
    QTimer m_linkProbe;
    int m_swrRun = 0;                         // our TX: readings in a row at kSwrStopMin or more
    double m_swrLast = 0.0;                   // the last of them
    // CW text (docs section 11): m_cwText from this client's first cw_macros until the
    // radio's cw_macros_empty (or a refusal, a stop, an unkey); m_cwKeyed once the radio
    // reported TX during it; m_cwChars the characters sent in it, kept under the radio's
    // queue (kX6200CwQueueMax) so none is dropped there unannounced.
    bool m_cwText = false;
    bool m_cwKeyed = false;
    int m_cwChars = 0;
    bool m_cwPendingSpace = false;   // a lone space typed, for the next text
    // A trx:0,false before the radio keyed: a refusal unless TX or the end follows
    // (kCwRefusalWaitMs). The radio on receive with no cw_macros_empty for two settle
    // times: the session is let go, so a lost end never leaves it open.
    QTimer m_cwRefusalWait, m_cwIdleEnd;
    // Zoom B: the view width AetherSDR zoomed to, Hz; 0 = none yet (the radio's span).
    double m_viewHz = 0.0;
    // Where a drag or an anchored zoom moved the view, Hz, clamped at each publish;
    // none = on the dial. Never a retune: the dial moves only by a tune.
    std::optional<double> m_viewCentreHz;
    bool m_panPublishQueued = false;
    // TUNE (docs section 9): m_tuneIntent while this client holds a `tune 1 PRESS`
    // lease; m_tuneSeen once the radio's state showed tune 1 for it. The lease is
    // renewed only while the coordinator still permits m_tuneOperation.
    bool m_tuneIntent = false;
    bool m_tuneSeen = false;
    bool m_radioTune = false;                     // the radio's state.tune, whoever started it
    quint32 m_tunePress = 0;
    TxCoordinator::Operation m_tuneOperation;
    QTimer m_tuneRenew;
    QTimer m_tuneConfirm;
    // The ATU cycle: the key held kAtuHoldMs (a short press would switch the ATU in or
    // out of line instead), then the cycle runs on its own and shows as TX. No TX within
    // kAtuStartMs of the press: the radio refused it, silently.
    bool m_atuKeyHeld = false;
    bool m_atuCycle = false;                      // pressed, the cycle not yet over
    bool m_atuCycleTx = false;                    // the radio transmitted for it
    // RIT: the radio keeps one offset, 0 = off, and AetherSDR shows exactly that: off is
    // off at 0, not an offset kept while off as a Flex slice keeps it (Paul, 2026-12-17:
    // AetherSDR at +-10 while the radio showed 0 read as a RIT the radio did not have).
    // m_ritLastHz, the last offset in use, is what AetherSDR's On brings back.
    bool m_ritOn = false;
    int m_ritHz = 0;
    int m_ritLastHz = 0;
    // Squelch: AetherSDR's last write was on at level 0, which the radio holds as its 0
    // (open, no enable of its own). Only this tells that write's 0 from an off.
    bool m_squelchOnAtZero = false;
    // LOCK: asked, not yet shown by the radio (`ulock`); held until a state shows it or
    // the settle time passes, then the radio's is shown again.
    std::optional<bool> m_lockReq;
    QTimer m_lockSettle;
    bool m_lockRefusalSaid = false;           // this hold's refusal has been said
    std::optional<int> m_ritRadio;            // the radio's last rit_offset
    std::optional<int> m_ritReq;              // asked, not yet shown by the radio
    std::optional<int> m_ritQueued;           // waiting for its window
    QTimer m_ritWindow, m_ritSettle;
    // Our last TCI setting: TCI takes control from the Panel session, which is ours.
    // m_tciTook: one went out and neither the radio's `ctl tci` nor a `control take`
    // of ours has followed.
    qint64 m_ownTciSetMs = 0;
    bool m_tciTook = false;
    bool m_tciIgnoredSaid = false;            // "did not take the change", said once
    QTimer m_atuRelease;
    QTimer m_atuStart;
    std::deque<float> m_txBuf;
    std::optional<TxCoordinator::Context> m_txAudioContext;
    bool m_txRateWarned = false;
    // One transmission's account, logged when the intent ends (diagnostics only).
    struct TxStats {
        qint64 startMs = 0;
        int chronos = 0;
        qint64 samplesIn = 0;
        qint64 samplesOut = 0;
        qint64 silencePadded = 0;
        float peakIn = 0.0f;
        double peakWatts = 0.0;
        double peakSwr = 0.0;
    };
    TxStats m_txStats;

    // Pairing. The token is held only to send `auth`; never logged.
    QString m_credentialId;
    std::optional<QString> m_token;
    quint64 m_session = 0;                 // bumps on every connect and teardown
    bool m_authSent = false;
    std::optional<PanelRoleLine> m_role;   // the radio's last `role` line
    std::optional<PanelControl> m_control; // its last `ctl` line
    quint64 m_pairRequestId = 0;           // a pair.request waiting for its line
    quint64 m_pairCompleteId = 0;          // a pair.complete waiting for `paired`
    bool m_unpairing = false;
    qint64 m_lastTakeMs = 0;               // the last `control take`, so a drag sends one
    bool m_revokedWarned = false;

    // Raw spectrum (modified firmware, "psd?"): see kRawAskEveryMs.
    // A stock firmware answers "err unknown command psd?": no more questions this session
    // and the 0xFFFF frames stay in use.
    enum class RawSpectrum { Unknown, On, Unsupported };
    RawSpectrum m_raw = RawSpectrum::Unknown;
    // TEMPORARY (firmware PR demo): the Display panel's "Enable X6200 raw spectrum"
    // box (extension x6200 raw.set). Off: no "psd?", the Panel's processed spectrum.
    // Kept across reconnects; the box resends it with each new pan.
    bool m_rawWanted = true;
    int m_rawInFlight = 0;                 // questions not yet answered
    qint64 m_rawLastAskMs = 0;             // when the last question went out
    qint64 m_rawLastReplyMs = 0;           // when the last answer (frame or err) came
    qint64 m_rawHoldUntilMs = 0;           // after "err psd: ...": no questions before this
    quint32 m_rawSeq = 0;                  // the last frame drawn, so a repeat is not
    QTimer m_rawPoll;
    qint64 m_lastRawMs = 0;
    quint32 m_rawSpanHz = 0;               // the span last published from raw frames, 0 none
    float m_micPeakWindow = 0.0f;         // largest |sample| sent since the last TX:MICPEAK
    int m_micPeakChronos = 0;
    std::optional<int> m_powerReq;         // drive percent asked, not yet in a state
    std::optional<int> m_powerReqTenths;   // the same request in 0.1 W, as `pwr` will show it
    int m_powerFromTenths = 0;             // what the radio held when it was asked
    QTimer m_powerSettle;
};

}  // namespace AetherSDR::xiegu

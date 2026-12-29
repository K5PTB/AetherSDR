#pragma once

#include "core/backends/tci/TciClientBackend.h"
#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QPointer>
#include <QTimer>

#include <array>
#include <optional>
#include <vector>

namespace AetherSDR::xiegu {

class X6200PanelLink;

// Family "x6200": a Xiegu X6200 running OpenX6X00 firmware. The radio is a TCI server, and
// tci::TciClientBackend does everything TCI has: frequency, mode, filter, AGC, RIT, power,
// S-meter, audio, keying and CW text. This layer adds what only the firmware's Panel socket
// has (docs/x6200-panel-controls.md), and nothing it adds repeats a TCI command:
//  - the spectrum, processed or raw ("psd?"), and AetherSDR's zoom over it;
//  - pairing: unpaired, AetherSDR listens and tunes; it transmits nothing and sets nothing
//    else (Paul, 2026-12-18);
//  - RF gain, preamp, attenuator, NB, NR, squelch and LOCK;
//  - the radio's own TUNE and its ATU cycle;
//  - AGC "slow" and "med", for which the firmware has no TCI 2.1 word.
//
// The session needs both sockets, and ends when either is lost. A TCI setting takes control
// of the radio from the Panel, also when it is our own, so the next Panel setting takes it
// back first (panelSet).
class X6200Backend final : public tci::TciClientBackend {
    Q_OBJECT

public:
    static constexpr const char* kFamily = "x6200";
    static constexpr quint16 kDefaultPanelPort = 50002;
    static constexpr quint16 kDefaultTciPort = 50001;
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
    void connectRadio(const RadioConnectRequest& request) override;

    // TCI's, after what the radio is known to refuse.
    void setSliceFrequency(int sliceId, double hz) override;
    void setSliceMode(int sliceId, const QString& mode) override;
    void setTxPower(int percent) override;
    ReceiveDispatch requestSliceControl(int sliceId, const SliceControlRequest& request) override;
    QString sendCwText(const QString& text, const TxCoordinator::Operation& operation,
                       const TxCoordinator::Completion& completion = {}) override;

    // Zoom B (docs/x6200-zoom.md): AetherSDR's zoom asks for a view width; a centre (a
    // drag, an anchored zoom) places the view inside the radio's span and never retunes.
    // The view is cut out of the radio's frames, kept across retunes, and the radio's
    // own zoom is set behind it (paired) so the bins on screen are as fine as it makes.
    ReceiveDispatch requestPanDisplay(const QString& panId, const QString& clientHandle,
                                      const PanDisplayRequest& request,
                                      const RadioControlCompletion& completion = {},
                                      const RadioControlFence& current = {}) override;
    void setPanBandwidth(const QString& panId, double hz) override;
    // The radio's own TUNE and ATU cycle. Both key the transmitter; both need a paired
    // session that may transmit.
    void setTune(bool on, int tunePowerPercent, const TxCoordinator::Operation& operation,
                 const TxCoordinator::Completion& completion = {}) override;
    void setAtu(bool start, const TxCoordinator::Operation& operation,
                const TxCoordinator::Completion& completion = {}) override;
    // The receive front end (docs/x6200-panel-controls.md section 8): Panel `set`, paired
    // only, confirmed by the Panel's `state`.
    void setPanRfGain(const QString& panId, int gain) override;
    void setPanPreamp(const QString& panId, int step) override;
    void setPanAttenuator(const QString& panId, int step) override;
    ReceiveDispatch requestSliceDsp(int sliceId, const SliceDspRequest& request) override;
    ReceiveDispatch requestSliceSquelch(int sliceId, const SliceSquelchRequest& request) override;
    // AetherSDR's VFO lock is the radio's own LOCK (`set lock`, `ulock`), both ways (Paul,
    // 2026-12-18: "They should match each other").
    ReceiveDispatch requestSliceLock(int sliceId, bool locked) override;
    void invokeExtension(const QString& ns, const QString& verb,
                         quint64 requestId, const QVariant& arg = {}) override;

protected:
    // What this layer joins to the TCI session.
    [[nodiscard]] bool layerReady() const override { return m_helloSeen && m_last.has_value(); }
    void onSessionStarted() override;
    void onSessionEnded() override;
    [[nodiscard]] QString connectTimeoutReason() const override;
    [[nodiscard]] QString transmitRefusal() const override;
    [[nodiscard]] QString refusedStartHint() const override;
    // NB and NR go over the Panel until the firmware's TCI has them.
    [[nodiscard]] bool noiseControlsOverTci() const override { return false; }
    // Its TCI server answers lock and tune with a fixed false.
    [[nodiscard]] bool operatingControlsOverTci() const override { return false; }
    void onTransmitSwitchedOff() override;
    bool sendAgcMode(const QString& neutral) override;
    void onSettingSent() override;
    [[nodiscard]] QString ignoredSettingHint() const override;
    [[nodiscard]] double maxPowerWatts() const override { return kX6200PowerMaxW; }
    void publishPan() override;

private:
    void onHello(const QString& version, const QString& boot);
    void onState(const PanelState& state);
    void onSpectrum(const SpectrumFrame& frame);
    void onRawSpectrum(const RawSpectrumFrame& frame);
    void onRadioTx(bool tx);
    // The pan's span: the raw frames' own span while they flow, else the Panel's 100 kHz / zoom.
    [[nodiscard]] double panSpanMhz(int zoom) const;
    // What the pan shows: the view AetherSDR zoomed to, else the radio's span.
    [[nodiscard]] double shownSpanMhz(int zoom) const;
    // The frame cut to the view around its centre (unchanged while no view is set).
    [[nodiscard]] std::vector<float> toView(std::vector<float> dbm, double centreHz, double spanHz) const;
    // The view's centre, Hz: where a drag or a zoom put it, kept inside the radio's span
    // around the dial; the dial while none is set.
    [[nodiscard]] double viewCentreHz() const;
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

    // Pairing and control (docs/x6200-panel-controls.md section 7).
    void onPanelInfo(const PanelLine& line);
    void sendAuthIfReady();
    void publishPairing();
    void failPairingRequests(const QString& reason);
    [[nodiscard]] QVariantMap pairingStatus() const;
    // Paired: the Panel takes a `set`, and this client may transmit.
    [[nodiscard]] bool panelControlPath() const;
    bool panelSet(const std::optional<QString>& command);
    void snapBackPending();
    // The receive controls are locked (greyed) while connected and unpaired; a change
    // is announced with capabilitiesChanged.
    void publishRxLock();

    // The Panel fields this layer owns; what TCI has too is not read from here.
    void publishChanges(const std::optional<PanelState>& prev, const PanelState& state);
    // A receive control's request: coalesced to one `set` per kCoalesceMs (a slider drag),
    // held until a `state` shows it or the settle time ends.
    bool requestRx(PanelRxControl control, int value);
    void flushRx(PanelRxControl control);
    void expireRx(PanelRxControl control);
    void republishRx(PanelRxControl control);
    void publishRx(PanelRxControl control, int value);
    void expireLock();
    // True when the radio's lock refuses a tune or mode change. The hold of a firmware app
    // is told once, naming the app.
    bool refusedByLock();

    void renewTune();
    void onTuneConfirmTimeout();
    // Ends this client's TUNE: `tune 0` when sendStop and the link is up. Never gated.
    void stopTune(bool sendStop);
    void publishTune(bool on);
    void releaseAtuKey();
    void onAtuStartTimeout();
    void finishAtuCycle(const QString& status);
    void publishAtuStatus(const QString& status);
    void onTuneAtuState(const PanelState& state, bool tuneMoved, bool atuMoved);

    void initTimer(QTimer& timer, int intervalMs, void (X6200Backend::*slot)());
    // The radio's own dial ranges (board.h): HF/6 m and the VHF air band, receive only.
    [[nodiscard]] static bool tunable(qint64 hz);

    QPointer<X6200PanelLink> m_panel;
    std::optional<QString> m_boot;
    bool m_refreshNext = false;
    bool m_helloSeen = false;
    std::optional<PanelState> m_last;
    quint64 m_session = 0;                 // bumps on every connect and end

    std::array<std::optional<int>, kPanelRxControlCount> m_rxReq;      // asked, not yet in a state
    std::array<std::optional<int>, kPanelRxControlCount> m_rxQueued;   // waiting for its window
    std::array<QTimer, kPanelRxControlCount> m_rxSettle;
    std::array<QTimer, kPanelRxControlCount> m_rxWindow;
    bool m_rxLocked = false;               // what the last capabilitiesChanged said
    // Squelch: AetherSDR's last write was on at level 0, which the radio holds as its 0
    // (open, no enable of its own). Only this tells that write's 0 from an off.
    bool m_squelchOnAtZero = false;
    // LOCK: asked, not yet shown by the radio (`ulock`); held until a state shows it or
    // the settle time passes, then the radio's is shown again.
    std::optional<bool> m_lockReq;
    QTimer m_lockSettle;
    bool m_lockRefusalSaid = false;        // this hold's refusal has been said

    // Zoom B: the view width AetherSDR zoomed to, Hz; 0 = none yet (the radio's span).
    double m_viewHz = 0.0;
    // Where a drag or an anchored zoom moved the view, Hz, clamped at each publish;
    // none = on the dial. Never a retune: the dial moves only by a tune.
    std::optional<double> m_viewCentreHz;
    qint64 m_panDialHz = 0;                // the dial at the last publishPan
    bool m_panPublishQueued = false;

    // TUNE (docs section 9): m_tuneIntent while this client holds a `tune 1 PRESS`
    // lease; m_tuneSeen once the radio's state showed tune 1 for it. The lease is
    // renewed only while the coordinator still permits m_tuneOperation.
    bool m_tuneIntent = false;
    bool m_tuneSeen = false;
    bool m_radioTune = false;              // the radio's state.tune, whoever started it
    quint32 m_tunePress = 0;
    TxCoordinator::Operation m_tuneOperation;
    QTimer m_tuneRenew;
    QTimer m_tuneConfirm;
    // The ATU cycle: the key held kAtuHoldMs (a short press would switch the ATU in or
    // out of line instead), then the cycle runs on its own and shows as TX. No TX within
    // kAtuStartMs of the press: the radio refused it, silently.
    bool m_atuKeyHeld = false;
    bool m_atuCycle = false;               // pressed, the cycle not yet over
    bool m_atuCycleTx = false;             // the radio transmitted for it
    QTimer m_atuRelease;
    QTimer m_atuStart;

    // Pairing. The token is held only to send `auth`; never logged.
    QString m_credentialId;
    std::optional<QString> m_token;
    bool m_authSent = false;
    std::optional<PanelRoleLine> m_role;   // the radio's last `role` line
    std::optional<PanelControl> m_control; // its last `ctl` line
    quint64 m_pairRequestId = 0;           // a pair.request waiting for its line
    quint64 m_pairCompleteId = 0;          // a pair.complete waiting for `paired`
    bool m_unpairing = false;
    bool m_revokedWarned = false;
    qint64 m_lastTakeMs = 0;               // the last `control take`, so a drag sends one
    // Our last TCI setting. m_tciTook: one went out and neither the radio's `ctl tci` nor
    // a `control take` of ours has followed.
    qint64 m_ownTciSetMs = 0;
    bool m_tciTook = false;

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
};

}  // namespace AetherSDR::xiegu

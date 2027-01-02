#pragma once

#include "core/RadioSettingsScope.h"
#include "core/backends/IRadioBackend.h"
#include "core/backends/rtl/RtlPanFeed.h"
#include "core/backends/tci/KiwiPanFeed.h"
#include "core/backends/tci/TciClientProtocol.h"
#include "core/backends/tci/TciControlRequest.h"
#include "core/backends/tci/TciTransport.h"

#include <QElapsedTimer>
#include <QPointer>
#include <QTimer>

#include <array>
#include <deque>
#include <optional>
#include <vector>

namespace AetherSDR::tci {

class TciClientLink;

// Family "tci": any radio behind a TCI 2.1 server (docs/tci-client-backend.md), such as
// tcid for the radios Hamlib knows. A pure seam backend like Icom: no RadioConnection, no
// PanadapterStream, everything on the owner's thread over one WebSocket.
//
// The server owns every setting (Constitution II). A setter only asks; the model moves
// when the server reports a value, and a request it does not take within kSettleMs is
// undone on screen. A control is offered once the server has reported its value, because
// TCI has no list of what a radio can do.
//
// Transmit (Constitution VI): a key request is sent once and never retried. It counts as
// taken when the server asks for transmit audio, or, where it carries no audio, when it
// reports `trx` true; `trx` true by itself may be the operator at the radio. An unkey is
// never gated.
//
// One receiver, TCI's number 0, which is slice 0.
class TciClientBackend : public IRadioBackend {
    Q_OBJECT

public:
    static constexpr const char* kFamily = "tci";
    static constexpr quint16 kDefaultPort = 50001;      // ExpertSDR3's; tcid listens on 50002
    static constexpr int kConnectTimeoutMs = 10000;
    static constexpr int kCoalesceMs = 50;
    // tcid needs up to 1.6 s with a slow radio: it checks what the radio really took.
    static constexpr int kSettleMs = 2500;
    // The server moved a value, but not to what was asked: a radio takes the nearest filter
    // or power it has. Shown this soon, unless another report follows.
    static constexpr int kAdjustedMs = 300;
    // After a mode change, how long a filter for the new mode waits for the server's own
    // edges in it, which show how it measures them (serverFilter).
    static constexpr int kFilterFormWaitMs = 400;
    static constexpr int kKeyConfirmMs = 2000;
    // The server asks for transmit audio on its own clock; asks this far behind real time
    // mean an unkey would reach the radio late too, so the transmission is ended.
    static constexpr int kTxLinkLagMs = 500;
    // A server's TUNE need not have a time limit of its own.
    static constexpr int kTuneLimitMs = 15000;
    static constexpr int kTuneConfirmMs = 3000;
    static constexpr int kTuneWatchMs = 100;
    // The radio still on the air this long after our unkey: said, and keying waits until
    // the radio is on receive and a ping comes back within kLinkOkRttMs.
    static constexpr int kTxTailWarnMs = 1000;
    static constexpr int kLinkOkRttMs = 250;
    static constexpr int kLinkProbeMs = 1000;
    // How long a `trx` false after CW text was sent waits for the radio's TX before it
    // reads as a refusal: the end of an earlier text sends one as well.
    static constexpr int kCwRefusalWaitMs = 500;
    static constexpr int kCwQueueMax = 1000;            // characters waiting at the server
    // Transmit audio waiting to be asked for: 250 ms at 24 kHz, the oldest dropped.
    static constexpr std::size_t kTxBufferMaxSamples = 6000;
    // What a server still has to play once the last of that is sent, for finishTxAudio. From
    // the servers' code, not measured: tcid up to about 220 ms (its next ask, two packets and
    // its 50 ms buffer, the sound device), OpenX6X00 about 120 ms. A slow network adds its
    // last round trip, up to the limit.
    static constexpr int kTxServerTailMs = 220;
    static constexpr int kTxNetworkTailMaxMs = 150;
    static constexpr int kSensorMs = 100;
    // A radio's own SWR protection ends a transmission and says so only on its screen. An
    // over it ends after this many readings in a row this high is told as most likely that.
    static constexpr double kSwrStopMin = 1.5;
    static constexpr int kSwrStopReadings = 3;

    // Without a factory each connection is a WebSocket.
    explicit TciClientBackend(QObject* parent = nullptr, TciTransportFactory transports = {});
    ~TciClientBackend() override;

    [[nodiscard]] RadioCapabilities capabilities() const override;
    [[nodiscard]] bool ownsRxAudio() const override { return true; }
    void connectRadio(const RadioConnectRequest& request) override;
    void disconnectRadio() override;
    [[nodiscard]] bool isConnected() const override { return m_connected; }

    void setSliceFrequency(int sliceId, double hz) override;
    void setSliceMode(int sliceId, const QString& mode) override;
    void setSliceFilter(int sliceId, int lowHz, int highHz) override;
    void setSliceAgc(int sliceId, const QString& mode, int thresholdDb) override;
    // The view of the empty pan is the client's own: a width zooms it and a centre moves it.
    // Neither is ever sent or retunes.
    ReceiveDispatch requestPanDisplay(const QString& panId, const QString& clientHandle,
                                      const PanDisplayRequest& request,
                                      const RadioControlCompletion& completion = {},
                                      const RadioControlFence& current = {}) override;
    void setPanCenter(const QString& panId, double hz, PanCenterIntent intent) override;
    ReceiveDispatch requestSliceControl(int sliceId, const SliceControlRequest& request) override;
    // NB, NR, ANF and the manual notch, on and off. TCI has no level for them, and the notch's
    // frequency stays at the radio.
    ReceiveDispatch requestSliceDsp(int sliceId, const SliceDspRequest& request) override;
    ReceiveDispatch requestSliceLock(int sliceId, bool locked) override;
    ReceiveDispatch requestSliceSquelch(int sliceId, const SliceSquelchRequest& request) override;
    // The radio's own volume, 0..100 %. AetherSDR's is not touched.
    void setLineoutGain(int percent) override;
    void setLineoutMute(bool mute) override;

    // Reads the transmit switch as it was left for this radio.
    void configureSettingsScope(const RadioSettingsScope& scope, const RadioSerialIdentity& identity) override;
    // AetherSDR's own transmit switch, remembered for each radio: neither a link that drops
    // and comes back nor a restart may turn transmit on again.
    ReceiveDispatch requestOperatorTxSwitch(bool on) override;
    void setKeying(bool key, const TxCoordinator::Operation& operation,
                   const TxCoordinator::Completion& completion = {}) override;
    void setTune(bool on, int tunePowerPercent, const TxCoordinator::Operation& operation,
                 const TxCoordinator::Completion& completion = {}) override;
    void setTxPower(int percent) override;
    ReceiveDispatch requestTransmitControl(const TransmitControlRequest& request,
                                           TunePowerContext context = TunePowerContext::Deferred) override;
    void submitTxAudio(const QByteArray& int16Stereo, int sampleRateHz, TxAudioSource source,
                       const TxCoordinator::Context& context) override;
    int finishTxAudio(const TxCoordinator::Context& context) override;
    QString sendCwText(const QString& text, const TxCoordinator::Operation& operation,
                       const TxCoordinator::Completion& completion = {}) override;
    void abortCwText(const TxCoordinator::Operation& operation,
                     const TxCoordinator::Completion& completion = {}) override;

    // "tci": `rtl.show` with an RtlPanSetup draws an RTL-SDR's spectrum on the pan, `rtl.hide`
    // ends it. `kiwi.show` {name, endpoint, password, callsign, web888} and `kiwi.hide` do the
    // same with a KiwiSDR. Nothing of it reaches the server.
    void invokeExtension(const QString& ns, const QString& verb, quint64 requestId,
                         const QVariant& arg = {}) override;

private:
    static constexpr int kSlice = 0;
    [[nodiscard]] static QString panId() { return QStringLiteral("0"); }
    void completeConnectWhenReady();
    [[nodiscard]] QString connectTimeoutReason() const;
    [[nodiscard]] static QString ownServerReason();
    // Why this client may not transmit now; empty when it may. Asked before every key,
    // TUNE and CW text, never before an unkey.
    [[nodiscard]] QString transmitRefusal() const;
    [[nodiscard]] static QString transmitOffReason();
    [[nodiscard]] QString modeName() const;
    // The server's value again, undoing what the UI showed. Nothing while a request for
    // that control is still open.
    void publishPan();
    [[nodiscard]] double viewWidthHz() const;
    void moveView(double hz);
    void showWhereTheRadioIs();
    void publishFrequency();
    void publishMode();
    void publishAgc();
    void publishOffset(Offset which);
    void publishPower();
    void publishLock();
    void publishSquelch();
    void publishVolume();
    void publishMute();
    void publishTunePower();

    void showRtl(const QVariantMap& setup, quint64 requestId);
    void showKiwi(const QVariantMap& receiver, quint64 requestId);
    void rememberTxSwitch();
    bool onNoiseCommand(const Command& c);
    bool onOperatingCommand(const Command& c);
    void onTuneReported(bool on);
    void watchTune();
    // Ends this client's TUNE and sends the stop.
    void stopTune();
    void publishTune(bool on);
    void publishNoise(int index);
    enum class Phase { Idle, Connecting, Connected };

    // What the server said, in its own terms. An empty optional: it has not.
    struct ServerState {
        QString device;
        bool receiveOnly = false;
        bool ready = false;
        bool audio = false;                    // it described an audio stream before `ready`
        std::optional<qint64> minHz, maxHz;
        QStringList modes;                     // modulations_list, its own spelling
        std::optional<qint64> freq;
        std::optional<QString> mode;           // lower case
        std::optional<FilterEdges> filter;
        std::optional<QString> agc;
        std::array<std::optional<bool>, kNoiseControls> noise;
        std::optional<int> drive;
        std::optional<bool> lock;
        std::optional<bool> squelch;
        std::optional<int> squelchDb;
        std::optional<int> volumeDb;
        std::optional<bool> mute;
        std::optional<bool> tune;
        bool split = false;                    // on: it would transmit on VFO B, which is not shown
        std::optional<int> tuneDrive;
        std::optional<int> cwSpeed;
        std::optional<bool> txEnabled;         // tcid: false while it cannot reach its radio
    };
    // RIT or XIT. A server may forget the offset when it is switched off (OpenX6X00 has
    // one value, 0 = off), so the last one in use is kept to switch on with.
    struct OffsetState {
        std::optional<bool> on;
        std::optional<int> hz;
        int lastHz = 0;
        ControlRequest<IncrementalTuning> request;
        [[nodiscard]] bool known() const { return on && hz; }
    };

    static constexpr int kReceiver = 0;

    void onCommand(const Command& command);
    void onReceiverCommand(const Command& command);
    void onReady();
    void completeConnect();
    void onConnectTimeout();
    void onLinkLost(const QString& reason);
    void teardown(const QString& reason);
    // The controls the server has shown it has; a change is a capabilitiesChanged.
    [[nodiscard]] quint32 offeredControls() const;
    void announceControls();

    [[nodiscard]] QStringList offeredModes() const;
    void publishFilter();
    void fillFilter(SliceDelta& delta) const;

    // A setting may go out now: never on the air, where a tune would move the transmitter.
    [[nodiscard]] bool settable() const;
    void onUnanswered(bool timedOut, const char* what);
    void flushFilterForNewMode();
    [[nodiscard]] OffsetState& offset(Offset which) { return which == Offset::Rit ? m_rit : m_xit; }
    ReceiveDispatch requestOffset(Offset which, const IncrementalTuning& wanted);
    void onOffsetReported(Offset which);

    void onRxAudio(int receiver, const std::vector<float>& mono);
    void onTxRequested(const TxRequest& request);
    void onTrx(bool on);
    void onTxSensors(const Command& command);
    void confirmKey();
    void onKeyConfirmTimeout();
    void checkTxLag();
    void setLinkSlow(const QString& why);
    void onRoundTrip(int ms);
    // Ends this client's transmission here; the caller decides whether an unkey goes out.
    void endTxIntent();
    void reportTxFailure(const QString& reason);
    void onCwRefusalWait();
    void endCwText();
    void clearRequests();

    const TciTransportFactory m_transports;
    Phase m_phase = Phase::Idle;
    bool m_connected = false;
    double m_viewHz = 48000.0;                 // the empty pan's width; kept over a reconnect
    double m_viewCenterHz = 0.0;
    double m_viewDialHz = 0.0;                 // the dial the view was last checked against
    rtl::RtlPanFeed m_rtl{this};               // one of these two at a time
    KiwiPanFeed m_kiwi{panId(), this};
    QPointer<TciClientLink> m_link;
    QTimer m_connectTimer;
    ServerState m_server;
    quint32 m_offered = 0;
    bool m_linkOpen = false;

    int m_settleMs = kSettleMs;
    ControlRequest<qint64> m_freqReq;
    ControlRequest<QString> m_modeReq;         // the server's own spelling
    ControlRequest<FilterEdges> m_filterReq;   // the server's own form
    ControlRequest<QString> m_agcReq;          // AetherSDR's name
    std::array<ControlRequest<bool>, kNoiseControls> m_noiseReq;
    ControlRequest<int> m_powerReq;
    ControlRequest<bool> m_lockReq, m_squelchReq, m_muteReq;
    ControlRequest<int> m_squelchDbReq, m_volumeReq, m_tunePowerReq;
    OffsetState m_rit, m_xit;
    // The slice's filter for a mode the server has not confirmed yet.
    std::optional<FilterEdges> m_filterForNewMode;
    QTimer m_filterFormWait;
    bool m_ignoredSaid = false;                // "did not take the change", said once

    // m_txIntent: this client asked to key and has not ended it; only then does transmit
    // audio flow. m_radioTx: the server's `trx`, whoever keyed.
    bool m_txIntent = false;
    bool m_txConfirmed = false;
    bool m_txFailReported = false;
    bool m_radioTx = false;
    bool m_awaitEarlierRx = false;             // keyed while an earlier over was still ending
    QTimer m_keyConfirm;
    std::deque<float> m_txBuf;
    std::optional<TxCoordinator::Context> m_txAudioContext;
    bool m_txRateWarned = false;
    int m_swrRun = 0;                          // our over: high SWR readings in a row
    double m_swrLast = 0.0;
    float m_micPeak = 0.0f;
    int m_micPeakAsks = 0;

    int m_txLagLimitMs = kTxLinkLagMs;
    QTimer m_txLagCheck;
    qint64 m_txFirstAskMs = 0;                 // 0: none yet this key
    qint64 m_txFramesSinceFirst = 0;
    qint64 m_unkeyAtMs = 0;                    // our unkey while the radio was on the air
    bool m_txSwitchedOff = false;              // the operator's switch; not reset by teardown
    RadioSettingsScope m_settingsScope;
    bool m_linkSlow = false;
    int m_lastRttMs = -1;
    QTimer m_linkProbe;

    // TUNE asked for by this client and not yet ended; m_tuneSeen once the server said so.
    bool m_tuneIntent = false;
    bool m_tuneSeen = false;
    bool m_tuneAwaitEarlierEnd = false;        // asked for while an earlier one was ending
    int m_tuneLimitMs = kTuneLimitMs;
    TxCoordinator::Operation m_tuneOperation;
    QElapsedTimer m_tuneClock;
    QTimer m_tuneWatch;

    // CW text: from this client's first cw_macros until cw_macros_empty, a refusal, or a
    // stop. m_cwKeyed once the radio transmitted during it.
    bool m_cwText = false;
    bool m_cwKeyed = false;
    int m_cwChars = 0;
    bool m_cwPendingSpace = false;
    QTimer m_cwRefusalWait, m_cwIdleEnd;
};

}  // namespace AetherSDR::tci

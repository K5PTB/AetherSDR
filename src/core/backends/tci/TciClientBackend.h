#pragma once

#include "core/backends/IRadioBackend.h"
#include "core/backends/tci/TciClientProtocol.h"
#include "core/backends/tci/TciControlRequest.h"
#include "core/backends/tci/TciTransport.h"

#include <QPointer>
#include <QTimer>

#include <array>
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
// Receive only: it declares no transmitter, and none of its code can key one (Constitution
// VI). The operator can still transmit at the radio, which is followed.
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
    // it has. Shown this soon, unless another report follows.
    static constexpr int kAdjustedMs = 300;
    // After a mode change, how long a filter for the new mode waits for the server's own
    // edges in it, which show how it measures them (serverFilter).
    static constexpr int kFilterFormWaitMs = 400;
    static constexpr int kSensorMs = 100;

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

    // Sends nothing.
    void setKeying(bool key, const TxCoordinator::Operation& operation,
                   const TxCoordinator::Completion& completion = {}) override;

    // TCI has no extensions here: every request is answered with an error.
    void invokeExtension(const QString& ns, const QString& verb, quint64 requestId,
                         const QVariant& arg = {}) override;

private:
    static constexpr int kSlice = 0;
    [[nodiscard]] static QString panId() { return QStringLiteral("0"); }
    void completeConnectWhenReady();
    [[nodiscard]] QString connectTimeoutReason() const;
    [[nodiscard]] static QString ownServerReason();
    [[nodiscard]] QString modeName() const;
    // The server's value again, undoing what the UI showed. Nothing while a request for
    // that control is still open.
    void publishPan();
    [[nodiscard]] double viewWidthHz() const;
    void moveView(double hz);
    void publishFrequency();
    void publishMode();
    void publishAgc();
    void publishOffset(Offset which);
    void publishLock();
    void publishSquelch();
    void publishVolume();
    void publishMute();

    bool onNoiseCommand(const Command& c);
    bool onOperatingCommand(const Command& c);
    void publishNoise(int index);
    enum class Phase { Idle, Connecting, Connected };

    // What the server said, in its own terms. An empty optional: it has not.
    struct ServerState {
        QString device;
        bool ready = false;
        bool audio = false;                    // it described an audio stream before `ready`
        std::optional<qint64> minHz, maxHz;
        QStringList modes;                     // modulations_list, its own spelling
        std::optional<qint64> freq;
        std::optional<QString> mode;           // lower case
        std::optional<FilterEdges> filter;
        std::optional<QString> agc;
        std::array<std::optional<bool>, kNoiseControls> noise;
        std::optional<bool> lock;
        std::optional<bool> squelch;
        std::optional<int> squelchDb;
        std::optional<int> volumeDb;
        std::optional<bool> mute;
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

    // A setting may go out now: never while the radio is on the air, where a new frequency
    // would move its transmitter.
    [[nodiscard]] bool settable() const;
    void onUnanswered(bool timedOut, const char* what);
    void flushFilterForNewMode();
    [[nodiscard]] OffsetState& offset(Offset which) { return which == Offset::Rit ? m_rit : m_xit; }
    ReceiveDispatch requestOffset(Offset which, const IncrementalTuning& wanted);
    void onOffsetReported(Offset which);

    void onRxAudio(int receiver, const std::vector<float>& mono);
    void clearRequests();

    const TciTransportFactory m_transports;
    Phase m_phase = Phase::Idle;
    bool m_connected = false;
    double m_viewHz = 48000.0;                 // the empty pan's width; kept over a reconnect
    double m_viewCenterHz = 0.0;
    double m_viewDialHz = 0.0;                 // the dial the view was last checked against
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
    ControlRequest<bool> m_lockReq, m_squelchReq, m_muteReq;
    ControlRequest<int> m_squelchDbReq, m_volumeReq;
    OffsetState m_rit, m_xit;
    // The slice's filter for a mode the server has not confirmed yet.
    std::optional<FilterEdges> m_filterForNewMode;
    QTimer m_filterFormWait;
    bool m_ignoredSaid = false;                // "did not take the change", said once

    bool m_radioTx = false;                    // the server's `trx`
};

}  // namespace AetherSDR::tci

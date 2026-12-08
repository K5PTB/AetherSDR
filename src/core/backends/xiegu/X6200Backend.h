#pragma once

#include "core/backends/IRadioBackend.h"
#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QPointer>
#include <QTimer>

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
// nothing (the pan centre IS the dial). Still receive-only: setKeying refuses a key-on
// (canTransmit is false); TX arrives in M3.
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
    void setKeying(bool key, const AetherSDR::TxCoordinator::Operation& operation,
                   const AetherSDR::TxCoordinator::Completion& completion = {}) override;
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
    void onRxAudio(const std::vector<float>& mono);
    void onLinkLost(const QString& reason);
    void onConnectTimeout();

    void completeConnect();
    void publishChanges(const PanelState& state, bool full);
    void noteViewOnly();
    void settleRequests(const PanelState& state);
    void republishFrequency();
    void republishMode();
    void republishFilter();
    void republishAgc();
    void flushFrequency();
    void flushFilter();
    void expireFrequency();
    void expireMode();
    void expireFilter();
    void expireAgc();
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
};

}  // namespace AetherSDR::xiegu

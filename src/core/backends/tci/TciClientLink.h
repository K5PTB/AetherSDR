#pragma once

#include "core/backends/tci/TciClientProtocol.h"
#include "core/backends/tci/TciTransport.h"

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

#include <memory>
#include <optional>
#include <vector>

namespace AetherSDR::tci {

// The session with a TCI server, on the owner's thread, over one TciTransport. It carries text one way through
// a single whitelisted send path (isAllowedText) and hands every received command on; it
// keeps no radio state. The one binary send path is sendTxAudio, refused unless a key
// with this client's audio was requested.
class TciClientLink : public QObject {
    Q_OBJECT

public:
    // Asked this often whether the server still answers, and given up on after the second.
    // A dead peer on Wi-Fi closes nothing by itself.
    static constexpr int kPingMs = 5000;
    static constexpr int kSilentMs = 20000;

    // Without a transport: a WebSocket.
    explicit TciClientLink(QObject* parent = nullptr, std::unique_ptr<TciTransport> transport = {});
    ~TciClientLink() override;

    void open(const QUrl& url);
    // Sends the unkey when a key is outstanding and stops the audio, then closes. Reports
    // no link loss.
    void close();

    // False: not on the whitelist, or the socket is not open.
    bool send(const QString& text);
    bool send(const std::optional<QString>& text) { return text && send(*text); }

    bool startAudio(int receiver);
    // requestUnkey goes out whenever the socket is open, keyed or not: never gated.
    bool requestKey(int receiver, bool withAudio);
    bool requestUnkey(int receiver);
    // TUNE, the server's own carrier. The stop goes out whenever the socket is open, and
    // close() sends it when a TUNE is outstanding.
    bool requestTune(int receiver, bool on);
    bool sendTxAudio(int receiver, const std::vector<float>& mono, int channels);

    void pingNow();
    [[nodiscard]] QHostAddress peerAddress() const { return m_transport->peerAddress(); }

signals:
    void opened();
    void commandReceived(const AetherSDR::tci::Command& command);
    void rxAudio(int receiver, const std::vector<float>& mono);
    // The server wants this much transmit audio now.
    void txRequested(const AetherSDR::tci::TxRequest& request);
    void roundTrip(int ms);
    void linkLost(const QString& reason);

private:
    void onText(const QString& text);
    void onBinary(const QByteArray& frame);
    void onPingTimer();
    void lose(const QString& reason);

    [[nodiscard]] bool usable() const { return !m_closing && m_transport->isOpen(); }

    const std::unique_ptr<TciTransport> m_transport;
    bool m_opening = false;
    QTimer m_ping;
    QElapsedTimer m_heard;                 // since the server last sent anything
    bool m_closing = false;
    bool m_lost = false;
    bool m_formatWarned = false;
    std::optional<int> m_audioReceiver;    // audio_start sent for it
    std::optional<int> m_keyed;            // a key requested for it, not yet unkeyed
    bool m_keyedWithAudio = false;
    std::optional<int> m_tuning;           // TUNE requested for it, not yet stopped
};

}  // namespace AetherSDR::tci

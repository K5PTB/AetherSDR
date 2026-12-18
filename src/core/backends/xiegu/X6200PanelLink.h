#pragma once

#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QHash>
#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

class QWebSocket;

namespace AetherSDR::xiegu {

// One QWebSocket to the radio's Panel (ws://HOST:50002/), on the owner's thread
// (no worker anywhere in this backend). It starts the stream (`screen 0`, `panel 1`,
// a keep-alive `ping N`) and, from v2, carries pairing (`auth`, `pair?`, `pair`,
// `unpair`), `control take` and the `set` names the backend maps. One send path,
// guarded by an anchored whitelist, so a later bug cannot send `key POWER` (a hold
// powers the radio off), `key LOCK` (a hold resets the baseband) or any other command
// (docs/x6200-panel-controls.md section 4). Refused lines are logged redacted.
class X6200PanelLink : public QObject {
    Q_OBJECT

public:
    static constexpr int kPingIntervalMs = 5000;
    static constexpr int kLivenessMs = 10000;

    explicit X6200PanelLink(QObject* parent = nullptr);
    ~X6200PanelLink() override;

    void open(const QUrl& url);
    // Closes without reporting link loss: a close the owner asked for.
    void close();

    // The exact set of texts this link will send.
    [[nodiscard]] static bool isAllowedText(const QString& text);
    // Sends a text the backend built through OpenX6Protocol: false when it is absent,
    // off the whitelist, or the socket is not open.
    bool request(const std::optional<QString>& text);
    // A ping now, besides the keep-alive's: its pong's round trip comes as roundTrip().
    void pingNow();

signals:
    void hello(const QString& version, const QString& boot);
    void stateReceived(const AetherSDR::xiegu::PanelState& state);
    void sMeter(double dbm);
    void txMeters(double watts, double swr, double alc);
    void txState(bool tx);
    // role, ctl, modes, volmax, pwrmax, err, paired, pairing: for the backend's
    // pairing and control state. A `paired` line carries the token: never log it.
    void info(const AetherSDR::xiegu::PanelLine& line);
    void spectrum(const AetherSDR::xiegu::SpectrumFrame& frame);
    // A modified firmware's raw spectrum (0xFFFC): its answer to "psd?".
    void rawSpectrum(const AetherSDR::xiegu::RawSpectrumFrame& frame);
    // The socket failed or closed under us, or nothing arrived for kLivenessMs.
    void linkLost(const QString& reason);
    // A ping's answer, the round trip in ms: how far behind the link is.
    void roundTrip(int ms);

private:
    void send(const QString& text);
    // The command word of a refused line, for the log; never its arguments.
    [[nodiscard]] static QString redacted(const QString& text);
    void onText(const QString& text);
    void onBinary(const QByteArray& frame);
    void touch();
    void lose(const QString& reason);

    QWebSocket* m_socket = nullptr;
    QTimer m_pingTimer;
    QTimer m_livenessTimer;
    quint64 m_pingSeq = 0;
    QHash<quint64, qint64> m_pingSentMs;      // pings not yet answered (the last few)
    bool m_closing = false;
    bool m_lost = false;
};

}  // namespace AetherSDR::xiegu

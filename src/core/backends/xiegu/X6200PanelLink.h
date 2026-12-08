#pragma once

#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QObject>
#include <QString>
#include <QTimer>
#include <QUrl>

class QWebSocket;

namespace AetherSDR::xiegu {

// One QWebSocket to the radio's Panel (ws://HOST:50002/), on the owner's thread
// (no worker anywhere in this backend). It speaks only enough to start the stream:
// `screen 0`, `panel 1` and a keep-alive `ping N`. M1 is view-only, and a send-path
// whitelist makes that a property of the class, so a later bug cannot send `set ...`.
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

    // The only three texts this link will send.
    [[nodiscard]] static bool isAllowedText(const QString& text);

signals:
    void hello(const QString& version, const QString& boot);
    void stateReceived(const AetherSDR::xiegu::PanelState& state);
    void sMeter(double dbm);
    void txMeters(double watts, double swr, double alc);
    void txState(bool tx);
    // role, ctl, modes, volmax, pwrmax, err: carried for display and diagnostics.
    void info(const AetherSDR::xiegu::PanelLine& line);
    void spectrum(const AetherSDR::xiegu::SpectrumFrame& frame);
    // The socket failed or closed under us, or nothing arrived for kLivenessMs.
    void linkLost(const QString& reason);

private:
    void send(const QString& text);
    void onText(const QString& text);
    void onBinary(const QByteArray& frame);
    void touch();
    void lose(const QString& reason);

    QWebSocket* m_socket = nullptr;
    QTimer m_pingTimer;
    QTimer m_livenessTimer;
    quint64 m_pingSeq = 0;
    bool m_closing = false;
    bool m_lost = false;
};

}  // namespace AetherSDR::xiegu

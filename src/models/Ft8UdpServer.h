// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool as a WSJT-X "client" on the UDP protocol that
// GridTracker, JTAlert and the like speak (~/wsjtx/Network/MessageClient.cpp is the reference).
// Out: Heartbeat every 15 s, Status when it changes, Decode for each shown decode, Clear when
// Band Activity is erased, Close when the tool stops. In (only with "Accept UDP requests"):
// Replay, Clear, HighlightCallsign, Location, Reply, HaltTx, FreeText and Configure. The four that can
// transmit or reconfigure (Reply, HaltTx, FreeText, Configure) are only SIGNALS here: the owner does them
// through the same panel and engine paths a click uses. Close and SwitchConfiguration are refused with a
// log line (Close would close AetherSDR; there are no configurations to switch).
//
// A multicast server (224.0.0.1 for one) is reached on each selected interface with the
// configured hop count. If the server is the group AetherSDR's own WsjtxClient listens on, our
// decodes show up there as panadapter spots: the client only reads Decode messages with the
// "new" flag set, plus Status for the dial, and ignores Clear, so a Replay never spots twice.

#include "models/Ft8PocConfig.h"
#include "models/Ft8UdpMessages.h"

#include <QColor>
#include <QHash>
#include <QHostAddress>
#include <QNetworkAddressEntry>
#include <QList>
#include <QObject>
#include <QQueue>
#include <QString>

class QNetworkInterface;
class QTimer;
class QUdpSocket;

namespace AetherSDR {

struct Ft8PocDecode;

class Ft8UdpServer : public QObject {
    Q_OBJECT
public:
    static constexpr int kMaxKeptDecodes = 5000;   // a Replay's worth

    explicit Ft8UdpServer(QObject* parent = nullptr);
    ~Ft8UdpServer() override;   // sends Close if still running

    // The id in every message ("AetherSDR-FT8" is what GridTracker and JTAlert show).
    static QString defaultId();
    void setId(const QString& id) { m_id = id; }
    QString id() const { return m_id; }
    void setVersion(const QString& version, const QString& revision);

    // Whom a datagram is taken from (RFC #8044 condition 3), given the server address and this machine's interface
    // addresses: with a loop-back server, only this machine; with another single host, only that host; with a
    // multicast group, this machine and hosts on its own subnets (LAN click-to-call), never one routed in from beyond.
    static bool senderAllowed(const QHostAddress& server, const QHostAddress& sender,
                              const QList<QNetworkAddressEntry>& local);
    // A datagram as the socket received it: taken only from a sender senderAllowed() accepts. (The socket's path;
    // tests call it with a sender of their choosing.)
    void receive(const QByteArray& datagram, const QHostAddress& sender);

    // Takes effect at once while the tool runs, as WSJT-X's MessageClient does: a new port is used from the next
    // datagram on; a new server is looked up and greeted with a Heartbeat; no server or port 0 stops sending; a
    // server set while there was none starts sending. Never a Close: WSJT-X sends that only when it exits.
    void setConfig(const Ft8PocConfig::Network& config);
    const Ft8PocConfig::Network& config() const { return m_config; }

    // Opens the socket and sends the first Heartbeat and the current Status. Returns false (and
    // emits error) when there is nowhere to send: no server, port 0, a broadcast address.
    bool start();
    // Sends Close and closes the socket. The decodes kept for Replay are forgotten.
    void stop();
    bool isRunning() const { return m_running; }
    quint16 localPort() const;
    quint32 schema() const { return m_schema; }

    // Sent when it differs from the last Status.
    void setStatus(const Ft8Udp::StatusFields& status);
    // A decode that is shown: Decode (new), and kept for Replay.
    void postDecode(const Ft8PocDecode& decode);
    // A QSO was logged: QSO Logged and Logged ADIF go out (MessageClient::qso_logged, logged_ADIF).
    void postQsoLogged(const Ft8Udp::QsoLoggedFields& fields, const QByteArray& adifRecord);
    // Band Activity was erased: Clear, and the decodes kept for Replay are dropped.
    void postClear();

    // The Decode message for a model decode (public so the layout test can feed it).
    static Ft8Udp::DecodeFields fieldsFor(const Ft8PocDecode& decode);
    // Whether a Reply request names this decode (replyToCQ, mainwindow.cpp:13283-13322, which searches
    // the Band Activity text for the very line): the same time, SNR, DT (to a tenth, -0.0 as 0.0),
    // offset, mode character and message. A trailing "?" and an AP tag are not part of the message.
    static bool replyMatches(const Ft8Udp::Request& reply, const Ft8PocDecode& decode);

signals:
    // Each accepted request, after it has been acted on if the server does it (Replay), else for
    // the owner to do: Clear (window 0 Band Activity, 1 Rx Frequency, 2 both), HighlightCallsign
    // (as sent: both colors invalid cancels, "CLEARALL!" clears the list) and Location (a valid grid).
    void clearRequested(int window);
    void highlightRequested(const QString& call, const QColor& background, const QColor& foreground,
                            bool lastPeriodOnly);
    void locationRequested(const QString& grid);
    // Reply (mainwindow.cpp:13279): the decode it names and the modifier byte; the owner finds it.
    void replyRequested(const AetherSDR::Ft8Udp::Request& reply);
    // HaltTx (mainwindow.cpp:682): auto_only unticks Enable Tx, else Halt Tx.
    void haltTxRequested(bool autoOnly);
    // FreeText (mainwindow.cpp:692).
    void freeTextRequested(const QString& text, bool send);
    // Configure (mainwindow.cpp:15373): the whole request; the owner applies the fields it can.
    void configureRequested(const AetherSDR::Ft8Udp::Request& configure);
    // Any request that was accepted (for "Notify on accepted UDP request").
    void requestAccepted(int type);
    // A request that would transmit or reconfigure, or was not wanted: it was not acted on.
    void requestRefused(int type, const QString& reason);
    void error(const QString& text);

private:
    void open();
    void closeSocket();
    void sendHeartbeat();
    void send(const QByteArray& datagram);
    void sendNow(const QByteArray& datagram);
    void onReadyRead();
    void handle(const QByteArray& datagram);
    void replay();
    QList<QNetworkInterface> outgoingInterfaces() const;

    QString m_id;
    QString m_version;
    QString m_revision;
    Ft8PocConfig::Network m_config;
    QUdpSocket* m_socket = nullptr;
    QTimer* m_heartbeat = nullptr;
    QHostAddress m_server;
    int m_lookupId = -1;
    QQueue<QByteArray> m_pending;   // sent before a host-name lookup finished
    bool m_running = false;
    bool m_wanted = false;   // between start() and stop(): the tool runs, whether or not there is a server
    void halt(bool sendClose);   // stop sending; Close only when asked (stop(), not a settings change)
    quint32 m_schema = Ft8Udp::kFirstSchema;
    Ft8Udp::StatusFields m_status;
    bool m_haveStatus = false;
    QByteArray m_lastStatus;
    QHash<QString, qint64> m_ignoredLogged;   // sender -> when its last "ignored" line was logged
    QList<Ft8Udp::DecodeFields> m_decodes;
};

} // namespace AetherSDR

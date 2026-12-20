// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8UdpServer.h"

#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8Log.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QHostInfo>
#include <QLoggingCategory>
#include <QNetworkDatagram>
#include <QNetworkInterface>
#include <QRegularExpression>
#include <QTimer>
#include <QUdpSocket>

#include <algorithm>

Q_DECLARE_LOGGING_CATEGORY(lcFt8Poc)

namespace AetherSDR {

Ft8UdpServer::Ft8UdpServer(QObject* parent)
    : QObject(parent), m_id(defaultId()), m_revision(QStringLiteral("FT8 PoC"))
{
    m_version = QCoreApplication::applicationVersion().isEmpty() ? QStringLiteral("dev")
                                                                 : QCoreApplication::applicationVersion();
    m_heartbeat = new QTimer(this);
    m_heartbeat->setInterval(Ft8Udp::kHeartbeatSeconds * 1000);
    connect(m_heartbeat, &QTimer::timeout, this, &Ft8UdpServer::sendHeartbeat);
}

Ft8UdpServer::~Ft8UdpServer()
{
    stop();
}

QString Ft8UdpServer::defaultId() { return QStringLiteral("AetherSDR-FT8"); }

void Ft8UdpServer::setVersion(const QString& version, const QString& revision)
{
    m_version = version;
    m_revision = revision;
}

quint16 Ft8UdpServer::localPort() const { return m_socket ? m_socket->localPort() : 0; }

void Ft8UdpServer::setConfig(const Ft8PocConfig::Network& config)
{
    // WSJT-X sends Close only when its client goes away (MessageClient::impl::closedown from the destructor,
    // MessageClient.cpp:57, 452), never on a settings change. A new port is used from the next datagram on
    // (set_server_port, :564); a new server is looked up and greeted with a Heartbeat (set_server -> start,
    // :108-131, :150-200). Before 2026-12-12 a change sent Close, and to the new server (T2 live UDP test).
    const bool serverMoved = config.udpServer != m_config.udpServer;
    m_config = config;
    if (!m_wanted) return;
    if (m_config.udpServer.isEmpty() || m_config.udpPort == 0) {
        halt(false);   // nowhere to send: quiet
        return;
    }
    if (!m_running || serverMoved) {
        const QList<Ft8Udp::DecodeFields> kept = m_decodes;   // a Replay request from the new server still gets them
        halt(false);
        start();
        m_decodes = kept;
        return;
    }
    if (m_socket && m_server.isMulticast())
        m_socket->setSocketOption(QAbstractSocket::MulticastTtlOption, m_config.udpTtl);
}

bool Ft8UdpServer::start()
{
    m_wanted = true;
    if (m_running) return true;
    if (m_config.udpServer.isEmpty() || m_config.udpPort == 0) return false;   // off, not an error
    m_server = QHostAddress(m_config.udpServer);
    if (m_server.isNull()) {
        // A host name: look it up, queueing what is sent meanwhile (MessageClient::impl::set_server).
        m_running = true;
        m_lookupId = QHostInfo::lookupHost(m_config.udpServer, this, [this](const QHostInfo& info) {
            if (info.lookupId() != m_lookupId) return;
            m_lookupId = -1;
            if (info.error() != QHostInfo::NoError || info.addresses().isEmpty()) {
                emit error(tr("UDP server DNS lookup failed: %1").arg(info.errorString()));
                m_pending.clear();
                m_running = false;
                return;
            }
            m_server = info.addresses().first();
            open();
        });
        return true;
    }
    m_running = true;
    open();
    return m_running;
}

void Ft8UdpServer::open()
{
    if (m_server.isBroadcast()) {
        emit error(tr("IPv4 broadcast not supported for the UDP server; use the loop-back address, a "
                      "server host address or a multicast group address"));
        m_pending.clear();
        m_running = false;
        return;
    }
    if (!m_socket) {
        m_socket = new QUdpSocket(this);
        connect(m_socket, &QUdpSocket::readyRead, this, &Ft8UdpServer::onReadyRead);
    }
    // An ephemeral port: replies come back to it from the server we send to. On the loop-back address when the
    // server is there, so the tool listens beyond this machine only when the operator chose a host or a multicast
    // group (RFC #8044 condition 3); else on any interface, as WSJT-X's MessageClient does.
    const bool v6 = m_server.protocol() == QAbstractSocket::IPv6Protocol;
    const QHostAddress at = m_server.isLoopback() ? (v6 ? QHostAddress::LocalHostIPv6 : QHostAddress::LocalHost)
                                                  : (v6 ? QHostAddress::AnyIPv6 : QHostAddress::AnyIPv4);
    if (!m_socket->bind(at)) {
        emit error(tr("UDP server socket: %1").arg(m_socket->errorString()));
        m_pending.clear();
        m_running = false;
        return;
    }
    m_socket->setSocketOption(QAbstractSocket::MulticastTtlOption, m_config.udpTtl);
    m_schema = Ft8Udp::kFirstSchema;
    m_lastStatus.clear();
    sendHeartbeat();   // lets a server negotiate the schema
    m_heartbeat->start();
    while (!m_pending.isEmpty()) sendNow(m_pending.dequeue());
    if (m_haveStatus) setStatus(m_status);
}

void Ft8UdpServer::stop()
{
    m_wanted = false;
    halt(true);
}

void Ft8UdpServer::halt(bool sendClose)
{
    if (!m_running) return;
    if (sendClose && m_socket && m_socket->state() == QAbstractSocket::BoundState)
        sendNow(Ft8Udp::close(m_id, m_schema));
    m_running = false;
    m_heartbeat->stop();
    m_pending.clear();
    m_decodes.clear();
    m_lastStatus.clear();
    if (m_lookupId != -1) {
        QHostInfo::abortHostLookup(m_lookupId);
        m_lookupId = -1;
    }
    closeSocket();
}

void Ft8UdpServer::closeSocket()
{
    if (!m_socket) return;
    m_socket->close();
    m_socket->deleteLater();
    m_socket = nullptr;
}

void Ft8UdpServer::sendHeartbeat()
{
    // Heartbeats always go out, even when identical (MessageClient::impl::heartbeat).
    send(Ft8Udp::heartbeat(m_id, m_schema, m_version, m_revision));
}

void Ft8UdpServer::send(const QByteArray& datagram)
{
    if (!m_running) return;
    if (m_server.isNull() || !m_socket) {
        if (m_pending.size() < 100) m_pending.enqueue(datagram);   // the lookup is still running
        return;
    }
    sendNow(datagram);
}

// The loopback interface when none is chosen (WSJT-X's default selection), else the named ones.
QList<QNetworkInterface> Ft8UdpServer::outgoingInterfaces() const
{
    QList<QNetworkInterface> out;
    if (m_config.udpInterfaces.isEmpty()) {
        for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) {
            const auto need = QNetworkInterface::IsUp | QNetworkInterface::CanMulticast | QNetworkInterface::IsLoopBack;
            if ((i.flags() & need) == need) out.append(i);
        }
        return out;
    }
    for (const QString& name : m_config.udpInterfaces) {
        const QNetworkInterface i = QNetworkInterface::interfaceFromName(name);
        if (i.isValid()) out.append(i);
    }
    return out;
}

void Ft8UdpServer::sendNow(const QByteArray& datagram)
{
    if (!m_socket || m_server.isNull()) return;
    if (m_server.isMulticast()) {
        for (const QNetworkInterface& i : outgoingInterfaces()) {
            m_socket->setMulticastInterface(i);
            m_socket->writeDatagram(datagram, m_server, quint16(m_config.udpPort));
        }
    } else {
        m_socket->writeDatagram(datagram, m_server, quint16(m_config.udpPort));
    }
}

void Ft8UdpServer::setStatus(const Ft8Udp::StatusFields& status)
{
    m_status = status;
    m_haveStatus = true;
    if (!m_running) return;
    // A Status identical to the last one is not sent again (MessageClient::send_message).
    const QByteArray bytes = Ft8Udp::status(m_id, m_schema, status);
    if (bytes == m_lastStatus) return;
    m_lastStatus = bytes;
    send(bytes);
}

Ft8Udp::DecodeFields Ft8UdpServer::fieldsFor(const Ft8PocDecode& d)
{
    Ft8Udp::DecodeFields f;
    f.isNew = true;
    const int h = d.slotUtc / 10000, m = d.slotUtc / 100 % 100, s = d.slotUtc % 100;
    f.timeMs = quint32(((h * 60 + m) * 60 + s) * 1000);
    f.snr = d.snr;
    f.deltaTime = double(float(d.dt));   // WSJT-X sends a float
    f.deltaFreq = quint32(std::max(d.hz, 0));
    // The mode character of the decode line, as WSJT-X sends it: '~' for FT8, '+' for FT4.
    f.mode = QString(QLatin1Char(Ft8ModeInfo::lineMark(Ft8ModeInfo::fromName(d.mode))));
    f.message = d.message;
    // jt9 marks a low-confidence decode with '?' where the AP tag would be.
    if (d.raw.trimmed().endsWith(QLatin1Char('?'))) {
        f.lowConfidence = true;
        while (f.message.endsWith(QLatin1Char('?')) || f.message.endsWith(QLatin1Char(' ')))
            f.message.chop(1);
    }
    f.offAir = false;
    return f;
}

namespace {
// mainwindow.cpp:13289-13296: "? a2" and "q3" style tags end the text; the decode's own '?' goes too.
QString replyText(QString text)
{
    static const QRegularExpression ap(QStringLiteral(R"((?:\?\s)?(?:a[0-9]|q[0-9][0-9]?)$)"));
    const int pos = text.lastIndexOf(ap);
    if (pos >= 0) text = text.left(pos);
    text = text.trimmed();
    while (text.endsWith(QLatin1Char('?'))) text.chop(1);
    return text.trimmed();
}
} // namespace

bool Ft8UdpServer::replyMatches(const Ft8Udp::Request& r, const Ft8PocDecode& d)
{
    const Ft8Udp::DecodeFields f = fieldsFor(d);
    return r.replyTimeMs == f.timeMs && r.replySnr == f.snr && qRound(r.replyDeltaTime * 10) == qRound(d.dt * 10)
        && r.replyDeltaFreq == f.deltaFreq && r.replyMode == f.mode
        && replyText(r.replyMessage) == replyText(d.message);
}

void Ft8UdpServer::postDecode(const Ft8PocDecode& decode)
{
    if (!m_running) return;
    if (!decode.toUdpDecode()) return;   // an injected decode is never announced
    Ft8Udp::DecodeFields f = fieldsFor(decode);
    if (decode.replayed) {
        // WSJT-X sends a disk decode with off_air set (MessageClient::decode's last argument is m_diskData,
        // mainwindow.cpp:13415). We also clear "new", so a client that ignores off_air (AetherSDR's own
        // WsjtxClient reads only the new flag) never takes it for a live signal.
        f.offAir = true;
        f.isNew = false;
    }
    m_decodes.append(f);
    if (m_decodes.size() > kMaxKeptDecodes) m_decodes.removeFirst();
    send(Ft8Udp::decode(m_id, m_schema, f));
}

void Ft8UdpServer::postQsoLogged(const Ft8Udp::QsoLoggedFields& fields, const QByteArray& adifRecord)
{
    if (!m_running) return;
    send(Ft8Udp::qsoLogged(m_id, m_schema, fields));
    send(Ft8Udp::loggedAdif(m_id, m_schema, Ft8Log::loggedAdifText(adifRecord)));
}

void Ft8UdpServer::postClear()
{
    m_decodes.clear();
    if (m_running) send(Ft8Udp::clear(m_id, m_schema));
}

void Ft8UdpServer::replay()
{
    for (Ft8Udp::DecodeFields f : m_decodes) {
        f.isNew = false;
        send(Ft8Udp::decode(m_id, m_schema, f));
    }
    // "After all the old decodes have been broadcast a Status message is also broadcast."
    m_lastStatus.clear();
    if (m_haveStatus) setStatus(m_status);
}

bool Ft8UdpServer::senderAllowed(const QHostAddress& server, const QHostAddress& sender,
                                 const QList<QNetworkAddressEntry>& local)
{
    if (sender.isNull()) return false;
    const auto same = [](const QHostAddress& a, const QHostAddress& b) {
        return a.isEqual(b, QHostAddress::ConvertV4MappedToIPv4);
    };
    if (server.isLoopback()) return sender.isLoopback();
    if (!server.isMulticast()) return same(sender, server);
    if (sender.isLoopback()) return true;
    // The sender as IPv4 when it came as an IPv4-mapped IPv6 address, so it matches the subnets.
    bool v4 = false;
    const quint32 ip4 = sender.toIPv4Address(&v4);
    const QHostAddress plain = v4 ? QHostAddress(ip4) : sender;
    for (const QNetworkAddressEntry& e : local) {
        if (e.ip().isNull()) continue;
        if (same(plain, e.ip())) return true;                                   // this machine
        if (e.prefixLength() > 0 && plain.isInSubnet(e.ip(), e.prefixLength())) return true;   // its subnets
    }
    return false;
}

void Ft8UdpServer::onReadyRead()
{
    while (m_socket && m_socket->hasPendingDatagrams()) {
        const QNetworkDatagram dg = m_socket->receiveDatagram();
        if (!dg.isValid()) continue;   // an error read (below), not a message
        receive(dg.data(), dg.senderAddress());
    }
}

void Ft8UdpServer::receive(const QByteArray& datagram, const QHostAddress& sender)
{
    // No sender: not a message. On Windows, with the server at 127.0.0.1 and no program listening there, the socket
    // reported reads with no sender, about one per message sent (by all signs the ICMP "port unreachable" each send
    // provokes): the log filled with "UDP datagram from  ignored" several times a second (Paul, 2026-12-20).
    if (sender.isNull()) return;
    QList<QNetworkAddressEntry> local;
    if (m_server.isMulticast()) {   // this machine's addresses and subnets, as they are now
        for (const QNetworkInterface& i : QNetworkInterface::allInterfaces()) local += i.addressEntries();
    }
    if (!senderAllowed(m_server, sender, local)) {
        // Once a minute per sender: a program on the network that keeps sending must not flood the log.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const QString who = sender.toString();
        const auto last = m_ignoredLogged.constFind(who);
        if (last == m_ignoredLogged.cend() || now - *last >= 60000) {
            m_ignoredLogged.insert(who, now);
            qCInfo(lcFt8Poc).noquote() << "UDP datagram from" << who
                                       << "ignored: not this machine, the server or this network (logged once a minute)";
        }
        return;
    }
    handle(datagram);
}

void Ft8UdpServer::handle(const QByteArray& datagram)
{
    Ft8Udp::Request r;
    if (!Ft8Udp::parse(datagram, &r)) return;
    // A server's message names the schema in use; never go higher than it (MessageClient::parse_message).
    if (r.schema > m_schema) {
        m_schema = r.schema;
        m_lastStatus.clear();
    }
    using Ft8Udp::Disposition;
    const Disposition how = Ft8Udp::dispositionOf(r.type);
    if (how == Disposition::Ignore) return;
    // A multicast group is shared with other programs, and every request names its target.
    // (WSJT-X does not look at the id; ignoring other ids keeps a Clear meant for WSJT-X from
    // clearing us.)
    if (r.id != m_id) {
        qCDebug(lcFt8Poc) << "UDP request" << Ft8Udp::typeName(r.rawType) << "for" << r.id << "is not for us";
        return;
    }
    if (!m_config.acceptRequests) {
        qCInfo(lcFt8Poc) << "UDP request" << Ft8Udp::typeName(r.rawType) << "ignored: Accept UDP requests is off";
        return;
    }
    if (how == Disposition::Refuse) {
        const QString why = tr("%1 refused: this tool does not close or switch configurations on a request")
                                .arg(Ft8Udp::typeName(r.rawType));
        qCWarning(lcFt8Poc).noquote() << "UDP request" << why;
        emit requestRefused(int(r.type), why);
        return;
    }
    switch (r.type) {
    case Ft8Udp::Replay:
        replay();
        break;
    case Ft8Udp::Clear:
        // 0 Band Activity (the default), 1 Rx Frequency, 2 both; anything else is read as WSJT-X does
        // (window + 1 as a bit set), which erases nothing for a larger value.
        emit clearRequested(int(r.clearWindow));
        break;
    case Ft8Udp::HighlightCallsign:
        if (r.call.isEmpty()) return;   // WSJT-X drops it too (MessageClient.cpp)
        emit highlightRequested(r.call, r.background, r.foreground, r.lastPeriodOnly);
        break;
    case Ft8Udp::Location: {
        const QString grid = Ft8Udp::validLocation(r.location);
        if (grid.isEmpty()) {
            qCInfo(lcFt8Poc) << "UDP Location ignored: not a grid:" << r.location;
            return;
        }
        emit locationRequested(grid);
        break;
    }
    case Ft8Udp::Reply:
        emit replyRequested(r);
        break;
    case Ft8Udp::HaltTx:
        emit haltTxRequested(r.haltAutoOnly);
        break;
    case Ft8Udp::FreeText:
        emit freeTextRequested(r.freeText, r.freeTextSend);
        break;
    case Ft8Udp::Configure:
        emit configureRequested(r);
        break;
    default:
        return;
    }
    qCInfo(lcFt8Poc) << "UDP request accepted:" << Ft8Udp::typeName(r.rawType);
    emit requestAccepted(int(r.type));
}

} // namespace AetherSDR

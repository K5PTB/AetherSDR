// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8PskReporterSpotter.h"

#include "models/Ft8ReceiveModel.h"
#include "models/Ft8Message.h"

#include <QDateTime>
#include <QLoggingCategory>
#include <QRandomGenerator>
#include <QTimeZone>
#include <QTcpSocket>
#include <QTimer>
#include <QUdpSocket>

#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcFt8)

namespace AetherSDR {

Ft8PskReporterSpotter::Ft8PskReporterSpotter(QObject* parent)
    : QObject(parent), m_clock([] { return QDateTime::currentMSecsSinceEpoch(); })
{
    m_observationId = QRandomGenerator::global()->generate();   // WSJT-X: a random 32-bit id per run
    m_timer = new QTimer(this);
    m_timer->setInterval(1000);
    connect(m_timer, &QTimer::timeout, this, &Ft8PskReporterSpotter::poll);
}

Ft8PskReporterSpotter::~Ft8PskReporterSpotter()
{
    closeSocket();
}

qint64 Ft8PskReporterSpotter::now() const
{
    return m_clock();
}

void Ft8PskReporterSpotter::setConfig(const Ft8ToolConfig::PskReporter& config)
{
    const bool transportChanged = config.host != m_config.host || config.port != m_config.port
                                  || config.tcp != m_config.tcp;
    const bool wasEnabled = m_config.enabled;
    m_config = config;
    if (!m_running) return;
    if (!m_config.enabled) {
        if (wasEnabled) {   // WSJT-X: disabling sends what is queued and closes
            send(true);
            closeSocket();
            m_timer->stop();
        }
        m_spots.clear();
    } else if (!wasEnabled) {
        connectSocket();
    } else if (transportChanged) {
        send(true);
        connectSocket();
    }
}

void Ft8PskReporterSpotter::setLocalStation(const QString& call, const QString& grid, const QString& antenna,
                                            const QString& rig)
{
    m_receiver.callsign = call;
    m_receiver.locator = grid;
    m_receiver.antenna = antenna;
    m_receiver.rigInformation = rig;
}

void Ft8PskReporterSpotter::start()
{
    m_running = true;
    if (m_config.enabled) connectSocket();
}

void Ft8PskReporterSpotter::stop()
{
    if (!m_running) return;
    if (m_config.enabled) send(true);
    closeSocket();
    m_timer->stop();
    m_running = false;
}

void Ft8PskReporterSpotter::connectSocket()
{
    closeSocket();
    if (m_config.tcp) {
        m_socket = new QTcpSocket(this);
        m_sendDescriptors = 1;
    } else {
        m_socket = new QUdpSocket(this);
        m_sendDescriptors = 3;   // UDP has no session: the templates go out three times
    }
    connect(m_socket, &QAbstractSocket::errorOccurred, this, [this](QAbstractSocket::SocketError e) {
        if (e == QAbstractSocket::RemoteHostClosedError || e == QAbstractSocket::TemporaryError) return;
        m_spots.clear();
        if (!m_socket) return;
        const QString text = m_socket->errorString();
        qCWarning(lcFt8) << "PSK Reporter socket error:" << text;
        // Once per outage: each send tries to connect again.
        if (!m_errorShown) {
            m_errorShown = true;
            emit error(tr("PSK Reporter: %1").arg(text));
        }
    });
    connect(m_socket, &QAbstractSocket::connected, this, [this] { m_errorShown = false; });
    // A UDP socket "connects" to the host so write() can be used, as WSJT-X does.
    m_socket->connectToHost(m_config.host, quint16(m_config.port), QAbstractSocket::WriteOnly);
    m_nextSendMs = now() + qint64(kSendIntervalS) * 1000;
    m_nextDescriptorMs = now() + 3600 * 1000;   // hourly
    m_timer->start();
}

void Ft8PskReporterSpotter::closeSocket()
{
    if (!m_socket) return;
    QAbstractSocket* old = std::exchange(m_socket, nullptr);
    old->disconnect(this);
    old->setParent(nullptr);
    // A TCP socket still has the last reports in its buffer: close it, as WSJT-X does, and let it finish.
    if (old->state() == QAbstractSocket::ConnectedState && old->socketType() == QAbstractSocket::TcpSocket) {
        connect(old, &QAbstractSocket::disconnected, old, &QObject::deleteLater);
        QTimer::singleShot(kCloseTimeoutMs, old, &QObject::deleteLater);   // the server is gone
        old->flush();
        old->disconnectFromHost();
        return;
    }
    old->abort();
    old->deleteLater();
}

std::optional<Ft8PskIpfix::Spot> Ft8PskReporterSpotter::spotFor(const Ft8Decode& d, const QString& mode,
                                                                const QString& myBaseCall, const QString& myGrid)
{
    // A decode with no slice has no dial to add the offset to; jt9 marks a low-confidence one with '?'.
    if (d.dialMhz <= 0 || d.raw.trimmed().endsWith(QLatin1Char('?'))) return std::nullopt;
    // WSJT-X's guard against spotting ourselves when several instances run: our call and our grid
    // in one message. A hashed call ("<...>") is not one WSJT-X's tokenizer matches either.
    if (d.message.contains(QLatin1Char('<'))) return std::nullopt;
    if (!myBaseCall.isEmpty() && d.message.contains(myBaseCall) && d.message.contains(myGrid.left(4)))
        return std::nullopt;
    const Ft8Message msg = Ft8Message::parse(d.message);
    if (!msg.hasSender()) return std::nullopt;
    // Spot a station that sent its grid, or that is calling CQ.
    if (msg.grid.isEmpty() && !msg.cq) return std::nullopt;

    Ft8PskIpfix::Spot spot;
    spot.callsign = msg.from;
    spot.locator = msg.grid;
    spot.snr = d.snr;
    spot.frequencyHz = qRound64(d.dialMhz * 1e6) + d.hz;
    spot.mode = mode;
    spot.time = QDateTime::fromMSecsSinceEpoch(d.slotStartMs, QTimeZone::UTC);
    return spot;
}

QString Ft8PskReporterSpotter::antennaForBand(const QList<Ft8StationItem>& stations, const QString& band)
{
    for (const Ft8StationItem& s : stations)
        if (s.band == band) return s.antenna;
    return {};
}

bool Ft8PskReporterSpotter::addDecode(const Ft8Decode& decode, const QString& mode)
{
    // Never a decode of a saved file (WSJT-X's pskPost returns on m_diskData, mainwindow.cpp:7567).
    if (decode.replayed) return false;
    // Never spot without My Call and My Grid: the report would carry no receiver.
    if (!m_running || !m_config.enabled || m_receiver.callsign.isEmpty() || m_receiver.locator.isEmpty())
        return false;
    const auto spot = spotFor(decode, mode, Ft8Message::baseCall(m_receiver.callsign), m_receiver.locator);
    if (!spot) return false;
    addSpot(*spot);
    return true;
}

bool Ft8PskReporterSpotter::addSpot(const Ft8PskIpfix::Spot& spot)
{
    const qint64 nowS = now() / 1000;
    // A repeat of a call within five minutes is dropped, except above 49 MHz.
    const auto it = m_cache.constFind(spot.callsign);
    if (it == m_cache.constEnd() || spot.frequencyHz > kRepeatsAboveHz || nowS - it.value() > kCacheTimeoutS) {
        m_spots.enqueue(spot);
        m_cache.insert(spot.callsign, nowS);
    }
    bool accepted = true;
    while (m_spots.size() > kMaxPendingSpots) {
        m_spots.dequeue();
        accepted = false;
    }
    for (auto c = m_cache.begin(); c != m_cache.end();) {
        if (nowS - c.value() > kCacheKeepS) c = m_cache.erase(c);
        else ++c;
    }
    return accepted;
}

void Ft8PskReporterSpotter::flush()
{
    if (m_running && m_config.enabled) send(true);
}

void Ft8PskReporterSpotter::poll()
{
    if (!m_running || !m_config.enabled || !m_socket) return;
    const qint64 t = now();
    if (t >= m_nextDescriptorMs) {
        m_nextDescriptorMs = t + 3600 * 1000;
        if (!m_config.tcp) m_sendDescriptors = 3;   // the collector may have restarted and lost them
    }
    if (t >= m_nextSendMs) {
        // No network when it started, or the connection dropped: connect again, and send at the next interval
        // (WSJT-X's check_connection).
        if (m_socket->state() == QAbstractSocket::UnconnectedState) {
            connectSocket();
            return;
        }
        m_nextSendMs = t + qint64(kSendIntervalS) * 1000;
        send(false);
    }
}

void Ft8PskReporterSpotter::send(bool residue)
{
    if (!m_socket || m_socket->state() != QAbstractSocket::ConnectedState) return;
    const bool flush = (++m_flushCounter % kFlushEvery) == 0 || residue;
    if (m_spots.isEmpty() && !flush && m_sendDescriptors == 0) return;

    const QList<Ft8PskIpfix::Spot> spots(m_spots.begin(), m_spots.end());
    m_spots.clear();
    const bool descriptors = m_sendDescriptors > 0;
    if (descriptors) --m_sendDescriptors;
    const auto packets = Ft8PskIpfix::buildPackets(
        m_receiver, spots, descriptors, m_sequence, m_observationId, quint32(now() / 1000),
        m_config.tcp ? Ft8PskIpfix::kMaxTcpPayload : Ft8PskIpfix::kMaxUdpPayload);
    for (const Ft8PskIpfix::Packet& p : packets) {
        m_socket->write(p.payload);
        m_sequence += quint32(p.spotCount);
        qCInfo(lcFt8) << "PSK Reporter: sent" << p.payload.size() << "bytes," << p.spotCount << "spots";
    }
}

} // namespace AetherSDR

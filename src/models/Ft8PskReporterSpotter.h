// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: spots decoded stations to PSK Reporter, as WSJT-X does
// (WSJT-X's Network/PSKReporter.cpp and MainWindow::pskPost/pskSetLocal). Decodes are queued, a
// repeat of a call is dropped for five minutes below 49 MHz, and the queue goes out as IPFIX over
// UDP (or TCP) 121 s after the connection starts and every 121 s after that, and when asked to
// flush (a band change, a disable). The templates go with the first message and, over UDP, again
// every hour. This is separate from core/PskReporterClient, which fetches reports of our own signal.
//
// Testing is local only: the host and port are Ft8ToolConfig::PskReporter's hidden fields, and the
// tests point them at a localhost socket. The clock is injectable, so timing is testable.

#include "models/Ft8ToolConfig.h"
#include "models/Ft8PskReporterIpfix.h"

#include <QHash>
#include <QList>
#include <QObject>
#include <QQueue>
#include <QString>

#include <functional>
#include <optional>

class QAbstractSocket;
class QTimer;

namespace AetherSDR {

struct Ft8Decode;

class Ft8PskReporterSpotter : public QObject {
    Q_OBJECT
public:
    static constexpr int kSendIntervalS = 121;     // WSJT-X MIN_SEND_INTERVAL + 1
    static constexpr int kFlushEvery = 125;        // an empty keep-alive every 125th send (FLUSH_INTERVAL)
    static constexpr int kMaxPendingSpots = 2048;
    static constexpr int kCacheTimeoutS = 300;     // a repeat of a call is spotted again after this
    static constexpr int kCacheKeepS = 600;        // and forgotten after this
    static constexpr qint64 kRepeatsAboveHz = 49000000;   // above this every spot goes out

    // Milliseconds since the epoch, UTC.
    using Clock = std::function<qint64()>;

    explicit Ft8PskReporterSpotter(QObject* parent = nullptr);
    ~Ft8PskReporterSpotter() override;

    void setClock(Clock clock) { m_clock = std::move(clock); }
    // Takes effect now when running (a changed host, port or transport reconnects).
    void setConfig(const Ft8ToolConfig::PskReporter& config);
    const Ft8ToolConfig::PskReporter& config() const { return m_config; }
    void setProgramInfo(const QString& info) { m_receiver.programInfo = info; }
    // The receiver's own details; the antenna is the Station Information entry for the band.
    void setLocalStation(const QString& call, const QString& grid, const QString& antenna, const QString& rig);

    // Connects and starts the send timer. Does nothing while the config is off.
    void start();
    // Sends what is queued and disconnects.
    void stop();
    bool isRunning() const { return m_running; }

    // WSJT-X's pskPost: queues the decode when it is spottable. Returns true when queued.
    bool addDecode(const Ft8Decode& decode, const QString& mode);
    // WSJT-X's addRemoteStation, with its de-duplication. False when the queue overflowed.
    bool addSpot(const Ft8PskIpfix::Spot& spot);
    // Sends the queue now (WSJT-X sendReport()).
    void flush();
    // Sends when the interval has passed (the timer calls it each second; tests call it directly).
    void poll();

    int pendingCount() const { return int(m_spots.size()); }
    quint32 sequenceNumber() const { return m_sequence; }
    quint32 observationId() const { return m_observationId; }
    void setObservationId(quint32 id) { m_observationId = id; }   // for the tests

    // The decode as a spot, or nothing: the rules of MainWindow::pskPost. `myBaseCall` and `myGrid`
    // are the receiver's, for the self-spot check.
    static std::optional<Ft8PskIpfix::Spot> spotFor(const Ft8Decode& decode, const QString& mode,
                                                    const QString& myBaseCall, const QString& myGrid);
    // The Station Information antenna for a band ("20m"), as pskSetLocal: the first exact match.
    static QString antennaForBand(const QList<Ft8StationItem>& stations, const QString& band);

signals:
    void error(const QString& text);

private:
    static constexpr int kCloseTimeoutMs = 5000;

    void connectSocket();
    void closeSocket();
    void send(bool residue);
    qint64 now() const;

    Ft8ToolConfig::PskReporter m_config;
    Clock m_clock;
    QTimer* m_timer = nullptr;
    QAbstractSocket* m_socket = nullptr;
    bool m_running = false;
    bool m_errorShown = false;   // this outage has been reported
    Ft8PskIpfix::Receiver m_receiver;
    QQueue<Ft8PskIpfix::Spot> m_spots;
    QHash<QString, qint64> m_cache;     // call -> seconds when last queued
    quint32 m_sequence = 0;
    quint32 m_observationId = 0;
    int m_sendDescriptors = 0;
    unsigned m_flushCounter = 0;
    qint64 m_nextSendMs = 0;
    qint64 m_nextDescriptorMs = 0;
};

} // namespace AetherSDR

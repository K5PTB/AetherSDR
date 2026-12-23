// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the Fox of WSJT-X 3.0.2's FT8 DXpedition mode (not SuperFox). It keeps the Hounds that call, the
// operator's queue and the QSOs in progress, and says which messages the next over carries, up to five at once.
//   the callers          lib/decoder.f90:1160-1189, 1626-1700; houndCallers 14573, sortHoundCalls 14388
//   the queue            selectHound 14541, doubleClickOnFoxQueue 14966, doubleClickOnFoxInProgress 15003
//   a Hound's R+report   foxRxSequencer 14667
//   the next over        foxTxSequencer 14704
//
// Pure: no radio, no timer, no widget, no file. The engine asks for the message until it keys: next() works on a copy,
// and only commit(), when the over has started, moves the queues. So a Halt before the over leaves them as they were.
//
// Different from WSJT-X: the message with two calls carries reports in 2 dB steps (pack77_01), and the report logged is
// the one sent; a queued Hound is matched by its whole call, not as text; "RR73" is not a grid; a Hound whose call can't
// be in the messages is refused instead of called by another name. Not ported: SuperFox and
// OTP, the Score sort (an outside program's values), foxTest, FoxQSO.txt, and "Show Already Worked" (its line can never
// be reached, 14629).

#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <functional>

namespace AetherSDR {

// A Hound that calls.
struct Ft8FoxCaller {
    QString call;
    QString grid;            // empty: it sent none
    int snr = 0;
    int hz = 0;
    int distanceKm = -1;     // -1: not known
    int age = 0;             // 30 s periods since it was last heard, 0 to 4
    QString continent;
};

struct Ft8FoxQueued {
    QString call;
    QString report;          // to send: "+05"
    QString grid;
};

// A Hound being worked (FoxQSO).
struct Ft8FoxQso {
    QString grid;
    QString sent;            // the reports
    QString rcvd;            // empty until its R+report arrives
    int calls = 0;           // times the report was sent
    int rr73s = 0;           // times RR73 was sent
    int reportAt = -1;       // the over count when its R+report arrived; -1: it has not
    int rr73At = -1;         // ... when RR73 was last sent
};

struct Ft8FoxSettings {
    // The order of the callers (comboBoxHoundSort).
    enum Sort { Random, Call, Grid, Snr, Distance, Age, Continent };
    QString myCall;
    QString myGrid;
    int maxSignals = 3;      // sbNslots, 1 to 5
    int maxCallers = 12;     // sbNlist
    int sort = Snr;
    bool workedOnlyNow = false;   // cbWorkDupes: a Hound worked on this band is listed only while it is heard
    bool moreCqs = false;    // cbMoreCQs
    bool sendText = false;   // cbSendMsg
    QString text;            // the free text, 13 characters
    QString cq = QStringLiteral("CQ");   // "CQ", "CQ EU", "CQ 3"
};

// A QSO the over completes: RR73 goes out in it.
struct Ft8FoxDone {
    QString call;
    QString grid;
    QString sent;
    QString rcvd;
};

class Ft8FoxSequencer {
public:
    static constexpr int kMaxQueue = 10;      // MAX_HOUNDS_IN_QUEUE
    static constexpr int kMaxCalls = 3;       // m_maxStrikes
    static constexpr int kMaxWait = 3;        // m_maxFoxWait, overs
    static constexpr int kCqEvery = 10;       // m_foxCQtime, overs
    static constexpr int kMaxAge = 4;         // a caller is kept this many 30 s periods

    void setSettings(const Ft8FoxSettings& s);
    // The continent of a call ("EU"); whether it is in the log on this band. Either may be missing.
    void setContinent(std::function<QString(const QString& call)> f) { m_continent = std::move(f); }
    void setWorked(std::function<bool(const QString& call)> f) { m_worked = std::move(f); }

    // Every decode, then the end of its slot (callers not heard for two minutes go).
    void onDecode(const QString& message, int snr, int hz, qint64 slotStartMs);
    void onSlotDone(qint64 slotStartMs);
    // Reset, and a change of band: no callers, no queue, no QSO in progress.
    void reset();

    // The operator. enqueue() says why not, or nothing when the Hound is in the queue now.
    QString enqueue(const QString& call, bool first);
    void moveToFront(const QString& call);
    void remove(const QString& call);
    void giveUp(const QString& call);         // a Hound in progress is called no more

    // The next over's messages, joined by '|'. Empty without My Call.
    QString next() const;
    // The over with `message` has started: the queues move on. What it completes is returned, to be logged.
    QList<Ft8FoxDone> commit(const QString& message);

    QList<Ft8FoxCaller> callers() const;      // as the list shows them
    int callersHeard() const { return int(m_heard.size()); }
    const QList<Ft8FoxQueued>& queue() const { return m_state.queue; }
    const QStringList& inProgress() const { return m_state.inProgress; }
    Ft8FoxQso qso(const QString& call) const { return m_state.qso.value(call); }

    // Why a Fox may not transmit on this dial frequency (MHz): within 3 kHz of an FT8 frequency, or over a WSPR one
    // (mainwindow.cpp:7750-7795). Empty: it may. WSJT-X's loops leave out the last of each list, 70.154 and 28.1246 MHz.
    static QString dialProblem(double dialMhz);

private:
    struct State {
        QMap<QString, Ft8FoxQso> qso;         // by call; kept a while after RR73, in case the Hound asks again
        QStringList inProgress;
        QList<Ft8FoxQueued> queue;
        int over = 0;                         // m_tFoxTx
        int cqOver = 0;                       // m_tFoxTx0
        int sinceCq = 999;                    // m_tFoxTxSinceCQ
    };
    struct Heard {
        Ft8FoxCaller caller;
        qint64 period = 0;                    // slot start / 30 s
        double lot = 0;                       // for the Random order
    };
    QStringList plan(State& s, QList<Ft8FoxDone>* done) const;

    Ft8FoxSettings m_s;
    std::function<QString(const QString&)> m_continent;
    std::function<bool(const QString&)> m_worked;
    State m_state;
    QMap<QString, Heard> m_heard;             // the last call of each
    qint64 m_period = 0;                      // the newest slot's
};

} // namespace AetherSDR

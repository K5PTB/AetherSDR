// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxSequencer.h"

#include "core/MaidenheadLocator.h"
#include "models/Ft8Message.h"
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxEncoder.h"
#include "models/Ft8TxWaveform.h"

#include <QObject>
#include <QRandomGenerator>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <utility>

namespace AetherSDR {

namespace {

// What the message with two calls makes of a report: -30 to +32 in steps of 2 (pack77_01).
QString dualReport(const QString& report)
{
    return QString::asprintf("%+03d", 2 * std::clamp((report.toInt() + 30) / 2, 0, 31) - 30);
}

// The call area of a call, for a CQ to one ("CQ 3"): its last digit but for the first character (14626-14633).
int callArea(const QString& call)
{
    for (qsizetype i = call.size() - 1; i > 0; --i) {
        if (call.at(i).isDigit()) return call.at(i).digitValue();
    }
    return -1;
}

} // namespace

void Ft8FoxSequencer::setSettings(const Ft8FoxSettings& s)
{
    m_s = s;
    m_s.myCall = s.myCall.trimmed().toUpper();
    m_s.maxSignals = std::clamp(s.maxSignals, 1, kFt8FoxMaxSignals);
}

QString Ft8FoxSequencer::dialProblem(double dialMhz)
{
    static constexpr qint64 ft8[] = {1840000,  3573000,  7074000,  10136000, 14074000, 18100000,
                                     21074000, 24915000, 28074000, 50313000, 70154000};
    static constexpr qint64 wspr[] = {1836600,  5364700,  3568600,  7038600,  10138700,
                                      14095600, 18104600, 21094600, 24924600, 28124600};
    const qint64 hz = std::llround(dialMhz * 1.0e6);
    for (qint64 f : ft8) {
        if (std::llabs(hz - f) < 3000) return QObject::tr("A Fox must be 3 kHz or more from %1 MHz").arg(double(f) / 1.0e6, 0, 'f', 3);
    }
    for (qint64 f : wspr) {
        if (hz - f > -3500 && hz - f < 300) return QObject::tr("A Fox may not transmit over the WSPR frequency %1 MHz").arg(double(f) / 1.0e6, 0, 'f', 4);
    }
    return {};
}

// ---------------------------------------------------------------- what is heard

void Ft8FoxSequencer::onDecode(const QString& message, int snr, int hz, qint64 slotStartMs)
{
    QString text = message.trimmed().toUpper();
    text.remove(QLatin1Char('<'));
    text.remove(QLatin1Char('>'));
    const QStringList w = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (m_s.myCall.isEmpty() || w.size() < 2) return;
    // A Hound whose own call leaves no room for mine says "DE PJ4/K1ABC".
    const bool forMe = w.at(0) == m_s.myCall || w.at(0) == ft8BaseCallsign(m_s.myCall)
        || (w.at(0) == QLatin1String("DE") && w.at(1).contains(QLatin1Char('/')));
    if (!forMe) return;
    const QString& call = w.at(1);
    if (!Ft8Message::looksLikeCall(call)) return;

    // "R-05", or "R -05".
    static const QRegularExpression report(QStringLiteral(R"(\AR([-+]\d\d)\z)"));
    if (const auto m = report.match(w.mid(2, 2).join(QString())); m.hasMatch()) {
        for (auto it = m_state.qso.begin(); it != m_state.qso.end(); ++it) {
            if (it.key() != call && ft8BaseCallsign(it.key()) != call && ft8BaseCallsign(call) != it.key()) continue;
            it->rcvd = m.captured(1);
            it->reportAt = m_state.over;
        }
        return;
    }
    // A call, with a grid or without, from above 1000 Hz (decoder.f90:1647-1685).
    if (hz < 1000 || w.size() > 3 || (w.size() == 3 && !Ft8Message::isGrid(w.at(2)))) return;
    Heard h;
    h.caller.call = call;
    h.caller.grid = w.value(2);
    h.caller.snr = snr;
    h.caller.hz = hz;
    double km = 0, bearing = 0;
    if (!h.caller.grid.isEmpty() && MaidenheadLocator::gridDistance(m_s.myGrid, h.caller.grid, km, bearing))
        h.caller.distanceKm = int(std::lround(km));
    if (m_continent) h.caller.continent = m_continent(call);
    h.period = slotStartMs / 30000;
    h.lot = QRandomGenerator::global()->generateDouble();
    m_period = std::max(m_period, h.period);
    m_heard.insert(call, h);
}

void Ft8FoxSequencer::onSlotDone(qint64 slotStartMs)
{
    m_period = std::max(m_period, slotStartMs / 30000);
    m_heard.removeIf([this](const std::pair<const QString&, Heard&>& h) { return m_period - h.second.period > kMaxAge; });
}

void Ft8FoxSequencer::reset()
{
    m_heard.clear();
    m_state.qso.clear();
    m_state.queue.clear();
    m_state.inProgress.clear();
}

QList<Ft8FoxCaller> Ft8FoxSequencer::callers() const
{
    QList<Heard> shown;
    for (const Heard& h : m_heard) {
        const QString& call = h.caller.call;
        if (m_state.qso.contains(call)
            || std::any_of(m_state.queue.cbegin(), m_state.queue.cend(), [&](const Ft8FoxQueued& q) { return q.call == call; }))
            continue;
        if (m_s.workedOnlyNow && h.period != m_period && m_worked && m_worked(call)) continue;
        // A CQ to a continent or a call area is for those only.
        const QString to = m_s.cq.section(QLatin1Char(' '), 1, 1);
        if (to.size() == 2 && h.caller.continent != to) continue;
        if (to.size() == 1 && callArea(call) != to.toInt()) continue;
        shown.append(h);
        shown.last().caller.age = int(m_period - h.period);
    }
    // They are in the order of their calls; stable, so that stays among equals.
    const auto by = [&shown](auto less) { std::stable_sort(shown.begin(), shown.end(), less); };
    switch (m_s.sort) {
    case Ft8FoxSettings::Random: by([](const Heard& a, const Heard& b) { return a.lot < b.lot; }); break;
    case Ft8FoxSettings::Grid:   // none last
        by([](const Heard& a, const Heard& b) {
            return std::pair(a.caller.grid.isEmpty(), a.caller.grid) < std::pair(b.caller.grid.isEmpty(), b.caller.grid);
        });
        break;
    case Ft8FoxSettings::Snr: by([](const Heard& a, const Heard& b) { return a.caller.snr > b.caller.snr; }); break;
    case Ft8FoxSettings::Distance: by([](const Heard& a, const Heard& b) { return a.caller.distanceKm > b.caller.distanceKm; }); break;
    case Ft8FoxSettings::Age: by([](const Heard& a, const Heard& b) { return a.caller.age < b.caller.age; }); break;
    case Ft8FoxSettings::Continent: by([](const Heard& a, const Heard& b) { return a.caller.continent < b.caller.continent; }); break;
    default: break;
    }
    QList<Ft8FoxCaller> out;
    for (const Heard& h : std::as_const(shown)) {
        if (out.size() >= m_s.maxCallers) break;
        out.append(h.caller);
    }
    return out;
}

// ---------------------------------------------------------------- the operator

QString Ft8FoxSequencer::enqueue(const QString& call, bool first)
{
    const QList<Ft8FoxCaller> all = callers();
    const auto it = std::find_if(all.cbegin(), all.cend(), [&](const Ft8FoxCaller& c) { return c.call == call; });
    if (it == all.cend()) return QObject::tr("%1 is not calling now").arg(call);
    if (m_state.queue.size() >= kMaxQueue) return QObject::tr("The queue is full (%1)").arg(kMaxQueue);
    const QString message = QStringLiteral("%1 %2 -05").arg(ft8BaseCallsign(call), ft8BaseCallsign(m_s.myCall));
    if (!Ft8TxEncoder::encode(Ft8Mode::Ft8, message).ok) return QObject::tr("%1 doesn't fit in a Fox's messages").arg(call);
    const Ft8FoxQueued q{it->call, ft8FormatReport(it->snr), it->grid};
    m_state.queue.insert(first ? 0 : m_state.queue.size(), q);
    return {};
}

void Ft8FoxSequencer::moveToFront(const QString& call)
{
    for (qsizetype i = 0; i < m_state.queue.size(); ++i) {
        if (m_state.queue.at(i).call == call) {
            m_state.queue.move(i, 0);
            return;
        }
    }
}

void Ft8FoxSequencer::remove(const QString& call)
{
    m_state.queue.removeIf([&](const Ft8FoxQueued& q) { return q.call == call; });
}

void Ft8FoxSequencer::giveUp(const QString& call)
{
    if (m_state.qso.contains(call)) m_state.qso[call].calls = kMaxCalls + 1;   // 15012
}

// ---------------------------------------------------------------- the over

QString Ft8FoxSequencer::next() const
{
    State copy = m_state;
    return plan(copy, nullptr).join(QLatin1Char('|'));
}

QList<Ft8FoxDone> Ft8FoxSequencer::commit(const QString& message)
{
    State after = m_state;
    QList<Ft8FoxDone> done;
    // Not this Fox's over: a Tune, or one that was planned before the queues changed. Nothing it says is ours to log.
    if (plan(after, &done).join(QLatin1Char('|')) != message) return {};
    m_state = after;
    return done;
}

// foxTxSequencer (14704). The passes over the QSOs are in the order of the calls, as WSJT-X's map has them.
QStringList Ft8FoxSequencer::plan(State& s, QList<Ft8FoxDone>* done) const
{
    if (m_s.myCall.isEmpty()) return {};
    QStringList out;
    const QString myBase = ft8BaseCallsign(m_s.myCall);
    const auto room = [&out, this] { return m_s.maxSignals - int(out.size()); };
    const auto cq = [&] {
        s.sinceCq = -1;
        s.cqOver = s.over;
        out << (m_s.myCall.contains(QLatin1Char('/')) ? QStringLiteral("%1 %2").arg(m_s.cq, m_s.myCall)
                                                      : QStringLiteral("%1 %2 %3").arg(m_s.cq, m_s.myCall, m_s.myGrid.left(4).toUpper()));
    };
    ++s.over;

    if (s.sinceCq >= kCqEvery && m_s.moreCqs) {                     // 14725: a CQ by itself
        cq();
    } else {
        const QString text = m_s.text.simplified().toUpper().left(13).trimmed();
        if (m_s.sendText && !text.isEmpty()) out << text;           // 14741

        // Who gets RR73 (14760-14797): those who asked again long after theirs, those who had none yet, then those who
        // asked again since.
        QStringList rr73;
        const auto pass = [&](auto due) {
            for (auto it = s.qso.begin(); it != s.qso.end() && rr73.size() < room(); ++it) {
                if (it->reportAt < 0 || !due(*it)) continue;
                rr73 << it.key();
                it->rr73At = s.over;
                ++it->rr73s;
            }
        };
        pass([](const Ft8FoxQso& q) { return q.reportAt - q.rr73At > 3; });
        pass([](const Ft8FoxQso& q) { return q.rr73At < 0; });
        pass([](const Ft8FoxQso& q) { return q.rr73At <= q.reportAt; });

        // Who gets a report (14799-14842): those in progress first, then the queue.
        QStringList report;
        for (const QString& call : std::as_const(s.inProgress)) {
            const Ft8FoxQso q = s.qso.value(call);
            if (report.size() < room() && s.qso.contains(call) && q.reportAt < 0 && q.calls < kMaxCalls) report << call;
        }
        while (!s.queue.isEmpty() && report.size() < room()) {
            const Ft8FoxQueued q = s.queue.takeFirst();
            report << q.call;
            s.inProgress << q.call;
            Ft8FoxQso fresh;
            fresh.grid = q.grid;
            fresh.sent = q.report;
            s.qso.insert(q.call, fresh);
        }

        // One signal does both where it can (14844-14893).
        const qsizetype signalCount = std::max(rr73.size(), report.size());
        for (qsizetype i = 0; i < signalCount; ++i) {
            const QString thanks = rr73.value(i), calls = report.value(i);
            if (!calls.isEmpty()) ++s.qso[calls].calls;
            if (!thanks.isEmpty() && !calls.isEmpty()) {
                s.qso[calls].sent = dualReport(s.qso[calls].sent);
                out << QStringLiteral("%1 RR73; %2 <%3> %4").arg(ft8BaseCallsign(thanks), ft8BaseCallsign(calls), m_s.myCall, s.qso[calls].sent);
            } else if (!thanks.isEmpty()) {
                out << QStringLiteral("%1 %2 RR73").arg(ft8BaseCallsign(thanks), myBase);
            } else {
                out << QStringLiteral("%1 %2 %3").arg(ft8BaseCallsign(calls), myBase, s.qso[calls].sent);
            }
            if (!thanks.isEmpty()) {
                const Ft8FoxQso q = s.qso.value(thanks);
                const bool logged = q.rr73s > 1 || (m_worked && m_worked(thanks));   // 14857
                if (done && !logged) done->append({thanks, q.grid, q.sent, q.rcvd});
                s.inProgress.removeAll(thanks);
            }
        }
        // 14895: a signal to spare calls CQ, when there is nothing else to send or every fourth over.
        if (room() > 0 && (signalCount == 0 || (m_s.moreCqs && s.over - s.cqOver >= 4))) cq();
    }
    ++s.sinceCq;

    // 14930-14942: a Hound that doesn't answer, or has its RR73, is let go in the end.
    s.qso.removeIf([&s](const std::pair<const QString&, Ft8FoxQso&>& e) {
        Ft8FoxQso& q = e.second;
        if (q.calls >= kMaxCalls) ++q.calls;
        const bool gone = (q.reportAt > 0 && s.over - q.reportAt > 2 * kMaxWait) || (q.rr73At > 0 && s.over - q.rr73At > kMaxWait)
            || q.calls >= kMaxCalls + kMaxWait || q.rr73s >= kMaxCalls;
        if (gone) s.inProgress.removeAll(e.first);
        return gone;
    });
    return out;
}

} // namespace AetherSDR

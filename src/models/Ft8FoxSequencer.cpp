// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxSequencer.h"

#include "core/MaidenheadLocator.h"
#include "models/Ft8QsoSequencer.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {

QString stripBrackets(QString s)
{
    s.remove(QLatin1Char('<'));
    s.remove(QLatin1Char('>'));
    return s;
}

// isgrid4 (lib/decoder.f90:1613-1619): two letters A-R and two digits (RR73 passes, as there).
bool isGrid4(const QString& s)
{
    static const QRegularExpression re(QStringLiteral("^[A-R]{2}[0-9]{2}$"));
    return re.match(s).hasMatch();
}

} // namespace

QString Ft8FoxPlan::joined() const
{
    QStringList l;
    for (const Ft8FoxSlot& s : overSlots) l.append(s.message);
    return l.join(QLatin1Char('|'));
}

QString Ft8FoxSequencer::baseCall(const QString& call)
{
    return Ft8QsoSequencer::baseCallsign(call);
}

// selectHound (14541-14553): the report is the Hound's SNR, with a sign and two digits.
QString Ft8FoxSequencer::reportText(const QString& snr)
{
    QString t2 = snr;
    if (t2.left(1) != QLatin1String("-") && t2.left(1) != QLatin1String("+")) t2 = QStringLiteral("+") + t2;
    if (t2.size() == 2) t2 = t2.left(1) + QLatin1Char('0') + t2.mid(1, 1);
    return t2;
}

// What pack77_01 sends of a report: 2 * ((n + 30) / 2) - 30, n5 held to 0..31 (-30 .. +32).
QString Ft8FoxSequencer::dualReport(const QString& report)
{
    bool ok = false;
    const int n = report.toInt(&ok);
    if (!ok) return report;
    const int n5 = std::clamp((n + 30) / 2, 0, 31);
    return QString::asprintf("%+03d", 2 * n5 - 30);
}

bool Ft8FoxSequencer::onFtEightFrequency(double dialMhz)
{
    static const qint64 kHz[] = {1840000, 3573000, 7074000, 10136000, 14074000, 18100000, 21074000, 24915000, 28074000, 50313000};
    const qint64 hz = qint64(std::llround(dialMhz * 1.0e6));
    return std::any_of(std::begin(kHz), std::end(kHz), [hz](qint64 f) { return std::llabs(hz - f) < 3000; });
}

QString Ft8FoxSequencer::queueRow(const Ft8HoundQueued& q)
{
    return q.call.leftJustified(12) + q.rpt;
}

QStringList Ft8FoxSequencer::inProgressRows() const
{
    QStringList rows;
    for (const QString& hc : m_state.inProgress) {
        const int ncall = m_state.qso.contains(hc) ? m_state.qso.value(hc).ncall : 0;
        rows.append(hc.leftJustified(13) + QString::number(ncall)
                    + (ncall > kMaxStrikes ? QStringLiteral(" (rx) ") : QStringLiteral(" ")));   // 14698
    }
    return rows;
}

// ---------------------------------------------------------------- what arrives

void Ft8FoxSequencer::apply(const std::function<void(Ft8FoxState&)>& op)
{
    if (m_frozen) m_held.append(op);
    else op(m_state);
}

// foxRxSequencer (14667-14684): "myCall houndCall R+rpt" from a Hound in one of our slots.
void Ft8FoxSequencer::rxReport(Ft8FoxState& s, const QString& houndCall, const QString& rptRcvd) const
{
    if (s.qso.contains(houndCall)) {
        s.qso[houndCall].rcvd = rptRcvd.mid(1);
        s.qso[houndCall].tFoxRrpt = s.tFoxTx;
        return;
    }
    for (const QString& hc : s.qso.keys()) {        // a matching compound call
        if (hc.contains(QLatin1Char('/') + houndCall) || hc.contains(houndCall + QLatin1Char('/'))) {
            s.qso[hc].rcvd = rptRcvd.mid(1);
            s.qso[hc].tFoxRrpt = s.tFoxTx;
        }
    }
}

void Ft8FoxSequencer::onDecode(const QString& messageIn, int snr, int freq, qint64 slotStartMs)
{
    const QString message = messageIn.trimmed().toUpper();
    const QString my = m_s.myCall.toUpper();
    if (my.isEmpty() || message.isEmpty()) return;
    const QString base = baseCall(my);
    const QString padded = QLatin1Char(' ') + message + QLatin1Char(' ');
    const QString clean = stripBrackets(message);
    QStringList w = clean.split(QLatin1Char(' '), Qt::SkipEmptyParts);

    // 6321-6334: a Hound's "R+report" / "R-report" for us.
    if (message.contains(QStringLiteral("R+")) || message.contains(QStringLiteral("R-"))) {
        const bool forUs = padded.contains(QLatin1Char(' ') + my + QLatin1Char(' ')) || padded.contains(QLatin1Char(' ') + base)
            || padded.contains(base + QLatin1Char(' ')) || padded.contains(QStringLiteral(" <") + my + QStringLiteral("> "))
            || padded.contains(QStringLiteral(" DE "));
        if (forUs && w.size() >= 3) {
            QString rpt = w.at(2);
            if (rpt == QLatin1String("R") && w.size() > 3) rpt = w.at(3);
            const QString houndCall = w.at(1);
            apply([this, houndCall, rpt](Ft8FoxState& s) { rxReport(s, houndCall, rpt); });
        }
    }

    // lib/decoder.f90:1647-1685: a call to us from a Hound, with a grid or none, at 1000 Hz or more.
    if (w.size() >= 2 && w.size() <= 3 && freq >= 1000) {
        const QString c1 = w.at(0);
        const QString c2 = w.at(1);
        const QString g2 = w.size() == 3 ? w.at(2) : QString();
        bool b0 = c1 == my;
        if (c1 == QLatin1String("DE") && c2.indexOf(QLatin1Char('/')) >= 1) b0 = true;
        if (c1.size() != my.size() && (c1.contains(my) || my.contains(c1))) b0 = true;
        const bool b1 = w.size() == 3 && isGrid4(g2);
        const bool b2 = w.size() == 2;
        if (b0 && (b1 || b2) && !m_discardThisCycle) {
            Heard h;
            h.call = c2;
            h.grid = b1 ? g2 : QString();
            h.snr = snr;
            h.freq = freq;
            h.n30 = slotStartMs / 30000;
            m_heard.append(h);
        }
    }
}

// houndcallers.txt is rewritten after each decode: entries older than 4 periods of 30 s go (decoder.f90:1160-1189).
void Ft8FoxSequencer::endOfDecodePeriod(qint64 slotStartMs)
{
    m_lastN30 = slotStartMs / 30000;
    if (m_discardThisCycle) {           // 14590: "discard decoded messages until the next cycle"
        m_heard.clear();
        m_discardThisCycle = false;
    }
    m_heard.erase(std::remove_if(m_heard.begin(), m_heard.end(),
                                 [this](const Heard& h) { return std::min<qint64>(99, m_lastN30 - h.n30) > kCallerMaxAge; }),
                  m_heard.end());
    m_callersSeen = int(m_heard.size());
}

int Ft8FoxSequencer::callersCount() const { return m_callersSeen; }

void Ft8FoxSequencer::reset()
{
    m_heard.clear();
    m_discardThisCycle = true;
    m_callersSeen = 0;
    apply([](Ft8FoxState& s) {          // FoxReset (14291): the queues, not the log of what was worked
        s.queue.clear();
        s.qso.clear();
        s.inProgress.clear();
    });
}

bool Ft8FoxSequencer::selectHound(const QString& call, bool top)
{
    if (call.isEmpty()) return false;
    for (const Ft8HoundQueued& q : m_state.queue)
        if (q.call == call) return false;                           // 14522: already enqueued
    for (const QString& p : m_state.inProgress)
        if (p == call) return false;
    if (m_state.queue.size() >= kMaxHoundsInQueue) return false;    // 15021
    const QList<Ft8HoundCaller> all = callers(now());
    const auto it = std::find_if(all.begin(), all.end(), [&](const Ft8HoundCaller& c) { return c.call == call; });
    if (it == all.end()) return false;
    Ft8HoundQueued q;
    q.call = call;
    q.rpt = reportText(QString::number(it->snr));
    q.grid = it->grid.isEmpty() ? QStringLiteral("....") : it->grid;
    apply([q, top](Ft8FoxState& s) {
        if (top) s.queue.prepend(q);
        else s.queue.append(q);
    });
    return true;
}

void Ft8FoxSequencer::removeFromQueue(const QString& call)
{
    apply([call](Ft8FoxState& s) {      // 14994-15001
        s.queue.erase(std::remove_if(s.queue.begin(), s.queue.end(), [&](const Ft8HoundQueued& q) { return q.call == call; }),
                      s.queue.end());
    });
}

void Ft8FoxSequencer::moveToTop(const QString& call)
{
    apply([call](Ft8FoxState& s) {      // 14972-14988
        for (int i = 0; i < s.queue.size(); ++i) {
            if (s.queue.at(i).call == call) {
                const Ft8HoundQueued q = s.queue.takeAt(i);
                s.queue.prepend(q);
                return;
            }
        }
    });
}

void Ft8FoxSequencer::timeOut(const QString& call)
{
    apply([call](Ft8FoxState& s) {      // 15012: "time them out"
        if (s.qso.contains(call)) s.qso[call].ncall = kMaxStrikes + 1;
    });
}

// ---------------------------------------------------------------- the callers list

QList<Ft8HoundCaller> Ft8FoxSequencer::callers(const QDateTime& nowT) const
{
    Q_UNUSED(nowT);
    // houndCallers() (14597-14650): filters, then the latest line of each call, sorted.
    QMap<QString, Ft8HoundCaller> latest;
    for (const Heard& h : m_heard) {
        if (std::any_of(m_state.queue.begin(), m_state.queue.end(), [&](const Ft8HoundQueued& q) { return q.call == h.call; }))
            continue;
        const bool heardNow = h.n30 == m_lastN30;
        if (m_s.workDupes && m_state.loggedByFox.value(h.call).contains(m_s.band) && !heardNow) continue;
        if (m_state.inProgress.contains(h.call) || m_state.qso.contains(h.call)) continue;
        const QString continent = m_continent ? m_continent(h.call) : QString();
        const QString cq = m_s.cq;
        if (cq.size() == 5 && continent != cq.mid(3, 2)) continue;          // a directed CQ: CQ EU
        if (cq.size() == 4) {                                               // CQ 3: the call area
            int area = -1;
            for (int i = int(h.call.size()) - 1; i > 0; --i) {
                const QChar c = h.call.at(i);
                if (c.digitValue() > 0) area = c.digitValue();
                if (c == QLatin1Char('0')) area = 0;
                if (area >= 0) break;
            }
            if (area != cq.mid(3, 1).toInt()) continue;
        }
        Ft8HoundCaller c;
        c.call = h.call;
        c.grid = h.grid;
        c.snr = h.snr;
        c.freq = h.freq;
        double km = 0, bearing = 0;
        c.distKm = h.grid.size() == 4 && MaidenheadLocator::gridDistance(m_s.myGrid.left(6), h.grid, km, bearing)
            ? int(std::lround(km)) : 9999;
        c.age = int(std::min<qint64>(99, m_lastN30 - h.n30));
        c.continent = continent;
        latest[h.call] = c;                                                 // the most recent transmission of each caller
    }
    QList<Ft8HoundCaller> lines;
    for (const Ft8HoundCaller& c : latest) lines.append(c);                // alphabetical, as QMap keys() are
    lines.erase(std::remove_if(lines.begin(), lines.end(), [](const Ft8HoundCaller& c) { return c.snr > kMaxDb; }), lines.end());

    const int isort = std::clamp(m_s.houndSort, 0, 7);
    static const QString abc = QStringLiteral("ABCDEFGHIJKLMNOPQRSTUVWXYZ _");
    static const QString continents = QStringLiteral(" AF AN AS EU NA OC SA UN ");
    const bool reverse = isort >= 3 && isort <= 6;
    QList<Ft8HoundCaller> out;
    if (isort == 0) {                                                       // shuffled (14486-14498)
        const int nn = int(lines.size());
        QList<int> a;
        for (int i = 0; i < nn; ++i) a.append(i);
        for (int i = nn - 1; i > -1; --i) {
            const double r = m_random ? m_random() : 0.5;
            const int j = std::clamp(int((i + 1) * r), 0, i);
            std::swap(a[j], a[i]);
            out.append(lines.at(a.at(i)));
        }
    } else if (isort == 1 || isort == 7) {
        out = lines;                                                        // by call (Score: no external value)
    } else {
        QList<int> keys;
        for (int j = 0; j < lines.size(); ++j) {
            const Ft8HoundCaller& c = lines.at(j);
            int n = j;
            switch (isort) {
            case 2: {
                const QString g = c.grid.isEmpty() ? QStringLiteral("ZZ99") : c.grid;
                const int i1 = int(abc.indexOf(g.mid(0, 1)));
                const int i2 = int(abc.indexOf(g.mid(1, 1)));
                n = 1000 * (100 * (26 * i1 + i2) + g.mid(2, 2).toInt()) + j;
                break;
            }
            case 3: n = 1000 * (c.snr + 100) + j; break;
            case 4: n = 1000 * (c.distKm + 100) + j; break;
            case 5: n = 1000 * ((100 < c.age ? 100 : 100 - c.age) + 100) + j; break;
            case 6:
                n = c.continent.isEmpty() ? j
                                          : 1000 + 1000 * int(continents.indexOf(QLatin1Char(' ') + c.continent + QLatin1Char(' '))) + j;
                break;
            }
            keys.append(n);
        }
        if (reverse) std::sort(keys.begin(), keys.end(), std::greater<int>());
        else std::sort(keys.begin(), keys.end());
        for (int n : keys) out.append(lines.at(n % 1000));                  // k = list[i] % 1000
    }
    const int keep = std::max(0, m_s.nList);
    if (out.size() > keep) out = out.mid(0, keep);
    return out;
}

// ---------------------------------------------------------------- the over

Ft8FoxPlan Ft8FoxSequencer::plan(Ft8FoxState& s, QList<Ft8FoxToLog>* toLog) const
{
    Ft8FoxPlan out;
    const QString my = m_s.myCall.toUpper();
    if (my.isEmpty() || m_s.nSlots < 1) return out;
    out.valid = true;
    const QString baseMy = baseCall(my);
    const int nSlots = std::clamp(m_s.nSlots, 1, 5);
    const QString grid4 = m_s.myGrid.left(4);
    int islot = 0;
    int ncallsSent = 0;
    QStringList list1, list2;

    const auto gen = [&](const QString& fm, const QString& rr73, const QString& rep, bool freeText) {
        Ft8FoxSlot slot;
        slot.message = fm.trimmed();
        slot.rr73Hound = rr73;
        slot.reportHound = rep;
        slot.cq = slot.message.startsWith(QStringLiteral("CQ "));
        slot.freeText = freeText;
        if (slot.cq) s.tFoxTxSinceCQ = -1;                      // 15037
        out.overSlots.append(slot);
    };
    const auto finish = [&]() {
        s.tFoxTxSinceCQ++;                                      // 14928 (after "Transmit:")
        for (const QString& hc : s.qso.keys()) {                // 14930-14942: strike out or time out
            Ft8FoxQso& q = s.qso[hc];
            if (q.ncall >= kMaxStrikes) q.ncall++;
            const bool b1 = (s.tFoxTx - q.tFoxRrpt) > 2 * kMaxFoxWait && q.tFoxRrpt > 0;
            const bool b2 = (s.tFoxTx - q.tFoxTxRR73) > kMaxFoxWait && q.tFoxTxRR73 > 0;
            const bool b3 = q.ncall >= kMaxStrikes + kMaxFoxWait;
            const bool b4 = q.nRR73 >= kMaxStrikes;
            if (b1 || b2 || b3 || b4) {
                s.qso.remove(hc);
                s.inProgress.removeOne(hc);
            }
        }
        return out;
    };

    s.tFoxTx++;                                                 // 14719

    // Is it time for a stand-alone CQ? (14725-14739)
    if (s.tFoxTxSinceCQ >= kCqEvery && m_s.moreCQs) {
        QString fm = m_s.cq + QLatin1Char(' ') + my;
        if (!fm.contains(QLatin1Char('/'))) fm += QLatin1Char(' ') + grid4;
        s.tFoxTx0 = s.tFoxTx;
        ++islot;
        gen(fm, {}, {}, false);
        return finish();
    }
    // The free text message (14741-14747; an empty one is not sent)
    if (m_s.sendFreeText && !m_s.freeText.trimmed().isEmpty() && islot < nSlots) {
        ++islot;
        gen(m_s.freeText.trimmed().toUpper().left(13), {}, {}, true);
    }

    // list1: up to nSlots - islot Hounds to be sent RR73 (14760-14797); each pass in call order.
    const auto addRr73 = [&](const QString& hc) {
        list1 << hc;
        s.qso[hc].tFoxTxRR73 = s.tFoxTx;
        s.qso[hc].nRR73++;
    };
    const auto full1 = [&] { return list1.size() >= nSlots - islot; };
    [&] {
        for (const QString& hc : s.qso.keys()) {                // first priority: a long time since RR73
            if (s.qso[hc].tFoxRrpt < 0) continue;
            if (s.qso[hc].tFoxRrpt - s.qso[hc].tFoxTxRR73 > 3) {
                if (full1()) return;
                addRr73(hc);
            }
        }
        for (const QString& hc : s.qso.keys()) {                // second: RR73 not yet sent
            if (s.qso[hc].tFoxRrpt < 0) continue;
            if (s.qso[hc].tFoxTxRR73 < 0) {
                if (full1()) return;
                addRr73(hc);
            }
        }
        for (const QString& hc : s.qso.keys()) {                // third: R+rpt more recent than the RR73
            if (s.qso[hc].tFoxRrpt < 0) continue;
            if (s.qso[hc].tFoxTxRR73 <= s.qso[hc].tFoxRrpt) {
                if (full1()) return;
                addRr73(hc);
            }
        }
    }();

    // list2: up to nSlots Hounds to be sent a report (14799-14842)
    const int nMax = nSlots;
    [&] {
        for (const QString& hc : s.inProgress) {                // those in progress first
            if (!s.qso.contains(hc)) continue;
            if (s.qso[hc].tFoxRrpt < 0 && s.qso[hc].ncall < kMaxStrikes) {
                if (list2.size() >= nMax - islot) return;
                list2 << hc;
                if (list2.size() == nMax) return;
            }
        }
        while (!s.queue.isEmpty()) {                            // start a QSO with a new Hound
            if (list2.size() == nMax - islot) break;
            const Ft8HoundQueued t = s.queue.takeFirst();
            list2 << t.call;
            s.inProgress.append(t.call);
            Ft8FoxQso q;
            q.grid = t.grid;
            q.sent = t.rpt;
            s.qso[t.call] = q;
        }
    }();

    const int n1 = int(list1.size());
    const int n2 = int(list2.size());
    const int n3 = std::min(std::max(n1, n2), nSlots);
    for (int i = 0; i < n3; ++i) {
        QString hc1, hc2, fm;
        if (i < n1 && i < n2) {
            hc1 = list1.at(i);
            hc2 = list2.at(i);
            s.qso[hc2].ncall++;
            // The dual message carries the report in 2 dB steps (pack77_01: n5 = (n + 30) / 2, 0..31). WSJT-X
            // sends that and logs the unrounded number; the report is made what is sent, so that the log, the
            // later messages and the encoder's check of what goes on the air agree.
            s.qso[hc2].sent = dualReport(s.qso[hc2].sent);
            fm = baseCall(hc1) + QStringLiteral(" RR73; ") + baseCall(hc2) + QStringLiteral(" <") + my
                + QStringLiteral("> ") + s.qso[hc2].sent;
        }
        if (i < n1 && i >= n2) {
            hc1 = list1.at(i);
            fm = baseCall(hc1) + QLatin1Char(' ') + baseMy + QStringLiteral(" RR73");
        }
        if (!hc1.isEmpty() && toLog) {                          // 14852-14879
            Ft8FoxToLog item;
            item.call = hc1;
            item.grid = s.qso[hc1].grid;
            item.sent = s.qso[hc1].sent;
            item.rcvd = s.qso[hc1].rcvd;
            item.band = m_s.band;
            item.dupe = s.loggedByFox.value(hc1).contains(m_s.band + QLatin1Char(' '));
            if (!item.dupe) s.loggedByFox[hc1] += m_s.band + QLatin1Char(' ');
            toLog->append(item);
        }
        if (i < n2 && fm.isEmpty()) {
            hc2 = list2.at(i);
            s.qso[hc2].ncall++;
            fm = baseCall(hc2) + QLatin1Char(' ') + baseMy + QLatin1Char(' ') + s.qso[hc2].sent;
        }
        ++islot;
        ++ncallsSent;
        gen(fm, hc1, hc2, false);
    }

    if (islot < nSlots) {                                       // 14895-14907: a CQ in an otherwise empty slot
        if (ncallsSent == 0 || ((s.tFoxTx - s.tFoxTx0 >= 4) && m_s.moreCQs)) {
            QString fm = m_s.cq + QLatin1Char(' ') + my;
            if (!fm.contains(QLatin1Char('/'))) {
                fm += QLatin1Char(' ') + grid4;
                s.tFoxTx0 = s.tFoxTx;
            }
            ++islot;
            gen(fm, {}, {}, false);
        }
    }
    return finish();
}

Ft8FoxPlan Ft8FoxSequencer::preview() const
{
    Ft8FoxState copy = m_state;
    return plan(copy, nullptr);
}

const Ft8FoxPlan& Ft8FoxSequencer::freeze()
{
    if (!m_frozen) {
        m_planned = m_state;
        m_plannedLog.clear();
        m_plan = plan(m_planned, &m_plannedLog);
        m_frozen = m_plan.valid;
    }
    return m_plan;
}

QList<Ft8FoxToLog> Ft8FoxSequencer::commit()
{
    QList<Ft8FoxToLog> logged;
    if (!m_frozen) return logged;
    m_state = m_planned;
    m_frozen = false;
    const QDateTime t = now();
    for (Ft8FoxToLog item : m_plannedLog) {
        if (!item.dupe) {
            item.simulated = m_simulated && m_simulated(item.call);
            item.added = item.simulated || !m_log || m_log->add(t, item.call, item.grid, item.sent, item.rcvd, item.band);
            if (item.added) m_removals.append({item.call, t.addMSecs(kRemoveAfterMs)});
        }
        logged.append(item);
    }
    m_plannedLog.clear();
    const auto held = m_held;
    m_held.clear();
    for (const auto& op : held) op(m_state);
    return logged;
}

void Ft8FoxSequencer::abandon()
{
    if (!m_frozen) return;
    m_frozen = false;
    m_plannedLog.clear();
    const auto held = m_held;
    m_held.clear();
    for (const auto& op : held) op(m_state);
}

void Ft8FoxSequencer::tick()
{
    const QDateTime t = now();
    for (int i = int(m_removals.size()) - 1; i >= 0; --i) {
        if (t < m_removals.at(i).due) continue;
        const QString call = m_removals.at(i).call;
        m_removals.removeAt(i);
        apply([call](Ft8FoxState& s) { s.inProgress.removeOne(call); });
    }
}

} // namespace AetherSDR

#include "models/Ft8FoxSequencer.h"
#include "models/Ft8TxEncoder.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QTimeZone>

#include <cstdio>

// The Fox's queues and slots (sprint item 15), pure: Hounds heard, queued, called, answered, RR73'd and logged,
// against WSJT-X 3.0.2's mainwindow.cpp:14573-15030 (houndCallers, sortHoundCalls, selectHound, foxRxSequencer,
// foxTxSequencer, doubleClickOnFoxQueue, doubleClickOnFoxInProgress, FoxReset) and lib/decoder.f90:1626-1700 (who
// counts as a caller). Where ft8code is built, every message a Fox makes is packed with it. Nothing here touches a radio.

namespace {

using namespace AetherSDR;

int g_failed = 0;

#define CHECK(cond, what)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "ft8_fox_sequencer_test: %s:%d: %s\n", __func__, __LINE__, what); \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

#define CHECK_TEXT(got, want)                                                   \
    do {                                                                        \
        if ((got) != QString(want)) {                                           \
            std::fprintf(stderr, "ft8_fox_sequencer_test: %s:%d: got \"%s\" want \"%s\"\n", \
                         __func__, __LINE__, qPrintable(got), want);            \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

const qint64 kSlot0 = 1796000000000LL / 30000 * 30000;     // a slot start (ms), on a 30 s boundary

struct Rig {
    Ft8FoxSequencer fox;
    Ft8FoxLog log;
    QDateTime clock = QDateTime::fromMSecsSinceEpoch(kSlot0 + 14000, QTimeZone::utc());
    qint64 slot = kSlot0;

    explicit Rig(const QString& call = QStringLiteral("KH1/KH7Z"), int nSlots = 3)
    {
        Ft8FoxSettings s;
        s.myCall = call;
        s.myGrid = QStringLiteral("BL01");
        s.nSlots = nSlots;
        s.band = QStringLiteral("20m");
        fox.setSettings(s);
        fox.setClock([this] { return clock; });
        fox.setLog(&log);
        fox.setContinent([](const QString& c) { return c.startsWith(QLatin1Char('W')) || c.startsWith(QLatin1Char('N')) ? QStringLiteral("NA") : QStringLiteral("EU"); });
    }
    // Hounds call in the slot after the Fox's: slot + 15 s, then the period ends.
    void hear(const QString& msg, int snr, int hz) { fox.onDecode(msg, snr, hz, slot + 15000); }
    void endPeriod() { fox.endOfDecodePeriod(slot + 15000); slot += 30000; }
    // One over: freeze, commit.
    QList<Ft8FoxToLog> over(QStringList* messages = nullptr)
    {
        const Ft8FoxPlan& p = fox.freeze();
        if (messages) {
            messages->clear();
            for (const auto& s : p.overSlots) messages->append(s.message);
        }
        const auto logged = fox.commit();
        clock = clock.addSecs(30);
        return logged;
    }
};

void testCallers()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z N5J"), -3, 1700);                // no grid: also a caller
    r.hear(QStringLiteral("KH1/KH7Z K1ABC FN42"), -15, 900);          // below 1000 Hz: not heard
    r.hear(QStringLiteral("CQ W1AW FN31"), -5, 1500);                  // not to us
    r.hear(QStringLiteral("KH1/KH7Z W1AW -05"), -5, 1500);             // a report, not a call
    r.hear(QStringLiteral("DE W6XX/P"), -5, 1500);                    // a Hound with a compound call calls "DE call"
    r.endPeriod();
    const auto list = r.fox.callers(r.clock);
    CHECK(list.size() == 3, "three callers: with a grid, without, and \"DE call\"");
    CHECK_TEXT(list.at(0).call, "N5J");                              // the default sort is S/N, strongest first
    CHECK_TEXT(list.at(1).call, "W6XX/P");
    CHECK_TEXT(list.at(2).call, "W9XYZ");
    CHECK(list.at(0).grid.isEmpty() && list.at(2).grid == QLatin1String("EM10"), "the grids");
    CHECK(list.at(2).freq == 1200 && list.at(2).snr == -8 && list.at(2).age == 0, "freq, SNR and age");
    CHECK(list.at(2).distKm > 1000 && list.at(2).distKm < 12000, "the distance from BL01");
    CHECK_TEXT(list.at(2).continent, "NA");
    // a call heard again keeps its latest line
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), 2, 1250);
    r.endPeriod();
    const auto again = r.fox.callers(r.clock);
    CHECK(again.size() == 3 && again.at(0).call == QLatin1String("W9XYZ") && again.at(0).snr == 2, "the latest line of a call");
    // callers go after 2 minutes (4 periods of 30 s)
    for (int i = 0; i < 5; ++i) r.endPeriod();
    CHECK(r.fox.callers(r.clock).isEmpty(), "gone after 5 periods");
}

void testSorts()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z K1ABC FN42"), 4, 1800);
    r.hear(QStringLiteral("KH1/KH7Z G4DEF IO91"), -20, 1300);
    r.endPeriod();
    auto setSort = [&](int n) {
        Ft8FoxSettings s = r.fox.settings();
        s.houndSort = n;
        r.fox.setSettings(s);
        QStringList calls;
        for (const auto& c : r.fox.callers(r.clock)) calls.append(c.call);
        return calls.join(QLatin1Char(' '));
    };
    CHECK_TEXT(setSort(1), "G4DEF K1ABC W9XYZ");        // call
    CHECK_TEXT(setSort(2), "W9XYZ K1ABC G4DEF");        // grid: EM10, FN42, IO91
    CHECK_TEXT(setSort(3), "K1ABC W9XYZ G4DEF");        // S/N, strongest first
    CHECK_TEXT(setSort(4), "G4DEF K1ABC W9XYZ");        // distance, farthest first (from the South Pacific)
}

// Hounds queued, called in slots, answered, RR73'd (the dual message pairs an RR73 with a new report).
void testDual()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z N5J EM13"), 4, 1300);
    r.hear(QStringLiteral("KH1/KH7Z K1ABC FN42"), -12, 1400);
    r.hear(QStringLiteral("KH1/KH7Z G4DEF IO91"), -3, 1500);
    r.endPeriod();
    CHECK(r.fox.selectHound(QStringLiteral("W9XYZ")) && r.fox.selectHound(QStringLiteral("N5J"))
              && r.fox.selectHound(QStringLiteral("K1ABC")) && r.fox.selectHound(QStringLiteral("G4DEF")),
          "four Hounds queued");
    CHECK(!r.fox.selectHound(QStringLiteral("N5J")), "a Hound already queued is refused");
    CHECK_TEXT(Ft8FoxSequencer::queueRow(r.fox.state().queue.at(0)).trimmed(), "W9XYZ       -08");
    CHECK_TEXT(r.fox.state().queue.at(1).rpt, "+04");
    CHECK_TEXT(r.fox.state().queue.at(3).rpt, "-03");

    QStringList m;
    auto logged = r.over(&m);
    CHECK(m.size() == 3, "three slots");
    CHECK_TEXT(m.at(0), "W9XYZ KH7Z -08");
    CHECK_TEXT(m.at(1), "N5J KH7Z +04");
    CHECK_TEXT(m.at(2), "K1ABC KH7Z -12");
    CHECK(logged.isEmpty(), "nothing to log yet");
    CHECK(r.fox.state().queue.size() == 1 && r.fox.state().inProgress.size() == 3, "one left in the queue, three in progress");
    CHECK(r.fox.state().qso.value(QStringLiteral("N5J")).ncall == 1, "counted once");

    r.hear(QStringLiteral("<KH1/KH7Z> W9XYZ R-09"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z N5J R+02"), 4, 1300);
    r.endPeriod();
    CHECK_TEXT(r.fox.state().qso.value(QStringLiteral("W9XYZ")).rcvd, "-09");
    CHECK(r.fox.state().qso.value(QStringLiteral("N5J")).tFoxRrpt == r.fox.txCycles(), "the cycle it arrived in");
    CHECK(r.fox.state().qso.value(QStringLiteral("K1ABC")).tFoxRrpt < 0, "no reply from K1ABC");

    logged = r.over(&m);
    CHECK(m.size() == 2, "two slots");
    CHECK_TEXT(m.at(0), "N5J RR73; K1ABC <KH1/KH7Z> -12");
    CHECK_TEXT(m.at(1), "W9XYZ RR73; G4DEF <KH1/KH7Z> -04");      // -03 goes out as -04: the dual message's 2 dB steps
    CHECK_TEXT(r.fox.state().qso.value(QStringLiteral("G4DEF")).sent, "-04");
    CHECK(logged.size() == 2 && logged.at(0).call == QLatin1String("N5J") && logged.at(1).call == QLatin1String("W9XYZ"),
          "N5J and W9XYZ are logged");
    CHECK(Ft8FoxSequencer::dualReport(QStringLiteral("-31")) == QLatin1String("-30")
              && Ft8FoxSequencer::dualReport(QStringLiteral("+49")) == QLatin1String("+32")
              && Ft8FoxSequencer::dualReport(QStringLiteral("+05")) == QLatin1String("+04")
              && Ft8FoxSequencer::dualReport(QStringLiteral("-08")) == QLatin1String("-08"),
          "the report in 2 dB steps, -30 to +32");
}

void testOvers2()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z N5J EM13"), 4, 1300);
    r.endPeriod();
    r.fox.selectHound(QStringLiteral("W9XYZ"));
    r.fox.selectHound(QStringLiteral("N5J"));
    QStringList m;
    r.over(&m);
    CHECK(m.size() == 2 && m.at(0) == QLatin1String("W9XYZ KH7Z -08") && m.at(1) == QLatin1String("N5J KH7Z +04"),
          "two Hounds, two slots");
    r.hear(QStringLiteral("<KH1/KH7Z> W9XYZ R-09"), -8, 1200);
    r.hear(QStringLiteral("<KH1/KH7Z> N5J R+02"), 4, 1300);
    r.endPeriod();
    r.fox.freeze();
    QStringList sent;
    for (const auto& sl : r.fox.freeze().overSlots) sent.append(sl.message);
    m = sent;
    auto logged = r.fox.commit();
    // RR73 to both, one slot each (no new Hound to pair with): the standard message with the base call
    CHECK(m.size() == 2, "two slots");
    CHECK_TEXT(m.at(0), "N5J KH7Z RR73");
    CHECK_TEXT(m.at(1), "W9XYZ KH7Z RR73");
    CHECK(logged.size() == 2 && logged.at(0).added && logged.at(1).added, "both logged");
    CHECK_TEXT(logged.at(0).call, "N5J");
    CHECK_TEXT(logged.at(0).rcvd, "+02");
    CHECK_TEXT(logged.at(1).rcvd, "-09");
    CHECK_TEXT(logged.at(1).sent, "-08");
    CHECK(r.log.count() == 2 && r.log.dupe(QStringLiteral("W9XYZ"), QStringLiteral("20m")), "the Fox log has both");
    // The In Progress rows of the logged Hounds go after 13 s.
    CHECK(r.fox.state().inProgress.size() == 2, "still in progress");
    r.clock = r.clock.addSecs(12);
    r.fox.tick();
    CHECK(r.fox.state().inProgress.size() == 2, "not before 13 s");
    r.clock = r.clock.addSecs(2);
    r.fox.tick();
    CHECK(r.fox.state().inProgress.isEmpty(), "gone after 13 s");
    // A Hound worked again on this band is noted, not logged twice.
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.endPeriod();
    r.fox.selectHound(QStringLiteral("W9XYZ"));
    r.over(&m);
    r.hear(QStringLiteral("<KH1/KH7Z> W9XYZ R-09"), -8, 1200);
    r.endPeriod();
    logged = r.over(&m);
    CHECK(logged.size() == 1 && logged.at(0).dupe && !logged.at(0).added && r.log.count() == 2, "a dupe is not logged again");
}

// The plan is frozen until the over starts; what arrives meanwhile waits; a plan dropped changes nothing.
void testFreeze()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z N5J EM13"), 4, 1300);
    r.endPeriod();
    r.fox.selectHound(QStringLiteral("W9XYZ"));
    const Ft8FoxPlan& p = r.fox.freeze();
    CHECK(p.overSlots.size() == 1 && p.overSlots.at(0).message == QLatin1String("W9XYZ KH7Z -08"), "W9XYZ is planned");
    CHECK(r.fox.state().queue.size() == 1 && r.fox.state().inProgress.isEmpty(), "the state has not moved");
    CHECK(r.fox.freeze().overSlots.size() == 1, "the same plan comes back");
    // The operator queues another while frozen: it waits.
    r.fox.selectHound(QStringLiteral("N5J"));
    CHECK(r.fox.state().queue.size() == 1, "held while frozen");
    r.fox.abandon();                                  // Halt before the slot
    CHECK(r.fox.state().queue.size() == 2 && r.fox.state().inProgress.isEmpty() && r.fox.state().tFoxTx == 0,
          "an abandoned plan changed nothing, and the held edit was made");
    const Ft8FoxPlan& q = r.fox.freeze();
    CHECK(q.overSlots.size() == 2, "both are planned now");
    CHECK(r.log.count() == 0, "nothing logged by planning");
    r.hear(QStringLiteral("<KH1/KH7Z> W9XYZ R-05"), -8, 1200);   // arrives while frozen
    r.fox.commit();
    CHECK_TEXT(r.fox.state().qso.value(QStringLiteral("W9XYZ")).rcvd, "-05");
    CHECK(r.fox.state().qso.value(QStringLiteral("W9XYZ")).tFoxRrpt == 1, "applied after the commit, in the next cycle's count");
}

// A Hound that never answers is called three times, then dropped; a time-out by the operator drops it at once.
void testStrikes()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.endPeriod();
    r.fox.selectHound(QStringLiteral("W9XYZ"));
    QStringList m;
    for (int i = 0; i < 3; ++i) {
        r.over(&m);
        CHECK(m.at(0) == QLatin1String("W9XYZ KH7Z -08"), "called again");
    }
    r.over(&m);   // 3 strikes: the report is not repeated; a CQ fills the slot
    CHECK(m.size() == 1 && m.at(0).startsWith(QLatin1String("CQ KH1/KH7Z")), "after three calls it is not called again");
    for (int i = 0; i < 5; ++i) r.over(&m);
    CHECK(r.fox.state().qso.isEmpty() && r.fox.state().inProgress.isEmpty(), "dropped after the wait");

    Rig s;
    s.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    s.endPeriod();
    s.fox.selectHound(QStringLiteral("W9XYZ"));
    s.over(&m);
    s.fox.timeOut(QStringLiteral("W9XYZ"));
    s.over(&m);
    CHECK(m.at(0).startsWith(QLatin1String("CQ ")), "timed out by the operator: not called");
}

void testCqAndFreeText()
{
    Rig r(QStringLiteral("K5PTB"), 2);
    QStringList m;
    r.over(&m);
    CHECK(m.size() == 1 && m.at(0) == QLatin1String("CQ K5PTB BL01"), "nobody queued: a CQ with the grid");
    Ft8FoxSettings s = r.fox.settings();
    s.sendFreeText = true;
    s.freeText = QStringLiteral("73 from KH7Z");
    s.cq = QStringLiteral("CQ NA");
    r.fox.setSettings(s);
    r.over(&m);
    CHECK(m.size() == 2 && m.at(0) == QLatin1String("73 FROM KH7Z") && m.at(1) == QLatin1String("CQ NA K5PTB BL01"),
          "the free text first, a directed CQ in the slot left");
    // "More CQs": a CQ at least every 10 overs, and every 4th over alongside Hounds
    Rig q(QStringLiteral("K5PTB"), 3);
    s = q.fox.settings();
    s.moreCQs = true;
    q.fox.setSettings(s);
    int cqs = 0;
    for (int i = 0; i < 12; ++i) {
        q.over(&m);
        cqs += m.at(0).startsWith(QLatin1String("CQ "));
    }
    CHECK(cqs == 12, "with nobody calling every over is a CQ");
}

void testCallerFilters()
{
    Rig r;
    r.hear(QStringLiteral("KH1/KH7Z W9XYZ EM10"), -8, 1200);
    r.hear(QStringLiteral("KH1/KH7Z G4DEF IO91"), -3, 1500);
    r.endPeriod();
    Ft8FoxSettings s = r.fox.settings();
    s.cq = QStringLiteral("CQ EU");
    r.fox.setSettings(s);
    auto l = r.fox.callers(r.clock);
    CHECK(l.size() == 1 && l.at(0).call == QLatin1String("G4DEF"), "CQ EU: only the Europeans (the continent lookup)");
    s.cq = QStringLiteral("CQ 9");
    r.fox.setSettings(s);
    l = r.fox.callers(r.clock);
    CHECK(l.size() == 1 && l.at(0).call == QLatin1String("W9XYZ"), "CQ 9: only the call area 9");
    s.cq = QStringLiteral("CQ");
    r.fox.setSettings(s);
    r.fox.selectHound(QStringLiteral("W9XYZ"));
    CHECK(r.fox.callers(r.clock).size() == 1, "a queued Hound leaves the list");
    // the queue's own limit
    Rig q;
    for (int i = 0; i < 12; ++i) q.hear(QStringLiteral("KH1/KH7Z W%1AA EM10").arg(i), -5, 1200);
    q.endPeriod();
    int accepted = 0;
    for (int i = 0; i < 12; ++i) accepted += q.fox.selectHound(QStringLiteral("W%1AA").arg(i));
    CHECK(accepted == 10, "ten in the queue at most");
    q.fox.removeFromQueue(QStringLiteral("W3AA"));
    q.fox.moveToTop(QStringLiteral("W5AA"));
    CHECK(q.fox.state().queue.size() == 9 && q.fox.state().queue.at(0).call == QLatin1String("W5AA"), "delete and Alt: to the top");
    q.fox.reset();
    CHECK(q.fox.state().queue.isEmpty() && q.fox.callers(q.clock).isEmpty(), "Reset empties the queue and the list");
}

void testFoxLog()
{
    Ft8FoxLog log;
    const QDateTime now = QDateTime::fromSecsSinceEpoch(1796000000, QTimeZone::utc());
    CHECK(log.rate(now) == QLatin1String("Last 10: 0, Last 100: 0, Last 60m: 0"), "empty");
    for (int i = 0; i < 12; ++i)
        CHECK(log.add(now.addSecs(-3000 + i * 60), QStringLiteral("W%1AA").arg(i), QStringLiteral("EM10"), QStringLiteral("-08"),
                      QStringLiteral("-05"), QStringLiteral("20m")), "added");
    CHECK(!log.add(now, QStringLiteral("W3AA"), {}, {}, {}, QStringLiteral("20m")), "the same call on the same band is refused");
    CHECK(log.add(now, QStringLiteral("W3AA"), {}, {}, {}, QStringLiteral("40m")), "on another band it is not");
    // the last 10 are W3..W11 plus the 40m W3AA: the oldest of them is 9 * 60 s + ... before the newest
    CHECK(log.rate60m(now) == 13, "all in the last hour");
    CHECK(log.rateLastN(100, now) > 13.0 * 3600.0 / 3100.0 - 0.5 && log.rateLastN(100, now) < 13.0 * 3600.0 / 3000.0 + 0.5,
          "the rate over all 13 is 13 per (now - first)");
    const QByteArray adif = log.exportAdif(QStringLiteral("KH1/KH7Z"), QStringLiteral("BL01"), QString());
    CHECK(adif.startsWith("WSJT-X FT8 DXpedition Mode Fox Log\n<eoh>\n<band:3>20m <mode:3>FT8 <qso_date:8>"), "the ADIF header and first fields");
    CHECK(adif.contains("<call:4>W0AA <gridsquare:4>EM10 <rst_sent:3>-08 <rst_rcvd:3>-05 <station_callsign:8>KH1/KH7Z"),
          "the QSO fields");
    log.reset();
    CHECK(log.count() == 0, "reset");
}

// Every message a Fox makes packs as WSJT-X's own ft8code reads it (the dual message is i3 0, n3 1).
// A part needing an installed WSJT-X (jt9, ft8code) skipped and nothing failed: exit 77, which ctest reports as skipped
// (RFC #8044); a failure anywhere still exits 1.
bool g_skippedWsjtx = false;

void testPacking()
{
    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    if (!QFileInfo(dir + "/ft8code").isExecutable()) {
        std::printf("SKIP: ft8code not in %s; the Fox messages were not packed\n", qPrintable(dir));
        g_skippedWsjtx = true;
        return;
    }
    for (const QString& msg : {QStringLiteral("N5J RR73; G4DEF <KH1/KH7Z> -04"), QStringLiteral("W9XYZ KH7Z RR73"),
                               QStringLiteral("W9XYZ KH7Z -08"), QStringLiteral("CQ KH1/KH7Z"), QStringLiteral("CQ NA K5PTB BL01"),
                               QStringLiteral("73 FROM KH7Z")}) {
        const Ft8TxEncoding e = Ft8TxEncoder::encode(QStringLiteral("FT8"), msg, dir);
        if (!e.ok || e.tones.size() != 79) {
            std::fprintf(stderr, "ft8_fox_sequencer_test: ft8code refused \"%s\": %s\n", qPrintable(msg), qPrintable(e.error));
            ++g_failed;
            return;
        }
        if (msg.contains(QLatin1String("RR73;")) && !(e.i3 == 0 && e.n3 == 1)) {
            std::fprintf(stderr, "ft8_fox_sequencer_test: \"%s\" is i3.n3 %d.%d, not 0.1\n", qPrintable(msg), e.i3, e.n3);
            ++g_failed;
            return;
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testCallers();
    testSorts();
    testDual();
    testOvers2();
    testFreeze();
    testStrikes();
    testCqAndFreeText();
    testCallerFilters();
    testFoxLog();
    testPacking();
    if (g_failed != 0) {
        std::fprintf(stderr, "ft8_fox_sequencer_test: %d failed\n", g_failed);
        return 1;
    }
    std::puts(g_skippedWsjtx ? "ft8_fox_sequencer_test: ok, WSJT-X part skipped" : "ft8_fox_sequencer_test: ok");
    return g_skippedWsjtx ? 77 : 0;
}

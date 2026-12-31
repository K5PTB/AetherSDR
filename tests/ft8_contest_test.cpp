// The contests of the FT8/FT4 tool: the rules and messages against WSJT-X 3.0.2 (worked out by hand from the lines
// Ft8Contest.h cites), a QSO in each contest between two stations, and the contest log with its Cabrillo export.
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Contest.h"
#include "models/Ft8Log.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxEncoder.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>

#include <cstdio>

using namespace AetherSDR;
using Op = Ft8SpecOp;

namespace {

int failures = 0;
void check(bool ok, const QString& what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", qPrintable(what));
    if (!ok) { ++failures; }
}
void same(const QString& got, const QString& want, const QString& what)
{
    check(got == want, got == want ? what : QStringLiteral("%1: got \"%2\", want \"%3\"").arg(what, got, want));
}

Ft8ToolConfig::Contest contestOf(Op op, const QString& fieldDay = {}, const QString& rtty = {})
{
    Ft8ToolConfig::Contest c;
    c.enabled = op != Op::None;
    c.selected = int(op);
    c.fieldDayExchange = fieldDay;
    c.rttyExchange = rtty;
    return c;
}

void rules()
{
    check(Ft8Contest::activity(contestOf(Op::NaVhf)) == Op::NaVhf, "the chosen contest is on");
    Ft8ToolConfig::Contest off = contestOf(Op::NaVhf);
    off.enabled = false;
    check(Ft8Contest::activity(off) == Op::None, "...and off with the box");
    for (int id : {0, 6, 7, 9, 10, -1}) {
        check(Ft8Contest::fromId(id) == Op::None, QStringLiteral("id %1 is no contest here").arg(id));
    }
    check(Ft8Contest::fromId(8) == Op::ArrlDigi && Ft8Contest::all().size() == 6, "ARRL Digi has WSJT-X's id, 8");
    int nexp = 0;
    for (Op op : {Op::None, Op::NaVhf, Op::EuVhf, Op::FieldDay, Op::Rtty, Op::WwDigi, Op::ArrlDigi}) { nexp = nexp * 10 + Ft8Contest::nexpDecode(op); }
    check(nexp == 123411, "jt9 is told which exchange to try");
    check(Ft8Contest::startsWithTx2(Op::NaVhf) && !Ft8Contest::startsWithTx2(Op::EuVhf) && !Ft8Contest::startsWithTx2(Op::None),
          "every contest but EU VHF starts with Tx2");
    check(Ft8Contest::usesSerial(Op::EuVhf, {}) && Ft8Contest::usesSerial(Op::Rtty, QStringLiteral("DX"))
              && Ft8Contest::usesSerial(Op::Rtty, QStringLiteral("#")) && !Ft8Contest::usesSerial(Op::Rtty, QStringLiteral("NJ"))
              && !Ft8Contest::usesSerial(Op::NaVhf, QStringLiteral("DX")),
          "a serial number: EU VHF, and FT Roundup with DX");
    for (const char* good : {"6A SNJ", "12b dx", "32FWI", "1D EMA"}) { check(Ft8Contest::validFieldDayExchange(QLatin1String(good)), QStringLiteral("Field Day: %1").arg(QLatin1String(good))); }
    for (const char* bad : {"33A SNJ", "0A SNJ", "6G SNJ", "6A", "6A XYZ", ""}) { check(!Ft8Contest::validFieldDayExchange(QLatin1String(bad)), QStringLiteral("Field Day refuses \"%1\"").arg(QLatin1String(bad))); }
    for (const char* good : {"NJ", "dx", "0001", "0100", "0105", "7999", "X05", "NWT"}) { check(Ft8Contest::validRttyExchange(QLatin1String(good)), QStringLiteral("FT Roundup: %1").arg(QLatin1String(good))); }
    for (const char* bad : {"0000", "8000", "X00", "ZZ", "105", ""}) { check(!Ft8Contest::validRttyExchange(QLatin1String(bad)), QStringLiteral("FT Roundup refuses \"%1\"").arg(QLatin1String(bad))); }
    same(Ft8Contest::normalizeFieldDayExchange(QStringLiteral("6asnj")), QStringLiteral("6A SNJ"), "a Field Day exchange gets its space and its capitals");

    // The comments (logqso.cpp:296-349).
    Ft8ToolConfig::Logging l;
    Ft8ToolConfig::Contest c = contestOf(Op::FieldDay);
    const QString typed = QStringLiteral("typed");
    same(Ft8Contest::commentsFor(Op::FieldDay, c, l, typed), typed, "comments: left alone with the option off");
    l.contestInComments = true;
    same(Ft8Contest::commentsFor(Op::FieldDay, c, l, typed), QStringLiteral("ARRL Field Day"), "comments: the contest");
    c.individualContestName = true;
    c.contestName = QStringLiteral("SPRT");
    same(Ft8Contest::commentsFor(Op::FieldDay, c, l, typed), QStringLiteral("SPRT Contest"), "comments: its own name");
    l.reportInComments = true;
    same(Ft8Contest::commentsFor(Op::FieldDay, c, l, typed), typed, "comments: the reports come first");
}

struct Row {
    const char* name;
    Op op;
    const char* fieldDay;
    const char* rtty;
    int serial;
    int report;
    const char* tx2;
    const char* tx3;
    const char* cq;
};

void messages()
{
    const Row rows[] = {
        {"NA VHF", Op::NaVhf, "", "", 1, -12, "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "CQ TEST K5PTB EM13"},
        {"WW Digi", Op::WwDigi, "", "", 1, -12, "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "CQ WW K5PTB EM13"},
        {"ARRL Digi", Op::ArrlDigi, "", "", 1, -12, "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "CQ TEST K5PTB EM13"},
        {"Field Day", Op::FieldDay, "6A SNJ", "", 1, -12, "W9XYZ K5PTB 6A SNJ", "W9XYZ K5PTB R 6A SNJ", "CQ FD K5PTB EM13"},
        {"FT Roundup, a state", Op::Rtty, "", "NJ", 9, -12, "W9XYZ K5PTB 549 NJ", "W9XYZ K5PTB R 549 NJ", "CQ RU K5PTB EM13"},
        {"FT Roundup, DX", Op::Rtty, "", "DX", 7, 3, "W9XYZ K5PTB 569 0007", "W9XYZ K5PTB R 569 0007", "CQ RU K5PTB EM13"},
        {"EU VHF", Op::EuVhf, "", "", 1, -12, "<W9XYZ> <K5PTB> 540001 EM13KL", "<W9XYZ> <K5PTB> R 540001 EM13KL", "CQ TEST K5PTB EM13"},
        {"EU VHF, strong", Op::EuVhf, "", "", 42, 20, "<W9XYZ> <K5PTB> 590042 EM13KL", "<W9XYZ> <K5PTB> R 590042 EM13KL", "CQ TEST K5PTB EM13"},
        {"EU VHF, weak", Op::EuVhf, "", "", 2047, -30, "<W9XYZ> <K5PTB> 522047 EM13KL", "<W9XYZ> <K5PTB> R 522047 EM13KL", "CQ TEST K5PTB EM13"},
        {"no contest", Op::None, "6A SNJ", "NJ", 5, -12, "W9XYZ K5PTB -12", "W9XYZ K5PTB R-12", "CQ K5PTB EM13"},
    };
    for (const Row& r : rows) {
        Ft8StdMsgInput in;
        in.myCall = QStringLiteral("K5PTB");
        in.myGrid = QStringLiteral("EM13KL");
        in.dxCall = QStringLiteral("W9XYZ");
        in.report = r.report;
        in.sendRR73 = in.unconditional = true;
        in.contest = r.op;
        in.fieldDayExchange = QLatin1String(r.fieldDay);
        in.rttyExchange = QLatin1String(r.rtty);
        in.serial = r.serial;
        const Ft8StdMsgs g = ft8GenStdMsgs(in);
        const QString name = QLatin1String(r.name);
        const QString want[6] = {QStringLiteral("W9XYZ K5PTB EM13"), QLatin1String(r.tx2), QLatin1String(r.tx3),
                                 QStringLiteral("W9XYZ K5PTB RR73"), QStringLiteral("W9XYZ K5PTB 73"), QLatin1String(r.cq)};
        for (int i = 0; i < 6; ++i) {
            same(g.tx[i], want[i], QStringLiteral("%1, Tx%2").arg(name).arg(i + 1));
            const Ft8TxEncoding e = Ft8TxEncoder::encode(Ft8Mode::Ft8, g.tx[i]);
            check(e.ok, QStringLiteral("...is sent as written %1").arg(e.error));
        }
    }
    Ft8StdMsgInput in;
    in.myCall = QStringLiteral("K5PTB");
    in.myGrid = QStringLiteral("EM13");
    in.contest = Op::NaVhf;
    in.cqType = QStringLiteral("CQ DX");
    same(ft8GenStdMsgs(in).tx[5], QStringLiteral("CQ TEST K5PTB EM13"), "the contest's word replaces CQ DX");
    in.cqName = QStringLiteral("SPRT");
    same(ft8GenStdMsgs(in).tx[5], QStringLiteral("CQ SPRT K5PTB EM13"), "...and its own name that");
    in.myCall = QStringLiteral("PJ4/K5PTB");
    in.cqType = QStringLiteral("CQ");
    same(ft8GenStdMsgs(in).tx[5], QStringLiteral("CQ PJ4/K5PTB"), "a compound call has no room for it");
    in.myCall = QStringLiteral("K5PTB");
    in.dxCall = QStringLiteral("W9XYZ");
    in.contest = Op::EuVhf;
    check(!Ft8TxEncoder::encode(Ft8Mode::Ft8, ft8GenStdMsgs(in).tx[1]).ok, "an EU VHF exchange with a 4-character grid is not sent");
}

Ft8SeqDecode dec(const QString& message, int hz = 1500, qint64 slot = 45)
{
    Ft8SeqDecode d;
    d.message = message;
    d.snr = -8;
    d.hz = hz;
    d.slotSeconds = slot;
    return d;
}

struct Station {
    Ft8QsoGen gen;
    Ft8QsoSequencer seq;
    QDateTime clock = QDateTime(QDate(2026, 12, 10), QTime(12, 3, 17), QTimeZone::utc());
    Ft8ToolConfig::Contest contest;
    std::optional<Ft8QsoComplete> logged;

    Station(const char* call, const char* grid, const Ft8ToolConfig::Contest& c, bool answers, bool ft4 = false, int serial = 1) : contest(c)
    {
        const Op op = Ft8Contest::activity(c);
        gen.setStation(QLatin1String(call), QLatin1String(grid));
        gen.setContest(c);
        gen.setSerial(serial, true);
        gen.setTx1Enabled(!Ft8Contest::startsWithTx2(op));
        Ft8SeqSettings s;
        s.myCall = QLatin1String(call);
        s.myGrid = QLatin1String(grid);
        s.autoSeq = s.sendRR73 = true;
        s.call1st = answers;
        s.ft4 = ft4;
        s.contest = op;
        seq.setSettings(s);
        seq.setGenerator([this](const Ft8QsoGenInput& in) { return gen.generate(in); });
        seq.setClock([this] { return clock; });
        seq.regenerate();
    }
    // The message sent now, if any.
    QString over()
    {
        if (!seq.txEnabled()) { return {}; }
        const QString text = seq.txMessage();
        const Ft8SeqUpdate u = seq.onTxStarted();
        if (u.qsoComplete) { logged = u.qsoComplete; }
        seq.onTxFinished();
        return text;
    }
    Ft8SeqUpdate hears(const QString& message)
    {
        const Ft8SeqUpdate u = seq.onDecode(dec(message));
        if (u.qsoComplete) { logged = u.qsoComplete; }
        return u;
    }
};

// Two stations work each other from the CQ to both logs.
void qsoBetweenTwoStations()
{
    struct Case {
        const char* name;
        Ft8ToolConfig::Contest a, b;
        QStringList overs;            // after the CQ
        const char* xA;               // what A sends, and B
        const char* xB;
        const char* rptA;
        const char* gridB;            // B's grid in A's log
    };
    const Case cases[] = {
        {"NA VHF", contestOf(Op::NaVhf), contestOf(Op::NaVhf),
         {"K5PTB W9XYZ EN37", "W9XYZ K5PTB R EM13", "K5PTB W9XYZ RR73", "W9XYZ K5PTB 73"}, "EM13", "EN37", "", "EN37"},
        {"WW Digi", contestOf(Op::WwDigi), contestOf(Op::WwDigi),
         {"K5PTB W9XYZ EN37", "W9XYZ K5PTB R EM13", "K5PTB W9XYZ RR73", "W9XYZ K5PTB 73"}, "EM13", "EN37", "", "EN37"},
        {"ARRL Digi", contestOf(Op::ArrlDigi), contestOf(Op::ArrlDigi),
         {"K5PTB W9XYZ EN37", "W9XYZ K5PTB R EM13", "K5PTB W9XYZ RR73", "W9XYZ K5PTB 73"}, "EM13", "EN37", "", "EN37"},
        {"Field Day", contestOf(Op::FieldDay, "6A SNJ"), contestOf(Op::FieldDay, "3A WI"),
         {"K5PTB W9XYZ 3A WI", "W9XYZ K5PTB R 6A SNJ", "K5PTB W9XYZ RR73", "W9XYZ K5PTB 73"}, "6A SNJ", "3A WI", "6A", ""},
        {"FT Roundup", contestOf(Op::Rtty, {}, "DX"), contestOf(Op::Rtty, {}, "WI"),
         {"K5PTB W9XYZ 549 WI", "W9XYZ K5PTB R 549 0017", "K5PTB W9XYZ RR73", "W9XYZ K5PTB 73"}, "549 0017", "549 WI", "549", ""},
        {"EU VHF", contestOf(Op::EuVhf), contestOf(Op::EuVhf),
         {"K5PTB W9XYZ EN37", "<W9XYZ> <K5PTB> 540017 EM13KL", "<K5PTB> <W9XYZ> R 540004 EN37AB", "W9XYZ K5PTB RR73", "K5PTB W9XYZ 73"},
         "540017 EM13KL", "540004 EN37AB", "54", "EN37AB"},
    };
    for (const Case& c : cases) {
        const QString name = QLatin1String(c.name);
        Station a("K5PTB", "EM13KL", c.a, true, false, 17);
        Station b("W9XYZ", "EN37AB", c.b, false, false, 4);
        a.seq.onSelectTx(6, true);
        a.seq.onEnableTx(true);
        b.seq.onDoubleClick(dec(a.over()));
        QStringList overs;
        for (int i = 0; i < 6; ++i) {
            Station& from = i % 2 ? a : b;
            Station& to = i % 2 ? b : a;
            const QString text = from.over();
            if (text.isEmpty()) { break; }
            overs.append(text);
            to.hears(text);
        }
        check(overs == c.overs, QStringLiteral("%1: the QSO runs by itself: %2").arg(name, overs.join(QLatin1String(" / "))));
        check(a.logged && b.logged, name + ": both stations have a QSO to log");
        if (!a.logged || !b.logged) { continue; }
        same(a.logged->xSent, QLatin1String(c.xA), name + ": A logs what it sent");
        same(a.logged->xRcvd, QLatin1String(c.xB), name + ": A logs what B sent");
        same(b.logged->xSent, QLatin1String(c.xB), name + ": B logs what it sent");
        same(b.logged->xRcvd, QLatin1String(c.xA), name + ": B logs what A sent");
        same(a.logged->rptSent, QLatin1String(c.rptA), name + ": the report is the exchange's");
        same(a.logged->dxGrid, QLatin1String(c.gridB), name + ": the grid");
        const Ft8LogQso q = Ft8Log::initialQso(*a.logged, QStringLiteral("FT8"), 14075500, QStringLiteral("20m"), QStringLiteral("K5PTB"),
                                         QStringLiteral("EM13KL"), {}, c.a);
        check(q.contest == Ft8Contest::activity(c.a) && q.xSent == QLatin1String(c.xA) && q.xRcvd == QLatin1String(c.xB), name + ": the Log QSO window starts with them");
        same(a.seq.dxGrid(), QLatin1String(c.gridB), name + ": DX Grid");
    }
}

void exchangesBelongToAStation()
{
    // A Field Day QSO that isn't finished; then another station.
    Station s("K5PTB", "EM13", contestOf(Op::FieldDay, "6A SNJ"), false);
    s.seq.onDoubleClick(dec("CQ FD W9XYZ EN37"));
    s.over();
    s.hears("K5PTB W9XYZ R 3A WI");
    same(s.seq.currentQso().xRcvd, "3A WI", "the exchange received");
    s.hears("K5PTB N0ABC 1D MN");
    same(s.seq.currentQso().xRcvd, "3A WI", "another station's exchange is not this one's");
    s.seq.onDoubleClick(dec("CQ FD N0ABC EN34"));
    check(s.seq.currentQso().xRcvd.isEmpty() && s.seq.currentQso().xSent.isEmpty(), "a new station has no exchange yet");
    s.seq.onDoubleClick(dec("K5PTB N0ABC 1D MN"));
    same(s.seq.currentQso().xRcvd, "1D MN", "a double-click on its exchange has it");
    s.over();
    s.seq.clearQsoStart();
    check(s.seq.currentQso().xRcvd.isEmpty() && s.seq.currentQso().xSent.isEmpty(), "logged: the exchanges are done with");

    // By hand, without Auto Seq.
    Station h("K5PTB", "EM13", contestOf(Op::Rtty, {}, "NJ"), false);
    Ft8SeqSettings set = h.seq.settings();
    set.autoSeq = false;
    h.seq.setSettings(set);
    h.seq.onDoubleClick(dec("CQ RU W9XYZ EN37"));
    h.hears("K5PTB W9XYZ R 579 WI");
    same(h.seq.currentQso().xRcvd, "579 WI", "without Auto Seq the exchange is still taken");
    h.seq.setTxText(3, QStringLiteral("W9XYZ K5PTB R 559 NJ"));
    h.seq.onSelectTx(3, true);
    h.over();
    same(h.seq.currentQso().xSent, "559 NJ", "the exchange sent is the one in the message, edited or not");

    Station e("K5PTB", "EM13KL", contestOf(Op::EuVhf), false);
    e.seq.onDoubleClick(dec("CQ TEST W9XYZ EN37"));
    e.hears("<K5PTB> <N0ABC> 570002 JO65AB");
    check(e.seq.dxCall() == QLatin1String("W9XYZ") && e.seq.currentQso().xRcvd.isEmpty(), "EU VHF: another caller neither takes the QSO nor its exchange");
    check(!e.seq.onDoubleClick(dec("<K5PTB> <...> 570002 JO65AB")).processed, "an exchange from an unknown call can't be answered");
}

void missingGrid()
{
    Station s("K5PTB", "EM13", contestOf(Op::NaVhf), false);
    s.seq.setDxCall(QStringLiteral("W9XYZ"));
    check(s.seq.currentQso().xRcvd.isEmpty(), "a grid contest without their grid has no exchange received");
    Ft8SeqSettings set = s.seq.settings();
    set.zz00 = true;
    s.seq.setSettings(set);
    same(s.seq.currentQso().xRcvd, "ZZ00", "...or ZZ00, as for the log");
}

void afterTu()
{
    Station s("K5PTB", "EM13", contestOf(Op::Rtty, {}, "NJ"), false, true);
    s.seq.onDoubleClick(dec("CQ RU W9XYZ EN37"));
    s.over();
    const Ft8SeqUpdate u = s.hears("TU; K5PTB W9XYZ R 579 WI");
    check(u.ntx == 4, "FT4: \"TU; ... R 579 WI\" gets RR73");
    same(s.seq.currentQso().xRcvd, "579 WI", "...and its exchange is taken");

    // Our own TU: the next caller double-clicked within 3 s of the last RR73 (9658-9666).
    for (int late : {2, 4}) {
        Station t("K5PTB", "EM13", contestOf(Op::Rtty, {}, "NJ"), false, true);
        t.seq.onDoubleClick(dec("CQ RU W9XYZ EN37"));
        t.over();
        t.clock = t.clock.addSecs(7);
        t.hears("K5PTB W9XYZ RR73");
        t.clock = t.clock.addSecs(late);
        same(t.seq.onDoubleClick(dec("K5PTB N0ABC 559 MN")).txMessage, late < 3 ? "TU; N0ABC K5PTB R 549 NJ" : "N0ABC K5PTB R 549 NJ",
             late < 3 ? "FT4: Tx3 thanks the last station too" : "...not after three seconds");
    }
}

void hintsAndArms()
{
    Station s("K5PTB", "EM13", contestOf(Op::None), false);
    s.seq.onDoubleClick(dec("CQ W9XYZ EN37"));
    check(s.hears("K5PTB W9XYZ 3A WI").hint.contains(QLatin1String("ARRL Field Day")), "no contest on, and a Field Day exchange comes: a hint");
    check(s.hears("K5PTB W9XYZ -05").hint.isEmpty(), "...none for a report");
    Station f("K5PTB", "EM13", contestOf(Op::FieldDay, "6A SNJ"), false);
    f.seq.onDoubleClick(dec("CQ FD W9XYZ EN37"));
    check(f.hears("K5PTB W9XYZ R 3A WI").hint.isEmpty(), "...nor in that contest");
    Station r("K5PTB", "EM13", contestOf(Op::FieldDay, "6A SNJ"), false);
    r.seq.onDoubleClick(dec("CQ FD W9XYZ EN37"));
    const Ft8SeqUpdate u = r.hears("K5PTB W9XYZ -05");
    check(u.ntx == 2, "a plain report in Field Day gets the exchange again");
    r.seq.onEnableTx(false);
    check(!r.seq.onDxCallButton(true).waitCall, "Wait & Call is not for contests");
    Station w("K5PTB", "EM13", contestOf(Op::None), true);
    w.seq.setDxCall(QStringLiteral("W9XYZ"));
    check(w.seq.onDxCallButton(true).waitCall, "(it is on)");
    Ft8SeqSettings set = w.seq.settings();
    set.contest = Op::NaVhf;
    w.seq.setSettings(set);
    check(!w.seq.anyArmed(), "choosing a contest clears every arm");
}

void serialNumbers()
{
    Ft8QsoGen g;
    g.setStation(QStringLiteral("K5PTB"), QStringLiteral("EM13KL"));
    g.setContest(contestOf(Op::EuVhf));
    g.setSerial(8, true);
    Ft8QsoGenInput a, b;
    a.dxCall = QStringLiteral("W9XYZ");
    b.dxCall = QStringLiteral("N0ABC");
    check(g.generate(a).tx[1].contains(QLatin1String("0008")), "the first station gets number 8");
    check(g.generate(b).tx[1].contains(QLatin1String("0008")), "not logged: the next one too");
    g.serialLogged(a.dxCall);
    g.setSerial(9, false);
    check(g.generate(b).tx[1].contains(QLatin1String("0008")), "a late log doesn't change the number of a QSO in progress");
    g.serialLogged(b.dxCall);
    g.setSerial(10, false);
    check(g.generate(b).tx[1].contains(QLatin1String("0010")), "worked again after its log: a new number");
    g.setSerial(33, true);
    check(g.generate(b).tx[1].contains(QLatin1String("0033")), "a number the operator types counts at once");
}

QByteArray readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly | QIODevice::Text) ? f.readAll() : QByteArray();
}

void contestLog()
{
    QTemporaryDir dir;
    const QString path = Ft8CabrilloLog::filePath(dir.filePath("ft8"));
    const Ft8CabrilloQso first{14075500, "FT8", 1797000000, "W9XYZ", "549 NJ", "579 WI"};
    const Ft8CabrilloQso earlier{144175500, "FT8", 1796990000, "G4\tABC", "570001 IO91NP", "590002 JO65AB"};
    QString error;
    {
        Ft8CabrilloLog log;
        log.setPath(path);
        check(log.qsos().isEmpty() && !QFile::exists(path), "a new contest log is empty, and makes no file");
        check(log.add(first, &error) && log.add(earlier, &error) && error.isEmpty(), "two QSOs are added");
        check(!log.add({14075500, "FT8", 1797000000, "W9XYZ", "549 NJ", " "}, &error) && !error.isEmpty() && log.qsos().size() == 2,
              "one without the exchange received is not");
    }
    Ft8CabrilloLog log;
    log.setPath(path);
    check(log.qsos().size() == 2 && log.qsos().first() == first && log.qsos().last().call == QLatin1String("G4 ABC"),
          "they are there the next time, and a tab in a field does no harm");

    // A line that isn't ours survives.
    QFile f(path);
    check(f.open(QIODevice::Append | QIODevice::Text) && f.write("a note\n") == 7, "(a line of someone else's)");
    f.close();
    log.setPath(path);
    check(log.add(first, &error) && readAll(path).contains("a note\n") && log.qsos().size() == 3, "a line that is no QSO is kept");
    log.removeLast();
    log.setPath(path);
    check(log.qsos().size() == 2, "a QSO taken back is out of the file too");

    Ft8ToolConfig::Contest::Cabrillo h;
    h.location = "SNJ"; h.contest = "ARRL-RTTY"; h.callsign = "K5PTB"; h.categoryOperator = "SINGLE-OP"; h.categoryTransmitter = "ONE";
    h.categoryPower = "LOW"; h.categoryAssisted = "NON-ASSISTED"; h.categoryBand = "ALL"; h.claimedScore = "12"; h.operators = "K5PTB";
    h.club = "ARC"; h.name = "Op"; h.address1 = "Street"; h.address2 = "Town";
    const QString out = dir.filePath("out.cbr");
    check(log.exportTo(out, h, "K5PTB", &error), "the export is written");
    same(QString::fromUtf8(readAll(out)),
         "START-OF-LOG:3.0\nLOCATION: SNJ\nCONTEST: ARRL-RTTY\nCALLSIGN: K5PTB\nCATEGORY-OPERATOR: SINGLE-OP\n"
         "CATEGORY-TRANSMITTER: ONE\nCATEGORY-POWER: LOW\nCATEGORY-ASSISTED: NON-ASSISTED\nCATEGORY-BAND: ALL\nCLAIMED-SCORE: 12\n"
         "OPERATORS: K5PTB\nCLUB: ARC\nNAME: Op\nADDRESS: Street\nADDRESS: Town\n"
         "QSO:   144 DG 2026-12-11 1153 K5PTB        570001 IO91NP G4 ABC       590002 JO65AB\n"
         "QSO: 14075 DG 2026-12-11 1440 K5PTB        549 NJ        W9XYZ        579 WI       \n"
         "END-OF-LOG:\n",
         "...as ExportCabrillo writes it, in the order of time");
    check(!log.exportTo(dir.path(), h, "K5PTB", &error) && error.contains(dir.path()), "an export that can't be written says so");
    const std::pair<quint64, const char*> bands[] = {{50313000, "50"}, {70154000, "70"}, {144174000, "144"}, {222065000, "222"},
                                                     {432174000, "432"}, {1296174000, "1.2G"}, {10368000000, "10G"}, {7074000, "7074"}};
    for (const auto& [hz, name] : bands) { same(Ft8CabrilloLog::frequencyString(hz), QLatin1String(name), "the band's Cabrillo name"); }

    QString kept;
    check(log.reset(QDateTime(QDate(2026, 12, 12), QTime(1, 2, 3), QTimeZone::UTC), &kept, &error) && log.qsos().isEmpty() && !QFile::exists(path),
          "a reset starts an empty log");
    check(kept.endsWith("cabrillo_log_20261212_010203.tsv") && readAll(kept).contains("579 WI"), "...and keeps the old one");
    check(log.reset(QDateTime::currentDateTimeUtc(), &kept, &error) && kept.isEmpty(), "an empty log has nothing to keep");
    check(log.add(first, &error) && log.qsos().size() == 1, "...and takes QSOs again");

    // There, but it can't be read: replacing it would lose it. (Where permissions don't stop a read, nothing to test.)
    log.setPath(path);
    const QByteArray whole = readAll(path);
    QFile::setPermissions(path, QFileDevice::WriteOwner);
    if (!QFile(path).open(QIODevice::ReadOnly)) {
        log.setPath(path);
        check(!log.add(earlier, &error) && error.contains(path) && log.qsos().isEmpty(), "a log that can't be read takes no QSO, and says why");
    }
    QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
    check(!whole.isEmpty() && readAll(path) == whole, "...and is not written over");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    rules();
    messages();
    qsoBetweenTwoStations();
    exchangesBelongToAStation();
    missingGrid();
    afterTu();
    hintsAndArms();
    serialNumbers();
    contestLog();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

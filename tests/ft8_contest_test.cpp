// FT8 PoC special operating activities (sprint item 14), pure. Golden strings come from reading WSJT-X 3.0.2's code
// paths (mainwindow.cpp genStdMsgs / genCQMsg / processMessage, logqso.cpp, CabrilloLog.cpp, ExportCabrillo.cpp), and
// every message is packed with ft8code where it is built. Sequencer transcripts replay a QSO per activity through the
// real Ft8QsoGen and Ft8QsoSequencer, then log it into the contest log. Nothing here touches a radio or a network.
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Contest.h"
#include "models/Ft8Log.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxEncoder.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QTimeZone>

#include <cstdio>

using namespace AetherSDR;
using P = Ft8QsoProgress;

namespace {

int failures = 0;
void check(bool ok, const QString& what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", qPrintable(what));
    if (!ok) ++failures;
}
void checkText(const QString& got, const QString& want, const QString& what)
{
    const bool ok = got == want;
    if (!ok) std::printf("    got  \"%s\"\n    want \"%s\"\n", qPrintable(got), qPrintable(want));
    check(ok, what);
}

QString toolDir()
{
    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    return QFileInfo(dir + "/ft8code").isExecutable() ? dir : QString();
}

// Every message that is sent must pack; with no ft8code built that half is skipped.
void packs(const QString& message, const QString& what)
{
    const QString tools = toolDir();
    if (tools.isEmpty() || message.trimmed().isEmpty()) return;
    const Ft8TxEncoding e = Ft8TxEncoder::encode(QStringLiteral("FT8"), message, tools);
    check(e.ok, QString("  packs (%1): \"%2\"%3").arg(what, message, e.ok ? QString() : "  (" + e.error + ")"));
}

Ft8PocConfig::Contest contestOf(Ft8SpecOp op, const QString& fd = QString(), const QString& rtty = QString())
{
    Ft8PocConfig::Contest c;
    c.enabled = op != Ft8SpecOp::None;
    c.selected = Ft8Contest::id(op);
    c.fieldDayExchange = fd;
    c.rttyExchange = rtty;
    return c;
}

Ft8StdMsgInput input(Ft8SpecOp op, const char* dx, int rpt, const QString& fd = QString(),
                     const QString& rtty = QString(), int serial = 1)
{
    Ft8StdMsgInput in;
    in.myCall = "K5PTB";
    in.myGrid = "EM13KL";
    in.dxCall = dx;
    in.report = rpt;
    in.sendRR73 = true;
    in.unconditional = true;
    in.specOp = op;
    in.fieldDayExchange = fd;
    in.rttyExchange = rtty;
    in.serial = serial;
    return in;
}

// ---- the rules ---------------------------------------------------------------------------------------------------

void testRules()
{
    check(Ft8Contest::activity(contestOf(Ft8SpecOp::NaVhf)) == Ft8SpecOp::NaVhf, "activity: NA VHF selected");
    Ft8PocConfig::Contest off = contestOf(Ft8SpecOp::NaVhf);
    off.enabled = false;
    check(Ft8Contest::activity(off) == Ft8SpecOp::None, "activity: the group box off is None (Configuration.cpp:1638)");
    for (int id : {9, 0, 10, -1})
        check(Ft8Contest::fromId(id) == Ft8SpecOp::None, QString("activity: id %1 is not an activity here").arg(id));
    check(Ft8Contest::fromId(6) == Ft8SpecOp::Fox && Ft8Contest::fromId(7) == Ft8SpecOp::Hound,
          "activity: Fox is 6 and Hound is 7 (item 15)");
    check(Ft8Contest::fromId(8) == Ft8SpecOp::ArrlDigi && Ft8Contest::id(Ft8SpecOp::ArrlDigi) == 8,
          "ARRL Digi keeps WSJT-X's id 8");
    checkText(Ft8Contest::indicatorText(Ft8SpecOp::Rtty), "FT RU", "indicator: FT Roundup is \"FT RU\"");
    checkText(Ft8Contest::indicatorText(Ft8SpecOp::FieldDay), "Field Day", "indicator: Field Day");
    check(Ft8Contest::indicatorText(Ft8SpecOp::None).isEmpty(), "indicator: none for no activity");
    // nexp_decode, mainwindow.cpp:5492-5496.
    check(Ft8Contest::nexpDecode(Ft8SpecOp::None, false) == 0 && Ft8Contest::nexpDecode(Ft8SpecOp::None, true) == 32,
          "nexp_decode: none 0, +32 for Single decode");
    check(Ft8Contest::nexpDecode(Ft8SpecOp::NaVhf, false) == 1 && Ft8Contest::nexpDecode(Ft8SpecOp::WwDigi, false) == 1
              && Ft8Contest::nexpDecode(Ft8SpecOp::ArrlDigi, false) == 1,
          "nexp_decode: NA VHF, WW Digi and ARRL Digi are 1");
    check(Ft8Contest::nexpDecode(Ft8SpecOp::EuVhf, false) == 2 && Ft8Contest::nexpDecode(Ft8SpecOp::FieldDay, false) == 3
              && Ft8Contest::nexpDecode(Ft8SpecOp::Rtty, true) == 36,
          "nexp_decode: EU VHF 2, Field Day 3, FT Roundup 4 (+32)");
    check(Ft8Contest::startsWithTx2(Ft8SpecOp::NaVhf) && Ft8Contest::startsWithTx2(Ft8SpecOp::FieldDay)
              && Ft8Contest::startsWithTx2(Ft8SpecOp::ArrlDigi) && !Ft8Contest::startsWithTx2(Ft8SpecOp::EuVhf)
              && !Ft8Contest::startsWithTx2(Ft8SpecOp::None),
          "Tx1 is left out for every activity but EU VHF");
    check(Ft8Contest::usesSerial(Ft8SpecOp::EuVhf, "") && Ft8Contest::usesSerial(Ft8SpecOp::Rtty, "DX")
              && Ft8Contest::usesSerial(Ft8SpecOp::Rtty, "#") && !Ft8Contest::usesSerial(Ft8SpecOp::Rtty, "NJ")
              && !Ft8Contest::usesSerial(Ft8SpecOp::NaVhf, "DX"),
          "the serial box: EU VHF, and FT Roundup with DX or #");
    check(Ft8Contest::validFieldDayExchange("6A SNJ") && Ft8Contest::validFieldDayExchange("12b dx")
              && Ft8Contest::validFieldDayExchange("32FWI") && !Ft8Contest::validFieldDayExchange("33A SNJ")
              && !Ft8Contest::validFieldDayExchange("6G SNJ") && !Ft8Contest::validFieldDayExchange("6A")
              && !Ft8Contest::validFieldDayExchange(""),
          "Field Day exchange: class, section (Configuration.cpp:262-279)");
    check(Ft8Contest::validRttyExchange("NJ") && Ft8Contest::validRttyExchange("dx") && Ft8Contest::validRttyExchange("0001")
              && Ft8Contest::validRttyExchange("7999") && Ft8Contest::validRttyExchange("X05") && Ft8Contest::validRttyExchange("NWT")
              && !Ft8Contest::validRttyExchange("0000") && !Ft8Contest::validRttyExchange("8000") && !Ft8Contest::validRttyExchange("X00")
              && !Ft8Contest::validRttyExchange("ZZ") && !Ft8Contest::validRttyExchange(""),
          "FT Roundup exchange: state, DX, X01-X99, 0001-7999 (Configuration.cpp:227-257)");
    checkText(Ft8Contest::normalizeFieldDayExchange("6asnj"), "6A SNJ", "Field Day exchange: upper case, a space after the class");
    checkText(Ft8Contest::normalizeFieldDayExchange("6A SNJ"), "6A SNJ", "Field Day exchange: an existing space is kept");
}

// ---- genStdMsgs / genCQMsg per activity ---------------------------------------------------------------------------

struct Row {
    const char* name;
    Ft8StdMsgInput in;
    const char* tx[6];
};

void testMessages()
{
    // The report -12 gives 5(n+36)/6 = 4 : "54" in the EU VHF report and "549" in FT Roundup (mainwindow.cpp:9619-9623).
    const std::vector<Row> rows = {
        {"NA VHF: the exchange is the grid (9633)", input(Ft8SpecOp::NaVhf, "W9XYZ", -12),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ TEST K5PTB EM13"}},
        {"WW Digi: grid, CQ WW", input(Ft8SpecOp::WwDigi, "W9XYZ", -12),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ WW K5PTB EM13"}},
        {"ARRL Digi: grid, CQ TEST", input(Ft8SpecOp::ArrlDigi, "W9XYZ", -12),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB EM13", "W9XYZ K5PTB R EM13", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ TEST K5PTB EM13"}},
        {"Field Day: the exchange (9637)", input(Ft8SpecOp::FieldDay, "W9XYZ", -12, "6A SNJ"),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB 6A SNJ", "W9XYZ K5PTB R 6A SNJ", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ FD K5PTB EM13"}},
        {"FT Roundup: RST and state (9638-9648)", input(Ft8SpecOp::Rtty, "W9XYZ", -12, "", "NJ"),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB 549 NJ", "W9XYZ K5PTB R 549 NJ", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ RU K5PTB EM13"}},
        {"FT Roundup, exchange DX: RST and the serial number", input(Ft8SpecOp::Rtty, "W9XYZ", -12, "", "DX", 7),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB 549 0007", "W9XYZ K5PTB R 549 0007", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ RU K5PTB EM13"}},
        {"FT Roundup, exchange #: the serial number too", input(Ft8SpecOp::Rtty, "W9XYZ", 3, "", "#", 1234),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB 569 1234", "W9XYZ K5PTB R 569 1234", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ RU K5PTB EM13"}},
        {"EU VHF: <calls>, RS, serial, the 6-character grid (9649-9654)", input(Ft8SpecOp::EuVhf, "W9XYZ", -12, "", "", 1),
         {"W9XYZ K5PTB EM13", "<W9XYZ> <K5PTB> 540001 EM13KL", "<W9XYZ> <K5PTB> R 540001 EM13KL", "W9XYZ K5PTB RR73",
          "W9XYZ K5PTB 73", "CQ TEST K5PTB EM13"}},
        {"EU VHF, strong signal: the RS saturates at 59", input(Ft8SpecOp::EuVhf, "W9XYZ", 20, "", "", 42),
         {"W9XYZ K5PTB EM13", "<W9XYZ> <K5PTB> 590042 EM13KL", "<W9XYZ> <K5PTB> R 590042 EM13KL", "W9XYZ K5PTB RR73",
          "W9XYZ K5PTB 73", "CQ TEST K5PTB EM13"}},
        {"EU VHF, weak signal: the RS floors at 52", input(Ft8SpecOp::EuVhf, "W9XYZ", -30, "", "", 2047),
         {"W9XYZ K5PTB EM13", "<W9XYZ> <K5PTB> 522047 EM13KL", "<W9XYZ> <K5PTB> R 522047 EM13KL", "W9XYZ K5PTB RR73",
          "W9XYZ K5PTB 73", "CQ TEST K5PTB EM13"}},
        {"no activity is unchanged", input(Ft8SpecOp::None, "W9XYZ", -12),
         {"W9XYZ K5PTB EM13", "W9XYZ K5PTB -12", "W9XYZ K5PTB R-12", "W9XYZ K5PTB RR73", "W9XYZ K5PTB 73",
          "CQ K5PTB EM13"}},
        {"CQ only, NA VHF", input(Ft8SpecOp::NaVhf, "", -12), {"", "", "", "", "", "CQ TEST K5PTB EM13"}},
        {"CQ only, Field Day", input(Ft8SpecOp::FieldDay, "", -12, "6A SNJ"), {"", "", "", "", "", "CQ FD K5PTB EM13"}},
    };
    for (const Row& r : rows) {
        const Ft8StdMsgs g = ft8GenStdMsgs(r.in);
        bool same = true;
        for (int i = 0; i < 6; ++i)
            if (g.tx[i] != QString::fromLatin1(r.tx[i])) {
                same = false;
                std::printf("    Tx%d: got \"%s\" want \"%s\"\n", i + 1, qPrintable(g.tx[i]), r.tx[i]);
            }
        check(same, QString("Tx1..Tx6: ") + r.name);
        for (const QString& m : g.tx) packs(m, r.name);
    }

    // genCQMsg: a modifier is dropped, the individual contest name replaces the word (9505-9526); a call that is not
    // standard keeps the plain text.
    Ft8StdMsgInput cq = input(Ft8SpecOp::NaVhf, "", 0);
    cq.cqType = "CQ DX";
    checkText(ft8GenStdMsgs(cq).tx[5], "CQ TEST K5PTB EM13", "CQ DX becomes CQ TEST in an activity (the modifier is dropped)");
    cq.cqType = "CQ";
    cq.individualContestName = true;
    cq.contestName = "SPRT";
    checkText(ft8GenStdMsgs(cq).tx[5], "CQ SPRT K5PTB EM13", "the individual contest name goes after CQ");
    cq.individualContestName = false;
    cq.myCall = "PJ4/K5PTB";
    checkText(ft8GenStdMsgs(cq).tx[5], "CQ PJ4/K5PTB", "a compound call keeps the plain CQ (stdCall false, 9511)");

    // The FT4 "TU; " in front of Tx3 only for FT Roundup and only when asked (9658-9666).
    Ft8StdMsgInput tu = input(Ft8SpecOp::Rtty, "W9XYZ", -12, "", "NJ");
    tu.tuMessage = true;
    checkText(ft8GenStdMsgs(tu).tx[2], "TU; W9XYZ K5PTB R 549 NJ", "FT4 FT Roundup: TU; before Tx3");
    packs(ft8GenStdMsgs(tu).tx[2], "TU");
    tu.specOp = Ft8SpecOp::NaVhf;
    checkText(ft8GenStdMsgs(tu).tx[2], "W9XYZ K5PTB R EM13", "TU; is for FT Roundup only");
}

// ---- sequencer transcripts ---------------------------------------------------------------------------------------

Ft8SeqDecode dec(const QString& msg, int snr, int hz = 1500, qint64 slot = 45)
{
    Ft8SeqDecode d;
    d.message = msg;
    d.snr = snr;
    d.hz = hz;
    d.slotSeconds = slot;
    return d;
}

struct Rig {
    Ft8QsoGen gen;
    Ft8QsoSequencer seq;
    QDateTime clock = QDateTime(QDate(2026, 12, 10), QTime(12, 3, 17), QTimeZone::utc());
    QStringList sent;     // every over, in order

    explicit Rig(Ft8SpecOp op, const QString& fd = QString(), const QString& rtty = QString(), bool ft4 = false,
                 bool call1st = true)
    {
        gen.setStation(QStringLiteral("K5PTB"), QStringLiteral("EM13KL"));
        gen.setContest(contestOf(op, fd, rtty));
        if (Ft8Contest::startsWithTx2(op)) gen.setTx1Enabled(false);
        Ft8SeqSettings s;
        s.myCall = QStringLiteral("K5PTB");
        s.myGrid = QStringLiteral("EM13KL");
        s.autoSeq = true;
        s.call1st = call1st;
        s.sendRR73 = true;
        s.ft4 = ft4;
        s.specOp = op;
        seq.setSettings(s);
        seq.setGenerator([this](const Ft8QsoGenInput& in) { return gen.generate(in); });
        seq.setClock([this] { return clock; });
        seq.regenerate();
    }

    // An over: the message the sequencer would send now, packed when the tool is there.
    Ft8SeqUpdate over(const QString& activity)
    {
        const Ft8SeqUpdate u = seq.onTxStarted();
        sent.append(seq.txMessage());
        packs(seq.txMessage(), activity);
        seq.onTxFinished();
        return u;
    }
};

// A QSO I start with a CQ and a caller answers with the activity's first message; then RR73, our 73 and the log.
struct CqCase {
    const char* name;
    Ft8SpecOp op;
    const char* fd;
    const char* rtty;
    const char* cqText;        // Tx6
    const char* call;          // the caller's first message
    int callSnr;
    const char* tx3;           // our answer
    int ntx3;
    P progress3;
    const char* xSent;
    const char* xRcvd;
    const char* xSentRaw;      // m_xSent / m_xRcvd after the QSO: only FD, FT Roundup and EU VHF keep them (the others
    const char* xRcvdRaw;     // are worked out from the grids when the QSO is logged, 10556-10590)
    const char* rptSent;
    const char* rptRcvd;
    const char* grid;
};

void testCqTranscript(const CqCase& c)
{
    Rig r(c.op, c.fd, c.rtty);
    QString what = c.name;
    checkText(r.seq.txSet().tx[5], c.cqText, what + ": Tx6");
    Ft8SeqUpdate u = r.seq.onSelectTx(6, true);
    u = r.seq.onEnableTx(true);
    r.over(what);
    check(r.seq.callingCq(), what + ": calling CQ");
    u = r.seq.onDecode(dec(c.call, c.callSnr));
    check(u.processed && u.ntx == c.ntx3 && u.progress == c.progress3,
          QString("%1: the caller's message picks Tx%2").arg(what).arg(c.ntx3));
    checkText(u.txMessage, c.tx3, what + ": our answer");
    r.over(what);
    // The exchange as it is now remembered.
    checkText(r.seq.xSent(), c.xSentRaw, what + ": the exchange sent, as the sequencer holds it");
    checkText(r.seq.xRcvd(), c.xRcvdRaw, what + ": the exchange received, as the sequencer holds it");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ RR73"), -5));
    check(u.ntx == 5 && u.progress == P::Signoff, what + ": RR73 gets our 73");
    checkText(u.txMessage, "W9XYZ K5PTB 73", what + ": Tx5");
    u = r.over(what);
    check(u.qsoComplete.has_value(), what + ": the QSO is complete when our 73 starts");
    if (!u.qsoComplete) return;
    const Ft8QsoComplete& q = *u.qsoComplete;
    checkText(q.dxCall, "W9XYZ", what + ": DX call");
    checkText(q.xSent, c.xSent, what + ": logged exchange sent");
    checkText(q.xRcvd, c.xRcvd, what + ": logged exchange received");
    checkText(q.rptSent, c.rptSent, what + ": logged report sent");
    checkText(q.rptRcvd, c.rptRcvd, what + ": logged report received");
    checkText(q.dxGrid, c.grid, what + ": logged grid");

    // The log: what the dialog starts with, what accept() makes of it, the contest log line.
    Ft8PocConfig::Logging lg;
    const Ft8PocConfig::Contest contest = contestOf(c.op, c.fd, c.rtty);
    Ft8LogQso lq = Ft8Log::initialQso(q, "FT8", 14074000 + q.txFreq, "20m", "K5PTB", "EM13KL", lg, contest);
    QString why;
    check(Ft8Contest::finalizeQso(lq.specOp, lq, &why), what + ": the QSO is acceptable: " + why);
    Ft8CabrilloLog log;
    check(log.add(lq.dialHz, lq.mode, lq.off, lq.call, lq.xSent, lq.xRcvd), what + ": added to the contest log");
    check(log.count() == 1, what + ": one QSO in the contest log");
    const QString line = log.qsoLines("K5PTB");
    const QString want = QString("QSO: 14075 DG 2026-12-10 1203 %1 %2 %3 %4\n")
                             .arg("K5PTB", -12).arg(c.xSent, -13).arg("W9XYZ", -12).arg(c.xRcvd, -13);
    checkText(line, want, what + ": the Cabrillo QSO line");
    r.seq.clearExchange();
    check(r.seq.xSent().isEmpty() && r.seq.xRcvd().isEmpty(), what + ": the exchange is cleared after logging");
}

// A QSO where I answer a CQ: the double-click, the exchange, their R+exchange, my RR73 and their 73.
void testAnswerNaVhf()
{
    Rig r(Ft8SpecOp::NaVhf, "", "", false, false);
    Ft8SeqUpdate u = r.seq.onDoubleClick(dec(QStringLiteral("CQ TEST W9XYZ EN37"), -8, 1000));
    check(u.processed && u.ntx == 2 && u.progress == P::Report, "NA VHF answer: the double-click starts with Tx2 (Tx1 is left out)");
    checkText(u.txMessage, "W9XYZ K5PTB EM13", "NA VHF answer: Tx2 is my grid");
    r.over("answer");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ R EN37"), -8, 1000));
    check(u.ntx == 4 && u.progress == P::Rogers, "NA VHF answer: their R grid gets RR73");
    checkText(u.txMessage, "W9XYZ K5PTB RR73", "NA VHF answer: Tx4");
    u = r.over("answer");     // sending RR73 is the first 73: the QSO is complete (8108)
    check(u.qsoComplete.has_value(), "NA VHF answer: sending RR73 completes the QSO");
    if (u.qsoComplete) {
        checkText(u.qsoComplete->xSent, "EM13", "NA VHF answer: exchange sent is my 4-character grid");
        checkText(u.qsoComplete->xRcvd, "EN37", "NA VHF answer: exchange received is their grid");
    }
}

void testAnswerFieldDay()
{
    Rig r(Ft8SpecOp::FieldDay, "6A SNJ", "", false, false);
    Ft8SeqUpdate u = r.seq.onDoubleClick(dec(QStringLiteral("CQ FD W9XYZ EN37"), -8, 1000));
    check(u.ntx == 2 && u.progress == P::Report, "Field Day answer: Tx2");
    checkText(u.txMessage, "W9XYZ K5PTB 6A SNJ", "Field Day answer: Tx2 is my exchange");
    r.over("answer");
    check(r.seq.xSent() == "6A SNJ", "Field Day answer: the exchange sent is read from Tx2");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ R 3A WI"), -8, 1000));
    check(u.ntx == 4 && u.progress == P::Rogers, "Field Day answer: their R 3A WI gets RR73");
    checkText(r.seq.xRcvd(), "3A WI", "Field Day answer: the exchange received");
    u = r.over("answer");
    check(u.qsoComplete.has_value(), "Field Day answer: sending RR73 completes the QSO");
    if (u.qsoComplete) {
        checkText(u.qsoComplete->xSent, "6A SNJ", "Field Day answer: logged exchange sent");
        checkText(u.qsoComplete->xRcvd, "3A WI", "Field Day answer: logged exchange received");
    }
}

void testAnswerRtty()
{
    Rig r(Ft8SpecOp::Rtty, "", "NJ", false, false);
    Ft8SeqUpdate u = r.seq.onDoubleClick(dec(QStringLiteral("CQ RU W9XYZ EN37"), -8, 1000));
    check(u.ntx == 2, "FT Roundup answer: Tx2");
    checkText(u.txMessage, "W9XYZ K5PTB 549 NJ", "FT Roundup answer: RST and state");
    r.over("answer");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ R 579 WI"), -8, 1000));
    check(u.ntx == 4 && u.progress == P::Rogers, "FT Roundup answer: their R 579 WI gets RR73");
    checkText(r.seq.xRcvd(), "579 WI", "FT Roundup answer: the exchange received (9256-9260)");
    u = r.over("answer");
    check(u.qsoComplete.has_value(), "FT Roundup answer: sending RR73 completes the QSO");
    if (u.qsoComplete) {
        checkText(u.qsoComplete->rptSent, "549", "FT Roundup answer: the report sent is the exchange's RST");
        checkText(u.qsoComplete->rptRcvd, "579", "FT Roundup answer: the report received is the exchange's RST");
    }
}

// EU VHF: Tx1 stays, the exchange carries a serial number and the other station's grid.
void testEuVhf()
{
    Rig r(Ft8SpecOp::EuVhf);
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    r.over("EU");
    Ft8SeqUpdate u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ JO65"), -8));
    check(u.ntx == 2 && u.progress == P::Report, "EU VHF: a plain grid call gets Tx2");
    checkText(u.txMessage, "<W9XYZ> <K5PTB> 540001 EM13KL", "EU VHF: Tx2");
    r.over("EU");
    checkText(r.seq.xSent(), "540001 EM13KL", "EU VHF: the exchange sent is the last 13 characters of Tx2 (8056)");
    u = r.seq.onDecode(dec(QStringLiteral("<K5PTB> <W9XYZ> R 570002 JO65AB"), -8));
    check(u.processed && u.ntx == 4 && u.progress == P::Rogers, "EU VHF: their R exchange gets RR73");
    checkText(r.seq.xRcvd(), "570002 JO65AB", "EU VHF: the exchange received (7531)");
    checkText(u.dxCall, "W9XYZ", "EU VHF: the DX call");
    r.over("EU");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ 73"), -8));
    const Ft8QsoComplete q = r.seq.currentQso();
    checkText(q.rptSent, "54", "EU VHF: the report sent is the exchange's RS (10565)");
    checkText(q.rptRcvd, "57", "EU VHF: the report received is the exchange's RS (10566)");
    checkText(q.dxGrid, "JO65AB", "EU VHF: the logged grid is the exchange's (10567)");
    checkText(q.xSent, "540001 EM13KL", "EU VHF: exchange sent");
    checkText(q.xRcvd, "570002 JO65AB", "EU VHF: exchange received");
    // An EU VHF message from a station that is not the one we work is ignored when it was not double-clicked (9101).
    Rig r2(Ft8SpecOp::EuVhf);
    r2.seq.onDoubleClick(dec(QStringLiteral("CQ TEST W9XYZ EN37"), -8));
    u = r2.seq.onDecode(dec(QStringLiteral("<K5PTB> <N0ABC> 570002 JO65AB"), -8));
    checkText(u.dxCall, "W9XYZ", "EU VHF: another station's exchange does not take the QSO");
}

// A decode of another activity: the hint (9065-9095).
void testHints()
{
    Rig r(Ft8SpecOp::NaVhf);
    Ft8SeqUpdate u = r.seq.onDoubleClick(dec(QStringLiteral("K5PTB W9XYZ 3A WI"), -8));
    check(u.activityHint.contains("Field Day"), "a Field Day exchange in NA VHF hints at Field Day");
    Rig r2(Ft8SpecOp::None);
    u = r2.seq.onDoubleClick(dec(QStringLiteral("K5PTB W9XYZ 579 WI"), -8));
    check(u.activityHint.contains("FT Roundup"), "an FT Roundup exchange with no activity hints at FT Roundup");
    u = r2.seq.onDoubleClick(dec(QStringLiteral("K5PTB W9XYZ JO65"), -8));
    check(u.activityHint.isEmpty(), "a plain call gives no hint");
}

// FT4 FT Roundup: a double-click within 3 s of an RR73 puts "TU; " before Tx3.
void testTuMessage()
{
    Rig r(Ft8SpecOp::Rtty, "", "NJ", true, false);
    r.seq.onDoubleClick(dec(QStringLiteral("CQ RU W9XYZ EN37"), -8, 1000, 45));
    r.over("FT4");
    r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ 579 WI"), -8, 1000, 45));
    r.over("FT4");     // Tx3
    // RR73 arrives, and a new caller is double-clicked at once.
    r.seq.onDecode(dec(QStringLiteral("K5PTB W9XYZ RR73"), -8, 1000, 45));
    Ft8SeqUpdate u = r.seq.onDoubleClick(dec(QStringLiteral("CQ RU N0ABC FN42"), -8, 1200, 45));
    check(u.processed, "TU: the double-click is processed");
    check(r.seq.txSet().tx[2].startsWith("TU; N0ABC K5PTB R "), "FT4 FT Roundup: Tx3 starts with TU; after RR73 and a double-click");
    packs(r.seq.txSet().tx[2], "TU");
    r.clock = r.clock.addSecs(10);     // the RR73 is 10 s old: no TU;
    u = r.seq.onDoubleClick(dec(QStringLiteral("CQ RU N0ABC FN42"), -8, 1200, 45));
    check(!r.seq.txSet().tx[2].startsWith("TU; "), "no TU; when the RR73 is older than 3 s");
    Rig r8(Ft8SpecOp::Rtty, "", "NJ", false, false);
    r8.seq.onDoubleClick(dec(QStringLiteral("CQ RU W9XYZ EN37"), -8));
    check(!r8.seq.txSet().tx[2].startsWith("TU; "), "no TU; in FT8");
}

// ---- the logging side --------------------------------------------------------------------------------------------

void testLogRules()
{
    // on_logQSOButton_clicked (10556-10590)
    Ft8Contest::LogFields f = Ft8Contest::logFields(Ft8SpecOp::NaVhf, "EM13KL", "EN37", "", "", "", "", false);
    check(f.xSent == "EM13" && f.xRcvd == "EN37", "NA VHF: exchange is the 4-character grids");
    f = Ft8Contest::logFields(Ft8SpecOp::NaVhf, "EM13KL", "", "", "", "", "", true);
    check(f.xRcvd == "ZZ00", "NA VHF with ZZ00 on: an empty grid gives ZZ00 in the exchange");
    f = Ft8Contest::logFields(Ft8SpecOp::NaVhf, "EM13KL", "", "", "", "", "", false);
    check(f.xRcvd.isEmpty(), "NA VHF without ZZ00: the exchange stays empty");
    f = Ft8Contest::logFields(Ft8SpecOp::Rtty, "EM13", "", "549 NJ", "579 WI", "", "", false);
    check(f.rptSent == "549" && f.rptRcvd == "579" && f.xSent == "549 NJ", "FT Roundup: the reports are the first words");
    f = Ft8Contest::logFields(Ft8SpecOp::FieldDay, "EM13", "", "6A SNJ", "3A WI", "", "", false);
    check(f.rptSent == "6A" && f.rptRcvd == "3A", "Field Day: the reports are the first words");

    // LogQSO::accept (logqso.cpp:379-426)
    Ft8LogQso q;
    q.call = "W9XYZ";
    q.grid = "EN37MK";
    q.xSent = "EM13";
    q.xRcvd = "EN37";
    QString why;
    check(Ft8Contest::finalizeQso(Ft8SpecOp::NaVhf, q, &why) && q.grid == "EN37", "NA VHF logs the exchange grid");
    q.grid = "EN37MK";
    check(Ft8Contest::finalizeQso(Ft8SpecOp::ArrlDigi, q, &why) && q.grid == "EN37MK", "ARRL Digi keeps the dialog's grid");
    q.xRcvd.clear();
    why.clear();
    check(!Ft8Contest::finalizeQso(Ft8SpecOp::WwDigi, q, &why) && why.contains("exchange"), "no exchange received: refused");
    check(Ft8Contest::finalizeQso(Ft8SpecOp::None, q, &why), "no activity: nothing is checked");
    Ft8LogQso rq;
    rq.xSent = "549 NJ";
    rq.xRcvd = "579 WI";
    rq.rptSent = "-12";
    rq.rptRcvd = "";
    check(Ft8Contest::finalizeQso(Ft8SpecOp::Rtty, rq, &why) && rq.rptSent == "549" && rq.rptRcvd == "579",
          "FT Roundup: a report that is not in the exchange is replaced");

    // The decision (logqso.cpp:353-354).
    Ft8PocConfig::Logging l;
    l.autoLog = true;
    l.contestingOnly = true;
    check(Ft8Log::decide(l) == Ft8Log::Action::Prompt, "auto log, contesting only, no activity: the dialog shows");
    for (Ft8SpecOp op : Ft8Contest::all())
        check(Ft8Log::decide(l, op) == Ft8Log::Action::Auto, QString("auto log in %1: logged without the dialog").arg(Ft8Contest::indicatorText(op)));
    l.autoLog = false;
    l.promptToLog = true;
    check(Ft8Log::decide(l, Ft8SpecOp::NaVhf) == Ft8Log::Action::Prompt, "prompt to log in an activity: the dialog shows");
    l.promptToLog = false;
    check(Ft8Log::decide(l, Ft8SpecOp::NaVhf) == Ft8Log::Action::None, "neither: nothing happens");

    // The comments (logqso.cpp:296-349).
    Ft8PocConfig::Logging cl;
    cl.specOpInComments = true;
    Ft8PocConfig::Contest nc = contestOf(Ft8SpecOp::Rtty);
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::Rtty, nc, cl, "x"), "FT Roundup messages", "comments: the activity's name");
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, nc, cl, ""), "NA VHF Contest", "comments: NA VHF Contest");
    nc.individualContestName = true;
    nc.contestName = "SPRT";
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, nc, cl, ""), "SPRT Contest", "comments: the individual contest name");
    nc.contestName.clear();
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, nc, cl, "keep"), "keep", "comments: no name set: unchanged");
    cl.remember.saveComments = true;
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, contestOf(Ft8SpecOp::NaVhf), cl, "keep"), "keep", "comments: Retain wins");
    cl.remember.saveComments = false;
    cl.reportInComments = true;
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, contestOf(Ft8SpecOp::NaVhf), cl, "keep"), "keep", "comments: dB reports win");
    cl.reportInComments = false;
    cl.specOpInComments = false;
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::NaVhf, contestOf(Ft8SpecOp::NaVhf), cl, "keep"), "keep", "comments: setting off");
    cl.specOpInComments = true;
    checkText(Ft8Contest::commentsFor(Ft8SpecOp::None, contestOf(Ft8SpecOp::None), cl, "old"), "", "comments: no activity clears them (346-349)");

    // The ADIF record's contest fields (logbook.cpp:150-178).
    Ft8LogQso a;
    a.call = "W9XYZ";
    a.mode = "FT8";
    a.on = a.off = QDateTime(QDate(2026, 12, 10), QTime(12, 3, 17), QTimeZone::utc());
    a.band = "20m";
    a.myCall = "K5PTB";
    a.specOp = Ft8SpecOp::FieldDay;
    a.xSent = "6A SNJ";
    a.xRcvd = "3A WI";
    const QString fd = QString::fromLatin1(Ft8Log::qsoToAdif(a));
    check(fd.contains("<contest_id:14>ARRL-FIELD-DAY <SRX_STRING:5>3A WI <class:2>3A <arrl_sect:2>WI"),
          "ADIF: Field Day class and section");
    a.specOp = Ft8SpecOp::Rtty;
    a.xSent = "549 0001";
    a.xRcvd = "579 WI";
    const QString ru = QString::fromLatin1(Ft8Log::qsoToAdif(a));
    check(ru.contains("<state:2>WI") && ru.contains("<stx:4>0001"), "ADIF: FT Roundup state and serial");
    a.specOp = Ft8SpecOp::EuVhf;
    a.xSent = "540001 EM13KL";
    a.xRcvd = "570002 JO65AB";
    const QString eu = QString::fromLatin1(Ft8Log::qsoToAdif(a));
    check(eu.contains("<stx:4>0001") && eu.contains("<srx:4>0002"), "ADIF: EU VHF serials");
    a.specOp = Ft8SpecOp::NaVhf;
    a.xSent = "EM13";
    a.xRcvd = "EN37";
    check(!QString::fromLatin1(Ft8Log::qsoToAdif(a)).contains("contest_id"), "ADIF: NA VHF has no contest fields");
}

void testCabrillo()
{
    QTemporaryDir dir;
    check(dir.isValid(), "temp dir");
    const QString path = Ft8CabrilloLog::filePath(dir.path());
    Ft8CabrilloLog log;
    log.setPath(path);
    check(log.count() == 0, "an absent file is an empty log");
    const QDateTime t1(QDate(2026, 12, 10), QTime(12, 3, 17), QTimeZone::utc());
    const QDateTime t0 = t1.addSecs(-300);
    QString why;
    check(!log.add(14075500, "FT8", t1, "", "EM13", "EN37", &why), "no call: refused");
    check(!log.add(14075500, "FT8", t1, "W9XYZ", "", "EN37", &why), "no exchange sent: refused");
    check(log.count() == 0, "a refused QSO is not added");
    // Added out of order: the export is by time.
    check(log.add(14075500, "FT8", t1, "W9XYZ", "EM13", "EN37", &why), "add");
    check(log.add(50314500, "FT8", t0, "K1ABC", "EM13", "FN42", &why), "add (earlier)");
    checkText(log.qsoLines("K5PTB"),
              "QSO:    50 DG 2026-12-10 1158 K5PTB        EM13          K1ABC        FN42         \n"
              "QSO: 14075 DG 2026-12-10 1203 K5PTB        EM13          W9XYZ        EN37         \n",
              "Cabrillo QSO lines: 6 m is \"50\", HF is the kHz, sorted by time, padded as CabrilloLog.cpp:268-274");
    // The file persists and reloads.
    Ft8CabrilloLog again;
    again.setPath(path);
    check(again.count() == 2 && again.qsos() == log.qsos(), "the log is read back from its file");
    check(QFileInfo(path).dir().absolutePath() == QFileInfo(dir.path()).absoluteFilePath(), "the log file is in the folder given");
    // Frequencies (CabrilloLog.cpp:154-176).
    checkText(Ft8CabrilloLog::frequencyString(144174000), "144", "2 m is 144");
    checkText(Ft8CabrilloLog::frequencyString(432065000), "432", "70 cm is 432");
    checkText(Ft8CabrilloLog::frequencyString(1296500000), "1.2G", "23 cm is 1.2G");
    checkText(Ft8CabrilloLog::frequencyString(7075500), "7075", "40 m is its kHz");
    // The whole file against ExportCabrillo.cpp:77-128.
    Ft8PocConfig::Contest::Cabrillo h;
    h.location = "SNJ";
    h.contest = "ARRL-RTTY";
    h.callsign = "K5PTB";
    h.categoryOperator = "SINGLE-OP";
    h.categoryTransmitter = "ONE";
    h.categoryPower = "LOW";
    h.categoryAssisted = "NON-ASSISTED";
    h.categoryBand = "ALL";
    h.claimedScore = "12";
    h.operators = "K5PTB";
    h.club = "LAARK";
    h.name = "Paul";
    h.address1 = "1 Main St";
    h.address2 = "Little Rock, AR";
    const QString want =
        "START-OF-LOG:3.0\nLOCATION: SNJ\nCONTEST: ARRL-RTTY\nCALLSIGN: K5PTB\nCATEGORY-OPERATOR: SINGLE-OP\n"
        "CATEGORY-TRANSMITTER: ONE\nCATEGORY-POWER: LOW\nCATEGORY-ASSISTED: NON-ASSISTED\nCATEGORY-BAND: ALL\n"
        "CLAIMED-SCORE: 12\nOPERATORS: K5PTB\nCLUB: LAARK\nNAME: Paul\nADDRESS: 1 Main St\nADDRESS: Little Rock, AR\n"
        + log.qsoLines("K5PTB") + "END-OF-LOG:\n";
    checkText(log.exportText(h, "K5PTB"), want, "the Cabrillo file: header, QSO lines, END-OF-LOG");
    const QString out = dir.filePath("export.cbr");
    QFile written(out);   // read in Text mode: the file has the platform's line ends
    check(log.exportTo(out, h, "K5PTB") && written.open(QIODevice::ReadOnly | QIODevice::Text)
              && QString::fromUtf8(written.readAll()) == want,
          "the file is written where it is told");
    check(!log.exportTo(dir.filePath("no/such/dir/x.cbr"), h, "K5PTB", &why) && !why.isEmpty(), "an unwritable export says why");
    // Reset.
    check(log.reset() && log.count() == 0, "reset empties the log");
    Ft8CabrilloLog third;
    third.setPath(path);
    check(third.count() == 0, "reset is saved");
    check(log.exportText(h, "K5PTB").contains("ADDRESS: Little Rock, AR\nEND-OF-LOG:\n"), "an empty log exports a header only");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testRules();
    testMessages();
    const CqCase cases[] = {
        {"NA VHF CQ", Ft8SpecOp::NaVhf, "", "", "CQ TEST K5PTB EM13", "K5PTB W9XYZ EN37", -8,
         "W9XYZ K5PTB R EM13", 3, P::RogerReport, "EM13", "EN37", "", "", "", "", "EN37"},
        {"WW Digi CQ", Ft8SpecOp::WwDigi, "", "", "CQ WW K5PTB EM13", "K5PTB W9XYZ EN37", -8,
         "W9XYZ K5PTB R EM13", 3, P::RogerReport, "EM13", "EN37", "", "", "", "", "EN37"},
        {"ARRL Digi CQ", Ft8SpecOp::ArrlDigi, "", "", "CQ TEST K5PTB EM13", "K5PTB W9XYZ EN37", -8,
         "W9XYZ K5PTB R EM13", 3, P::RogerReport, "EM13", "EN37", "", "", "", "", "EN37"},
        {"Field Day CQ", Ft8SpecOp::FieldDay, "6A SNJ", "", "CQ FD K5PTB EM13", "K5PTB W9XYZ 3A WI", -8,
         "W9XYZ K5PTB R 6A SNJ", 3, P::RogerReport, "6A SNJ", "3A WI", "6A SNJ", "3A WI", "6A", "3A", ""},
        {"FT Roundup CQ", Ft8SpecOp::Rtty, "", "NJ", "CQ RU K5PTB EM13", "K5PTB W9XYZ 579 WI", -8,
         "W9XYZ K5PTB R 549 NJ", 3, P::RogerReport, "549 NJ", "579 WI", "549 NJ", "579 WI", "549", "579", ""},
    };
    for (const CqCase& c : cases) testCqTranscript(c);
    testAnswerNaVhf();
    testAnswerFieldDay();
    testAnswerRtty();
    testEuVhf();
    testHints();
    testTuMessage();
    testLogRules();
    testCabrillo();
    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

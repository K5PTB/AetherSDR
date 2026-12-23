#include "models/Ft8QsoSequencer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>

#include <cstdio>

// The FT8 auto-sequencer, pure: QSO transcripts replayed as decodes, checking the
// next message and the state after each. A fake generator stands in for
// Ft8StdMessages. Nothing here touches a radio.

namespace {

using namespace AetherSDR;
using P = Ft8QsoProgress;

int g_failed = 0;

#define CHECK(cond, what)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "ft8_qso_sequencer_test: %s:%d: %s\n", __func__, __LINE__, what); \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

#define CHECK_TEXT(got, want)                                                   \
    do {                                                                        \
        if ((got) != QString(want)) {                                           \
            std::fprintf(stderr, "ft8_qso_sequencer_test: %s:%d: got \"%s\" want \"%s\"\n", \
                         __func__, __LINE__, qPrintable(got), want);            \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

QString rpt(int n) { return QString::asprintf("%+03d", n); }

// genStdMsgs for a standard call, FT8 (mainwindow.cpp:9564-9710), in miniature.
Ft8QsoTxSet fakeGen(const Ft8QsoGenInput& in)
{
    Ft8QsoTxSet s;
    s.tx[5] = QStringLiteral("CQ K5PTB EM10");
    if (in.dxCall.isEmpty()) return s;
    const QString t0 = in.dxCall + QStringLiteral(" K5PTB ");
    s.tx[0] = t0 + QStringLiteral("EM10");
    s.tx[1] = t0 + rpt(in.report);
    s.tx[2] = t0 + QStringLiteral("R") + rpt(in.report);
    s.tx[3] = t0 + (in.sendRR73 ? QStringLiteral("RR73") : QStringLiteral("RRR"));
    s.tx[4] = t0 + QStringLiteral("73");
    return s;
}

Ft8SeqDecode dec(const QString& msg, int snr, int hz, qint64 slot = 45)
{
    Ft8SeqDecode d;
    d.message = msg;
    d.snr = snr;
    d.hz = hz;
    d.slotSeconds = slot;
    return d;
}

struct Rig {
    Ft8QsoSequencer seq;
    QDateTime clock = QDateTime(QDate(2026, 12, 9), QTime(12, 0, 17), QTimeZone::utc());

    explicit Rig(bool autoSeq = true, bool call1st = false, bool rr73 = true)
    {
        Ft8SeqSettings s;
        s.myCall = QStringLiteral("K5PTB");
        s.autoSeq = autoSeq;
        s.call1st = call1st;
        s.sendRR73 = rr73;
        seq.setSettings(s);
        seq.setGenerator(fakeGen);
        seq.setClock([this] { return clock; });
        seq.regenerate();
    }
};

// FT4 QSOs on the air (KE2UK and WA4MAE, 2026-12-19): each answered a CQ and sent 73 after their RR73, and neither was
// reported (no Log QSO prompt) because an FT8 QSO earlier in the session already had been: the once-per-QSO guard
// was cleared only by clearing the DX Call. Here a QSO where we called CQ, then two where we answered one, in FT4
// on one sequencer: each is reported once.
void testEveryQsoOfASessionIsReported()
{
    Rig r(true, true);   // Auto Seq and Call 1st, as when calling CQ
    Ft8SeqSettings s = r.seq.settings();
    s.ft4 = true;
    r.seq.setSettings(s);
    r.seq.regenerate();
    r.clock = QDateTime(QDate(2026, 12, 19), QTime(18, 41, 15, 500), QTimeZone::utc());
    const auto over = [&r] {
        r.clock = r.clock.addMSecs(500);
        auto started = r.seq.onTxStarted();
        r.clock = r.clock.addMSecs(5000);
        r.seq.onTxFinished();
        r.clock = r.clock.addMSecs(2000);
        return started;
    };
    int slot = 18 * 3600 + 41 * 60 + 15;

    // 1: we call CQ; K0LLT answers; their 73 to our RR73 completes it (9218).
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    over();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB K0LLT EN34"), 8, 2204, slot += 15));
    CHECK(u.ntx == 2 && u.progress == P::Report, "1: their call to our CQ: Tx2");
    over();
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K0LLT R+12"), 6, 2203, slot += 15));
    CHECK(u.ntx == 4, "1: their R+report: Tx4 (RR73)");
    u = over();
    CHECK(u.qsoComplete.has_value(), "1: RR73 sent: reported");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K0LLT 73"), 4, 2204, slot += 15));
    CHECK(!u.qsoComplete, "1: their 73 after it: not reported twice");

    // 2 and 3: we answer a CQ; their RR73; our 73 completes it (8108).
    for (const char* call : {"KE2UK", "WA4MAE"}) {
        u = r.seq.onDoubleClick(dec(QStringLiteral("CQ %1 FN20").arg(QLatin1String(call)), 0, 1669, slot += 15));
        CHECK(u.processed && u.enableTx && u.ntx == 1, "double-click on a CQ: Tx1");
        over();
        u = r.seq.onDecode(dec(QStringLiteral("K5PTB %1 -11").arg(QLatin1String(call)), 0, 1669, slot += 15));
        CHECK(u.ntx == 3, "their report: Tx3");
        over();
        u = r.seq.onDecode(dec(QStringLiteral("K5PTB %1 RR73").arg(QLatin1String(call)), -6, 1670, slot += 15));
        CHECK(u.ntx == 5, "their RR73: Tx5");
        u = over();
        CHECK(u.qsoComplete.has_value(), "our 73 starts: this QSO is reported too");
        CHECK_TEXT(u.qsoComplete->dxCall, call);
    }
}

// WSJT-X 9098-9102 (grid -> Tx2), 9164 ff (report, R+report, RR73), 8106-8143
// WSJT-X 9098-9102 (grid -> Tx2), 9164 ff (report, R+report, RR73), 8106-8143
// (73 sent: log, disable, back to CQ), quick call 9450.
void testAnswerCq()
{
    Rig r;
    auto u = r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    CHECK(u.processed && u.enableTx, "double-click on a CQ enables Tx");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "Tx1, REPLYING");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB EM10");
    CHECK_TEXT(u.dxCall, "W1AW");
    CHECK_TEXT(u.dxGrid, "FN31");
    CHECK(u.report == -8, "the report is the decode's SNR");
    CHECK(u.txFreq && *u.txFreq == 1000 && u.rxFreq && *u.rxFreq == 1000, "Tx and Rx follow the CQ");
    CHECK(u.txFirst && *u.txFirst, "slot parity gives Tx even/1st");
    r.seq.onTxStarted();
    r.seq.onTxFinished();

    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1000));
    CHECK(u.ntx == 3 && u.progress == P::RogerReport, "their report: Tx3, ROGER_REPORT");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB R-12");
    CHECK_TEXT(u.rptRcvd, "-10");
    CHECK(!u.enableTx && !u.disableTx, "no change to Enable Tx mid-QSO");
    r.seq.onTxStarted();
    r.seq.onTxFinished();

    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW RR73"), -12, 1000));
    CHECK(u.ntx == 5 && u.progress == P::Signoff, "RR73: Tx5, SIGNOFF");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB 73");
    CHECK(!u.qsoComplete, "not complete until our 73 starts");
    u = r.seq.onTxStarted();
    CHECK(u.qsoComplete.has_value(), "qsoComplete when our 73 starts");
    CHECK_TEXT(u.qsoComplete->dxCall, "W1AW");
    CHECK_TEXT(u.qsoComplete->dxGrid, "FN31");
    CHECK_TEXT(u.qsoComplete->rptSent, "-12");   // the last report sent: Tx3
    CHECK_TEXT(u.qsoComplete->rptRcvd, "-10");
    CHECK(u.disableTx, "Tx disabled after 73");
    CHECK(u.ntx == 6 && u.progress == P::Calling, "back to CQ, CALLING");
}

// 7018-7031 (CQ: First), 9098, 9250 (R+report), 8108 (RR73 sent logs).
void testCallCq()
{
    Rig r(true, true);
    auto u = r.seq.onSelectTx(6, true);
    CHECK(u.ntx == 6 && u.progress == P::Calling, "CQ selected");
    CHECK_TEXT(u.txMessage, "CQ K5PTB EM10");
    u = r.seq.onEnableTx(true);
    CHECK(u.enableTx, "Enable Tx");
    r.seq.onTxStarted();
    CHECK(r.seq.callingCq(), "calling CQ");
    r.seq.onTxFinished();

    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0XYZ EN34"), -3, 1800));
    CHECK(u.processed, "Call 1st picks the caller");
    CHECK(u.ntx == 2 && u.progress == P::Report, "Tx2, REPORT");
    CHECK_TEXT(u.txMessage, "N0XYZ K5PTB -03");
    CHECK_TEXT(u.dxCall, "N0XYZ");
    CHECK(!u.txFreq, "Tx stays on our CQ frequency: the caller addressed us");

    // a second caller in the same slot does not take over
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB AA1BB FN42"), -1, 900));
    CHECK_TEXT(u.dxCall, "N0XYZ");
    CHECK(u.ntx == 2, "still working the first");
    r.seq.onTxStarted();
    r.seq.onTxFinished();

    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0XYZ R-05"), -4, 1800, 60));
    CHECK(u.ntx == 4 && u.progress == P::Rogers, "R+report: Tx4, ROGERS");
    CHECK_TEXT(u.txMessage, "N0XYZ K5PTB RR73");
    CHECK_TEXT(u.rptRcvd, "-05");
    u = r.seq.onTxStarted();
    CHECK(u.qsoComplete && u.disableTx, "RR73 sent: complete, Tx off");
    CHECK_TEXT(u.qsoComplete->rptSent, "-03");
}

// Without Call 1st a caller is not picked (respond "CQ: None").
void testNoCall1stDoesNotPick()
{
    Rig r(true, false);
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    r.seq.onTxStarted();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0XYZ EN34"), -3, 1800));
    CHECK(!u.processed && u.dxCall.isEmpty(), "caller left to the operator");
    u = r.seq.onDoubleClick(dec(QStringLiteral("K5PTB N0XYZ EN34"), -3, 1800));
    CHECK(u.ntx == 2 && u.progress == P::Report, "double-click on the caller: Tx2");
}

// 9250: we sent Tx1, they answer R+report straight away.
void testSkippedStepRPlusReport()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW R-09"), -7, 1000));
    CHECK(u.ntx == 4 && u.progress == P::Rogers, "skipped step: Tx4, ROGERS");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB RR73");
    CHECK_TEXT(u.rptRcvd, "-09");
}

// 9164-9226: RRR is acknowledged with 73 exactly like RR73; our RRR waits for their 73.
void testRrrVersusRr73()
{
    {
        Rig r;
        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
        r.seq.onTxStarted();
        r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1000));
        r.seq.onTxStarted();
        auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW RRR"), -12, 1000));
        CHECK(u.ntx == 5 && u.progress == P::Signoff, "RRR: Tx5, SIGNOFF");
    }
    {
        Rig r(true, false, false);      // we send RRR, not RR73
        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
        r.seq.onTxStarted();
        auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW R-09"), -7, 1000));
        CHECK_TEXT(u.txMessage, "W1AW K5PTB RRR");
        u = r.seq.onTxStarted();
        CHECK(!u.qsoComplete && !u.disableTx, "RRR is not a 73: keep sending");
        u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW 73"), -7, 1000));
        CHECK(u.qsoComplete.has_value(), "their 73 completes the QSO");
        CHECK(u.disableTx, "and stops Tx (Auto Seq)");
        CHECK(u.ntx == 6 && u.progress == P::Signoff, "CQ next, SIGNOFF");
    }
}

// 7532-7540 and 7541-7548: a decode that is not for us must not advance the
// QSO; the station we call answering someone else on our frequency halts Tx.
void testWorkingSomeoneElse()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    auto u = r.seq.onDecode(dec(QStringLiteral("N0XYZ W1AW -05"), -2, 2200));
    CHECK(!u.processed && !u.haltTx, "someone else's exchange, elsewhere: ignored");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "state unchanged");
    u = r.seq.onDecode(dec(QStringLiteral("N0XYZ K1ABC -05"), -2, 2200));
    CHECK(!u.processed && u.ntx == 1, "an unrelated exchange: ignored");
    u = r.seq.onDecode(dec(QStringLiteral("N0XYZ W1AW -05"), -2, 1010));
    CHECK(u.haltTx && u.disableTx, "W1AW answers another caller on our frequency: halt");
    CHECK(u.haltReason == QLatin1String("Stopped: W1AW answered N0XYZ on your Tx frequency"),
          "... and says why, so it does not read as the operator's Halt");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "state unchanged by the halt");
}

// 8125-8143: Disable Tx after 73.
void testDisableTxAfter73()
{
    for (const bool disable : {true, false}) {
        Rig r(false);                   // Auto Seq off: only the setting counts
        auto s = r.seq.settings();
        s.disableTxOn73 = disable;
        r.seq.setSettings(s);
        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
        r.seq.onSelectTx(5, true);
        auto u = r.seq.onTxStarted();
        CHECK(u.disableTx == disable, "Disable Tx after sending 73 is honored");
        CHECK(u.qsoComplete.has_value(), "the QSO is complete either way");
        CHECK(u.ntx == 5, "without Auto Seq the selection stays on Tx5");
    }
}

// 12290: Halt stops at once and does not reset the QSO.
void testHalt()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    r.seq.onTxStarted();
    auto u = r.seq.onHalt();
    CHECK(u.haltTx && u.disableTx && !u.txEnabled, "Halt stops and disables Tx");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "the QSO state is kept");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1000));
    CHECK(!u.processed, "no auto-sequencing while Tx is off");
}

// 8981: the final 73 of our own QSO is not a CQ to answer.
void testDoubleClickOnFinal73()
{
    Rig r;
    auto u = r.seq.onDoubleClick(dec(QStringLiteral("K5PTB W1AW 73"), -5, 1000));
    CHECK(!u.processed, "double-click on the 73 to us: nothing");
}

// 9022-9037: Hold Tx Freq keeps the Tx offset, Shift moves it anyway.
void testHoldTxFreq()
{
    Rig r;
    auto s = r.seq.settings();
    s.holdTxFreq = true;
    r.seq.setSettings(s);
    r.seq.setTxFreq(1500);
    auto u = r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    CHECK(!u.txFreq && r.seq.txFreq() == 1500, "Tx offset held");
    CHECK(u.rxFreq && *u.rxFreq == 1000, "Rx offset follows");
    u = r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), {true, false, false});
    CHECK(u.txFreq && *u.txFreq == 1000, "Shift moves Tx");
    CHECK(!u.rxFreq, "and leaves Rx");
}

// 8542: calling CQ forces Call 1st.
void testForceCall1st()
{
    Rig r(false, false);
    auto s = r.seq.settings();
    s.forceCall1st = true;
    r.seq.setSettings(s);
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    auto u = r.seq.onTxStarted();
    CHECK(u.autoSeqForcedOn && r.seq.settings().autoSeq && r.seq.settings().call1st, "forced on");
}

// 7504-7511 (acceptable_73): a free-text 73 near our frequencies counts only
// once the QSO has reached ROGER_REPORT; before that it is ignored.
void testFreeText73NeedsRogerReport()
{
    Rig r(true, true);
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0XYZ EN34"), -3, 1800));
    CHECK(u.ntx == 2 && u.progress == P::Report, "working N0XYZ: Tx2, REPORT");
    r.seq.onTxStarted();            // our report goes out: no longer calling CQ (8079)
    r.seq.onTxFinished();
    CHECK(!r.seq.callingCq(), "Tx2 sent, not calling CQ");

    Ft8SeqDecode tnx = dec(QStringLiteral("TNX 73 GL"), -5, 1800, 60);
    tnx.standard = false;
    u = r.seq.onDecode(tnx);
    CHECK(!u.processed, "a free-text 73 at REPORT is not acted on");
    CHECK(u.ntx == 2 && u.progress == P::Report, "still Tx2, REPORT");

    r.seq.onSelectTx(3, true);
    CHECK(r.seq.progress() == P::RogerReport, "Tx3 now: ROGER_REPORT");
    u = r.seq.onDecode(tnx);
    CHECK(u.processed, "the same free-text 73 at ROGER_REPORT is acted on");
}

// Nothing is sequenced without an operator call (TX-DESIGN safety).
void testNoCallNoSequencing()
{
    Rig r;
    auto s = r.seq.settings();
    s.myCall.clear();
    r.seq.setSettings(s);
    auto u = r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000));
    CHECK(!u.processed && !u.enableTx, "no My Call, no QSO");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testAnswerCq();
    testEveryQsoOfASessionIsReported();
    testCallCq();
    testNoCall1stDoesNotPick();
    testSkippedStepRPlusReport();
    testRrrVersusRr73();
    testWorkingSomeoneElse();
    testDisableTxAfter73();
    testHalt();
    testDoubleClickOnFinal73();
    testHoldTxFreq();
    testForceCall1st();
    testFreeText73NeedsRogerReport();
    testNoCallNoSequencing();
    if (g_failed) return 1;
    std::printf("ft8_qso_sequencer_test: ok\n");
    return 0;
}

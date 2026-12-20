#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>

#include <cstdio>

// FT8 Hound mode (sprint item 15), pure: a Hound calling a regular Fox, replayed as decodes. WSJT-X 3.0.2's
// mainwindow.cpp:7385-7428 (the decode branch), 14261 (hound_reply), 7811-7840 and 7888-7892 (what the Tx start does),
// 8321-8336 (the Hound watchdog), 8848, 8965, 9017, 9032 (what a double-click does). The messages are made by the
// real Ft8QsoGen. Nothing here touches a radio.

namespace {

using namespace AetherSDR;
using P = Ft8QsoProgress;

int g_failed = 0;

#define CHECK(cond, what)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "ft8_hound_test: %s:%d: %s\n", __func__, __LINE__, what); \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

#define CHECK_TEXT(got, want)                                                   \
    do {                                                                        \
        if ((got) != QString(want)) {                                           \
            std::fprintf(stderr, "ft8_hound_test: %s:%d: got \"%s\" want \"%s\"\n", \
                         __func__, __LINE__, qPrintable(got), want);            \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

Ft8SeqDecode dec(const QString& msg, int snr, int hz, qint64 slot)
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
    QDateTime clock = QDateTime(QDate(2026, 12, 10), QTime(12, 0, 2), QTimeZone::utc());
    int randomCalls = 0;

    explicit Rig(Ft8SpecOp op = Ft8SpecOp::Hound, bool autoSeq = true)
    {
        gen.setStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"));
        gen.setActivity(op);
        Ft8SeqSettings s;
        s.myCall = QStringLiteral("K5PTB");
        s.myGrid = QStringLiteral("EM10");
        s.autoSeq = autoSeq;
        s.specOp = op;
        s.sendRR73 = true;
        seq.setSettings(s);
        seq.setGenerator([this](const Ft8QsoGenInput& in) { return gen.generate(in); });
        seq.setClock([this] { return clock; });
        seq.setRandom([this](int lo, int hi) { ++randomCalls; return (lo + hi) / 2; });
        seq.setTxFreq(1500);
        seq.regenerate();
    }
    void advance(int seconds) { clock = clock.addSecs(seconds); }
};

// A Hound answers the Fox's CQ (slot :30, the Fox's), gets a report in the Fox's next slot, sends R+report on the
// Fox's frequency, and logs the QSO at the RR73.
void testFullQso()
{
    Rig r;
    auto u = r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    CHECK(u.processed && u.enableTx, "double-click on the Fox's CQ enables Tx");
    CHECK_TEXT(u.dxCall, "KH1/KH7Z");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "Tx1, REPLYING");
    CHECK_TEXT(u.txMessage, "<KH1/KH7Z> K5PTB EM10");
    CHECK(u.txFirst && !*u.txFirst, "a Hound never transmits first (8965)");
    CHECK(!u.txFreq, "the Tx offset does not follow the Fox (9032)");
    CHECK(u.rxFreq && *u.rxFreq == 412, "the Rx offset does");
    r.seq.onTxStarted();
    r.seq.onTxFinished();

    // The Fox's report, in the Fox's slot (:00 or :30): SNR -9 as we hear it, the Fox's report to us -12.
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    CHECK(u.processed, "the report is acted on");
    CHECK(u.ntx == 3, "Tx3 is next");
    CHECK_TEXT(u.txMessage, "<KH1/KH7Z> K5PTB R-09");
    CHECK_TEXT(u.rptRcvd, "-12");
    CHECK(u.report == -9, "the report we send is the Fox's SNR");
    CHECK(u.txFreq && *u.txFreq == 416, "Tx3 goes out on the Fox's frequency (14269)");
    CHECK(!u.disableTx && !u.haltTx, "Tx stays on");

    // The first Tx3 is on the Fox's frequency; after it the offset moves 300 Hz up (the Fox is below 600 Hz).
    u = r.seq.onTxStarted();
    CHECK(u.ntx == 3, "Tx3 is what starts");
    u = r.seq.onTxFinished();
    CHECK(u.txFreq && *u.txFreq == 716, "a second Tx3 moves off the Fox's frequency (7831-7836)");

    // The Fox's RR73: stop and log, with what was sent and received.
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z RR73"), -9, 416, 30));
    CHECK(u.haltTx && u.disableTx, "RR73 stops transmit");
    CHECK(u.qsoComplete.has_value(), "RR73 completes the QSO");
    CHECK_TEXT(u.qsoComplete->dxCall, "KH1/KH7Z");
    CHECK_TEXT(u.qsoComplete->rptSent, "-09");
    CHECK_TEXT(u.qsoComplete->rptRcvd, "-12");
}

// The Fox's dual message "<hound1> RR73; <hound2> <Fox> -08": for us as hound2 it is the report, for us as hound1
// it is the RR73 (the dual message of 7388-7396).
void testDualMessage()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    auto u = r.seq.onDecode(dec(QStringLiteral("W9XYZ RR73; K5PTB <KH1/KH7Z> -15"), -7, 520, 0));
    CHECK(u.processed && u.ntx == 3, "named second in a dual message: the report");
    CHECK_TEXT(u.rptRcvd, "-15");
    CHECK_TEXT(u.txMessage, "<KH1/KH7Z> K5PTB R-07");
    CHECK(u.txFreq && *u.txFreq == 520, "on the frequency the dual message came in on");
    r.seq.onTxStarted();
    r.seq.onTxFinished();

    u = r.seq.onDecode(dec(QStringLiteral("K5PTB RR73; N5J <KH1/KH7Z> -03"), -7, 520, 30));
    CHECK(u.haltTx && u.qsoComplete.has_value(), "named first in a dual message: logged, Tx stopped");
    CHECK_TEXT(u.qsoComplete->rptRcvd, "-15");
}

// What the other stations say does not touch our QSO: an RR73 or a report from another Fox, a dual message for
// someone else, and a station calling in the Hounds' slot.
void testIgnored()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB OTHER RR73"), -9, 700, 0));
    CHECK(!u.qsoComplete && !u.haltTx, "another Fox's RR73 does not log our QSO");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB OTHER -05"), -9, 700, 0));
    CHECK(u.ntx == 1 && !u.processed, "another Fox's report is not ours");
    u = r.seq.onDecode(dec(QStringLiteral("W9XYZ RR73; N5J <KH1/KH7Z> -03"), -9, 520, 0));
    CHECK(!u.qsoComplete && u.ntx == 1, "a dual message for two other Hounds");
    u = r.seq.onDecode(dec(QStringLiteral("W9XYZ KH7Z -12"), -9, 520, 0));
    CHECK(u.ntx == 1, "a report for another Hound");
    // A double-click on a line of a Hound slot (:15, :45) does nothing (8848)
    Rig r2;
    u = r2.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -4, 1100, 15));
    CHECK(!u.processed && u.dxCall.isEmpty(), "a decode of the wrong slot is ignored");
    u = r2.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -4, 1100, 45));
    CHECK(!u.processed && u.dxCall.isEmpty(), "and the other wrong slot");
}

// 7888-7892: a Hound sends Tx1 or Tx3, whatever is selected; Tx1 may not be left out (8671).
void testTx1OrTx3Only()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    r.seq.onSelectTx(4, false);
    CHECK_TEXT(r.seq.txMessage(), "<KH1/KH7Z> K5PTB EM10");     // Tx4 selected, Tx1 sent
    auto u = r.seq.onTxStarted();
    CHECK(u.ntx == 1, "the over starts as Tx1");
    CHECK(!r.gen.elideTx1Allowed(), "Tx1 cannot be left out");
}

// 7811-7826: below 999 Hz a Hound moves to a random 1000-2998 Hz when it calls (not with Tx3).
void testRandomFrequency()
{
    Rig r;
    r.seq.setTxFreq(500);
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    auto u = r.seq.state();
    CHECK(r.randomCalls >= 1, "the random source was asked");
    // Enable Tx was turned on by the double-click: the Tx offset moved
    CHECK(r.seq.txFreq() == 1999, "to a random frequency from 1000 up (the test source returns the middle)");
    Rig r2;
    r2.seq.setTxFreq(1500);
    r2.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    CHECK(r2.randomCalls == 0 && r2.seq.txFreq() == 1500, "at 1000 Hz or more it is left alone");
}

// 8321-8336: five minutes after Enable Tx was last clicked a Hound that is still on Tx1 is switched off; the
// label counts down from three minutes.
void testHoundWatchdog()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    CHECK(r.seq.houndWatchdogMinutes() == -1, "nothing at first");
    r.advance(179);
    r.seq.onTick();
    CHECK(r.seq.houndWatchdogMinutes() == -1, "nothing before three minutes");
    r.advance(1);
    CHECK(r.seq.houndWatchdogMinutes() == 2, "HWD:2m at 180 s");
    r.advance(60);
    CHECK(r.seq.houndWatchdogMinutes() == 1, "HWD:1m at 240 s");
    r.advance(59);
    auto u = r.seq.onTick();
    CHECK(!u.disableTx && r.seq.txEnabled(), "still on at 299 s");
    r.advance(1);
    u = r.seq.onTick();
    CHECK(u.disableTx && u.houndWatchdog && !r.seq.txEnabled(), "off at 300 s");
}

// 14270: the Tx3 time-out, 11 periods (165 s).
void testTx3Timeout()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    r.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    r.advance(164);
    auto u = r.seq.onTick();
    CHECK(!u.disableTx, "still calling at 164 s");
    r.advance(1);
    u = r.seq.onTick();
    CHECK(u.disableTx, "Enable Tx off after 165 s of Tx3");
}

// The Fox's answer cannot turn Enable Tx back on after Halt, and a simulated decode never can (a difference from
// WSJT-X, whose hound_reply calls auto_tx_mode(true)).
void testNoRearm()
{
    Rig r;
    r.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    r.seq.onHalt();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    CHECK(u.ntx == 3 && !u.enableTx && !r.seq.txEnabled(), "the report after Halt selects Tx3 but does not arm");

    Rig s;
    s.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    s.seq.onEnableTx(false);
    s.seq.onEnableTx(true);
    s.seq.onEnableTx(false);
    Ft8SeqDecode d = dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0);
    d.simulated = true;
    u = s.seq.onDecode(d);
    CHECK(!u.enableTx && !s.seq.txEnabled(), "a simulated report never arms Enable Tx");

    // RFC #8044 condition 2: a Fox answering after the Hound stopped calling is answered only with the Reply arm.
    Rig off;
    off.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    off.seq.onEnableTx(false);
    u = off.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    CHECK(u.ntx == 3 && !u.enableTx && !off.seq.txEnabled(), "Enable Tx turned off: the Fox's answer does not arm");
    Rig armed;
    armed.seq.onDoubleClick(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30));
    armed.seq.onEnableTx(false);
    CHECK(armed.seq.onReplyButton(true).reply, "(a Hound may arm Reply)");
    u = armed.seq.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    CHECK(u.enableTx && armed.seq.txEnabled() && !armed.seq.replyArmed(), "armed: the Fox's answer is answered, once");
}

// Fox / Hound are not contests: nothing of the contest machinery applies.
void testNotAContest()
{
    CHECK(!Ft8Contest::isContest(Ft8SpecOp::Hound) && !Ft8Contest::isContest(Ft8SpecOp::Fox), "not contests");
    CHECK(Ft8Contest::isContest(Ft8SpecOp::NaVhf), "NA VHF is");
    CHECK(Ft8Contest::forMode(Ft8SpecOp::Hound, true) == Ft8SpecOp::None, "FT4 has no Hound");
    CHECK(Ft8Contest::forMode(Ft8SpecOp::Fox, false) == Ft8SpecOp::Fox, "FT8 has Fox");
    CHECK(Ft8Contest::forMode(Ft8SpecOp::NaVhf, true) == Ft8SpecOp::NaVhf, "the contests are as they were");
    CHECK(Ft8Contest::nexpDecode(Ft8SpecOp::Fox, false) == 6 && Ft8Contest::nexpDecode(Ft8SpecOp::Hound, true) == 39,
          "jt9's nexp_decode 6 and 7 (+32 for single decode)");
    Ft8PocConfig::Contest c;
    c.enabled = true;
    c.selected = 7;
    CHECK(Ft8Contest::activity(c) == Ft8SpecOp::Hound, "id 7 is the Hound");
    c.selected = 6;
    CHECK(Ft8Contest::activity(c) == Ft8SpecOp::Fox, "id 6 is the Fox");
    c.selected = 9;
    CHECK(Ft8Contest::activity(c) == Ft8SpecOp::None, "Q65 Pileup is not an activity here");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testFullQso();
    testDualMessage();
    testIgnored();
    testTx1OrTx3Only();
    testRandomFrequency();
    testHoundWatchdog();
    testTx3Timeout();
    testNoRearm();
    testNotAContest();
    if (g_failed != 0) {
        std::fprintf(stderr, "ft8_hound_test: %d failed\n", g_failed);
        return 1;
    }
    std::puts("ft8_hound_test: ok");
    return 0;
}

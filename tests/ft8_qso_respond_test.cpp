// What lets a decode turn Enable Tx on: Reply, Wait & Call and pounce, each only while the operator has armed
// it (RFC #8044, condition 2), and everything that clears an arm. Also the respond picks ("CQ: First" and the others).
// WSJT-X 3.0.2 widgets/mainwindow.cpp 7018-7125, 6426-6463, 3775-3812, 10096-10236, 7243-7262. Nothing here touches a
// radio.
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8Respond.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>

#include <cstdio>
#include <functional>
#include <string>
#include <vector>

namespace {

using namespace AetherSDR;
using P = Ft8QsoProgress;

int g_failed = 0;

#define CHECK(cond, what)                                                       \
    do {                                                                        \
        if (!(cond)) {                                                          \
            std::fprintf(stderr, "ft8_qso_respond_test: %s:%d: %s\n", __func__, __LINE__, what); \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

#define CHECK_TEXT(got, want)                                                   \
    do {                                                                        \
        if ((got) != QString(want)) {                                           \
            std::fprintf(stderr, "ft8_qso_respond_test: %s:%d: got \"%s\" want \"%s\"\n", \
                         __func__, __LINE__, qPrintable(got), want);            \
            ++g_failed;                                                         \
            return;                                                             \
        }                                                                       \
    } while (0)

Ft8SeqDecode dec(const QString& msg, int snr, int hz = 1000, qint64 slot = 45)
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
    QDateTime clock = QDateTime(QDate(2026, 12, 10), QTime(12, 0, 47), QTimeZone::utc());

    explicit Rig(Ft8Respond respond, bool ft4 = false)
    {
        Ft8SeqSettings s;
        s.myCall = QStringLiteral("K5PTB");
        s.myGrid = QStringLiteral("EM10");
        s.autoSeq = true;
        s.respond = respond;
        s.ft4 = ft4;
        s.sendRR73 = true;
        seq.setSettings(s);
        gen.setStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"));
        seq.setGenerator([this](const Ft8QsoGenInput& in) { return gen.generate(in); });
        seq.setClock([this] { return clock; });
        seq.regenerate();
    }
    void set(const std::function<void(Ft8SeqSettings&)>& f)
    {
        Ft8SeqSettings s = seq.settings();
        f(s);
        seq.setSettings(s);
    }
    // Calling CQ with Enable Tx on, as WSJT-X's m_auto && m_bCallingCQ.
    void callCq()
    {
        seq.onSelectTx(6, true);
        seq.onEnableTx(true);
        seq.onTxStarted();
        seq.onTxFinished();
    }
    void advance(int ms) { clock = clock.addMSecs(ms); }
};

// ---- the respond combo ---------------------------------------------------------------------------

void testRespondEnum()
{
    CHECK(kFt8RespondCount == 6, "WSJT-X's five items, and ours");
    CHECK_TEXT(ft8RespondText(Ft8Respond::NewOnes), "CQ: New Ones");
    CHECK_TEXT(ft8RespondText(Ft8Respond::None), "CQ: None");
    CHECK_TEXT(ft8RespondText(Ft8Respond::First), "CQ: First");
    CHECK_TEXT(ft8RespondText(Ft8Respond::MaxDist), "CQ: Max Dist");
    CHECK_TEXT(ft8RespondText(Ft8Respond::MaxDb), "CQ: Max dB");
    CHECK_TEXT(ft8RespondText(Ft8Respond::MinDb), "CQ: Min dB");
    CHECK(ft8RespondFromIndex(3) == Ft8Respond::MaxDb && ft8RespondFromIndex(9) == Ft8Respond::None
              && ft8RespondFromIndex(-1) == Ft8Respond::None, "an index outside the list reads as None");
    // Alt+C / F6 (3886-3888): 0, 1, 2, then back to 0; Max dB and Min dB are never reached by the key.
    CHECK(ft8RespondNextByKey(0) == 1 && ft8RespondNextByKey(1) == 2 && ft8RespondNextByKey(2) == 0
              && ft8RespondNextByKey(3) == 0 && ft8RespondNextByKey(4) == 0 && ft8RespondNextByKey(5) == 0, "the key's loop is WSJT-X's");
}

// call1st alone still means CQ: First (the older settings), and the two stay one setting.
void testCall1stIsRespondFirst()
{
    Ft8QsoSequencer seq;
    Ft8SeqSettings s;
    s.call1st = true;
    seq.setSettings(s);
    CHECK(seq.settings().respond == Ft8Respond::First && seq.settings().call1st, "call1st -> First");
    s = seq.settings();
    s.respond = Ft8Respond::MaxDb;
    seq.setSettings(s);
    CHECK(!seq.settings().call1st && seq.settings().respond == Ft8Respond::MaxDb, "another pick is not Call 1st");
}

// ---- several callers in one slot ----------------------------------------------------------------------

// 7020-7032: the first caller is picked, and a second one in the same slot is not.
void testFirstPicksTheFirstCaller()
{
    Rig r(Ft8Respond::First);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -15));
    CHECK(u.processed && u.dxCall == QStringLiteral("W1AW"), "the first caller is picked");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K6XX CM87"), -3));
    CHECK(r.seq.dxCall() == QStringLiteral("W1AW"), "a second caller in the same slot is not");
}

// 7072-7101: Max dB goes to the strongest caller, in whatever order they decode.
void testMaxDbPicksTheStrongest()
{
    Rig r(Ft8Respond::MaxDb);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -15));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "-15 beats the start score of -28");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K6XX CM87"), -5));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("K6XX"), "-5 beats -15");
    CHECK_TEXT(u.txMessage, "K6XX K5PTB -05");   // they sent a grid: Tx2, our report
    CHECK(u.report == -5 && r.seq.maxDbPoints() == -5, "the report is the pick's SNR");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0AB DM79"), -10));
    CHECK(!u.processed && r.seq.dxCall() == QStringLiteral("K6XX"), "-10 does not");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0AB DM79"), -5));
    CHECK(r.seq.dxCall() == QStringLiteral("K6XX"), "an equal score does not move the pick (strictly greater)");
}

// A caller weaker than the start score of -28 is not picked at all.
void testMaxDbFloor()
{
    Rig r(Ft8Respond::MaxDb);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -28));
    CHECK(!u.processed && r.seq.dxCall().isEmpty(), "-28 does not beat -28");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -27));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "-27 does");
}

// 7104-7125: Min dB goes to the weakest caller.
void testMinDbPicksTheWeakest()
{
    Rig r(Ft8Respond::MinDb);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -15));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "-15 is below the start score of 99");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K6XX CM87"), -5));
    CHECK(!u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "-5 is stronger, so not");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0AB DM79"), -22));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("N0AB"), "-22 is weaker");
    CHECK(r.seq.minDbPoints() == -22, "the score follows");
}

// 7035-7069: Max Dist goes to the farthest grid. From EM10 (Texas): Maine, California, Colorado.
void testMaxDistPicksTheFarthest()
{
    Rig r(Ft8Respond::MaxDist);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9AB EN61"), -10));    // Chicago, 1,300 km
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W9AB"), "the first one with a grid");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -20));          // Connecticut, 2,300 km
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "Connecticut is farther than Chicago");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB N0AB DM79"), -2));           // Denver, 1,100 km
    CHECK(!u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "Denver is nearer than Connecticut");
    CHECK(r.seq.maxDistPoints() > 2000, "the score is the distance in km");
    CHECK_TEXT(r.seq.dxGrid(), "FN31");
    CHECK(u.rxFreq.has_value() == false || *u.rxFreq == 1000, "Rx stays on the pick's offset");
}

// 7048: a caller with no grid scores one point; it is picked only when nobody sent a grid.
void testMaxDistWithoutGrid()
{
    Rig r(Ft8Respond::MaxDist);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W9ZZ -07"), -7));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W9ZZ") && r.seq.maxDistPoints() == 1,
          "a caller without a grid scores 1 while we call CQ");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -20));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW"), "any grid beats it");
}

// A caller in the same square scores zero and is never picked (nDkm = 0 is not greater than maxDPoints = 0).
void testMaxDistSameSquareNeverPicked()
{
    Rig r(Ft8Respond::MaxDist);
    r.callCq();
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W5AB EM10"), -7));
    CHECK(!u.processed && r.seq.dxCall().isEmpty(), "0 km is not greater than 0 points");
}

// 73 or RR73 in the message is never a caller of the Max / Min picks (7041 and its twins), and a message not
// to us is not either. (CQ: First has no such test in WSJT-X, 7020: a stray RR73 gets our 73. Kept.)
void testNotACaller()
{
    for (Ft8Respond mode : {Ft8Respond::MaxDist, Ft8Respond::MaxDb, Ft8Respond::MinDb}) {
        Rig r(mode);
        r.callCq();
        auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW RR73"), -7));
        CHECK(r.seq.dxCall().isEmpty() && !u.processed, "RR73 is not a caller");
        u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW 73"), -7));
        CHECK(r.seq.dxCall().isEmpty(), "73 is not a caller");
        u = r.seq.onDecode(dec(QStringLiteral("N0AB W1AW FN31"), -7));
        CHECK(r.seq.dxCall().isEmpty(), "a message to someone else is not");
    }
}

// `filtered` and `ignored` keep a decode out of every pick.
void testFilteredAndIgnoredAreNeverPicked()
{
    for (Ft8Respond mode : {Ft8Respond::First, Ft8Respond::MaxDist, Ft8Respond::MaxDb, Ft8Respond::MinDb}) {
        Rig r(mode);
        r.callCq();
        Ft8SeqDecode d = dec(QStringLiteral("K5PTB W1AW FN31"), -7);
        d.eligible = false;
        r.seq.onDecode(d);
        CHECK(r.seq.dxCall().isEmpty(), "a filtered caller is not picked");
        d.eligible = true;
        d.ignored = true;
        r.seq.onDecode(d);
        CHECK(r.seq.dxCall().isEmpty(), "an ignored caller is not picked");
        d.ignored = false;
        d.ignoredWorkedBand = true;       // IgnoreB4 counts while Enable Tx is on
        r.seq.onDecode(d);
        CHECK(r.seq.dxCall().isEmpty(), "worked before on the band is ignored while Tx is enabled");
        d.ignoredWorkedBand = false;
        r.seq.onDecode(d);
        CHECK(r.seq.dxCall() == QStringLiteral("W1AW"), "and the same caller is picked when none applies");
    }
}

// Without Auto Seq the combo is hidden in WSJT-X (14094) and nothing is picked.
void testPicksNeedAutoSeq()
{
    Rig r(Ft8Respond::MaxDb);
    r.callCq();
    r.set([](Ft8SeqSettings& s) { s.autoSeq = false; });
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -7));
    CHECK(r.seq.dxCall().isEmpty(), "no Auto Seq, no pick");
}

// 8542: calling CQ forces Call 1st only when the combo says None; another pick is left alone.
void testForceCall1stOnlyFromNone()
{
    Rig r(Ft8Respond::MaxDb);
    r.set([](Ft8SeqSettings& s) { s.forceCall1st = true; s.autoSeq = false; });
    r.seq.onSelectTx(6, true);
    r.seq.onEnableTx(true);
    auto u = r.seq.onTxStarted();
    CHECK(!u.autoSeqForcedOn && r.seq.settings().respond == Ft8Respond::MaxDb, "Max dB is left alone");
    Rig n(Ft8Respond::None);
    n.set([](Ft8SeqSettings& s) { s.forceCall1st = true; s.autoSeq = false; });
    n.seq.onSelectTx(6, true);
    n.seq.onEnableTx(true);
    u = n.seq.onTxStarted();
    CHECK(u.autoSeqForcedOn && n.seq.settings().respond == Ft8Respond::First && n.seq.settings().autoSeq,
          "None becomes First");
}

// The scores start again on Halt, on Esc / F4 and when the Log QSO dialog opens (12308, 9816, 10600).
void testPointsReset()
{
    Rig r(Ft8Respond::MaxDb);
    r.callCq();
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -5));
    CHECK(r.seq.maxDbPoints() == -5, "scored");
    r.seq.onHalt();
    CHECK(r.seq.maxDbPoints() == -28, "Halt resets");
    r.callCq();
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -5));
    r.seq.onClearDx();
    CHECK(r.seq.maxDbPoints() == -28, "clearing the DX call resets");
    r.callCq();
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -5));
    r.seq.onLogQsoOpened();
    CHECK(r.seq.maxDbPoints() == -28, "Log QSO resets");
}

// ---- pounce ---------------------------------------------------------------------------------------

// 10228-10236: a right-click on Enable Tx. It arms nothing by itself; the CQ it picks does.
void testPounceFirst()
{
    Rig r(Ft8Respond::First);
    auto u = r.seq.onPounceToggle();
    CHECK(u.pounce && !u.txEnabled && !u.enableTx, "pounce on, Enable Tx still off");
    u = r.seq.onDecode(dec(QStringLiteral("K9AB W1AW FN31"), -9));
    CHECK(!u.processed && !u.enableTx, "a message that is not a CQ is not pounced on");
    u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
    CHECK(u.processed && u.enableTx && u.txEnabled, "the CQ is picked and Enable Tx comes on");
    CHECK_TEXT(u.dxCall, "W1AW");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB EM10");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "Tx1, REPLYING");
    CHECK(u.txFreq && *u.txFreq == 1200, "Tx goes to the CQ's offset");
    CHECK(u.pounce, "pounce stays up for 3 s so a better CQ of the same burst can still win (3789)");
}

// ...and drops 3 s after the arming, so a later CQ is not pounced on (the QSO is under way).
void testPounceEndsThreeSecondsAfterThePick()
{
    Rig r(Ft8Respond::MaxDb);
    r.seq.onPounceToggle();
    auto u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -15));
    CHECK(u.processed && u.pounce, "picked");
    r.advance(2000);
    u = r.seq.onDecode(dec(QStringLiteral("CQ K6XX CM87"), -5));
    CHECK(u.processed && u.dxCall == QStringLiteral("K6XX"), "a stronger CQ within 3 s replaces it");
    r.advance(2000);                    // 3 s after the arming by the second pick has not passed
    u = r.seq.onDecode(dec(QStringLiteral("CQ N0AB DM79"), 10));
    CHECK(u.processed && u.dxCall == QStringLiteral("N0AB"), "still within 3 s of the last arming");
    r.advance(3100);
    u = r.seq.onTick();
    CHECK(!u.pounce, "pounce has gone");
    u = r.seq.onDecode(dec(QStringLiteral("CQ K1ZZ FN42"), 20));
    CHECK(!u.processed && r.seq.dxCall() == QStringLiteral("N0AB"), "and the next CQ is not picked");
}

// Pounce picks skip a call that is already in the log (7041), but First does not look at the log (7020).
void testPounceSkipsLoggedCalls()
{
    Rig m(Ft8Respond::MaxDb);
    m.seq.onPounceToggle();
    Ft8SeqDecode d = dec(QStringLiteral("CQ W1AW FN31"), -5);
    d.loggedBefore = true;
    auto u = m.seq.onDecode(d);
    CHECK(!u.processed && !u.enableTx, "Max dB skips a call already in the log");
    Rig f(Ft8Respond::First);
    f.seq.onPounceToggle();
    u = f.seq.onDecode(d);
    CHECK(u.processed && u.enableTx, "CQ: First does not");
}

// A pounce needs Wait features (3046) and a respond pick (10228).
void testPounceNeedsWaitFeaturesAndAPick()
{
    Rig r(Ft8Respond::First);
    r.set([](Ft8SeqSettings& s) { s.waitFeatures = false; });
    auto u = r.seq.onPounceToggle();
    CHECK(!u.pounce, "no pounce without Wait features");
    Rig n(Ft8Respond::None);
    u = n.seq.onPounceToggle();
    CHECK(!u.pounce, "no pounce with CQ: None");
    Rig e(Ft8Respond::First);
    e.callCq();
    u = e.seq.onPounceToggle();
    CHECK(!u.pounce, "no pounce while Enable Tx is on");
    Rig t(Ft8Respond::First);
    t.seq.onPounceToggle();
    u = t.seq.onPounceToggle();
    CHECK(!u.pounce, "the second click turns it off");
}

// Halt, and Enable Tx turned off, end a pounce.
void testHaltEndsPounce()
{
    Rig r(Ft8Respond::First);
    r.seq.onPounceToggle();
    CHECK(r.seq.pounce(), "on");
    r.seq.onHalt();
    CHECK(!r.seq.pounce(), "Halt ends it");
}

// The most important safety property of the pick paths: an injected decode never arms Enable Tx from nothing.
void testSimulatedNeverArms()
{
    Rig r(Ft8Respond::First);
    r.seq.onPounceToggle();
    Ft8SeqDecode d = dec(QStringLiteral("CQ W1AW FN31"), -9);
    d.simulated = true;
    auto u = r.seq.onDecode(d);
    CHECK(!u.processed && !u.enableTx && !r.seq.txEnabled(), "pounce ignores a simulated CQ");

    Rig w(Ft8Respond::None);
    w.seq.setDxCall(QStringLiteral("W1AW"));
    w.seq.onReplyButton(true);
    d = dec(QStringLiteral("K5PTB W1AW -10"), -9);
    d.simulated = true;
    u = w.seq.onDecode(d);
    CHECK(!u.processed && !u.enableTx, "Wait & Reply ignores a simulated message");

    Rig c(Ft8Respond::None);
    c.seq.setDxCall(QStringLiteral("W1AW"));
    c.seq.onDxCallButton(true);
    d = dec(QStringLiteral("CQ W1AW FN31"), -9);
    d.simulated = true;
    u = c.seq.onDecode(d);
    CHECK(!u.processed && !u.enableTx, "Wait & Call ignores a simulated CQ");

    Rig q(Ft8Respond::None);
    d = dec(QStringLiteral("CQ W1AW FN31"), -9);
    d.simulated = true;
    u = q.seq.onDoubleClick(d, {});
    CHECK(u.processed && !u.enableTx && !q.seq.txEnabled() && q.seq.dxCall() == QLatin1String("W1AW"),
          "a double-click on a simulated CQ chooses the station and arms nothing");
    u = q.seq.onUdpReply(d, {});
    CHECK(!u.enableTx && !q.seq.txEnabled(), "nor does a UDP Reply to it");

    // An armed QSO may still choose among simulated callers (it is armed by the operator).
    Rig armed(Ft8Respond::MaxDb);
    armed.callCq();
    d = dec(QStringLiteral("K5PTB W1AW FN31"), -9);
    d.simulated = true;
    u = armed.seq.onDecode(d);
    CHECK(u.processed, "an armed session still follows a simulated caller (the test harness path)");
}

// 2706-2716: a decode the lists filter resets a pounce's scores, so the next CQ starts from scratch.
void testListFilteredResetsPounceScores()
{
    Rig r(Ft8Respond::MaxDb);
    r.seq.onPounceToggle();
    r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -5));
    CHECK(r.seq.maxDbPoints() == -5, "scored");
    Ft8SeqDecode d = dec(QStringLiteral("CQ K6XX CM87"), 5);
    d.eligible = false;
    d.listFiltered = true;
    r.seq.onDecode(d);
    CHECK(r.seq.maxDbPoints() == -28, "reset by a list-filtered decode");
    d = dec(QStringLiteral("CQ K6XX CM87"), 5);
    d.eligible = false;           // another filter (territory, continent...) does not reset
    r.seq.onDecode(d);
    CHECK(r.seq.maxDbPoints() == -28, "and a filtered decode is not scored");
}

// 6522, 6551, 6671, 6700: a list hit with neither Bypass nor "Use filters for Wait and Pounce only" returns right
// there: after the Wait features, before the picks, the reset of a pounce's scores and the auto sequence.
void testListDroppedStopsAfterWaitFeatures()
{
    Ft8SeqDecode d = dec(QStringLiteral("K5PTB W1AW FN31"), -9);
    {
        Rig control(Ft8Respond::MaxDb);
        control.callCq();
        CHECK(control.seq.onDecode(d).processed, "(control) calling CQ, a caller is answered");
    }
    {
        Rig cq(Ft8Respond::MaxDb);
        cq.callCq();
        d.listFiltered = d.listDropped = true;
        CHECK(!cq.seq.onDecode(d).processed, "calling CQ: a caller the lists drop is not answered");
    }
    {
        Rig wr(Ft8Respond::None);
        wr.seq.setDxCall(QStringLiteral("W1AW"));
        wr.seq.onReplyButton(true);
        Ft8SeqDecode w = dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300);
        w.listFiltered = w.listDropped = true;
        const auto u = wr.seq.onDecode(w);
        CHECK(u.processed && u.enableTx, "Wait & Reply comes before the filters: the DX station is still answered");
    }
}

// ...and the reset of a pounce's scores comes after that return: a dropped decode leaves them.
void testListDroppedKeepsPounceScores()
{
    Rig p(Ft8Respond::MaxDb);
    p.seq.onPounceToggle();
    p.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -5));
    CHECK(p.seq.maxDbPoints() == -5, "scored");
    Ft8SeqDecode q = dec(QStringLiteral("CQ K6XX CM87"), 5);
    q.eligible = false;
    q.listFiltered = q.listDropped = true;
    p.seq.onDecode(q);
    CHECK(p.seq.maxDbPoints() == -5, "a dropped decode leaves a pounce's scores (the reset comes after the return)");
}

// ---- Wait & Reply -----------------------------------------------------------------------------------
// 6438-6447, only while the Reply button's arm is in force (RFC #8044 condition 2): WSJT-X answers whenever a DX Call
// is set and Enable Tx is off.

// W1AW in DX Call and the Reply button pressed. (A Rig is never copied: its clock captures it.)
void arm(Rig& r)
{
    r.seq.setDxCall(QStringLiteral("W1AW"));
    const auto u = r.seq.onReplyButton(true);
    CHECK(u.reply && r.seq.replyArmed(), "(the Reply button arms)");
}

// Armed: the DX station calls us, Enable Tx off: reply, Enable Tx on, off after 8 periods. The arm is used up.
void testWaitAndReply()
{
    Rig r(Ft8Respond::None);
    arm(r);
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300));
    CHECK(u.processed && u.enableTx && u.txEnabled, "the reply arms Tx");
    CHECK(!u.reply && !r.seq.replyArmed(), "...and uses the arm up");
    CHECK(u.ntx == 2 && u.progress == P::Report, "Tx2: send the report");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB -09");
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    r.advance(119000);
    u = r.seq.onTick();
    CHECK(!u.disableTx && r.seq.txEnabled(), "still on after 119 s (8 x 15 s = 120 s)");
    r.advance(2000);
    u = r.seq.onTick();
    CHECK(u.disableTx && !r.seq.txEnabled(), "off after 8 periods");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300));
    CHECK(!u.processed && !u.enableTx, "one reply per arm: the next message is not answered");
}

void testWaitAndReplyFt4Period()
{
    Rig r(Ft8Respond::None, true);
    arm(r);
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -9));
    r.advance(59000);
    CHECK(!r.seq.onTick().disableTx, "FT4: 8 x 7.5 s = 60 s");
    r.advance(2000);
    CHECK(r.seq.onTick().disableTx, "off after 60 s");
}

// ...only for a message to us from the DX call, never for a 73 (6437); a message it leaves keeps the arm.
void testWaitAndReplyConditions()
{
    Rig r(Ft8Respond::None);
    arm(r);
    auto u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW RR73"), -9));
    CHECK(!u.processed && !u.enableTx, "no reply to a sign-off");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW 73"), -9));
    CHECK(!u.processed, "no reply to 73");
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB K6XX -09"), -9));
    CHECK(!u.processed, "no reply to another station");
    u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9));
    CHECK(!u.processed, "a CQ from the DX call is not a call to us");
    CHECK(r.seq.replyArmed(), "the arm waits on");
    r.set([](Ft8SeqSettings& s) { s.waitFeatures = false; });
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW -09"), -9));
    CHECK(!u.processed && !u.enableTx && !r.seq.replyArmed(), "Wait features off: the arm goes, nothing");
}

// Without the arm a decode never turns Enable Tx on (condition 2): not after a typed DX Call, a double-click, Alt+
// double-click, or Enable Tx turned on and off again, whatever "Enable Wait features" says. WSJT-X answers in all
// of them.
void testWaitAndReplyNeedsTheArm()
{
    const Ft8SeqDecode call = dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300);
    {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));   // typed
        const auto u = r.seq.onDecode(call);
        CHECK(!u.enableTx && !r.seq.txEnabled(), "a typed DX Call, heard later without an arm: no transmit");
    }
    {
        Rig r(Ft8Respond::None);
        Ft8SeqModifiers alt;
        alt.alt = true;
        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -9, 1300), alt);
        r.seq.onEnableTx(false);
        const auto u = r.seq.onDecode(call);
        CHECK(r.seq.dxCall() == QLatin1String("W1AW") && !u.enableTx && !r.seq.txEnabled(),
              "Alt+double-click: DX Call set, no arm, no transmit");
    }
    {
        Rig r(Ft8Respond::None);
        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -9, 1300), {});
        r.seq.onEnableTx(false);
        const auto u = r.seq.onDecode(call);
        CHECK(!u.enableTx && !r.seq.txEnabled(), "a double-click, then Enable Tx off: no transmit");
    }
    {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));
        r.seq.onEnableTx(true);
        r.seq.onEnableTx(false);
        const auto u = r.seq.onDecode(call);
        CHECK(!u.enableTx && !r.seq.txEnabled(), "Enable Tx on and off again: no transmit");
    }
    {
        // (control) the same message with the arm is answered
        Rig r(Ft8Respond::None);
        arm(r);
        CHECK(r.seq.onDecode(call).enableTx, "(control) armed, the same message is answered");
    }
}

// The button is refused when the arm could not wait (Enable Tx on), or has nothing to wait for.
void testReplyButtonRefused()
{
    {
        Rig r(Ft8Respond::None);
        CHECK(!r.seq.state().replyArmable && !r.seq.onReplyButton(true).reply, "no DX Call: refused");
    }
    {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));
        CHECK(r.seq.state().replyArmable, "(control) a DX Call, Enable Tx off: armable");
        r.seq.onEnableTx(true);
        CHECK(!r.seq.state().replyArmable && !r.seq.onReplyButton(true).reply, "Enable Tx on: refused");
    }
    {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));
        r.set([](Ft8SeqSettings& s) { s.waitFeatures = false; });
        CHECK(!r.seq.onReplyButton(true).reply, "Wait features off: refused");
    }
    {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));
        r.set([](Ft8SeqSettings& s) { s.myCall.clear(); });
        CHECK(!r.seq.onReplyButton(true).reply, "no My Call: refused");
    }
}

// Every disarm (condition 2): after each, the DX station's call is not answered.
void testReplyDisarms()
{
    const Ft8SeqDecode call = dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300);
    struct Case {
        const char* what;
        std::function<void(Rig&)> act;
    };
    const std::vector<Case> cases = {
        {"the button off", [](Rig& r) { r.seq.onReplyButton(false); }},
        {"Halt", [](Rig& r) { r.seq.onHalt(); }},
        {"Enable Tx turned on", [](Rig& r) { r.seq.onEnableTx(true); r.seq.onEnableTx(false); }},
        {"a new DX Call", [](Rig& r) { r.seq.setDxCall(QStringLiteral("K6XX")); r.seq.setDxCall(QStringLiteral("W1AW")); }},
        {"a mode change", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.ft4 = true; }); }},
        {"a My Call change", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.myCall = QStringLiteral("K5PTC"); });
                                          r.set([](Ft8SeqSettings& s) { s.myCall = QStringLiteral("K5PTB"); }); }},
        {"Wait features off", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.waitFeatures = false; });
                                           r.set([](Ft8SeqSettings& s) { s.waitFeatures = true; }); }},
        {"the caller's Enable Tx off (a watchdog)", [](Rig& r) { r.seq.setTxEnabled(false); }},
        {"another station double-clicked", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.quickCall = false; });
                                                        r.seq.onDoubleClick(dec(QStringLiteral("CQ K6XX CM87"), -9));
                                                        r.seq.onDoubleClick(dec(QStringLiteral("CQ W1AW FN31"), -9)); }},
        {"DX Call cleared", [](Rig& r) { r.seq.onClearDx(); r.seq.setDxCall(QStringLiteral("W1AW")); }},
        {"the wait lapsing (6 min)", [](Rig& r) { r.advance(6 * 60000 + 1000); r.seq.onTick(); }},
    };
    for (const Case& c : cases) {
        Rig r(Ft8Respond::None);
        arm(r);
        c.act(r);
        const auto u = r.seq.onDecode(call);
        CHECK(!r.seq.replyArmed() && !u.enableTx && !r.seq.txEnabled(), (std::string("disarmed by ") + c.what).c_str());
    }
    {
        Rig r(Ft8Respond::None);
        arm(r);
        r.advance(6 * 60000 - 1000);
        r.seq.onTick();
        CHECK(r.seq.replyArmed() && r.seq.onDecode(call).enableTx, "(control) still armed a second before 6 minutes");
    }
    {
        Rig r(Ft8Respond::None);
        r.set([](Ft8SeqSettings& s) { s.replyWaitMinutes = 2; });
        r.seq.setDxCall(QStringLiteral("W1AW"));
        r.seq.onReplyButton(true);
        r.advance(2 * 60000 + 1000);
        r.seq.onTick();
        CHECK(!r.seq.replyArmed(), "the wait is the Tx watchdog's minutes (2 here)");
    }
    {
        Rig r(Ft8Respond::None);
        arm(r);
        r.seq.setDxCall(QStringLiteral("W1AW"));   // the same call again (a UDP Configure) changes nothing
        CHECK(r.seq.replyArmed(), "the same DX Call again leaves the arm");
    }
}

// The other arms: the same events clear each of them, and then the decode it waited for turns nothing on.
void testEveryArmIsCleared()
{
    struct Arm {
        const char* what;
        std::function<void(Rig&)> set;
        std::function<bool(const Rig&)> armed;
    };
    const std::vector<Arm> arms = {
        {"Wait & Call", [](Rig& r) { r.seq.setDxCall(QStringLiteral("W1AW")); r.seq.onDxCallButton(true); },
         [](const Rig& r) { return r.seq.waitCall(); }},
        {"pounce", [](Rig& r) { r.seq.onPounceToggle(); }, [](const Rig& r) { return r.seq.pounce(); }},
        {"New Ones", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.respond = Ft8Respond::NewOnes; s.call1st = false; }); r.seq.onPounceToggle(); },
         [](const Rig& r) { return r.seq.pounce(); }},
    };
    struct Event {
        const char* what;
        std::function<void(Rig&)> act;
    };
    const std::vector<Event> events = {
        {"Halt", [](Rig& r) { r.seq.onHalt(); }},
        {"Esc", [](Rig& r) { r.seq.onAbortQso(); r.seq.setDxCall(QStringLiteral("W1AW")); }},
        {"Enable Tx off", [](Rig& r) { r.seq.onEnableTx(false); }},
        {"the caller's Enable Tx off (a watchdog)", [](Rig& r) { r.seq.setTxEnabled(false); }},
        {"a mode change", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.ft4 = false; });
                                       r.set([](Ft8SeqSettings& s) { s.ft4 = true; }); }},
        {"a My Call change", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.myCall = QStringLiteral("K5PTC"); });
                                          r.set([](Ft8SeqSettings& s) { s.myCall = QStringLiteral("K5PTB"); }); }},
        {"Wait features off", [](Rig& r) { r.set([](Ft8SeqSettings& s) { s.waitFeatures = false; });
                                           r.set([](Ft8SeqSettings& s) { s.waitFeatures = true; }); }},
    };
    Ft8SeqDecode cq = dec(QStringLiteral("CQ W1AW FN31"), -9);
    cq.highlightKey = QStringLiteral("callBand");
    for (const Arm& arm : arms) {
        {
            Rig r(Ft8Respond::First, true);
            arm.set(r);
            CHECK(arm.armed(r) && r.seq.onDecode(cq).enableTx, (std::string("(control) armed: ") + arm.what).c_str());
        }
        for (const Event& e : events) {
            Rig r(Ft8Respond::First, true);
            arm.set(r);
            e.act(r);
            const auto u = r.seq.onDecode(cq);
            CHECK(!arm.armed(r) && !u.enableTx && !r.seq.txEnabled(),
                  (std::string(arm.what) + " is cleared by " + e.what).c_str());
        }
    }
}

// With nothing armed, no decode turns Enable Tx on, whatever the respond pick and the settings say.
void testNoArmNoTransmit()
{
    for (const Ft8Respond respond : {Ft8Respond::None, Ft8Respond::First, Ft8Respond::MaxDist, Ft8Respond::MaxDb, Ft8Respond::MinDb,
                                     Ft8Respond::NewOnes}) {
        for (const bool ft4 : {false, true}) {
            Rig r(respond, ft4);
            r.set([](Ft8SeqSettings& s) { s.forceCall1st = true; });
            r.seq.setDxCall(QStringLiteral("W1AW"));
            qint64 slot = 0;
            for (const char* text : {"CQ W1AW FN31", "CQ DX W1AW FN31", "K5PTB W1AW FN31", "K5PTB W1AW -10", "K5PTB W1AW R-10",
                                     "K5PTB W1AW RR73", "K5PTB W1AW 73", "K9XX W1AW RR73", "K9XX W1AW 73", "DE W1AW FN31",
                                     "K5PTB K6XX CM87", "CQ K6XX CM87", "TNX 73 GL"}) {
                Ft8SeqDecode d = dec(QString::fromLatin1(text), -9, 1500, slot += 15);
                d.highlightKey = QStringLiteral("callBand");
                const auto u = r.seq.onDecode(d);
                CHECK(!u.enableTx && !u.txEnabled, text);
            }
        }
    }
}

// A CQ that can't be answered neither turns Enable Tx on nor uses the pounce up (WSJT-X turns it on regardless).
void testPounceSurvivesAnUnusableCq()
{
    Rig r(Ft8Respond::First);
    r.seq.onPounceToggle();
    auto u = r.seq.onDecode(dec(QStringLiteral("TNX CQ TEST"), -9));
    CHECK(!u.processed && !u.enableTx && !r.seq.txEnabled(), "nothing to answer: Enable Tx stays off");
    r.advance(4000);
    r.seq.onTick();
    CHECK(r.seq.pounce(), "the pounce waits on");
    u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9));
    CHECK(u.enableTx && u.dxCall == QLatin1String("W1AW"), "and the next CQ of the slot is answered");
}

// ---- Wait & Call --------------------------------------------------------------------------------------

// 10096-10104: the DX Call button needs Auto Seq and a DX Call.
void testWaitCallButton()
{
    Rig r(Ft8Respond::None);
    auto u = r.seq.onDxCallButton(true);
    CHECK(!u.waitCall, "no DX Call: refused");
    r.seq.setDxCall(QStringLiteral("W1AW"));
    u = r.seq.onDxCallButton(true);
    CHECK(u.waitCall, "on with a DX Call");
    r.set([](Ft8SeqSettings& s) { s.autoSeq = false; });
    u = r.seq.onDxCallButton(true);
    CHECK(!u.waitCall, "refused without Auto Seq");
    u = r.seq.onDxCallButton(false);
    CHECK(!u.waitCall, "off");
}

// 6451-6463: the DX station sends CQ: call it, once; Wait & Call ends when it answers us; 6.2 periods otherwise.
void testWaitAndCall()
{
    Rig r(Ft8Respond::None);
    r.seq.setDxCall(QStringLiteral("W1AW"));
    r.seq.onDxCallButton(true);
    auto u = r.seq.onDecode(dec(QStringLiteral("CQ K6XX CM87"), -9));
    CHECK(!u.processed && !u.enableTx, "another station's CQ is not answered");
    u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -12, 1400));
    CHECK(u.processed && u.enableTx && u.waitCall, "the DX station's CQ is answered");
    CHECK_TEXT(u.txMessage, "W1AW K5PTB EM10");
    CHECK(u.ntx == 1 && u.progress == P::Replying, "Tx1");
    CHECK(u.txFreq && *u.txFreq == 1400, "at its offset");
    r.seq.onTxStarted();
    r.seq.onTxFinished();
    // a second CQ while we wait for his answer does not restart us (no_wait_and_call)
    u = r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -12, 1500));
    CHECK(!u.txFreq, "a second CQ is left alone");
    // his answer to us ends Wait & Call
    u = r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1400));
    CHECK(!u.waitCall && !r.seq.waitCall(), "his call to us ends Wait & Call");
    CHECK(u.ntx == 3, "and the QSO goes on");
}

void testWaitAndCallOnSignOff()
{
    for (const char* text : {"K9XX W1AW RR73", "K9XX W1AW RRR", "K9XX W1AW 73"}) {
        Rig r(Ft8Respond::None);
        r.seq.setDxCall(QStringLiteral("W1AW"));
        r.seq.onDxCallButton(true);
        auto u = r.seq.onDecode(dec(QString::fromLatin1(text), -9));
        CHECK(u.processed && u.enableTx, "the DX station finished a QSO: call it");
    }
}

void testWaitAndCallTimeout()
{
    Rig r(Ft8Respond::None);
    r.seq.setDxCall(QStringLiteral("W1AW"));
    r.seq.onDxCallButton(true);
    r.seq.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -12));
    r.advance(92000);
    auto u = r.seq.onTick();
    CHECK(!u.disableTx && u.waitCall, "6.2 x 15 s = 93 s not yet");
    r.advance(2000);
    u = r.seq.onTick();
    CHECK(u.disableTx && !u.waitCall && !r.seq.txEnabled(), "Wait & Call times out and Tx goes off");
}

// Halt and Enable Tx off turn Wait & Call off (3780, 12299).
void testWaitCallEndsWithTx()
{
    Rig r(Ft8Respond::None);
    r.seq.setDxCall(QStringLiteral("W1AW"));
    r.seq.onDxCallButton(true);
    r.seq.onHalt();
    CHECK(!r.seq.waitCall(), "Halt");
    r.seq.onDxCallButton(true);
    r.seq.onEnableTx(true);
    r.seq.onEnableTx(false);
    CHECK(!r.seq.waitCall(), "Enable Tx turned off");
}

// 10161: a right-click on the DX Call button clears the call, the grid and the scores.
void testWaitCallRightClick()
{
    Rig r(Ft8Respond::MaxDb);
    r.callCq();
    r.seq.onDecode(dec(QStringLiteral("K5PTB W1AW FN31"), -5));
    auto u = r.seq.onDxCallButtonRightClick();
    CHECK(r.seq.dxCall().isEmpty() && r.seq.dxGrid().isEmpty() && r.seq.maxDbPoints() == -28,
          "call, grid and scores cleared");
    CHECK(u.messagesChanged, "Tx1 to Tx5 rewritten");
}

// ---- Ignore B4 and the others -------------------------------------------------------------------------

// IgnoreB4 only counts while Enable Tx or pounce is on (2995).
void testIgnoreWorkedBandOnlyWhileActive()
{
    Rig r(Ft8Respond::First);
    r.seq.onPounceToggle();
    Ft8SeqDecode d = dec(QStringLiteral("CQ W1AW FN31"), -9);
    d.ignoredWorkedBand = true;
    auto u = r.seq.onDecode(d);
    CHECK(!u.processed, "pounce: a station worked before on the band is ignored");
    d.ignoredWorkedBand = false;
    d.ignored = true;
    u = r.seq.onDecode(d);
    CHECK(!u.processed, "pounce: an ignored station is ignored");
}

// ---- New Ones --------------------------------------------------------------------------------------------

Ft8SeqDecode cqDecode(const char* text, const char* key, int hz = 1300)
{
    Ft8SeqDecode d = dec(QString::fromLatin1(text), -9, hz, 45);
    d.highlightKey = QString::fromLatin1(key);
    return d;
}

// WSJT-X's Best S+P (7243-7262) as a pick: a CQ that is a new call on the band or a new DXCC, in FT8 and FT4, once.
void testNewOnes()
{
    for (const bool ft4 : {false, true}) {
        Rig r(Ft8Respond::NewOnes, ft4);
        auto u = r.seq.onDecode(cqDecode("CQ W1AW FN31", "callBand"));
        CHECK(!u.processed && !u.enableTx, "without pounce nothing is answered");
        CHECK(r.seq.onPounceToggle().pounce, "pounce is on");
        u = r.seq.onDecode(cqDecode("CQ K6XX CM87", "cq"));
        CHECK(!u.processed && !u.enableTx, "a CQ that is not new is not answered");
        CHECK(!r.seq.onDecode(cqDecode("K5ABC K6XX CM87", "")).processed, "nor a message to another station");
        r.advance(600000);
        CHECK(r.seq.onTick().pounce, "it waits as long as it takes");
        u = r.seq.onDecode(cqDecode("CQ W1AW FN31", "callBand"));
        CHECK(u.processed && u.enableTx && r.seq.dxCall() == QStringLiteral("W1AW"), "a new call on the band is answered");
        CHECK(u.ntx == 1 && u.progress == P::Replying, "...with Tx1");
        u = r.seq.onDecode(cqDecode("CQ N7NEW CN85", "callBand", 1500));
        CHECK(r.seq.dxCall() == QStringLiteral("W1AW"), "another new call does not take its place");
        u = r.seq.onDecode(cqDecode("CQ VK2AB QF56", "dxcc", 1700));
        CHECK(r.seq.dxCall() == QStringLiteral("VK2AB") && r.seq.rxFreq() == 1700, "a new DXCC in the same period does");
        u = r.seq.onDecode(cqDecode("CQ W1AW FN31", "callBand"));
        CHECK(r.seq.dxCall() == QStringLiteral("VK2AB"), "...and not the other way round");
        r.advance(3100);
        CHECK(!r.seq.onTick().pounce, "pounce is over 3 s after the pick");
    }
}

// Worked on another band: Max dB leaves it out, New Ones is for exactly that.
void testNewOnesWorkedElsewhere()
{
    Ft8SeqDecode d = cqDecode("CQ W1AW FN31", "callBand");
    d.loggedBefore = true;
    Rig m(Ft8Respond::MaxDb);
    m.seq.onPounceToggle();
    CHECK(!m.seq.onDecode(d).processed, "(Max dB: worked before)");
    Rig r(Ft8Respond::NewOnes);
    r.seq.onPounceToggle();
    CHECK(r.seq.onDecode(d).processed, "New Ones: new on this band");
}

void testNewOnesHonorsFiltersAndSimulation()
{
    Rig r(Ft8Respond::NewOnes);
    r.seq.onPounceToggle();
    Ft8SeqDecode d = cqDecode("CQ W1AW FN31", "dxcc");
    d.eligible = false;
    CHECK(!r.seq.onDecode(d).processed, "filtered");
    d.eligible = true;
    d.ignored = true;
    CHECK(!r.seq.onDecode(d).processed, "ignored");
    d.ignored = false;
    d.simulated = true;
    CHECK(!r.seq.onDecode(d).enableTx && !r.seq.txEnabled(), "a simulated decode arms nothing");
    d.simulated = false;
    CHECK(r.seq.onDecode(d).processed, "and taken when none of them");
}

// While we call CQ it is CQ: First: whoever calls is answered, new or not, one per period.
void testNewOnesWhileCallingCq()
{
    Rig r(Ft8Respond::NewOnes);
    r.callCq();
    auto u = r.seq.onDecode(cqDecode("K5PTB W1AW FN31", ""));
    CHECK(u.processed && r.seq.dxCall() == QStringLiteral("W1AW") && u.ntx == 2, "the first caller is answered");
    r.seq.onDecode(cqDecode("K5PTB VK2AB QF56", "", 1700));
    CHECK(r.seq.dxCall() == QStringLiteral("W1AW"), "the second in the same period is not");
}

// The loudest CQ could not be answered (it is our own call): it must not bar a weaker one that can.
void testUnansweredPickBarsNothing()
{
    for (const Ft8Respond pick : {Ft8Respond::MaxDb, Ft8Respond::NewOnes}) {
        Rig r(pick);
        r.seq.onPounceToggle();
        Ft8SeqDecode mine = cqDecode("CQ K5PTB EM13", "dxcc");
        mine.snr = 10;
        const auto u = r.seq.onDecode(mine);
        CHECK(!u.processed && !r.seq.txEnabled() && r.seq.pounce(), "(our own CQ is not answered, and pounce waits on)");
        CHECK(r.seq.onDecode(cqDecode("CQ W1AW FN31", "callBand")).processed, "the next one is");
    }
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testRespondEnum();
    testCall1stIsRespondFirst();
    testFirstPicksTheFirstCaller();
    testMaxDbPicksTheStrongest();
    testMaxDbFloor();
    testMinDbPicksTheWeakest();
    testMaxDistPicksTheFarthest();
    testMaxDistWithoutGrid();
    testMaxDistSameSquareNeverPicked();
    testNotACaller();
    testFilteredAndIgnoredAreNeverPicked();
    testPicksNeedAutoSeq();
    testForceCall1stOnlyFromNone();
    testPointsReset();
    testPounceFirst();
    testPounceEndsThreeSecondsAfterThePick();
    testPounceSkipsLoggedCalls();
    testPounceNeedsWaitFeaturesAndAPick();
    testHaltEndsPounce();
    testSimulatedNeverArms();
    testListFilteredResetsPounceScores();
    testListDroppedStopsAfterWaitFeatures();
    testListDroppedKeepsPounceScores();
    testWaitAndReply();
    testWaitAndReplyFt4Period();
    testWaitAndReplyConditions();
    testWaitAndReplyNeedsTheArm();
    testReplyButtonRefused();
    testReplyDisarms();
    testEveryArmIsCleared();
    testNoArmNoTransmit();
    testPounceSurvivesAnUnusableCq();
    testWaitCallButton();
    testWaitAndCall();
    testWaitAndCallOnSignOff();
    testWaitAndCallTimeout();
    testWaitCallEndsWithTx();
    testWaitCallRightClick();
    testIgnoreWorkedBandOnlyWhileActive();
    testNewOnes();
    testNewOnesWorkedElsewhere();
    testNewOnesHonorsFiltersAndSimulation();
    testNewOnesWhileCallingCq();
    testUnansweredPickBarsNothing();
    if (g_failed) return 1;
    std::printf("ft8_qso_respond_test: ok\n");
    return 0;
}

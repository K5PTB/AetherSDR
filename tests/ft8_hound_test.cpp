// FT8 DXpedition mode: what a Hound does by itself while it calls a Fox. Against WSJT-X 3.0.2 (the lines are in the
// headers). No radio.
#include "models/Ft8Contest.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8RxPaneRule.h"

#include <QCoreApplication>
#include <QTimeZone>

#include <cstdio>

using namespace AetherSDR;

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) { ++failures; }
}

constexpr qint64 kPeriodMs = 30000;
constexpr qint64 kStart = 1797000000000 / kPeriodMs * kPeriodMs;

struct Hound {
    Ft8QsoGen gen;
    Ft8QsoSequencer seq;
    QDateTime clock = QDateTime::fromMSecsSinceEpoch(kStart, QTimeZone::UTC);
    QList<Ft8QsoComplete> logged;

    explicit Hound(const char* call, const char* grid = "EM13")
    {
        gen.setStation(QLatin1String(call), QLatin1String(grid));
        Ft8SeqSettings s;
        s.myCall = QLatin1String(call);
        s.myGrid = QLatin1String(grid);
        s.autoSeq = s.sendRR73 = s.holdTxFreq = true;
        s.hound = true;
        seq.setSettings(s);
        seq.setGenerator([this](const Ft8QsoGenInput& in) { return gen.generate(in); });
        seq.setClock([this] { return clock; });
        seq.regenerate();
    }
    Ft8SeqUpdate hears(const QString& message, int snr = -8, int hz = 500, qint64 slotSeconds = 30)
    {
        Ft8SeqDecode d;
        d.message = message;
        d.snr = snr;
        d.hz = hz;
        d.slotSeconds = slotSeconds;
        Ft8SeqUpdate u = seq.onDecode(d);
        if (u.qsoComplete) { logged << *u.qsoComplete; }
        return u;
    }
    void calls(const QString& foxCq)
    {
        Ft8SeqDecode d;
        d.message = foxCq;
        d.hz = 500;
        d.slotSeconds = 30;
        seq.onDoubleClick(d);
        seq.onTick();
    }
    QString over()
    {
        if (!seq.txEnabled()) { return {}; }
        const QString text = seq.txMessage();
        seq.onTxStarted();
        seq.onTxFinished();
        return text;
    }
};

void aHoundByItself()
{
    Hound h("K1ABC");
    h.calls("CQ KH7Z AJ10");
    check(h.seq.txEnabled() && h.seq.txMessage() == "KH7Z K1ABC EM13" && h.seq.txFreq() >= 1000 && !h.seq.txFirst(), "a Hound calls above 1000 Hz, in the second slot");
    h.seq.setTxFreq(400);
    const Ft8SeqUpdate moved = h.seq.onTick();
    check(moved.txFreq && *moved.txFreq >= 1000, "...and is moved up if the operator goes below");
    h.seq.onSelectTx(2, true);
    check(h.seq.txMessage() == "KH7Z K1ABC EM13", "it sends Tx1 or Tx3 only");
    Hound odd("K1ABC");
    odd.calls("K1ABC KH7Z AJ10");
    check(odd.seq.txMessage() == "KH7Z K1ABC EM13", "...whatever it was sent");
    check(!h.hears("K1ABC KH7Z -05", -8, 500, 15).processed || h.seq.ntx() == 3, "(the Fox's slot)");
    h.hears("K1ABC KH7Z -05", -8, 512);
    check(h.seq.txMessage() == "KH7Z K1ABC R-08" && h.seq.txFreq() == 512, "the Fox answers: R and the report, on the Fox's frequency");
    h.over();
    check(h.seq.txFreq() == 812, "not heard: the second try 300 Hz up");
    h.seq.setDxCall("KH7Z");
    h.hears("K1ABC W1AW RR73");
    check(h.logged.isEmpty() && h.seq.txEnabled(), "another station's RR73 is not the Fox's");
    const Ft8SeqUpdate end = h.hears("K1ABC RR73; W9XYZ <KH7Z> -10");
    check(h.logged.size() == 1 && end.haltTx && !h.seq.txEnabled() && end.haltReason.contains("KH7Z"), "the Fox's RR73 ends it: logged, and transmit is off");
    h.hears("K1ABC RR73; W9XYZ <KH7Z> -10");
    check(h.logged.size() == 1, "...once");
    h.hears("K1ABC KH7Z -05");
    check(!h.seq.txEnabled(), "a Fox that calls while Enable Tx is off is not answered");
    h.seq.onReplyButton(true);
    h.hears("K1ABC KH7Z -05");
    check(h.seq.txEnabled(), "...unless Reply is armed");
    h.seq.onHalt();
    h.seq.setDxCall("KH1/KH7Z");
    h.seq.onReplyButton(true);
    h.hears("W9XYZ RR73; K1ABC <KH1/KH7Z> -06");
    check(h.seq.txEnabled(), "...in a message for two as well");
    h.seq.onHalt();
    h.seq.onReplyButton(true);
    h.hears("K1ABC KH7Z -05");
    check(h.seq.txEnabled(), "...and from a compound call's base");
    h.seq.onHalt();
    h.hears("K1ABC KH7Z -05");
    check(!h.seq.txEnabled(), "...and not after Halt");

    Hound high("K1ABC");
    high.calls("CQ KH7Z AJ10");
    high.hears("K1ABC KH7Z -05", -8, 700);
    high.over();
    check(high.seq.txFreq() == 400, "from above 600 Hz the second try is 300 Hz down");

    Hound early("K1ABC");
    early.calls("CQ KH7Z AJ10");
    early.hears("K1ABC KH7Z RR73");
    check(early.logged.isEmpty(), "an RR73 before my report was sent logs nothing");

    Hound w("K1ABC");
    w.calls("CQ KH7Z AJ10");
    check(w.seq.houndMinutesLeft() == -1, "(five minutes to call)");
    w.clock = w.clock.addSecs(200);
    check(w.seq.houndMinutesLeft() == 2 && !w.seq.onTick().houndExpired, "the last two minutes show");
    w.clock = w.clock.addSecs(101);
    const Ft8SeqUpdate u = w.seq.onTick();
    check(u.houndExpired && u.disableTx && !w.seq.txEnabled(), "after five minutes a Hound stops calling");
    Hound t("K1ABC");
    t.calls("CQ KH7Z AJ10");
    t.hears("K1ABC KH7Z -05");
    t.clock = t.clock.addSecs(11 * 15 + 1);
    t.seq.onTick();
    check(!t.seq.txEnabled(), "R and report is sent for 11 periods at most");
}

void whereAndWhat()
{
    Ft8ToolConfig::Contest c;
    c.selected = kFt8HoundId;
    check(!ft8Hound(c, Ft8Mode::Ft8), "chosen but switched off: no Hound");
    c.enabled = true;
    check(ft8Hound(c, Ft8Mode::Ft8) && !ft8Hound(c, Ft8Mode::Ft4) && Ft8Contest::activity(c) == Ft8SpecOp::None, "a Hound in FT8 only, and no contest");
    c.selected = 6;
    check(!ft8Hound(c, Ft8Mode::Ft8) && Ft8Contest::activity(c) == Ft8SpecOp::None, "WSJT-X's Fox is nothing here");
    using R = Ft8RxPaneRule;
    check(R::shows("K1ABC KH7Z -05", "K1ABC", 500, 2000, true) && !R::shows("W9XYZ KH7Z -05", "K1ABC", 500, 500, true)
              && R::shows("W9XYZ KH7Z -05", "K1ABC", 500, 500), "a Hound's RX/QSO pane has only what is for it");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    aHoundByItself();
    whereAndWhat();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

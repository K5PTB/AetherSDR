// FT8 DXpedition mode: a Fox and its Hounds working each other, what a Fox sends in each over and why, what a Hound
// may do by itself, the Fox's waveform, and its log. Against WSJT-X 3.0.2 (the lines are in the headers). No radio.
#include "models/Ft8Contest.h"
#include "models/Ft8FoxLog.h"
#include "models/Ft8FoxSequencer.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8RxPaneRule.h"
#include "models/Ft8TxEncoder.h"
#include "models/Ft8TxWaveform.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>

#include <cmath>
#include <complex>
#include <cstdio>
#include <memory>
#include <numbers>

using namespace AetherSDR;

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

constexpr qint64 kPeriodMs = 30000;
constexpr qint64 kStart = 1797000000000 / kPeriodMs * kPeriodMs;

Ft8FoxSettings foxSettings(const char* call = "KH1/KH7Z", int maxSignals = 3)
{
    Ft8FoxSettings s;
    s.myCall = QLatin1String(call);
    s.myGrid = QStringLiteral("AJ10");
    s.maxSignals = maxSignals;
    return s;
}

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

// One Fox, five Hounds, two of them deaf once: everybody logs everybody, with the same reports.
void aPileUp()
{
    Ft8FoxSequencer fox;
    fox.setSettings(foxSettings());
    std::vector<std::unique_ptr<Hound>> hounds;
    for (const char* call : {"K1ABC", "W9XYZ", "G4AAA", "JA1BBB", "VK3CCC"}) { hounds.push_back(std::make_unique<Hound>(call)); }
    same(fox.next(), QStringLiteral("CQ KH1/KH7Z"), "with nobody to work a Fox calls CQ, without its grid if its call is compound");
    fox.commit(fox.next());
    for (auto& h : hounds) { h->calls(QStringLiteral("CQ KH1/KH7Z")); }

    QMap<QString, Ft8FoxDone> foxLog;
    QStringList overs;
    int most = 0;
    for (int period = 0; period < 14; ++period) {
        const qint64 slot = kStart + period * kPeriodMs + 15000;
        int n = 0;
        for (auto& h : hounds) {
            const QString text = h->over();
            if (text.isEmpty()) { continue; }
            check(Ft8TxEncoder::encode(Ft8Mode::Ft8, text).ok, QStringLiteral("(a Hound sends %1)").arg(text));
            fox.onDecode(text, -10 + n, text.contains(QLatin1String(" R")) ? h->seq.txFreq() : std::max(1000, h->seq.txFreq()), slot);
            ++n;
        }
        fox.onSlotDone(slot);
        for (const Ft8FoxCaller& c : fox.callers()) { fox.enqueue(c.call, false); }
        const QString next = fox.next();
        overs << next;
        const QStringList messages = next.split(QLatin1Char('|'));
        most = std::max(most, int(messages.size()));
        for (const QString& m : messages) {
            const Ft8TxEncoding e = Ft8TxEncoder::encode(Ft8Mode::Ft8, m);
            check(e.ok, QStringLiteral("(the Fox sends %1) %2").arg(m, e.error));
        }
        for (const Ft8FoxDone& d : fox.commit(next)) {
            check(!foxLog.contains(d.call), QStringLiteral("the Fox logs %1 once").arg(d.call));
            foxLog.insert(d.call, d);
        }
        for (size_t i = 0; i < hounds.size(); ++i) {
            if (i < 2 && period == 1) { continue; }   // deaf for one over
            hounds[i]->clock = hounds[i]->clock.addMSecs(kPeriodMs);
            for (const QString& m : messages) { hounds[i]->hears(m, -12); }
        }
    }
    check(most == 3, "it sends three signals at once at most, as it was told");
    check(foxLog.size() == 5, QStringLiteral("the Fox works all five: %1").arg(overs.join(QLatin1String("  //  "))));
    for (auto& h : hounds) {
        const QString call = h->seq.settings().myCall;
        check(h->logged.size() == 1, QStringLiteral("%1 logs the Fox once").arg(call));
        if (h->logged.isEmpty()) { continue; }
        const Ft8QsoComplete& q = h->logged.first();
        same(q.dxCall, QStringLiteral("KH1/KH7Z"), call + ": the Fox's whole call");
        same(q.rptRcvd, foxLog.value(call).sent, call + ": the report received is the one the Fox logs as sent");
        same(q.rptSent, foxLog.value(call).rcvd, call + ": and the other way");
        check(!h->seq.txEnabled() && h->seq.ntx() == 1, call + ": it stops calling");
    }
}

void hear(Ft8FoxSequencer& fox, const char* message, int snr = -10, int period = 0, int hz = 1500)
{
    fox.onDecode(QLatin1String(message), snr, hz, kStart + period * kPeriodMs + 15000);
}
QStringList calls(const Ft8FoxSequencer& fox)
{
    QStringList out;
    for (const Ft8FoxCaller& c : fox.callers()) { out << c.call; }
    return out;
}

void theCallers()
{
    Ft8FoxSequencer fox;
    Ft8FoxSettings s = foxSettings("KH7Z");
    fox.setSettings(s);
    fox.setContinent([](const QString& c) { return c.startsWith(QLatin1Char('G')) ? QStringLiteral("EU") : QStringLiteral("NA"); });
    hear(fox, "KH7Z K1ABC FN42", -5);
    hear(fox, "KH7Z W9XYZ EN37", 3);
    hear(fox, "KH7Z G4AAA IO91", -12);
    hear(fox, "KH7Z N0GRID");
    hear(fox, "KH7Z K0LOW EN34", 0, 0, 900);
    hear(fox, "W1AW K2OTH FN20");
    hear(fox, "KH7Z K3BYE RR73");
    hear(fox, "KH7Z K4RPT -05");
    hear(fox, "DE PJ4/K5COM", -20);
    same(calls(fox).join(' '), "W9XYZ K1ABC N0GRID G4AAA PJ4/K5COM", "who calls me above 1000 Hz, the strongest first; not other messages");
    const struct { int sort; const char* order; } orders[] = {
        {Ft8FoxSettings::Call, "G4AAA K1ABC N0GRID PJ4/K5COM W9XYZ"}, {Ft8FoxSettings::Grid, "W9XYZ K1ABC G4AAA N0GRID PJ4/K5COM"},
        {Ft8FoxSettings::Distance, "G4AAA K1ABC W9XYZ N0GRID PJ4/K5COM"}, {Ft8FoxSettings::Continent, "G4AAA K1ABC N0GRID PJ4/K5COM W9XYZ"}};
    for (const auto& o : orders) {
        s.sort = o.sort;
        fox.setSettings(s);
        same(calls(fox).join(' '), QLatin1String(o.order), QStringLiteral("sort order %1").arg(o.sort));
    }
    s.sort = Ft8FoxSettings::Random;
    fox.setSettings(s);
    check(calls(fox).size() == 5 && calls(fox) == calls(fox), "a random order stays while nothing new is heard");
    s.sort = Ft8FoxSettings::Age;
    fox.setSettings(s);
    hear(fox, "KH7Z G4AAA IO91", -12, 2);
    fox.onSlotDone(kStart + 2 * kPeriodMs);
    check(fox.callers().first().call == QLatin1String("G4AAA") && fox.callers().last().age == 2, "by age: the last heard first");
    fox.onSlotDone(kStart + 5 * kPeriodMs);
    same(calls(fox).join(' '), "G4AAA", "a caller is forgotten after two minutes");
    hear(fox, "KH7Z K1ABC FN42", -5, 5);
    s.cq = QStringLiteral("CQ EU");
    fox.setSettings(s);
    same(calls(fox).join(' '), "G4AAA", "CQ EU: Europe only");
    s.cq = QStringLiteral("CQ 1");
    fox.setSettings(s);
    same(calls(fox).join(' '), "K1ABC", "CQ 1: that call area only");
    s.cq = QStringLiteral("CQ");
    s.maxCallers = 1;
    fox.setSettings(s);
    check(fox.callers().size() == 1 && fox.callersHeard() == 2, "the list is as long as it was told");
    s.maxCallers = 12;
    s.workedOnlyNow = true;
    fox.setSettings(s);
    fox.setWorked([](const QString&) { return true; });
    same(calls(fox).join(' '), "K1ABC", "worked before: listed only while it is heard");
}

void theQueue()
{
    Ft8FoxSequencer fox;
    fox.setSettings(foxSettings("KH7Z", 1));
    for (int i = 0; i < 10; ++i) { hear(fox, qPrintable(QStringLiteral("KH7Z K%1AA FN42").arg(i)), -i); }
    hear(fox, "KH7Z TM100ABC");
    check(!fox.enqueue("TM100ABC", false).isEmpty(), "a call that doesn't fit in a Fox's messages is refused");
    check(!fox.enqueue("W1NOT", false).isEmpty(), "...and one that isn't calling");
    check(fox.enqueue("K1AA", false).isEmpty() && fox.enqueue("K2AA", false).isEmpty() && fox.enqueue("K3AA", true).isEmpty(), "three Hounds in the queue");
    check(!fox.enqueue("K1AA", false).isEmpty() && !calls(fox).contains("K1AA"), "none twice, and not in the list any more");
    const auto queued = [&fox] {
        QStringList out;
        for (const Ft8FoxQueued& q : fox.queue()) { out << q.call; }
        return out.join(' ');
    };
    same(queued(), "K3AA K1AA K2AA", "in their order, one put first");
    fox.moveToFront("K2AA");
    fox.remove("K1AA");
    same(queued(), "K2AA K3AA", "moved and removed");
    // What is asked for but not sent changes nothing.
    same(fox.next(), "K2AA KH7Z -02", "(the next over)");
    same(fox.next(), "K2AA KH7Z -02", "asking again: the same");
    check(fox.commit("something else").isEmpty() && fox.queue().size() == 2, "an over that wasn't this one moves nothing");
    fox.commit(fox.next());
    check(fox.queue().size() == 1 && fox.inProgress() == QStringList("K2AA"), "the over starts: the Hound is in progress");
    fox.giveUp("K2AA");
    same(fox.next(), "K3AA KH7Z -03", "a Hound given up is not called again");
    fox.reset();
    check(fox.callers().isEmpty() && fox.queue().isEmpty() && fox.inProgress().isEmpty(), "a reset empties everything");
    same(fox.next(), "CQ KH7Z AJ10", "...and the Fox calls CQ, with its grid");
}

void theOvers()
{
    Ft8FoxSequencer fox;
    Ft8FoxSettings s = foxSettings("KH7Z", 2);
    fox.setSettings(s);
    QSet<QString> worked;
    fox.setWorked([&worked](const QString& c) { return worked.contains(c); });
    const auto over = [&fox] {
        const QString text = fox.next();
        fox.commit(text);
        return text;
    };
    hear(fox, "KH7Z K1AA FN42", -9);
    hear(fox, "KH7Z K2AA FN42", 5);
    hear(fox, "KH7Z K3AA FN42", -9);
    for (const char* c : {"K1AA", "K2AA", "K3AA"}) { fox.enqueue(c, false); }
    same(over(), "K1AA KH7Z -09|K2AA KH7Z +05", "two signals: two reports");
    hear(fox, "KH7Z K1AA R-03");
    const QString both = fox.next();
    same(both, "K1AA RR73; K2AA <KH7Z> +04|K3AA KH7Z -09", "one signal ends a QSO and starts the next; its report is in 2 dB steps");
    const QList<Ft8FoxDone> done = fox.commit(both);
    check(done.size() == 1 && done.first().call == "K1AA" && done.first().sent == "-09" && done.first().rcvd == "-03" && done.first().grid == "FN42",
          "the QSO is logged as its RR73 goes out");
    same(fox.qso("K2AA").sent, "+04", "the report kept is the one that was sent");
    worked << "K1AA";
    hear(fox, "KH7Z K1AA R-03");
    const QString again = fox.next();
    check(again.startsWith("K1AA RR73; ") && fox.commit(again).isEmpty(), "a Hound that asks again gets RR73 again, and is not logged again");
    same(over(), "K3AA KH7Z -09", "(calling on)");
    QStringList later;
    for (int i = 0; i < 6; ++i) { later << over(); }
    check(later.last() == "CQ KH7Z AJ10" && fox.inProgress().isEmpty(), "a Hound that never answers is let go");

    s.moreCqs = true;
    s.sendText = true;
    s.text = "qrx  5 min please";
    fox.setSettings(s);
    check(over().startsWith("QRX 5 MIN PLE"), "the free text goes first, 13 characters of it");
    s.sendText = false;
    fox.setSettings(s);
    for (int period = 0; period < 12; ++period) {
        fox.onSlotDone(kStart + period * kPeriodMs);
        hear(fox, qPrintable(QStringLiteral("KH7Z N%1BB FN42").arg(period % 10)), -9, period);
        fox.enqueue(QStringLiteral("N%1BB").arg(period % 10), false);
    }
    check(!fox.next().contains("CQ KH7Z"), "(both signals are busy)");

    Ft8FoxSequencer busy;
    s = foxSettings("KH7Z", 2);
    s.moreCqs = true;
    busy.setSettings(s);
    busy.commit(busy.next());
    QString cqs;
    for (int i = 0; i < 9; ++i) {   // one Hound at a time: a signal to spare in every over
        hear(busy, qPrintable(QStringLiteral("KH7Z N%1BB FN42").arg(i)), -9, 0);
        busy.enqueue(QStringLiteral("N%1BB").arg(i), false);
        hear(busy, qPrintable(QStringLiteral("KH7Z N%1BB R-05").arg(i - 1)), -9, 0);
        const QString text = busy.next();
        cqs += text.contains("CQ KH7Z") ? '1' : '0';
        busy.commit(text);
    }
    same(cqs, "000100010", "More CQs: every fourth over, in a signal to spare");
}

void whereAFoxMayBe()
{
    for (double mhz : {14.074, 14.0711, 14.0769, 70.154, 14.0956, 28.1246, 14.0922}) {
        check(!Ft8FoxSequencer::dialProblem(mhz).isEmpty(), QStringLiteral("no Fox on %1 MHz").arg(mhz));
    }
    for (double mhz : {14.090, 14.0775, 14.071, 28.091, 50.323}) {
        check(Ft8FoxSequencer::dialProblem(mhz).isEmpty(), QStringLiteral("a Fox may be on %1 MHz").arg(mhz));
    }
    Ft8ToolConfig::Contest c;
    c.enabled = true;
    c.selected = 6;
    check(ft8FoxHound(c, Ft8Mode::Ft8) == Ft8FoxHound::Fox && ft8FoxHound(c, Ft8Mode::Ft4) == Ft8FoxHound::None && Ft8Contest::activity(c) == Ft8SpecOp::None,
          "Fox is FT8's only, and no contest");
    c.selected = 7;
    check(ft8FoxHound(c, Ft8Mode::Ft8) == Ft8FoxHound::Hound, "...Hound too");
    c.enabled = false;
    check(ft8FoxHound(c, Ft8Mode::Ft8) == Ft8FoxHound::None, "...and off with the box");
    using R = Ft8RxPaneRule;
    check(R::shows("K1ABC KH7Z -05", "K1ABC", 500, 2000, Ft8FoxHound::Hound) && !R::shows("W1AW KH7Z -05", "K1ABC", 500, 500, Ft8FoxHound::Hound),
          "a Hound's Rx pane has what is for it");
    check(R::shows("KH7Z K1ABC R-05", "KH7Z", 500, 2000, Ft8FoxHound::Fox) && !R::shows("KH7Z K1ABC FN42", "KH7Z", 500, 500, Ft8FoxHound::Fox)
              && !R::shows("W1AW K1ABC R-05", "KH7Z", 500, 500, Ft8FoxHound::Fox), "a Fox's has the Hounds' reports");
}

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

// Each signal of the sum carries its own message: the strongest of the eight tones, symbol by symbol.
void theWaveform()
{
    const QStringList messages = {"K1AA RR73; K3AA <KH1/KH7Z> -10", "K2AA KH7Z +05", "CQ KH1/KH7Z", "N0ABC KH7Z RR73", "QRX 5 MIN"};
    std::vector<std::vector<int>> tones;
    for (const QString& m : messages) { tones.push_back(Ft8TxEncoder::encode(Ft8Mode::Ft8, m).tones); }
    constexpr int rate = 12000, nsps = 1920;
    const std::vector<float> w = ft8FoxWaveform(tones, rate, 500);
    float peak = 0;
    for (float v : w) { peak = std::max(peak, std::abs(v)); }
    check(w.size() == size_t(79 * nsps) && std::abs(peak - 1.0f) < 1e-6f, "five signals: one over long, and no louder than one signal");
    if (w.empty()) { return; }
    int wrong = 0;
    for (size_t s = 0; s < tones.size(); ++s) {
        for (int sym = 0; sym < 79; ++sym) {
            int best = -1;
            double most = 0;
            for (int tone = 0; tone < 8; ++tone) {
                const double step = -2.0 * std::numbers::pi * (500 + 60.0 * double(s) + 6.25 * tone) / rate;
                std::complex<double> sum = 0;
                for (int i = 0; i < nsps; i += 2) { sum += double(w[size_t(sym * nsps + i)]) * std::polar(1.0, step * i); }
                if (std::abs(sum) > most) { most = std::abs(sum); best = tone; }
            }
            wrong += best != tones[s][size_t(sym)];
        }
    }
    check(wrong == 0, QStringLiteral("every symbol of every signal reads back (%1 wrong)").arg(wrong));
    tones.push_back(tones.front());
    check(ft8FoxWaveform(tones, rate, 500).empty() && ft8FoxWaveform({}, rate, 500).empty() && ft8FoxWaveform({{1, 2}}, rate, 500).empty(),
          "six signals, none, or no message: nothing");
}

void theFoxLog()
{
    QTemporaryDir dir;
    const QString path = Ft8FoxLog::filePath(dir.filePath("ft8"));
    const QDateTime now = QDateTime::fromSecsSinceEpoch(1797000000, QTimeZone::UTC);
    QString error, kept;
    Ft8FoxLog log;
    log.setPath(path);
    check(log.rateOfLast(10, now) == 0 && log.lastHour(now) == 0, "an empty log has no rate");
    for (int i = 0; i < 12; ++i) {
        check(log.add({now.toSecsSinceEpoch() - i * 360, QStringLiteral("K%1AA").arg(i), "FN42", "-05", "-10", "20m"}, &error), "(logged)");
    }
    check(log.rateOfLast(10, now) == 11 && log.rateOfLast(100, now) == 11 && log.lastHour(now) == 10, "ten QSOs in 54 minutes are 11 an hour");
    check(log.worked("K3AA", "20m") && !log.worked("K3AA", "40m") && !log.worked("K3A", "20m"), "worked: the call and the band");
    Ft8FoxLog again;
    again.setPath(path);
    check(again.entries() == log.entries(), "it is there the next time");
    check(again.reset(now, &kept, &error) && again.entries().isEmpty() && !QFile::exists(path) && QFile::exists(kept), "a reset keeps the old log beside it");
    again.setPath(dir.path());
    check(!again.add({1, "K1AA", "", "", "", "20m"}, &error) && error.contains(dir.path()) && again.worked("K1AA", "20m"),
          "a log that can't be written says so, and still knows who was worked");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    aPileUp();
    theCallers();
    theQueue();
    theOvers();
    whereAFoxMayBe();
    aHoundByItself();
    theWaveform();
    theFoxLog();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

// Tx1 to Tx6 (Ft8StdMessages) against WSJT-X 3.0.2's MainWindow::genStdMsgs and genCQMsg (widgets/mainwindow.cpp). Each
// row was worked out by hand from the cited lines, and every message must pack as written. Also Ft8QsoGen, which joins
// them to the sequencer.
#include "models/Ft8QsoGen.h"
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxEncoder.h"

#include <QString>

#include <cstdio>
#include <vector>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const QString& what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", qPrintable(what));
    if (!ok) ++failures;
}

struct Row {
    const char* name;
    Ft8StdMsgInput in;
    const char* tx[6];     // expected Tx1..Tx6
    bool packable;         // each non-empty message packs (the encoder accepts it)
};

Ft8StdMsgInput input(const char* my, const char* grid, const char* dx, int rpt, bool rr73,
                     const char* cq = "CQ")
{
    Ft8StdMsgInput in;
    in.myCall = my; in.myGrid = grid; in.dxCall = dx; in.report = rpt;
    in.sendRR73 = rr73; in.cqType = cq; in.unconditional = true;
    return in;
}

Ft8QsoGenInput genInput(const QString& dx, bool unconditional = false, int report = -10, bool rr73 = false)
{
    Ft8QsoGenInput in;
    in.dxCall = dx;
    in.report = report;
    in.sendRR73 = rr73;
    in.unconditional = unconditional;
    return in;
}

void generatorAdapter()
{
    Ft8QsoGen g;
    g.setStation(QStringLiteral("k5ptb"), QStringLiteral("em10dx"));

    Ft8QsoTxSet a = g.generate(genInput(QStringLiteral("W1AW")));
    check(a.tx[0] == QLatin1String("W1AW K5PTB EM10") && a.tx[1] == QLatin1String("W1AW K5PTB -10")
              && a.tx[2] == QLatin1String("W1AW K5PTB R-10") && a.tx[3] == QLatin1String("W1AW K5PTB RRR")
              && a.tx[4] == QLatin1String("W1AW K5PTB 73") && a.tx[5] == QLatin1String("CQ K5PTB EM10"),
          "Tx1..Tx6 for a standard call, My Call and My Grid from the station (grid cut to 4)");
    check(!a.keepTx5 && g.lastCallsign() == QLatin1String("W1AW"), "a new DX call rewrites Tx5 and is remembered");

    a = g.generate(genInput(QStringLiteral("W1AW"), false, -12));
    check(a.keepTx5 && a.tx[1] == QLatin1String("W1AW K5PTB -12"),
          "the same call again keeps Tx5 (the operator may have edited it) while Tx2 follows the report");
    a = g.generate(genInput(QStringLiteral("W1AW"), true));
    check(!a.keepTx5 && a.tx[4] == QLatin1String("W1AW K5PTB 73"), "an unconditional rewrite (double-click Next5) replaces Tx5");
    a = g.generate(genInput(QStringLiteral("W1AW/P")));
    check(g.lastCallsign() == QLatin1String("W1AW") && a.keepTx5,
          "the compared call is the base call: W1AW/P is still W1AW (mainwindow.cpp:9712)");
    a = g.generate(genInput(QStringLiteral("N0XYZ")));
    check(!a.keepTx5 && g.lastCallsign() == QLatin1String("N0XYZ"), "another call rewrites Tx5");

    a = g.generate(genInput(QString()));
    check(a.keepTx5 && a.tx[0].isEmpty() && a.tx[3].isEmpty() && a.tx[5] == QLatin1String("CQ K5PTB EM10"),
          "no DX call: Tx1-Tx4 are blank, Tx5 is left alone, Tx6 is the CQ");
    check(g.lastCallsign() == QLatin1String("N0XYZ"), "...and the remembered call is not forgotten");
    a = g.generate(genInput(QString(), true));
    check(!a.keepTx5 && a.tx[4].isEmpty(), "no DX call and unconditional: Tx5 is cleared (mainwindow.cpp:9573)");

    a = g.generate(genInput(QStringLiteral("W1AW"), false, -5, true));
    check(a.tx[3].endsWith(QLatin1String("RR73")), "sendRR73 makes Tx4 RR73");

    check(a.tx1Enabled, "Tx1 is enabled by default");
    g.setTx1Enabled(false);
    check(!g.generate(genInput(QStringLiteral("W1AW"))).tx1Enabled, "skip Tx1 follows the adapter's flag");

    g.setCqTypeFromTx6(QStringLiteral("cq dx k5ptb em10"));
    check(g.cqType() == QLatin1String("CQ DX") && g.generate(genInput(QString())).tx[5] == QLatin1String("CQ DX K5PTB EM10"),
          "the CQ type follows the Tx6 text (on_tx6_editingFinished)");
    g.setCqTypeFromTx6(QStringLiteral("CQ K5PTB EM10"));
    check(g.cqType() == QLatin1String("CQ"), "...and back to plain CQ");

    check(g.elideTx1Allowed(), "a standard call may elide Tx1");
    g.setStation(QStringLiteral("PJ4/K5PTB"), QStringLiteral("EM10"));
    check(!g.elideTx1Allowed(), "a compound call keeps Tx1: it is the message that carries the call");
    g.setStation(QString(), QStringLiteral("EM10"));
    const Ft8QsoTxSet none = g.generate(genInput(QStringLiteral("W1AW")));
    bool allEmpty = true;
    for (const QString& t : none.tx) allEmpty = allEmpty && t.isEmpty();
    check(allEmpty, "no My Call: every message is empty, nothing can be sent");

    // Wired into the sequencer: the Tx5 text the operator typed survives a regenerate for the same call.
    Ft8QsoGen gen;
    gen.setStation(QStringLiteral("K5PTB"), QStringLiteral("EM10"));
    Ft8QsoSequencer seq;
    Ft8SeqSettings s;
    s.myCall = QStringLiteral("K5PTB");
    seq.setSettings(s);
    seq.setGenerator([&gen](const Ft8QsoGenInput& in) { return gen.generate(in); });
    seq.setDxCall(QStringLiteral("W1AW"));
    seq.regenerate();
    seq.setTxText(5, QStringLiteral("TNX 73 GL"));
    seq.regenerate();
    check(seq.txSet().tx[4] == QLatin1String("TNX 73 GL"), "a typed Tx5 survives regenerate for the same call");
    seq.regenerate(true);
    check(seq.txSet().tx[4] == QLatin1String("W1AW K5PTB 73"), "...and is replaced by an unconditional one");
    seq.setDxCall(QStringLiteral("N0XYZ"));
    seq.regenerate();
    check(seq.txSet().tx[4] == QLatin1String("N0XYZ K5PTB 73"), "...and by a new call");
}

} // namespace

int main()
{
    // Standard calls both ways: t0 = "DX MY " (9601), Tx1 = t0 + grid (9606),
    // Tx2 = t0 + rpt (9689), Tx3 = t0 + "R" + rpt (9690), Tx4 = t0 + RR73/RRR
    // (9699), Tx5 = t0 + 73 (9706), Tx6 from genCQMsg (9488-9490).
    const std::vector<Row> rows = {
        {"standard, RR73", input("K5PTB", "EM13", "K1ABC", -12, true),
         {"K1ABC K5PTB EM13", "K1ABC K5PTB -12", "K1ABC K5PTB R-12", "K1ABC K5PTB RR73",
          "K1ABC K5PTB 73", "CQ K5PTB EM13"}, true},
        {"standard, RRR", input("K5PTB", "EM13", "K1ABC", -12, false),
         {"K1ABC K5PTB EM13", "K1ABC K5PTB -12", "K1ABC K5PTB R-12", "K1ABC K5PTB RRR",
          "K1ABC K5PTB 73", "CQ K5PTB EM13"}, true},
        {"report +5 is +05 (%+2.2d, 9658)", input("K5PTB", "EM13", "K1ABC", 5, true),
         {"K1ABC K5PTB EM13", "K1ABC K5PTB +05", "K1ABC K5PTB R+05", "K1ABC K5PTB RR73",
          "K1ABC K5PTB 73", "CQ K5PTB EM13"}, true},
        {"report 0 is +00", input("K5PTB", "EM13", "K1ABC", 0, true),
         {"K1ABC K5PTB EM13", "K1ABC K5PTB +00", "K1ABC K5PTB R+00", "K1ABC K5PTB RR73",
          "K1ABC K5PTB 73", "CQ K5PTB EM13"}, true},
        {"lower case in, upper case out", input("k5ptb", "em13kl", "k1abc", -24, true),
         {"K1ABC K5PTB EM13", "K1ABC K5PTB -24", "K1ABC K5PTB R-24", "K1ABC K5PTB RR73",
          "K1ABC K5PTB 73", "CQ K5PTB EM13"}, true},
        // Standard-call suffix /P is still a standard call (stdCall, 9540).
        {"my call with /P is standard", input("K5PTB/P", "EM13", "K1ABC", -12, true),
         {"K1ABC K5PTB/P EM13", "K1ABC K5PTB/P -12", "K1ABC K5PTB/P R-12",
          "K1ABC K5PTB/P RR73", "K1ABC K5PTB/P 73", "CQ K5PTB/P EM13"}, true},
        // DX call non-standard (PJ4/K1ABC): bHisCall false. t = t0a (9631),
        // Tx1 = t0a + grid (9634), Tx4/Tx5 = "DX <MY> ..." (9701, 9712).
        {"DX call compound", input("K5PTB", "EM13", "PJ4/K1ABC", -12, true),
         {"<PJ4/K1ABC> K5PTB EM13", "<PJ4/K1ABC> K5PTB -12", "<PJ4/K1ABC> K5PTB R-12",
          "PJ4/K1ABC <K5PTB> RR73", "PJ4/K1ABC <K5PTB> 73", "CQ K5PTB EM13"}, true},
        // My call non-standard: t = t0b (9628), Tx1 = t0a with no grid and a
        // trailing space (9629), Tx4/Tx5 = "<DX> MY ..." (9702, 9713). t0 uses
        // the base call (9597) but is only used for Tx4/Tx5 when both are standard.
        {"my call compound", input("PJ4/K5PTB", "EM13", "K1ABC", -12, true),
         {"<K1ABC> PJ4/K5PTB ", "K1ABC <PJ4/K5PTB> -12", "K1ABC <PJ4/K5PTB> R-12",
          "<K1ABC> PJ4/K5PTB RR73", "<K1ABC> PJ4/K5PTB 73", "CQ PJ4/K5PTB"}, true},
        // Both non-standard: t = t0a (the !bHisCall block runs last, 9631), Tx1 =
        // t0a + grid. Tx4 / Tx5 fall through to t0 = base calls (9699, neither
        // 9701 nor 9702 applies): "W1AW K5PTB RR73". WSJT-X does this; FT8 cannot
        // carry two non-standard calls: Ft8TxEncoder refuses Tx1 to Tx3.
        {"both non-standard (WSJT-X quirk)", input("PJ4/K5PTB", "EM13", "VP9/W1AW", -12, true),
         {"<VP9/W1AW> PJ4/K5PTB EM13", "<VP9/W1AW> PJ4/K5PTB -12", "<VP9/W1AW> PJ4/K5PTB R-12",
          "W1AW K5PTB RR73", "W1AW K5PTB 73", "CQ PJ4/K5PTB"}, false},
        // No DX call: only Tx6 (9570-9577).
        {"CQ only", input("K5PTB", "EM13", "", -12, true),
         {"", "", "", "", "", "CQ K5PTB EM13"}, true},
        {"CQ DX", input("K5PTB", "EM13", "", -12, true, "CQ DX"),
         {"", "", "", "", "", "CQ DX K5PTB EM13"}, true},
        {"CQ POTA", input("K5PTB", "EM13", "", -12, true, "CQ POTA"),
         {"", "", "", "", "", "CQ POTA K5PTB EM13"}, true},
        {"CQ with a compound call has no grid (9492)", input("PJ4/K5PTB", "EM13", "", 0, true),
         {"", "", "", "", "", "CQ PJ4/K5PTB"}, true},
        // Tx6 needs both call and grid (9471); Tx1 keeps WSJT-X's trailing space.
        {"empty grid: no Tx6, Tx1 trailing space", input("K5PTB", "", "K1ABC", -12, true),
         {"K1ABC K5PTB ", "K1ABC K5PTB -12", "K1ABC K5PTB R-12", "K1ABC K5PTB RR73",
          "K1ABC K5PTB 73", ""}, true},
        // Not as WSJT-X: no operator call, no messages.
        {"empty my call: nothing", input("", "EM13", "K1ABC", -12, true),
         {"", "", "", "", "", ""}, true},
    };

    for (const Row& r : rows) {
        const Ft8StdMsgs g = ft8GenStdMsgs(r.in);
        bool same = true;
        for (int i = 0; i < 6; ++i) {
            if (g.tx[i] != QString::fromLatin1(r.tx[i])) {
                same = false;
                std::printf("    Tx%d: got \"%s\" want \"%s\"\n", i + 1, qPrintable(g.tx[i]), r.tx[i]);
            }
        }
        check(same, QString("Tx1..Tx6: ") + r.name);
        if (r.packable) {
            for (int i = 0; i < 6; ++i) {
                if (g.tx[i].trimmed().isEmpty()) continue;
                const Ft8TxEncoding e = Ft8TxEncoder::encode(Ft8Mode::Ft8, g.tx[i]);
                check(e.ok, QString("  packs: ") + g.tx[i] + (e.ok ? "" : "  (" + e.error + ")"));
            }
        }
    }

    // isCq / tx5Updated bookkeeping (9712-9720).
    {
        Ft8StdMsgInput in = input("K5PTB", "EM13", "K1ABC", -12, true);
        in.unconditional = false;
        in.lastCallsign = "K1ABC";
        Ft8StdMsgs g = ft8GenStdMsgs(in);
        check(!g.tx5Updated && g.tx[4].isEmpty() && g.lastCallsign == "K1ABC",
              "Tx5 kept when the DX base call is unchanged");
        in.lastCallsign = "W9XYZ";
        g = ft8GenStdMsgs(in);
        check(g.tx5Updated && g.tx[4] == "K1ABC K5PTB 73" && g.lastCallsign == "K1ABC",
              "Tx5 rewritten when the DX base call changes");
        in.lastCallsign.clear();
        g = ft8GenStdMsgs(in);
        check(g.tx5Updated, "Tx5 written when there was no previous call");
        in.dxCall = "PJ4/K1ABC";   // base call K1ABC (right side wins when longer)
        in.lastCallsign = "K1ABC";
        g = ft8GenStdMsgs(in);
        check(!g.tx5Updated, "Tx5 compares base calls (PJ4/K1ABC -> K1ABC)");
        check(ft8GenStdMsgs(input("K5PTB", "EM13", "", 0, true)).isCq, "no DX call is a CQ");
        check(!ft8GenStdMsgs(input("K5PTB", "EM13", "K1ABC", 0, true)).isCq, "DX call is not a CQ");
    }

    // Helpers.
    check(ft8BaseCallsign("PJ4/K1ABC") == "K1ABC", "base call: prefix/call");
    check(ft8BaseCallsign("K1ABC/P") == "K1ABC", "base call: call/suffix");
    check(ft8BaseCallsign("k1abc/qrp") == "K1ABC", "base call: longer left side, upper case");
    check(ft8BaseCallsign("AB/CD") == "CD", "base call: right side wins a tie (Radio.cpp:161)");
    check(ft8IsStdCall("K5PTB") && ft8IsStdCall("W1AW") && ft8IsStdCall("3D2AB") &&
              ft8IsStdCall("K1ABC/R") && ft8IsStdCall("k1abc/p"),
          "stdCall: standard calls");
    check(!ft8IsStdCall("PJ4/K1ABC") && !ft8IsStdCall("K1ABC/QRP") && !ft8IsStdCall("") &&
              !ft8IsStdCall("VP9/W1AW"),
          "stdCall: non-standard calls");
    check(ft8CqTypeFromText("CQ DX K5PTB EM13") == "CQ DX", "CQ type DX");
    check(ft8CqTypeFromText("CQ 123 K5PTB EM13") == "CQ 123", "CQ type 3 digits");
    check(ft8CqTypeFromText("CQ K5PTB EM13") == "CQ", "CQ type: call is not a modifier");
    check(ft8CqTypeFromText("CQ POTA K5PTB EM13") == "CQ POTA", "CQ type POTA");
    check(ft8CqTypeFromText("CQ SOTAX K5PTB EM13") == "CQ", "CQ type: 5 letters is not a modifier");

    generatorAdapter();

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

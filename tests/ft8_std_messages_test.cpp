// FT8/FT4 tool: Tx1..Tx6 generation (Ft8StdMessages) against WSJT-X 3.0.2's
// MainWindow::genStdMsgs / genCQMsg (widgets/mainwindow.cpp). Each table row
// was worked out by hand from the cited lines; where ft8code is built, every
// non-empty message is also checked to pack and decode back unchanged.
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxEncoder.h"

#include <QDir>
#include <QFileInfo>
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

QString toolDir()
{
    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    return QFileInfo(dir + "/ft8code").isExecutable() ? dir : QString();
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
        // ft8code packs these as i3=2 (EU VHF), so only the text is checked.
        {"my call with /P is standard", input("K5PTB/P", "EM13", "K1ABC", -12, true),
         {"K1ABC K5PTB/P EM13", "K1ABC K5PTB/P -12", "K1ABC K5PTB/P R-12",
          "K1ABC K5PTB/P RR73", "K1ABC K5PTB/P 73", "CQ K5PTB/P EM13"}, false},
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
        // carry two non-standard calls anyway. The lead should decide whether
        // the sequencer must refuse this pair.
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
        // Safety deviation: no operator call, no messages.
        {"empty my call: nothing", input("", "EM13", "K1ABC", -12, true),
         {"", "", "", "", "", ""}, true},
    };

    const QString tools = toolDir();
    if (tools.isEmpty()) std::printf("SKIP: ft8code not found; packability not checked\n");
    // A part needing an installed WSJT-X (ft8code) skipped and nothing failed: exit 77, which ctest reports as skipped
    // (RFC #8044); a failure anywhere still exits 1.
    const bool skippedWsjtx = tools.isEmpty();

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
        if (!tools.isEmpty() && r.packable) {
            for (int i = 0; i < 6; ++i) {
                if (g.tx[i].trimmed().isEmpty()) continue;
                const Ft8TxEncoding e = Ft8TxEncoder::encode("FT8", g.tx[i], tools);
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

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : (skippedWsjtx ? 77 : 0);
}

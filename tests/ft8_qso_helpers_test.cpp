// FT8 PoC, transmit (item 12e): the pure pieces behind the QSO controls. The generator adapter that
// joins the sequencer to ft8GenStdMsgs, WSJT-X's blind-QSY rule, the keyboard map and the Tx Macros
// encode check. No widgets, no radio.
#include "models/Ft8BlindQsy.h"
#include "models/Ft8KeyMap.h"
#include "models/Ft8MacroCheck.h"
#include "models/Ft8QsoGen.h"

#include <QCoreApplication>

#include <cstdio>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

Ft8QsoGenInput input(const QString& dx, bool unconditional = false, int report = -10, bool rr73 = false)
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

    Ft8QsoTxSet a = g.generate(input(QStringLiteral("W1AW")));
    check(a.tx[0] == QLatin1String("W1AW K5PTB EM10") && a.tx[1] == QLatin1String("W1AW K5PTB -10")
              && a.tx[2] == QLatin1String("W1AW K5PTB R-10") && a.tx[3] == QLatin1String("W1AW K5PTB RRR")
              && a.tx[4] == QLatin1String("W1AW K5PTB 73") && a.tx[5] == QLatin1String("CQ K5PTB EM10"),
          "Tx1..Tx6 for a standard call, My Call and My Grid from the station (grid cut to 4)");
    check(!a.keepTx5 && g.lastCallsign() == QLatin1String("W1AW"), "a new DX call rewrites Tx5 and is remembered");

    a = g.generate(input(QStringLiteral("W1AW"), false, -12));
    check(a.keepTx5 && a.tx[1] == QLatin1String("W1AW K5PTB -12"),
          "the same call again keeps Tx5 (the operator may have edited it) while Tx2 follows the report");
    a = g.generate(input(QStringLiteral("W1AW"), true));
    check(!a.keepTx5 && a.tx[4] == QLatin1String("W1AW K5PTB 73"), "an unconditional rewrite (double-click Next5) replaces Tx5");
    a = g.generate(input(QStringLiteral("W1AW/P")));
    check(g.lastCallsign() == QLatin1String("W1AW") && a.keepTx5,
          "the compared call is the base call: W1AW/P is still W1AW (mainwindow.cpp:9712)");
    a = g.generate(input(QStringLiteral("N0XYZ")));
    check(!a.keepTx5 && g.lastCallsign() == QLatin1String("N0XYZ"), "another call rewrites Tx5");

    a = g.generate(input(QString()));
    check(a.keepTx5 && a.tx[0].isEmpty() && a.tx[3].isEmpty() && a.tx[5] == QLatin1String("CQ K5PTB EM10"),
          "no DX call: Tx1-Tx4 are blank, Tx5 is left alone, Tx6 is the CQ");
    check(g.lastCallsign() == QLatin1String("N0XYZ"), "...and the remembered call is not forgotten");
    a = g.generate(input(QString(), true));
    check(!a.keepTx5 && a.tx[4].isEmpty(), "no DX call and unconditional: Tx5 is cleared (mainwindow.cpp:9573)");

    a = g.generate(input(QStringLiteral("W1AW"), false, -5, true));
    check(a.tx[3].endsWith(QLatin1String("RR73")), "sendRR73 makes Tx4 RR73");

    check(a.tx1Enabled, "Tx1 is enabled by default");
    g.setTx1Enabled(false);
    check(!g.generate(input(QStringLiteral("W1AW"))).tx1Enabled, "skip Tx1 follows the adapter's flag");

    g.setCqTypeFromTx6(QStringLiteral("cq dx k5ptb em10"));
    check(g.cqType() == QLatin1String("CQ DX") && g.generate(input(QString())).tx[5] == QLatin1String("CQ DX K5PTB EM10"),
          "the CQ type follows the Tx6 text (on_tx6_editingFinished)");
    g.setCqTypeFromTx6(QStringLiteral("CQ K5PTB EM10"));
    check(g.cqType() == QLatin1String("CQ"), "...and back to plain CQ");

    check(g.elideTx1Allowed(), "a standard call may elide Tx1");
    g.setStation(QStringLiteral("PJ4/K5PTB"), QStringLiteral("EM10"));
    check(!g.elideTx1Allowed(), "a compound call keeps Tx1: it is the message that carries the call");
    g.setStation(QString(), QStringLiteral("EM10"));
    const Ft8QsoTxSet none = g.generate(input(QStringLiteral("W1AW")));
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

void blindQsy()
{
    // mainwindow.cpp:12090-12100: the old Tx signal is oldDial + txOffset; the new waterfall is
    // [newDial + start, newDial + start + span).
    constexpr qint64 old = 14074000;
    check(!ft8BlindQsy(old, old + 200, 1500, 100, 3000), "a 200 Hz QSY keeps the signal in view");
    check(ft8BlindQsy(old, 14080000, 1500, 100, 3000), "FT8 to FT4 (6 kHz) is blind");
    check(ft8BlindQsy(old, 7074000, 1500, 100, 3000), "a band change is blind");
    check(!ft8BlindQsy(old, old, 1500, 100, 3000), "no move is not blind");
    // Edges: the low edge is in view, the high edge is not (WSJT-X: `<=`).
    check(!ft8BlindQsy(old, old + 1400, 1500, 100, 3000), "a signal exactly at the waterfall's low edge is in view");
    check(ft8BlindQsy(old, old + 1401, 1500, 100, 3000), "one Hz below it is blind");
    check(ft8BlindQsy(old, old - 1600, 1500, 100, 3000), "a signal exactly at the high edge (open) is blind");
    check(!ft8BlindQsy(old, old - 1599, 1500, 100, 3000), "one Hz inside it is in view");
}

void keyMap()
{
    const auto cmd = [](int key, Qt::KeyboardModifiers m = Qt::NoModifier, bool alt = false) {
        return ft8KeyCommand(key, m, alt);
    };
    check(cmd(Qt::Key_Escape).key == Ft8Key::AbortQso, "Esc: Halt Tx and abort the QSO");
    check(cmd(Qt::Key_H, Qt::AltModifier).key == Ft8Key::HaltTx && cmd(Qt::Key_H).key == Ft8Key::None, "Alt+H halts, bare H is nothing");
    check(cmd(Qt::Key_F4).key == Ft8Key::ClearDx && cmd(Qt::Key_F4, Qt::AltModifier).key == Ft8Key::None, "F4 clears DX; Alt+F4 is the OS's");
    check(cmd(Qt::Key_F2).key == Ft8Key::OpenSettings, "F2 opens the settings");
    check(cmd(Qt::Key_F1).key == Ft8Key::None && cmd(Qt::Key_F3).key == Ft8Key::None && cmd(Qt::Key_F6).key == Ft8Key::None,
          "F1, F3, F5 (help windows) and F6 (files) are not ported");
    for (int n = 1; n <= 6; ++n) {
        const Ft8KeyCommand now = cmd(Qt::Key_0 + n, Qt::AltModifier);
        const Ft8KeyCommand next = cmd(Qt::Key_0 + n, Qt::ControlModifier);
        if (now.key != Ft8Key::TxNow || now.n != n || now.enableTx || next.key != Ft8Key::TxNext || next.n != n) {
            check(false, "Alt+1..6 send now, Ctrl+1..6 send next");
            break;
        }
        if (n == 6) check(true, "Alt+1..6 send now, Ctrl+1..6 send next");
    }
    check(cmd(Qt::Key_1).key == Ft8Key::None, "a bare digit is nothing");
    // The alternate bindings (:3898-3940): F1 Tx6, F2..F5 Tx2..Tx5, each with Enable Tx; F6 Call 1st.
    const Ft8KeyCommand f1 = cmd(Qt::Key_F1, Qt::NoModifier, true);
    check(f1.key == Ft8Key::TxNow && f1.n == 6 && f1.enableTx, "alternate F1: Enable Tx and Tx6");
    bool ok = true;
    for (int i = 2; i <= 5; ++i) {
        const Ft8KeyCommand c = cmd(Qt::Key_F1 + i - 1, Qt::NoModifier, true);
        ok = ok && c.key == Ft8Key::TxNow && c.n == i && c.enableTx;
    }
    check(ok, "alternate F2..F5: Enable Tx and Tx2..Tx5");
    check(cmd(Qt::Key_F6, Qt::NoModifier, true).key == Ft8Key::ToggleCall1st, "alternate F6 toggles Call 1st");
    check(cmd(Qt::Key_F2, Qt::NoModifier, true).key == Ft8Key::TxNow, "...and F2 no longer opens the settings");
    check(cmd(Qt::Key_F4, Qt::NoModifier, true).key == Ft8Key::TxNow && cmd(Qt::Key_F4, Qt::NoModifier, true).n == 4,
          "...nor F4 clears DX");
    check(cmd(Qt::Key_F11).key == Ft8Key::RxShift && cmd(Qt::Key_F11).n == -1 && cmd(Qt::Key_F12).n == 1, "F11 / F12: Rx +-1 Hz");
    check(cmd(Qt::Key_F11, Qt::ControlModifier).key == Ft8Key::RxTxShift, "Ctrl+F11: Rx and Tx together");
    check(cmd(Qt::Key_F12, Qt::ShiftModifier).key == Ft8Key::TxShift && cmd(Qt::Key_F12, Qt::ShiftModifier).n == 1,
          "Shift+F12: Tx up");
    check(cmd(Qt::Key_F11, Qt::ControlModifier | Qt::ShiftModifier).key == Ft8Key::None, "Ctrl+Shift+F11 (the dial) is not ported");
    check(ft8TxShiftHz(false) == 60 && ft8TxShiftHz(true) == 90, "Shift+F11/F12 move Tx 60 Hz (FT8) or 90 Hz (FT4)");
    check(cmd(Qt::Key_E, Qt::ControlModifier).key == Ft8Key::TxEven && cmd(Qt::Key_E, Qt::ShiftModifier).key == Ft8Key::TxOdd,
          "Ctrl+E / Shift+E: Tx even/1st on and off");
    check(cmd(Qt::Key_R, Qt::AltModifier).key == Ft8Key::Rr73 && cmd(Qt::Key_R, Qt::ControlModifier).key == Ft8Key::Rrr,
          "Alt+R / Ctrl+R: RR73 / RRR");
    check(cmd(Qt::Key_N, Qt::AltModifier).key == Ft8Key::ToggleEnableTx && cmd(Qt::Key_T, Qt::AltModifier).key == Ft8Key::ToggleTune
              && cmd(Qt::Key_G, Qt::AltModifier).key == Ft8Key::GenStdMsgs && cmd(Qt::Key_C, Qt::AltModifier).key == Ft8Key::ToggleCall1st
              && cmd(Qt::Key_Q, Qt::AltModifier).key == Ft8Key::LogQso,
          "Alt+N, Alt+T, Alt+G, Alt+C, Alt+Q");
    check(cmd(Qt::Key_B, Qt::AltModifier).key == Ft8Key::BestSp && cmd(Qt::Key_B).key == Ft8Key::None
              && cmd(Qt::Key_B, Qt::ControlModifier).key == Ft8Key::None,
          "Alt+B is Best S+P");
    // AetherSDR's View menu owns Ctrl+F: not taken.
    check(cmd(Qt::Key_F, Qt::ControlModifier).key == Ft8Key::None, "Ctrl+F is left to AetherSDR (a clash)");
}

void macroCheck()
{
    int calls = 0;
    const Ft8MacroEncoder encoder = [&calls](const QString& mode, const QString& text) {
        ++calls;
        Ft8TxEncoding e;
        if (mode != QLatin1String("FT4") && mode != QLatin1String("FT8")) {
            e.error = QStringLiteral("bad mode");
            return e;
        }
        if (text.size() > 13) {
            e.ok = true;
            e.message = text.left(13);             // the packer cuts it
            return e;
        }
        if (text.contains(QLatin1Char('#'))) {
            e.error = QStringLiteral("cannot be packed");
            return e;
        }
        e.ok = true;
        e.message = text;
        return e;
    };
    const QList<Ft8MacroVerdict> v = ft8CheckMacros(
        {QStringLiteral("TNX 73 GL"), QStringLiteral("THANKS FOR THE QSO 73"), QStringLiteral("A#B"), QString(),
         QStringLiteral("  73   GL ")},
        QStringLiteral("FT8"), encoder);
    check(v.size() == 5, "one verdict per macro, in order");
    check(v[0].ok, "a macro that packs as written is ok");
    check(!v[1].ok && v[1].reason.contains(QLatin1String("THANKS FOR TH")), "a macro the packer would cut says what would go out");
    check(!v[2].ok && v[2].reason == QLatin1String("cannot be packed"), "a macro the packer refuses says why");
    check(!v[3].ok, "an empty macro has nothing to send");
    check(v[4].ok, "whitespace is normalised before the check");
    check(calls == 4, "the encoder is not asked about an empty macro");
    check(!ft8CheckMacros({QStringLiteral("73")}, QStringLiteral("FT8"), {}).first().ok, "no encoder: not ok, with a reason");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    generatorAdapter();
    blindQsy();
    keyMap();
    macroCheck();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

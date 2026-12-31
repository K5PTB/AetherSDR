// "Reduce false decodes" (Ft8FalseDecodeFilter): each of WSJT-X v3.0.2's rules
// on a jt9 line, with a message that passes at the SNR where it is believed and
// is dropped below it, and the ALLCALL7.TXT stage with and without its list.

#include "models/Ft8FalseDecodeFilter.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

using namespace AetherSDR;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

// A jt9 line: "HHMMSS snr dt hz ~  message", the columns WSJT-X reads.
QString line(int snr, const char* message, const char* dt = " 0.2")
{
    return QStringLiteral("235615%1 %2 1844 ~  %3")
        .arg(snr, 4).arg(QLatin1String(dt)).arg(QLatin1String(message));
}

} // namespace

int main()
{
    Ft8FalseDecodeFilter f;   // no ALLCALL7: steps 1 and 2 only

    check(!f.shouldDrop(line(-5, "CQ N0ASN DM79"), true), "an ordinary CQ passes");
    check(!f.shouldDrop(line(-24, "CQ N0ASN DM79"), true), "an ordinary CQ passes even at -24 without the list");

    // Step 1: structurally suspect, believed at -12 or better.
    check(f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), true), "step 1: two hashes at -13");
    check(!f.shouldDrop(line(-12, "<K1ABC> <W9XYZ> -10"), true), "step 1: two hashes at -12 pass");
    check(f.shouldDrop(line(-13, "K1ABC/P W9XYZ/P R-10"), true), "step 1: two /P calls");
    check(f.shouldDrop(line(-13, "K1ABC/R W9XYZ/R -10"), true), "step 1: two /R calls");
    check(f.shouldDrop(line(-13, "K1ABC W9XYZ/R ?"), true), "step 1: /R with a question mark");
    check(f.shouldDrop(line(-13, "K1ABC; W9XYZ R -10"), true), "step 1: ; with R");
    check(!f.shouldDrop(line(-13, "K1ABC W9XYZ -10"), true), "step 1: a plain report is not caught");

    // Step 2: stricter floors for rarer shapes.
    // WSJT-X applies step 1 whatever "Reduce false decodes" says; step 2 only with it.
    check(f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), false), "step 1 applies with the option off");
    check(!f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), false), "step 2 needs the option");
    check(f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), true), "step 2: /P and R below -15");
    check(!f.shouldDrop(line(-15, "K1ABC/P W9XYZ R FN42"), true), "step 2: /P and R at -15 pass");
    check(f.shouldDrop(line(-16, "<...> W9XYZ/P FN42"), true), "step 2: hash and /P below -15");
    check(f.shouldDrop(line(-16, "<...> W9XYZ R FN42"), true), "step 2: hash and R below -15");
    check(f.shouldDrop(line(-16, "K1ABC; W9XYZ/R -10"), true), "step 2: ; and /R below -15");
    check(f.shouldDrop(line(-16, "ABCDEFGH K1ABC FN42"), true), "step 2: eight word characters");
    check(f.shouldDrop(line(-16, "K1ABC W9XYZ 579 123"), true), "step 2: 3 digits, space, 3 digits");
    check(!f.shouldDrop(line(-14, "K1ABC W9XYZ 579 123"), true), "step 2: that shape passes at -14");
    check(f.shouldDrop(line(-16, "K1ABC W9XYZ -10", " 2.3"), true), "step 2: a 2. in the line below -15");
    check(!f.shouldDrop(line(-14, "K1ABC W9XYZ -10", " 2.3"), true), "step 2: the same at -14 passes");
    check(f.shouldDrop(line(-19, "K1ABC W9XYZ R FN42"), true), "step 2: contest R below -18");
    check(!f.shouldDrop(line(-18, "K1ABC W9XYZ R FN42"), true), "step 2: contest R at -18 passes");
    check(f.shouldDrop(line(-12, "K1ABC <...> RR73", " 3.0"), true), "step 2: unresolved hash and a 3. dt");
    check(!f.shouldDrop(line(-12, "K1ABC <...> RR73"), true), "step 2: the same with a small dt passes");
    check(f.shouldDrop(line(-21, "K1ABC W9XYZ -21", " 2.1"), true), "step 2: SNR below -20 and a 2. dt");
    check(f.shouldDrop(line(-10, "K1ABC W9XYZ ? a2", " 2.1"), true), "step 2: low-confidence AP with a 2. dt");

    // FT4: step 2 and the ALLCALL7 stage are FT8 only (m_mode=="FT8" in WSJT-X's conditions);
    // step 1 is not.
    check(f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), true, Ft8Mode::Ft8), "step 2 on FT8 drops");
    check(!f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), true, Ft8Mode::Ft4), "step 2 does not apply to FT4");
    check(!f.shouldDrop(line(-21, "K1ABC W9XYZ -21", " 2.1"), true, Ft8Mode::Ft4), "the dt rule is FT8 only");
    check(f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), false, Ft8Mode::Ft4), "step 1 applies to FT4");
    check(f.shouldDrop(line(-13, "K1ABC/P W9XYZ/P R-10"), true, Ft8Mode::Ft4), "step 1's /P rule applies to FT4");
    Ft8FalseDecodeFilter::Context ft8;   // FT8, no activity, single-threaded, 20 m, "Reduce false decodes" on
    ft8.reduceFalseDecodes = true;
    ft8.dialMhz = 14.074;
    ft8.slotStartMs = 1000;
    {
        Ft8FalseDecodeFilter fa;
        fa.setAllCall(QStringLiteral("K1ABC,\nW9XYZ,\n"));
        Ft8FalseDecodeFilter::Context ft4 = ft8;
        ft4.mode = Ft8Mode::Ft4;
        check(fa.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), ft8) && !fa.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), ft4),
              "the ALLCALL7 stage is FT8 only");
        check(!fa.shouldDrop(line(-22, "QQQQ ZZZZ -22"), ft8),
              "the ALLCALL7 stage never drops: it only hides, as WSJT-X's `filtered` (mainwindow.cpp:6307, 6315)");
        Ft8FalseDecodeFilter::Context mt = ft8;
        mt.multithread = true;
        check(!fa.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), mt),
              "the ALLCALL7 stage is skipped with the multithreaded decoder (!m_multithreadFT8, :6276)");
        Ft8FalseDecodeFilter::Context off = ft8;
        off.reduceFalseDecodes = false;
        check(!fa.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), off), "the ALLCALL7 stage needs Reduce false decodes");
    }

    // The ALLCALL7 stage: SNR below -20 only.
    Ft8FalseDecodeFilter g;
    g.setAllCall(QStringLiteral("K1ABC,\nW9XYZ,\n"));
    check(g.hasAllCall(), "a list is set");
    check(!g.callsignCheckFails(line(-22, "K1ABC W9XYZ -22"), ft8), "both calls in the list pass");
    check(g.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), ft8), "calls in no list and of no call shape fail");
    check(!g.callsignCheckFails(line(-19, "QQQQ ZZZZ -19"), ft8), "above -20 the list is not consulted");
    check(!g.callsignCheckFails(line(-22, "CQ K1ABC FN42"), ft8), "a CQ from a listed call passes");
    check(!g.callsignCheckFails(line(-22, "K5ZZZ W9XYZ -22"), ft8), "an unlisted but well-formed call passes");
    check(!g.callsignCheckFails(line(-22, "K1ABC TNX 73"), ft8), "TNX is let through");
    check(!f.callsignCheckFails(line(-22, "QQQQ ZZZZ -22"), ft8), "without a list the callsign stage is skipped");

    // Steps 1 and 2 apply only with no Special Operating Activity (mainwindow.cpp:6190-6198).
    Ft8FalseDecodeFilter::Context contest = ft8;
    contest.specOpNone = false;
    check(f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), ft8) && !f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), contest),
          "step 1's shapes are not judged during an activity");
    check(f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), ft8) && !f.shouldDrop(line(-16, "K1ABC/P W9XYZ R FN42"), contest),
          "step 2 is not applied during an activity");
    Ft8FalseDecodeFilter::Context contestMt = contest;
    contestMt.multithread = contestMt.multithreadEarly = true;
    check(!f.shouldDrop(line(-13, "<K1ABC> <W9XYZ> -10"), contestMt),
          "an activity with MT at 2/3-Stage: step 1's shapes are still not judged (SpecOp::NONE==m_specOp && snr < -12)");

    // Step 1's repeat check (WSJT-X's earlyDecodes): FT8 with the multithreaded decoder at 2-Stage/3-Stage, or above
    // 45 MHz; a line whose padded columns 23-41 appear in a line already passed this period goes nowhere.
    {
        const QString first = line(-11, "KC8MLB AD8N RR73", " 0.3");
        const QString again = line(-8, "KC8MLB AD8N RR73", " 0.2");   // the later stage: other SNR and DT
        check(Ft8FalseDecodeFilter::repeatKey(first) == QStringLiteral(" KC8MLB AD8N RR73  "),
              "the key is a space and the message's first 18 characters, padded as jt9 prints them");

        Ft8FalseDecodeFilter::Context early = ft8;
        early.multithread = early.multithreadEarly = true;
        Ft8FalseDecodeFilter r;
        check(!r.shouldDrop(first, early), "the first time a message passes");
        r.noteShown(first, early);
        check(r.shouldDrop(again, early), "MT 3-Stage: the same message again in the period is dropped");
        check(!r.shouldDrop(line(-12, "KC8MLB AD8N 73"), early), "another message passes");
        const QString ap = QStringLiteral("235615 -20  0.5 1816 ~  %1 a1").arg(QStringLiteral("KC8MLB AD8N RR73"), -37);
        check(r.shouldDrop(ap, early), "an AP line repeating a plain one is dropped (padding matches)");
        r.noteShown(line(-5, "KC8MLB/R W9XYZ/R R-10"), early);
        check(r.shouldDrop(line(-5, "KC8MLB/R W9XYZ/R R+05"), early),
              "WSJT-X's key is only the message's first 18 characters: a message differing after them counts as a repeat");
        Ft8FalseDecodeFilter::Context next = early;
        next.slotStartMs = 16000;
        check(!r.shouldDrop(again, next), "a new period forgets the last one's lines");

        Ft8FalseDecodeFilter::Context normal = ft8;
        normal.multithread = true;   // multithreaded, Normal start
        Ft8FalseDecodeFilter n;
        n.noteShown(first, normal);
        check(!n.shouldDrop(again, normal), "MT Normal start on 20 m: no repeat check (WSJT-X has none either)");
        check(!n.shouldDrop(again, ft8), "single-threaded on 20 m: no repeat check");

        Ft8FalseDecodeFilter::Context six = ft8;
        six.dialMhz = 50.313;
        Ft8FalseDecodeFilter s6;
        s6.noteShown(first, six);
        check(s6.shouldDrop(again, six), "above 45 MHz the repeat check applies without the multithreaded decoder");
        Ft8FalseDecodeFilter::Context sixContest = six;
        sixContest.specOpNone = false;
        check(!s6.shouldDrop(again, sixContest), "... but not during an activity (unless MT starts at 2/3-Stage)");
        Ft8FalseDecodeFilter::Context sixContestMt = sixContest;
        sixContestMt.multithread = sixContestMt.multithreadEarly = true;
        check(s6.shouldDrop(again, sixContestMt), "an activity with MT at 2/3-Stage still drops repeats");
        Ft8FalseDecodeFilter::Context six4 = six;
        six4.mode = Ft8Mode::Ft4;
        Ft8FalseDecodeFilter s4;
        s4.noteShown(first, six4);
        check(!s4.shouldDrop(again, six4), "FT4 has no repeat check");
        Ft8FalseDecodeFilter::Context at45 = ft8;
        at45.dialMhz = 45.0;
        Ft8FalseDecodeFilter s45;
        s45.noteShown(first, at45);
        check(!s45.shouldDrop(again, at45), "exactly 45 MHz is not above it (m_freqNominal>45000000)");
    }

    // Loading ALLCALL7.TXT from the jt9 directory.
    QTemporaryDir dir;
    const QString jt9 = dir.filePath(QStringLiteral("jt9"));
    Ft8FalseDecodeFilter h;
    check(!h.loadAllCallFor(jt9), "a missing ALLCALL7.TXT is not loaded");
    QFile file(Ft8FalseDecodeFilter::allCallPathFor(jt9));
    check(file.fileName() == dir.filePath(QStringLiteral("ALLCALL7.TXT")), "the list sits next to jt9");
    check(file.open(QIODevice::WriteOnly) && file.write("K1ABC,\n") > 0, "write a list");
    file.close();
    check(!h.loadAllCallFor(jt9), "the miss is remembered for the same jt9 path");
    check(h.loadAllCallFor(dir.filePath(QStringLiteral("./jt9"))), "a new path is tried and loads");
    check(h.hasAllCall(), "the list is held");
    // As WSJT-X 3.0.2 and later install it: not beside jt9.
    for (const char* data : {"mac/Contents/Resources/wsjtx", "linux/share/wsjtx"}) {
        const QString d = dir.filePath(QLatin1String(data));
        QDir().mkpath(d);
        QFile list(d + QStringLiteral("/ALLCALL7.TXT"));
        check(list.open(QIODevice::WriteOnly) && list.write("K1ABC,\n") > 0, "write a list");
    }
    Ft8FalseDecodeFilter i;
    check(i.loadAllCallFor(dir.filePath(QStringLiteral("mac/Contents/MacOS/jt9"))), "the list is found in the Mac app's resources");
    check(i.loadAllCallFor(dir.filePath(QStringLiteral("linux/bin/jt9"))), "...and in share/wsjtx");
    return g_failures ? 1 : 0;
}

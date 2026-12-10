// "Reduce false decodes" (Ft8FalseDecodeFilter): each of WSJT-X v3.0.2's rules
// on a jt9 line, with a message that passes at the SNR where it is believed and
// is dropped below it, and the ALLCALL7.TXT stage with and without its list.

#include "models/Ft8FalseDecodeFilter.h"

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
    {
        Ft8FalseDecodeFilter fa;
        fa.setAllCall(QStringLiteral("K1ABC,\nW9XYZ,\n"));
        check(fa.shouldDrop(line(-22, "QQQQ ZZZZ -22"), true, Ft8Mode::Ft8)
                  && !fa.shouldDrop(line(-22, "QQQQ ZZZZ -22"), true, Ft8Mode::Ft4),
              "the ALLCALL7 stage is FT8 only");
    }

    // The ALLCALL7 stage: SNR below -20 only.
    Ft8FalseDecodeFilter g;
    g.setAllCall(QStringLiteral("K1ABC,\nW9XYZ,\n"));
    check(g.hasAllCall(), "a list is set");
    check(!g.shouldDrop(line(-22, "K1ABC W9XYZ -22"), true), "both calls in the list pass");
    check(g.shouldDrop(line(-22, "QQQQ ZZZZ -22"), true), "calls in no list and of no call shape drop");
    check(!g.shouldDrop(line(-19, "QQQQ ZZZZ -19"), true), "above -20 the list is not consulted");
    check(!g.shouldDrop(line(-22, "CQ K1ABC FN42"), true), "a CQ from a listed call passes");
    check(!g.shouldDrop(line(-22, "K5ZZZ W9XYZ -22"), true), "an unlisted but well-formed call passes");
    check(!g.shouldDrop(line(-22, "K1ABC TNX 73"), true), "TNX is let through");
    check(f.shouldDrop(line(-22, "QQQQ ZZZZ -22"), true) == false, "without a list the callsign stage is skipped");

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
    return g_failures ? 1 : 0;
}

// FT8 PoC: the transmit encoder wrapper (Ft8TxEncoder). The parser runs on
// output captured from WSJT-X 3.0.2's ft8code / ft4code (built in
// ~/wsjtx/build-jt9); a live run of the real tools follows when they exist.
#include "models/Ft8TxEncoder.h"

#include <QDir>
#include <QFileInfo>
#include <QString>

#include <cstdio>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

// Captured output, trimmed to the table and the channel-symbol block.
const char* kFt8Cq = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. CQ K5PTB EM13                         CQ K5PTB EM13                            1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 00000000100573271260504733616 3140652 67474212126035277247402503134 3140652
)CAP";
const char* kFt8Rr73 = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. K1ABC K5PTB RR73                      K1ABC K5PTB RR73                         1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 03224752350573271261742633505 3140652 23435162240761330104121062111 3140652
)CAP";
const char* kFt4Cq = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. CQ K5PTB EM13                         CQ K5PTB EM13                            1.  Standard msg                

Channel symbols (105 tones):
R Sync             Data              Sync             Data              Sync             Data              Sync R
0 0132 10331123303131102223011111122 1023 12130311310320302130223323113 2310 32310120111330232210332213130 3201 0
)CAP";
const char* kFt8Qrp = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. K1ABC/QRP K5PTB -12                   K1ABC K5PTB -12                       *  1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 03224752350573271261746143063 3140652 47164723210464261652362321065 3140652
)CAP";
const char* kFt8LongFree = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. NOTAMESSAGE LONGWORD XXXXXXXXXXXXX    NOTAMESSAGE L                         *  0.0 Free text                   

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 35042153602156167570373501145 3140652 16472713454733217673607623605 3140652
)CAP";
const char* kFt8Free = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. TNX BOB 73 GL                         TNX BOB 73 GL                            0.0 Free text                   

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 20744714706333640177350001770 3140652 64642730654607244050367013053 3140652
)CAP";
const char* kFt8Hashed = R"CAP(    Message                               Decoded                             Err i3.n3
----------------------------------------------------------------------------------------------------
 1. <PJ4/K1ABC> K5PTB R-12                <PJ4/K1ABC> K5PTB R-12                   1.  Standard msg                

Channel symbols (79 tones):
  Sync               Data               Sync               Data               Sync
3140652 00461340600573271262746143543 3140652 14474104444014246730127503004 3140652
)CAP";

QString s(const char* c) { return QString::fromLatin1(c); }

// The tones of the first captured FT8 message, spelled out.
const int kFt8CqTones[79] = {
    3,1,4,0,6,5,2,
    0,0,0,0,0,0,0,0,1,0,0,5,7,3,2,7,1,2,6,0,5,0,4,7,3,3,6,1,6,
    3,1,4,0,6,5,2,
    6,7,4,7,4,2,1,2,1,2,6,0,3,5,2,7,7,2,4,7,4,0,2,5,0,3,1,3,4,
    3,1,4,0,6,5,2};
} // namespace

int main()
{
    using E = Ft8TxEncoder;

    // FT8, standard message.
    Ft8TxEncoding e = E::parseToolOutput("FT8", "CQ K5PTB EM13", s(kFt8Cq));
    check(e.ok && e.tones.size() == 79, "FT8 CQ parses to 79 tones");
    check(e.message == "CQ K5PTB EM13" && e.i3 == 1 && e.n3 == -1 && e.typeName == "Standard msg",
          "FT8 CQ message and type (i3 1, no n3)");
    bool same = e.tones.size() == 79;
    for (int i = 0; same && i < 79; ++i) same = e.tones[i] == kFt8CqTones[i];
    check(same, "FT8 CQ tones are the Costas / data / Costas / data / Costas sequence");
    check(e.tones[0] == 3 && e.tones[6] == 2 && e.tones[36] == 3 && e.tones[72] == 3 && e.tones[78] == 2,
          "FT8 Costas 3140652 at 0, 36, 72");

    // Normalisation of the request: case and spacing.
    e = E::parseToolOutput("FT8", "  k1abc   k5ptb rr73 ", s(kFt8Rr73));
    check(e.ok && e.message == "K1ABC K5PTB RR73", "request normalised (case, spaces) before comparing");

    // Free text and the type name.
    e = E::parseToolOutput("FT8", "TNX BOB 73 GL", s(kFt8Free));
    check(e.ok && e.i3 == 0 && e.n3 == 0 && e.typeName == "Free text", "free text is i3.n3 0.0");

    // Hashed call in angle brackets still round-trips as typed.
    e = E::parseToolOutput("FT8", "<PJ4/K1ABC> K5PTB R-12", s(kFt8Hashed));
    check(e.ok && e.message == "<PJ4/K1ABC> K5PTB R-12", "hashed call message");

    // FT4: 105 channel symbols, the R ramp symbols dropped -> 103 tones.
    e = E::parseToolOutput("FT4", "CQ K5PTB EM13", s(kFt4Cq));
    check(e.ok && e.tones.size() == 103, "FT4 CQ parses to 103 tones (R symbols dropped)");
    check(e.ok && e.tones[0] == 0 && e.tones[1] == 1 && e.tones[2] == 3 && e.tones[3] == 2 &&
              e.tones[99] == 3 && e.tones[100] == 2 && e.tones[101] == 0 && e.tones[102] == 1,
          "FT4 sync arrays 0132 first and 3201 last");
    bool inRange = true;
    for (int t : e.tones)
        if (t > 3) inRange = false;
    check(inRange, "FT4 tones are 0..3");

    // Refusals.
    e = E::parseToolOutput("FT8", "K1ABC/QRP K5PTB -12", s(kFt8Qrp));
    check(!e.ok && e.tones.empty() && e.error.contains("K1ABC K5PTB -12"),
          "refused: the tool would send a different message (/QRP dropped)");
    e = E::parseToolOutput("FT8", "NOTAMESSAGE LONGWORD XXXXXXXXXXXXX", s(kFt8LongFree));
    check(!e.ok && e.tones.empty(), "refused: free text cut at 13 characters");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", s(kFt8Rr73));
    check(!e.ok, "refused: output is for another message");
    e = E::parseToolOutput("FT4", "CQ K5PTB EM13", s(kFt8Cq));
    check(!e.ok, "refused: 79 tones where FT4 needs 105");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", s(kFt4Cq));
    check(!e.ok, "refused: 105 tones where FT8 needs 79");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", "");
    check(!e.ok, "refused: empty output");
    e = E::parseToolOutput("FT8", "CQ K5PTB EM13", "garbage\nmore garbage\n");
    check(!e.ok, "refused: unparseable output");
    {
        QString broken = s(kFt8Cq);
        broken.replace("3140652 00000000", "3140652 0000000X");
        e = E::parseToolOutput("FT8", "CQ K5PTB EM13", broken);
        check(!e.ok, "refused: a non-digit in the tone line");
        QString ramp = s(kFt4Cq);
        ramp.replace("\n0 0132", "\n1 0132");
        e = E::parseToolOutput("FT4", "CQ K5PTB EM13", ramp);
        check(!e.ok, "refused: FT4 ramp symbol not zero");
    }
    e = E::parseToolOutput("JT65", "CQ K5PTB EM13", s(kFt8Cq));
    check(!e.ok, "refused: unknown mode");

    // encode() guards that need no tool.
    e = E::encode("FT8", "CQ K5PTB EM13", "/nonexistent/dir");
    check(!e.ok && e.error.contains("not found"), "refused: tool missing");
    e = E::encode("FT8", "", "/nonexistent/dir");
    check(!e.ok && e.error.contains("empty"), "refused: empty message");
    e = E::encode("FT8", "-T", "/nonexistent/dir");
    check(!e.ok, "refused: a message that looks like a tool option");
    e = E::encode("FT8", QString(40, QChar('A')), "/nonexistent/dir");
    check(!e.ok && e.error.contains("long"), "refused: over 37 characters");
    e = E::encode("FT8", QString::fromUtf8("CQ K5PTB \xc3\x89M13"), "/nonexistent/dir");
    check(!e.ok, "refused: non-ASCII");

    // Live run of the real tools.
    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    if (!QFileInfo(dir + "/ft8code").isExecutable() || !QFileInfo(dir + "/ft4code").isExecutable()) {
        std::printf("SKIP: ft8code / ft4code not in %s; live run not checked\n", qPrintable(dir));
    } else {
        e = E::encode("FT8", "CQ K5PTB EM13", dir);
        same = e.ok && e.tones.size() == 79;
        for (int i = 0; same && i < 79; ++i) same = e.tones[i] == kFt8CqTones[i];
        check(same, "live ft8code: CQ K5PTB EM13 gives the captured tones");
        e = E::encode("FT4", "CQ K5PTB EM13", dir);
        check(e.ok && e.tones.size() == 103 && e.i3 == 1, "live ft4code: 103 tones, i3 1");
        e = E::encode("FT8", "k1abc  k5ptb -12", dir);
        check(e.ok && e.message == "K1ABC K5PTB -12", "live ft8code: normalised message");
        e = E::encode("FT8", "K1ABC/QRP K5PTB -12", dir);
        check(!e.ok, "live ft8code: /QRP refused");
        e = E::encode("FT8", "NOTAMESSAGE LONGWORD XXXXXXXXXXXXX", dir);
        check(!e.ok, "live ft8code: long free text refused");
        e = E::encode("FT8", "TNX BOB 73 GL", dir);
        check(e.ok && e.i3 == 0 && e.n3 == 0, "live ft8code: free text");
        e = E::encode("FT8", QString(37, QChar('A')), dir);
        check(!e.ok, "live ft8code: a 37-character message is refused, not misparsed");
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

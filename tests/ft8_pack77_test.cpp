// FT8 PoC item 19: the in-process 77-bit packer (Ft8Pack77) against the golden corpus made by WSJT-X 3.0.2's own
// ft8code (tests/data/ft8_pack77_golden.tsv). Every row must be bit-identical in i3.n3, type name, echo, the 77 bits,
// the FT8 tones and the FT4 tones. A mismatch is a bug in the port, not a tolerance.
#include "models/Ft4Encode.h"
#include "models/Ft8Pack77.h"

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

using namespace AetherSDR;

#ifndef FT8_PACK77_GOLDEN
#error "FT8_PACK77_GOLDEN must name tests/data/ft8_pack77_golden.tsv"
#endif

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

std::vector<std::string> split(const std::string& s, char d)
{
    std::vector<std::string> v;
    std::string t;
    std::stringstream ss(s);
    while (std::getline(ss, t, d)) v.push_back(t);
    if (!s.empty() && s.back() == d) v.push_back("");
    return v;
}

std::string digits(const std::vector<int>& v)
{
    std::string s;
    for (int x : v) s += char('0' + x);
    return s;
}
} // namespace

int main()
{
    std::ifstream in(FT8_PACK77_GOLDEN);
    check(in.good(), "the golden corpus opens");
    std::string line;
    int rows = 0, bad = 0, shown = 0;
    std::map<std::string, int> byType;
    std::map<std::string, std::string> echoOf;   // message -> echo, for the must-encode list
    int badMessages = 0;
    while (std::getline(in, line)) {
        if (line.empty() || line.compare(0, 2, "# ") == 0) continue;   // a message may start with '#', never "# "
        std::vector<std::string> f = split(line, '\t');
        while (f.size() < 9) f.push_back("");
        ++rows;
        ++byType[f[4]];
        echoOf[f[0]] = f[5];
        const Ft8Pack77Result r = ft8Pack77(f[0]);
        std::vector<int> bits;
        for (char c : f[6]) bits.push_back(c - '0');
        std::string why;
        if (r.undefined) why += " undefined";
        if (std::to_string(r.i3) != f[2]) why += " i3";
        if ((r.i3 == 0 ? std::to_string(r.n3) : std::string()) != f[3]) why += " n3";
        if (ft8Pack77TypeName(r.i3, r.n3) != f[4]) why += " type";
        if (r.echo != f[5]) why += " echo(" + r.echo + ")";
        if (digits(r.bits) != f[6]) why += " bits";
        if (digits(r.tones) != f[7]) why += " ft8tones";
        if (r.ok && digits(ft8Tones(bits)) != f[7]) why += " ft8Tones()";
        if (digits(ft4Tones(bits)) != f[8]) why += " ft4tones";
        if (f[5] == "*** bad message ***") ++badMessages;
        if (!why.empty()) {
            ++bad;
            if (shown++ < 10) std::printf("  row \"%s\":%s\n", f[0].c_str(), why.c_str());
        }
    }
    std::printf("%d rows, %d mismatches\n", rows, bad);
    check(rows >= 5800, "the corpus has at least 5800 rows");
    check(bad == 0, "every corpus row matches ft8code: i3.n3, type name, echo, bits, FT8 and FT4 tones");
    // every message type the packer makes is in the corpus
    for (const char* t : {"Free text", "DXpedition mode", "ARRL Field Day", "Telemetry", "Standard msg", "EU VHF Contest",
                          "ARRL RTTY Roundup", "Nonstandard call", "Undefined type"})
        check(byType[t] >= 50, (std::string("the corpus covers \"") + t + "\"").c_str());
    check(badMessages >= 100, "the corpus holds messages ft8code turns into \"*** bad message ***\"");

    // Common messages an earlier, too eager undefined flag refused: they must be in the corpus, echo unchanged, and
    // not flagged (the unset variables of pack77_4 never reach a result pack77 discards).
    for (const char* m : {"CQ DX G4ABC/P", "CQ RU K1ABC/R", "QRZ G4ABC/P", "QRZ PJ4/K1ABC", "DE K1ABC/R", "CQ PJ4/K1ABC", "CQ G4ABC/P IO91"}) {
        const Ft8Pack77Result r = ft8Pack77(m);
        check(echoOf.count(m) && echoOf[m] == m && r.ok && !r.undefined && r.echo == m,
              (std::string("must encode identically to ft8code: ") + m).c_str());
    }

    // Messages whose ft8code answer depends on an unset Fortran variable are flagged, not guessed.
    for (const char* m : {"K1ABC W9XYZ 6A XX", "<AB> -50", "KH7Z/P JA1ABC/1", "ABCD/K1ABC 37", "K1ABC W9XYZ R SS00"}) {
        check(ft8Pack77(m).undefined, (std::string("flagged undefined: ") + m).c_str());
    }
    check(!ft8Pack77("CQ K5PTB EM13").undefined && ft8Pack77("CQ K5PTB EM13").ok, "an ordinary message is not flagged");

    // A fresh hash table per call: a hashed call saved by one message is not known to the next.
    check(ft8Pack77("<K1ABC> W9XYZ").echo == "<K1ABC> W9XYZ", "a hashed call in the message is echoed");
    check(ft8Pack77("<...> K1ABC").echo == "<...> K1ABC", "an unknown hash prints <...>, whatever came before");

    check(ft8Tones({}).empty() && ft8Tones(std::vector<int>(77, 2)).empty(), "tones refuse bad bit vectors");
    std::printf(failures ? "FAILED\n" : "all passed\n");
    return failures ? 1 : 0;
}

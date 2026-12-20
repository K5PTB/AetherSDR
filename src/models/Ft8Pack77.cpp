// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Pack77.h"

#include "Ft4Encode.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <utility>

// Every routine below cites the line of lib/77bit/packjt77.f90 (WSJT-X 3.0.2)
// it ports. Fortran character variables are blank padded; here they are
// std::string and the places where the padding matters (index(), comparisons
// with a literal, substrings past the end) go through the helpers below.

namespace AetherSDR {

namespace {

using Str = std::string;

constexpr int kNtokens = 2063592;
constexpr int kMax22 = 4194304;
constexpr int kMaxGrid4 = 32400;

// Set when the Fortran would read a variable it never set (stack garbage) or fail at run time.
// ft8code's answer for such a message depends on what the stack held, so it cannot be ported;
// the caller is told (Ft8Pack77Result::undefined) and the encoder refuses the message.
thread_local bool g_undefined = false;

// --- Fortran string helpers ---------------------------------------------------

Str rtrim(Str s)
{
    while (!s.empty() && s.back() == ' ') s.pop_back();
    return s;
}

int lenTrim(const Str& s) { return int(rtrim(s).size()); }

// A character variable of length n: cut or blank padded.
Str pad(const Str& s, int n)
{
    Str r = s.substr(0, size_t(n));
    r.resize(size_t(n), ' ');
    return r;
}

// s(i:i), 1-based, blank past the end.
char at(const Str& s, int i) { return (i >= 1 && i <= int(s.size())) ? s[size_t(i - 1)] : ' '; }

// s(a:b), 1-based, blank padded when it runs past the end; empty when b < a.
Str sub(const Str& s, int a, int b)
{
    Str r;
    for (int i = a; i <= b; ++i) r += at(s, i);
    return r;
}

// Fortran index(s, c) for one character: 1-based, 0 when absent.
int idx(const Str& s, char c)
{
    const size_t p = s.find(c);
    return p == Str::npos ? 0 : int(p) + 1;
}

// Fortran index(s, t) for a string.
int idxs(const Str& s, const Str& t)
{
    const size_t p = s.find(t);
    return p == Str::npos ? 0 : int(p) + 1;
}

// Compare as Fortran does: the shorter one is blank padded.
bool eq(const Str& a, const Str& b) { return rtrim(a) == rtrim(b); }

bool isDigit(char c) { return c >= '0' && c <= '9'; }
bool isLetter(char c) { return c >= 'A' && c <= 'Z'; }

Str adjustl(const Str& s)
{
    const size_t p = s.find_first_not_of(' ');
    if (p == Str::npos) return s;
    return s.substr(p) + Str(p, ' ');
}

Str adjustr(const Str& s)
{
    const Str t = rtrim(s);
    return Str(s.size() - t.size(), ' ') + t;
}

// A Fortran-style 0/1 string of an integer in a B w.w edit descriptor: stars
// when the value does not fit (negative values are written as 32-bit two's
// complement, which never fits a field narrower than 32).
Str bits(long long v, int w)
{
    if (v < 0 || v >= (1LL << w)) return Str(size_t(w), '*');
    Str r(size_t(w), '0');
    for (int i = 0; i < w; ++i)
        if ((v >> (w - 1 - i)) & 1) r[size_t(i)] = '1';
    return r;
}

// Sequential write(c77, fmt) of binary fields.
struct Writer {
    Str& s;
    int pos = 0;
    void put(long long v, int w)
    {
        const Str b = bits(v, w);
        for (int i = 0; i < w; ++i) s[size_t(pos + i)] = b[size_t(i)];
        pos += w;
    }
};

// Sequential read(c77, fmt) of binary fields (the caller has checked 0/1).
struct Reader {
    const Str& s;
    int pos = 0;
    long long get(int w)
    {
        long long v = 0;
        for (int i = 0; i < w; ++i) v = v * 2 + (s[size_t(pos + i)] == '1');
        pos += w;
        return v;
    }
};

// gfortran list-directed read of one integer from a word (checked against
// gfortran: "5,6" "5/" "1*5" read 5; "/" "," "3*" read nothing; "5X" "5.0" "+" "5;"
// and overflow of a 32-bit integer are errors).
enum class ListRead { Ok, Null, Error };

ListRead listReadInt(const Str& word, int& value)
{
    size_t i = 0;
    while (i < word.size() && word[i] == ' ') ++i;
    if (i >= word.size()) return ListRead::Null;   // end of record; callers using end= treat it alike
    if (word[i] == ',' || word[i] == '/') return ListRead::Null;
    size_t j = i;
    while (j < word.size() && word[j] != ' ' && word[j] != ',' && word[j] != '/') ++j;
    Str tok = word.substr(i, j - i);
    auto parse = [&](const Str& t, long long& out) {
        size_t k = 0;
        bool neg = false;
        if (k < t.size() && (t[k] == '+' || t[k] == '-')) { neg = t[k] == '-'; ++k; }
        if (k >= t.size()) return false;
        long long v = 0;
        for (; k < t.size(); ++k) {
            if (!isDigit(t[k])) return false;
            v = v * 10 + (t[k] - '0');
            if (v > 2147483648LL) return false;
        }
        if (neg) v = -v;
        if (v > 2147483647LL || v < -2147483648LL) return false;
        out = v;
        return true;
    };
    const size_t star = tok.find('*');
    if (star != Str::npos) {
        // r*c: a repeat count, then the value (or nothing for a null value)
        const Str rep = tok.substr(0, star);
        if (rep.empty()) return ListRead::Error;
        for (char c : rep) if (!isDigit(c)) return ListRead::Error;
        if (std::stoll(rep) < 1) return ListRead::Error;
        tok = tok.substr(star + 1);
        if (tok.empty()) return ListRead::Null;
    }
    long long v = 0;
    if (!parse(tok, v)) return ListRead::Error;
    value = int(v);
    return ListRead::Ok;
}

// One field of a read(c18, '(3z6)'): blanks ignored, an optional sign, hex digits.
bool zRead6(const Str& f, int& value)
{
    size_t k = 0;
    while (k < f.size() && f[k] == ' ') ++k;
    bool neg = false;
    if (k < f.size() && (f[k] == '+' || f[k] == '-')) { neg = f[k] == '-'; ++k; }
    long long v = 0;
    bool any = false;
    const bool signed_ = k > 0 && (f[k - 1] == '+' || f[k - 1] == '-');
    for (; k < f.size(); ++k) {
        const char c = f[k];
        int d;
        if (c == ' ') continue;
        if (isDigit(c)) d = c - '0';
        else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else return false;
        v = v * 16 + d;
        any = true;
    }
    if (signed_ && !any) return false;   // "+" or "-" alone is a read error
    value = int(neg ? -v : v);
    return true;
}

// Fortran nint() of a REAL (single precision) value: half away from zero.
int nint(float x) { return int(std::lround(x)); }

// write(crpt,'(i3.2)') n  (the 3-character result, stars on overflow)
Str fmtI32(int n)
{
    Str d = std::to_string(std::abs(n));
    if (d.size() < 2) d = Str(2 - d.size(), '0') + d;
    if (n < 0) d = "-" + d;
    if (d.size() > 3) return "***";
    return Str(3 - d.size(), ' ') + d;
}

// --- the callsign hash (packjt77.f90 46-184) ----------------------------------

struct HashTable {
    std::array<Str, 1024> calls10;
    std::array<Str, 4096> calls12;
    std::vector<std::pair<int, Str>> calls22;   // newest first, as ihash22/calls22 (MAXHASH 1000)
};

// ihashcall_from_n8 (113-148): the top m bits of the low 64 bits of 47055833459*n8.
int ihashcallFromN8(long long n8, int m)
{
    static constexpr long long hashFactor[4] = {2419, 62655, 10, 0};
    long long b[4], p[4];
    long long x = n8;
    for (int i = 0; i < 4; ++i) {
        b[i] = x % 65536;
        x = x / 65536;
    }
    long long carry = 0;
    for (int i = 0; i < 4; ++i) {
        long long term = carry;
        for (int j = 0; j <= i; ++j) term += hashFactor[j] * b[i - j];
        p[i] = term % 65536;
        carry = term / 65536;
    }
    if (m <= 16) return int(p[3] / (1LL << (16 - m)));
    return int(p[3] * (1LL << (m - 16)) + p[2] / (1LL << (32 - m)));
}

// ihashcall (92-111)
int ihashcall(const Str& c0, int m)
{
    static const Str c = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
    long long n8 = 0;
    for (int i = 1; i <= 11; ++i) {
        const int j = idx(c, at(c0, i)) - 1;
        n8 = 38 * n8 + j;
    }
    return ihashcallFromN8(n8, m);
}

// save_hash_call (150-184). The outputs are only set when the call is stored (true),
// as in Fortran, where an early return leaves the caller's variables alone.
bool saveHashCall(HashTable& h, const Str& c13, int& n10, int& n12, int& n22)
{
    Str cw = pad(c13, 13);
    if (cw[0] == ' ' || cw.compare(0, 5, "<...>") == 0) return false;
    if (cw[0] == '<') cw = pad(cw.substr(1), 13);
    const int i = idx(cw, '>');
    if (i > 0) cw = pad(cw.substr(0, size_t(i - 1)), 13);
    if (lenTrim(cw) < 3) return false;
    const Str c = rtrim(cw);

    n10 = ihashcall(cw, 10);
    if (n10 >= 0 && n10 <= 1023) h.calls10[size_t(n10)] = c;          // cw.ne.mycall13: mycall13 is blank
    n12 = ihashcall(cw, 12);
    if (n12 >= 0 && n12 <= 4095) h.calls12[size_t(n12)] = c;
    n22 = ihashcall(cw, 22);
    for (auto& e : h.calls22) {
        if (e.first == n22) {            // entry exists: keep the most recent callsign
            e.second = c;
            return true;
        }
    }
    h.calls22.insert(h.calls22.begin(), {n22, c});
    if (h.calls22.size() > 1000) h.calls22.pop_back();
    return true;
}

// hash10 / hash12 (46-72)
Str hash10(const HashTable& h, int n10)
{
    if (n10 < 0 || n10 > 1023) return "<...>";
    const Str& c = h.calls10[size_t(n10)];
    return c.empty() ? Str("<...>") : "<" + c + ">";
}

Str hash12(const HashTable& h, int n12)
{
    if (n12 < 0 || n12 > 4095) return "<...>";
    const Str& c = h.calls12[size_t(n12)];
    return c.empty() ? Str("<...>") : "<" + c + ">";
}

// hash22 (75-89)
Str hash22(const HashTable& h, int n22)
{
    for (const auto& e : h.calls22)
        if (e.first == n22) return "<" + e.second + ">";
    return "<...>";
}

// --- chkcall.f90 and callok (packjt77.f90 3452-3499) --------------------------

// lib/chkcall.f90: could w be a standard or compound callsign; bc is the base call.
bool chkcall(const Str& w0, Str& bc)
{
    const Str w = pad(w0, 13);
    bc = pad(w, 6);
    const int n1 = lenTrim(w);
    if (n1 > 11) return false;
    if (idx(w, '.') >= 1 || idx(w, '+') >= 1 || idx(w, '-') >= 1 || idx(w, '?') >= 1) return false;
    if (n1 > 6 && idx(w, '/') <= 0) return false;
    const int i0 = idx(w, '/');
    if (std::max(i0 - 1, n1 - i0) > 6) return false;
    if (i0 >= 2 && i0 <= n1 - 1) {
        if (i0 - 1 <= n1 - i0) bc = pad(sub(w, i0 + 1, n1) + "   ", 6);
        if (i0 - 1 > n1 - i0) bc = pad(sub(w, 1, i0 - 1) + "   ", 6);
    }
    const int nbc = lenTrim(bc);
    if (nbc > 6) return false;
    if (!isLetter(bc[0]) && !isLetter(bc[1])) return false;
    if (bc[0] == 'Q' && bc.compare(0, 5, "QU1RK") != 0) return false;
    int i1 = 0;
    if (isDigit(bc[1])) i1 = 2;
    if (isDigit(bc[2])) i1 = 3;
    if (i1 == 0) return false;
    if (i1 == nbc) return false;
    int n = 0;
    for (int i = i1 + 1; i <= nbc; ++i) {
        const char c = bc[size_t(i - 1)];
        if (c < 'A' || c > 'Z') return false;
        ++n;
    }
    return n >= 1 && n <= 3;
}

// callok (3452-3499)
bool callok(const Str& w0)
{
    const Str w = rtrim(w0);
    auto islet = [](char c) { return (c >= 65 && c <= 90) || (c >= 97 && c <= 122); };
    const int n = int(w.size());
    if (n < 3) return false;
    if (w[0] == 'Q') return false;
    int i = n;
    for (; i >= 1; --i)
        if (isDigit(at(w, i))) break;
    const int i0 = i;                  // 0 when there is no digit, as the Fortran loop leaves it
    if (i0 != 2 && i0 != 3) return false;
    const Str pfx = sub(w, 1, i0 - 1);
    const Str sfx = rtrim(sub(w, i0 + 1, int(w.size())));
    int nlp = 0;
    for (char c : rtrim(pfx)) if (islet(c)) ++nlp;
    if (nlp == 0) return false;
    int nls = 0;
    for (char c : sfx) if (islet(c)) ++nls;
    return nls >= int(sfx.size());
}

// --- grids (1644-1734) --------------------------------------------------------

bool toGrid4(int n, Str& g)
{
    int j1 = n / (18 * 10 * 10);
    if (j1 < 0 || j1 > 17) return false;
    n -= j1 * 18 * 10 * 10;
    int j2 = n / (10 * 10);
    if (j2 < 0 || j2 > 17) return false;
    n -= j2 * 10 * 10;
    int j3 = n / 10;
    if (j3 < 0 || j3 > 9) return false;
    int j4 = n - j3 * 10;
    if (j4 < 0 || j4 > 9) return false;
    g = {char(j1 + 'A'), char(j2 + 'A'), char(j3 + '0'), char(j4 + '0')};
    return true;
}

bool toGrid6(int n, Str& g)
{
    int j1 = n / (18 * 10 * 10 * 24 * 24);
    if (j1 < 0 || j1 > 17) return false;
    n -= j1 * 18 * 10 * 10 * 24 * 24;
    int j2 = n / (10 * 10 * 24 * 24);
    if (j2 < 0 || j2 > 17) return false;
    n -= j2 * 10 * 10 * 24 * 24;
    int j3 = n / (10 * 24 * 24);
    if (j3 < 0 || j3 > 9) return false;
    n -= j3 * 10 * 24 * 24;
    int j4 = n / (24 * 24);
    if (j4 < 0 || j4 > 9) return false;
    n -= j4 * 24 * 24;
    int j5 = n / 24;
    if (j5 < 0 || j5 > 23) return false;
    int j6 = n - j5 * 24;
    if (j6 < 0 || j6 > 23) return false;
    g = {char(j1 + 'A'), char(j2 + 'A'), char(j3 + '0'), char(j4 + '0'), char(j5 + 'A'), char(j6 + 'A')};
    return true;
}

// to_grid: 4 or 6 characters (the 6-character form is "......" with the last two blank for a 4-character grid)
bool toGrid(int n, Str& g)
{
    int j1 = n / (18 * 10 * 10 * 25 * 25);
    if (j1 < 0 || j1 > 17) return false;
    n -= j1 * 18 * 10 * 10 * 25 * 25;
    int j2 = n / (10 * 10 * 25 * 25);
    if (j2 < 0 || j2 > 17) return false;
    n -= j2 * 10 * 10 * 25 * 25;
    int j3 = n / (10 * 25 * 25);
    if (j3 < 0 || j3 > 9) return false;
    n -= j3 * 10 * 25 * 25;
    int j4 = n / (25 * 25);
    if (j4 < 0 || j4 > 9) return false;
    n -= j4 * 25 * 25;
    int j5 = n / 25;
    if (j5 < 0 || j5 > 24) return false;
    int j6 = n - j5 * 25;
    if (j6 < 0 || j6 > 24) return false;
    g = {char(j1 + 'A'), char(j2 + 'A'), char(j3 + '0'), char(j4 + '0')};
    if (j5 != 24 || j6 != 24) {
        g += char(j5 + 'A');
        g += char(j6 + 'A');
    }
    return true;
}

bool isGrid4(const Str& g)   // statement function in pack77_06 / pack77_1, g is character*4
{
    const Str s = pad(g, 4);
    return lenTrim(s) == 4 && s[0] >= 'A' && s[0] <= 'R' && s[1] >= 'A' && s[1] <= 'R' &&
           isDigit(s[2]) && isDigit(s[3]);
}

// --- free text (1528-1573, mp_short_ops 1575-1618) ----------------------------

const Str kTextSet = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ+-./?";

// The 71-bit number free text packs into, as three 32-bit limbs (least
// significant first): MSVC has no 128-bit integer. Only the two operations
// packtext77 and unpacktext77 need, by a small factor.
struct Text71 {
    uint32_t w[3] = {0, 0, 0};
    void mulAdd(uint32_t m, uint32_t a)
    {
        uint64_t carry = a;
        for (uint32_t& limb : w) {
            const uint64_t t = uint64_t(limb) * m + carry;
            limb = uint32_t(t);
            carry = t >> 32;
        }
    }
    uint32_t divMod(uint32_t d)   // this /= d, returns this % d
    {
        uint64_t rem = 0;
        for (int i = 2; i >= 0; --i) {
            const uint64_t t = (rem << 32) | w[i];
            w[i] = uint32_t(t / d);
            rem = t % d;
        }
        return uint32_t(rem);
    }
    bool bit(int k) const { return (w[k / 32] >> (k % 32)) & 1u; }
};

// packtext77: 13 characters as a base-42 number in 71 bits.
Str packtext77(const Str& c13)
{
    const Str w = adjustr(pad(c13, 13));
    Text71 n;
    for (int i = 1; i <= 13; ++i) {
        int j = idx(kTextSet, at(w, i)) - 1;
        if (j < 0) j = 0;
        n.mulAdd(42, uint32_t(j));
    }
    Str r(71, '0');
    for (int i = 0; i < 71; ++i)
        if (n.bit(70 - i)) r[size_t(i)] = '1';
    return r;
}

// unpacktext77
Str unpacktext77(const Str& c71)
{
    Text71 n;
    for (int i = 0; i < 71; ++i) n.mulAdd(2, c71[size_t(i)] == '1' ? 1u : 0u);
    Str c13(13, ' ');
    for (int i = 13; i >= 1; --i) c13[size_t(i - 1)] = kTextSet[size_t(n.divMod(42))];
    return c13;
}

// --- the packer (pack77 and the pack77_xx routines) ---------------------------

const char* const kSec[86] = {
    "AB", "AK", "AL", "AR", "AZ", "BC", "CO", "CT", "DE", "EB", "EMA", "ENY", "EPA", "EWA", "GA", "GH",
    "IA", "ID", "IL", "IN", "KS", "KY", "LA", "LAX", "NS", "MB", "MDC", "ME", "MI", "MN", "MO", "MS",
    "MT", "NC", "ND", "NE", "NFL", "NH", "NL", "NLI", "NM", "NNJ", "NNY", "TER", "NTX", "NV", "OH", "OK",
    "ONE", "ONN", "ONS", "OR", "ORG", "PAC", "PR", "QC", "RI", "SB", "SC", "SCV", "SD", "SDG", "SF", "SFL",
    "SJV", "SK", "SNJ", "STX", "SV", "TN", "UT", "VA", "VI", "VT", "WCF", "WI", "WMA", "WNY", "WPA", "WTX",
    "WV", "WWA", "WY", "DX", "PE", "NB"};

// The 171 ARRL RTTY multipliers (pack77_3 and unpack77 share one list).
const char* const kMult[171] = {
    "AL", "AK", "AZ", "AR", "CA", "CO", "CT", "DE", "FL", "GA", "HI", "ID", "IL", "IN", "IA", "KS", "KY",
    "LA", "ME", "MD", "MA", "MI", "MN", "MS", "MO", "MT", "NE", "NV", "NH", "NJ", "NM", "NY", "NC", "ND",
    "OH", "OK", "OR", "PA", "RI", "SC", "SD", "TN", "TX", "UT", "VT", "VA", "WA", "WV", "WI", "WY", "NB",
    "NS", "QC", "ON", "MB", "SK", "AB", "BC", "NWT", "NF", "LB", "NU", "YT", "PEI", "DC", "DR", "FR", "GD",
    "GR", "OV", "ZH", "ZL", "X01", "X02", "X03", "X04", "X05", "X06", "X07", "X08", "X09", "X10", "X11",
    "X12", "X13", "X14", "X15", "X16", "X17", "X18", "X19", "X20", "X21", "X22", "X23", "X24", "X25",
    "X26", "X27", "X28", "X29", "X30", "X31", "X32", "X33", "X34", "X35", "X36", "X37", "X38", "X39",
    "X40", "X41", "X42", "X43", "X44", "X45", "X46", "X47", "X48", "X49", "X50", "X51", "X52", "X53",
    "X54", "X55", "X56", "X57", "X58", "X59", "X60", "X61", "X62", "X63", "X64", "X65", "X66", "X67",
    "X68", "X69", "X70", "X71", "X72", "X73", "X74", "X75", "X76", "X77", "X78", "X79", "X80", "X81",
    "X82", "X83", "X84", "X85", "X86", "X87", "X88", "X89", "X90", "X91", "X92", "X93", "X94", "X95",
    "X96", "X97", "X98", "X99"};

struct Words {
    std::array<Str, 21> w;   // 1-based, character*13 each (trimmed here)
    int nwords = 0;
};

class Packer {
public:
    HashTable h;
    Str c77 = Str(77, ' ');   // genft8's local c77 is uninitialized; blanks make a bad message of it
    int i3 = -1;
    int n3 = -1;
    // An unset Fortran variable was used by the routine now running. It only matters when pack77 keeps that
    // routine's result (the routine leaves i3 >= 0: pack77 lines 214, 221, 241, 245, 249, 253, 257 all
    // "go to 900" then); a routine that leaves i3 < 0 is discarded and the next type is tried.
    bool pending = false;

    // pack77 (186-267)
    void pack77(const Str& msg0, int i3Hint, int n3Hint);

    // split77 (919-967)
    static void split77(Str& msg, Words& ww);

private:
    int pack28(Str c13);                                              // 703-833
    void pack77_01(const Words& ww);                                  // 970-1008
    void pack77_03(const Words& ww);                                  // 1011-1074
    void pack77_06(const Words& ww, int i3Hint, int n3Hint);          // 1077-1203
    void pack77_1(const Words& ww);                                   // 1206-1308
    void pack77_3(const Words& ww);                                   // 1311-1392
    void pack77_4(const Words& ww);                                   // 1395-1464
    void pack77_5(const Words& ww);                                   // 1466-1525
};

void Packer::split77(Str& msgIn, Words& ww)
{
    Str msg = pad(msgIn, 37);
    ww = Words();
    const int iz0 = lenTrim(msg);
    int j = 0, k = 0, n = 0;
    char c0 = ' ';
    for (int i = 1; i <= iz0; ++i) {
        if (msg[size_t(i - 1)] == 0) msg[size_t(i - 1)] = ' ';
        char c = msg[size_t(i - 1)];
        if (c == ' ' && c0 == ' ') continue;
        if (c != ' ' && c0 == ' ') {
            ++k;
            n = 0;
        }
        ++j;
        ++n;
        if (c >= 'a' && c <= 'z') c = char(c - 32);
        msg[size_t(j - 1)] = c;
        if (n <= 13 && k <= 20) ww.w[size_t(k)] += c;
        c0 = c;
    }
    const int iz = j;
    ww.nwords = k;
    if (ww.nwords <= 0) { msgIn = msg; return; }
    for (int i = iz + 1; i <= 37; ++i) msg[size_t(i - 1)] = ' ';
    msgIn = msg;
    if (ww.nwords < 3) return;
    Str bcall1;
    const bool ok1 = chkcall(ww.w[3], bcall1);
    if (ok1 && eq(ww.w[1], "CQ")) {
        ww.w[1] = rtrim("CQ_" + pad(ww.w[2], 13).substr(0, 10));   // "CQ " becomes "CQ_"
        for (int i = 2; i <= 12; ++i) ww.w[size_t(i)] = ww.w[size_t(i + 1)];   // w(2:12)=w(3:13)
        --ww.nwords;
    }
}

int Packer::pack28(Str c13)
{
    c13 = pad(c13, 13);
    int n28 = -1;
    auto finish = [&](int v) { return v & ((1 << 28) - 1); };   // 831: iand(n28,ishft(1,28)-1)

    // (The "3DA0" and "3X" work-arounds of lines 727-731 only set `callsign`, which
    // is overwritten before use on the one path that reads it, so they have no effect.)
    if (c13.compare(0, 3, "DE ") == 0) return finish(0);
    if (c13.compare(0, 4, "QRZ ") == 0) return finish(1);
    if (c13.compare(0, 3, "CQ ") == 0) return finish(2);

    if (c13.compare(0, 3, "CQ_") == 0) {
        const int n = lenTrim(c13);
        if (n >= 4 && n <= 7) {
            int nlet = 0, nnum = 0;
            for (int i = 4; i <= n; ++i) {
                const char c = c13[size_t(i - 1)];
                if (c >= 'A' && c <= 'Z') ++nlet;
                if (c >= '0' && c <= '9') ++nnum;
            }
            if (nnum == 3 && nlet == 0) {
                // read(c13(4:3+nnum),*) nqsy: three characters; digits for every message the packer lets by
                int nqsy = 0;
                if (listReadInt(sub(c13, 4, 3 + nnum), nqsy) == ListRead::Ok) return finish(3 + nqsy);
                g_undefined = true;            // the Fortran read has no err=: a run-time error
                return finish(3);
            }
            if (nlet >= 1 && nlet <= 4 && nnum == 0) {
                const Str c4 = adjustr(pad(sub(c13, 4, n), 4));
                int m = 0;
                for (int i = 1; i <= 4; ++i) {
                    int j = 0;
                    const char c = c4[size_t(i - 1)];
                    if (c >= 'A' && c <= 'Z') j = c - 'A' + 1;
                    m = 27 * m + j;
                }
                return finish(3 + 1000 + m);
            }
        }
    }

    if (c13[0] == '<') {
        int n10, n12, n22;
        saveHashCall(h, c13, n10, n12, n22);
        const int i2 = idx(c13, '>');
        c13 = pad(sub(c13, 2, i2 - 1), 13);
        n22 = ihashcall(c13, 22);
        return finish(kNtokens + n22);
    }

    // standard callsign?
    const int n = lenTrim(c13);
    int i = n;
    for (; i >= 2; --i)
        if (isDigit(at(c13, i))) break;
    const int iarea = i;                       // 1 when the loop found no digit
    int npdig = 0, nplet = 0;
    for (int k = 1; k <= iarea - 1; ++k) {
        if (isDigit(at(c13, k))) ++npdig;
        if (isLetter(at(c13, k))) ++nplet;
    }
    int nslet = 0;
    for (int k = iarea + 1; k <= n; ++k)
        if (isLetter(at(c13, k))) ++nslet;
    if (iarea < 2 || iarea > 3 || nplet == 0 || npdig >= iarea - 1 || nslet > 3) {
        int n10, n12, n22;
        saveHashCall(h, c13, n10, n12, n22);
        n22 = ihashcall(c13, 22);
        return finish(kNtokens + n22);
    }

    {
        int n10, n12, n22;
        saveHashCall(h, c13, n10, n12, n22);
    }
    Str callsign;
    if (iarea == 2) callsign = " " + sub(c13, 1, 5);
    if (iarea == 3) callsign = sub(c13, 1, 6);
    static const Str a1 = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const Str a2 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const Str a3 = "0123456789";
    static const Str a4 = " ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    const int i1 = idx(a1, callsign[0]) - 1;
    const int i2 = idx(a2, callsign[1]) - 1;
    const int i3_ = idx(a3, callsign[2]) - 1;
    const int i4 = idx(a4, callsign[3]) - 1;
    const int i5 = idx(a4, callsign[4]) - 1;
    const int i6 = idx(a4, callsign[5]) - 1;
    n28 = 36 * 10 * 27 * 27 * 27 * i1 + 10 * 27 * 27 * 27 * i2 + 27 * 27 * 27 * i3_ + 27 * 27 * i4 + 27 * i5 + i6;
    n28 += kNtokens + kMax22;
    return finish(n28);
}

void Packer::pack77_01(const Words& ww)
{
    const auto& w = ww.w;
    if (ww.nwords != 5) return;
    if (!eq(w[2], "RR73;")) return;
    if (at(w[4], 1) != '<') return;
    if (idx(w[4], '>') < 1) return;
    int n = -99;
    listReadInt(w[5], n);          // err= and a null value both leave -99
    if (n == -99) return;
    int n5 = (n + 30) / 2;
    if (n5 < 0) n5 = 0;
    if (n5 > 31) n5 = 31;
    Str bc1, bc2;
    if (!chkcall(w[1], bc1)) return;
    if (!chkcall(w[3], bc2)) return;

    i3 = 0;
    n3 = 1;
    const int n28a = pack28(w[1]);
    const int n28b = pack28(w[3]);
    int n10, n12, n22;
    saveHashCall(h, w[4], n10, n12, n22);
    const int i2 = idx(w[4], '>');
    const Str c13 = pad(sub(w[4], 2, i2 - 1), 13);
    n10 = ihashcall(c13, 10);
    Writer wr{c77};
    wr.put(n28a, 28); wr.put(n28b, 28); wr.put(n10, 10); wr.put(n5, 5); wr.put(n3, 3); wr.put(i3, 3);
}

void Packer::pack77_03(const Words& ww)
{
    const auto& w = ww.w;
    if (ww.nwords < 4 || ww.nwords > 5) return;
    Str bc1, bc2;
    const bool ok1 = chkcall(w[1], bc1);
    const bool ok2 = chkcall(w[2], bc2);
    if (!ok1 || !ok2) return;
    int isec = -1;
    const Str last3 = pad(w[size_t(ww.nwords)], 3);
    for (int i = 1; i <= 86; ++i) {
        if (pad(kSec[i - 1], 3) == last3) { isec = i; break; }
    }
    if (isec == -1) return;
    if (ww.nwords == 5 && !eq(w[3], "R")) return;

    int ntx = -1;
    const Str& wn1 = w[size_t(ww.nwords - 1)];
    const int j = lenTrim(wn1) - 1;
    if (j >= 1) {
        int v = -1;
        if (listReadInt(sub(wn1, 1, j), v) == ListRead::Ok) ntx = v;   // err= and end= leave ntx
    }
    if (ntx < 1 || ntx > 32) return;
    const int nclass = int((unsigned char)at(wn1, j + 1)) - 'A';

    const int m = lenTrim(w[size_t(ww.nwords)]);
    if (m < 2 || m > 3) return;

    i3 = 0;
    n3 = 3;
    int intx = ntx - 1;
    if (intx >= 16) {
        n3 = 4;
        intx = ntx - 17;
    }
    const int n28a = pack28(w[1]);
    const int n28b = pack28(w[2]);
    int ir = 0;
    if (pad(w[3], 2) == "R ") ir = 1;
    Writer wr{c77};
    wr.put(n28a, 28); wr.put(n28b, 28); wr.put(ir, 1); wr.put(intx, 4); wr.put(nclass, 3);
    wr.put(isec, 7); wr.put(n3, 3); wr.put(i3, 3);
}

void Packer::pack77_06(const Words& ww, int i3Hint, int n3Hint)
{
    const auto& w = ww.w;
    static const Str a2 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    constexpr int nzzz = 46656;
    auto isGrid6 = [](const Str& g0) {       // 1094-1101: 4 or 6 characters
        const Str g = pad(g0, 6);
        const int l = lenTrim(g);
        return (l == 6 || l == 4) && g[0] >= 'A' && g[0] <= 'R' && g[1] >= 'A' && g[1] <= 'R' &&
               isDigit(g[2]) && isDigit(g[3]) &&
               (l == 4 || (g[4] >= 'A' && g[4] <= 'X' && g[5] >= 'A' && g[5] <= 'X'));
    };

    const int m1 = lenTrim(w[1]);
    const int m2 = lenTrim(w[2]);
    const int m3 = lenTrim(w[3]);
    if (ww.nwords == 3 && m1 >= 3 && m1 <= 6 && m2 == 4 && m3 <= 2) {
        // WSPR Type 1
        if (!isGrid4(sub(w[2], 1, 4))) return;
        if (!isDigit(at(w[3], 1))) return;
        if (m3 == 2 && !isDigit(at(w[3], 2))) return;
        i3 = 0;
        n3 = 6;
        const int n28 = pack28(w[1]);
        const Str grid4 = sub(w[2], 1, 4);
        const int k1 = (grid4[0] - 'A') * 18 * 10 * 10;
        const int k2 = (grid4[1] - 'A') * 10 * 10;
        const int k3 = (grid4[2] - '0') * 10;
        const int k4 = grid4[3] - '0';
        const int igrid4 = k1 + k2 + k3 + k4;
        int idbm = 0;
        listReadInt(w[3], idbm);
        if (idbm < 0) idbm = 0;
        if (idbm > 60) idbm = 60;
        idbm = nint(0.3f * float(idbm));
        Writer wr{c77};
        wr.put(n28, 28); wr.put(igrid4, 15); wr.put(idbm, 5); wr.put(0, 1); wr.put(0, 1); wr.put(0, 21);
        wr.put(n3, 3); wr.put(i3, 3);
        return;
    }
    if (ww.nwords == 2 && m1 >= 5 && m1 <= 10 && m2 <= 2) {
        // WSPR Type 2
        const int i1 = idx(w[1], '/');
        if (i1 < 2 || i1 == m1) return;
        if (!isDigit(at(w[2], 1))) return;
        if (i1 == m1 - 3 && !isDigit(at(w[1], m1))) return;
        if (m2 == 2 && !isDigit(at(w[2], 2))) return;
        Str bcall;
        if (!chkcall(w[1], bcall)) return;
        int npfx = 0;   // (left undefined by the Fortran for a suffix of 4+ characters)
        if (i1 <= 4) {
            npfx = idx(a2, at(w[1], 1)) - 1;
            if (i1 >= 3) npfx = 36 * npfx + idx(a2, at(w[1], 2)) - 1;
            if (i1 == 4) npfx = 36 * npfx + idx(a2, at(w[1], 3)) - 1;
        } else {
            if (m1 - i1 == 1) npfx = idx(a2, at(w[1], i1 + 1)) - 1;
            if (m1 - i1 == 2) npfx = 36 * (idx(a2, at(w[1], i1 + 1)) - 1) + idx(a2, at(w[1], i1 + 2)) - 1;
            if (m1 - i1 > 3) pending = true;           // npfx is never set for a longer suffix (the write at 1168 then keeps it)
            if (m1 - i1 == 3) {
                if (!isDigit(at(w[1], i1 + 3))) return;
                npfx = 36 * 10 * (idx(a2, at(w[1], i1 + 1)) - 1) + 10 * (idx(a2, at(w[1], i1 + 2)) - 1) +
                       idx(a2, at(w[1], i1 + 3)) - 1;
            }
            npfx += nzzz;
        }
        i3 = 0;
        n3 = 6;
        const int n28 = pack28(rtrim(bcall) + "       ");
        int idbm = 0;
        listReadInt(w[2], idbm);
        if (idbm < 0) idbm = 0;
        if (idbm > 60) idbm = 60;
        idbm = nint(0.3f * float(idbm));
        Writer wr{c77};
        wr.put(n28, 28); wr.put(npfx, 16); wr.put(idbm, 5); wr.put(1, 1); wr.put(0, 21);
        wr.put(n3, 3); wr.put(i3, 3);
        return;
    }

    if (i3Hint == 0 && n3Hint == 6 && ww.nwords == 2 && m1 >= 5 && m1 <= 12 && m2 <= 6) {
        // WSPR Type 3 (only on the caller's hint; ft8code gives none)
        if (idx(w[1], '<') < 1 || idx(w[1], '>') < 1) return;
        const Str grid6 = pad(sub(w[2], 1, 6), 6);
        if (!isGrid6(grid6)) return;
        i3 = 0;
        n3 = 6;
        const int n28 = pack28(w[1]);
        const int n22 = n28 - 2063592;
        const int k1 = (grid6[0] - 'A') * 18 * 10 * 10 * 25 * 25;
        const int k2 = (grid6[1] - 'A') * 10 * 10 * 25 * 25;
        const int k3 = (grid6[2] - '0') * 10 * 25 * 25;
        const int k4 = (grid6[3] - '0') * 25 * 25;
        int igrid6;
        if (grid6.compare(4, 2, "  ") == 0) {
            igrid6 = k1 + k2 + k3 + k4 + 24 * 25 + 24;
        } else {
            const int k5 = (grid6[4] - 'A') * 25;
            const int k6 = grid6[5] - 'A';
            igrid6 = k1 + k2 + k3 + k4 + k5 + k6;
        }
        Writer wr{c77};
        wr.put(n22, 22); wr.put(igrid6, 25); wr.put(2, 3); wr.put(0, 21); wr.put(n3, 3); wr.put(i3, 3);
    }
}

void Packer::pack77_1(const Words& ww)
{
    const auto& w = ww.w;
    const int nwords = ww.nwords;
    if (nwords < 2 || nwords > 4) return;
    Str bcall1, bcall2;
    bool ok1 = chkcall(w[1], bcall1);
    bool ok2 = chkcall(w[2], bcall2);
    if (pad(w[1], 3) == "DE " || pad(w[1], 3) == "CQ_" || pad(w[1], 3) == "CQ " || pad(w[1], 4) == "QRZ ")
        ok1 = true;
    if (at(w[1], 1) == '<' && idx(w[1], '>') >= 5) ok1 = true;
    if (at(w[2], 1) == '<' && idx(w[2], '>') >= 5) ok2 = true;
    if (!ok1 || !ok2) return;
    if (at(w[1], 1) == '<' && idx(w[2], '/') > 0) return;
    if (at(w[2], 1) == '<' && idx(w[1], '/') > 0) return;
    if (nwords == 2 && (!ok2 || idx(w[2], '/') >= 2)) return;

    int ir = 0;
    int irpt = 0;                                  // undefined in the Fortran when it is not used
    if (nwords != 2) {
        const char c1 = at(w[size_t(nwords)], 1);
        const Str c2 = pad(w[size_t(nwords)], 2);
        const Str& wl = w[size_t(nwords)];
        if (!isGrid4(sub(wl, 1, 4)) && c1 != '+' && c1 != '-' && c2 != "R+" && c2 != "R-" && !eq(wl, "RRR") &&
            !eq(wl, "RR73") && !eq(wl, "73"))
            return;
        if (c1 == '+' || c1 == '-') {
            ir = 0;
            if (listReadInt(wl, irpt) == ListRead::Error) return;      // err=900
            if (irpt >= -50 && irpt <= -31) irpt += 101;
            irpt += 35;
        } else if (c2 == "R+" || c2 == "R-") {
            ir = 1;
            if (listReadInt(wl.substr(1), irpt) == ListRead::Error) return;
            if (irpt >= -50 && irpt <= -31) irpt += 101;
            irpt += 35;
        } else if (eq(wl, "RRR")) {
            ir = 0;
            irpt = 2;
        } else if (eq(wl, "RR73")) {
            ir = 0;
            irpt = 3;
        } else if (eq(wl, "73")) {
            ir = 0;
            irpt = 4;
        }
    }

    const int i1psuffix = idxs(w[1] + " ", "/P ");
    const int i2psuffix = idxs(w[2] + " ", "/P ");
    if (nwords == 2 || nwords == 3 || (nwords == 4 && pad(w[3], 2) == "R ")) {
        n3 = 0;
        i3 = 1;
        if (i1psuffix >= 4 || i2psuffix >= 4) i3 = 2;
    }
    Str c13 = bcall1;
    if (pad(c13, 3) == "CQ_" || at(w[1], 1) == '<') c13 = w[1];
    const int n28a = pack28(c13);
    c13 = bcall2;
    if (at(w[2], 1) == '<') c13 = w[2];
    const int n28b = pack28(c13);
    int ipa = 0, ipb = 0;
    if (i1psuffix >= 4 || idxs(w[1] + " ", "/R ") >= 4) ipa = 1;
    if (i2psuffix >= 4 || idxs(w[2] + " ", "/R ") >= 4) ipb = 1;

    const Str grid4 = sub(w[size_t(nwords)], 1, 4);
    int igrid4;
    if (isGrid4(grid4)) {
        ir = 0;
        if (eq(w[3], "R")) ir = 1;
        const int j1 = (grid4[0] - 'A') * 18 * 10 * 10;
        const int j2 = (grid4[1] - 'A') * 10 * 10;
        const int j3 = (grid4[2] - '0') * 10;
        const int j4 = grid4[3] - '0';
        igrid4 = j1 + j2 + j3 + j4;
    } else {
        igrid4 = kMaxGrid4 + irpt;
    }
    if (nwords == 2) {
        ir = 0;
        irpt = 1;
        igrid4 = kMaxGrid4 + irpt;
    }
    Writer wr{c77};
    wr.put(n28a, 28); wr.put(ipa, 1); wr.put(n28b, 28); wr.put(ipb, 1); wr.put(ir, 1); wr.put(igrid4, 15);
    wr.put(i3, 3);
}

void Packer::pack77_3(const Words& ww)
{
    const auto& w = ww.w;
    const int nwords = ww.nwords;
    if (at(w[1], 1) == '<' && at(w[2], 1) == '<') return;
    if (nwords != 4 && nwords != 5 && nwords != 6) return;
    int i1 = 1;
    if (eq(w[1], "TU;")) i1 = 2;
    Str bc1, bc2;
    const bool ok1 = chkcall(w[size_t(i1)], bc1);
    const bool ok2 = chkcall(w[size_t(i1 + 1)], bc2);
    if (!ok1 || !ok2) return;
    const Str crpt = sub(w[size_t(nwords - 1)], 1, 3);
    if (idx(crpt, '-') >= 1 || idx(crpt, '+') >= 1) return;
    int nserial = 0;    // uninitialized in the Fortran unless the exchange looks like 5x9
    const bool nserialSet = crpt[0] == '5' && crpt[1] >= '2' && crpt[1] <= '9' && crpt[2] == '9';
    if (crpt[0] == '5' && crpt[1] >= '2' && crpt[1] <= '9' && crpt[2] == '9') {
        nserial = 0;
        int v = 0;
        if (listReadInt(w[size_t(nwords)], v) == ListRead::Ok) nserial = v;
    }
    Str mult = "   ";
    int imult = -1;
    for (int i = 1; i <= 171; ++i) {
        if (eq(kMult[i - 1], w[size_t(nwords)])) {
            imult = i;
            mult = kMult[i - 1];
            break;
        }
    }
    // with no multiplier found, whether this is type 3 at all, and nexch, hang on the unset nserial
    // Here the unset value decides whether the routine yields type 3 at all (line 1371: nserial.gt.0), so what pack77
    // keeps depends on it whatever the port computes: flagged now, not only when the port's own result is kept.
    if (!nserialSet && imult < 0) g_undefined = true;
    int nexch = 0;
    if (nserial > 0) nexch = nserial;
    if (imult > 0) nexch = 8000 + imult;
    if (rtrim(mult) != "" || nserial > 0) {
        i3 = 3;
        n3 = 0;
        int itu = 0;
        if (eq(w[1], "TU;")) itu = 1;
        const int n28a = pack28(w[size_t(1 + itu)]);
        const int n28b = pack28(w[size_t(2 + itu)]);
        int ir = 0;
        if (pad(w[size_t(3 + itu)], 2) == "R ") ir = 1;
        int irpt = 0;
        const ListRead lr = listReadInt(w[size_t(3 + itu + ir)], irpt);
        if (lr == ListRead::Null) pending = true;                     // irpt never set
        if (lr == ListRead::Error) return;                             // err=900: i3 stays 3, c77 unwritten
        irpt = (irpt - 509) / 10 - 2;
        if (irpt < 0) irpt = 0;
        if (irpt > 7) irpt = 7;
        Writer wr{c77};
        wr.put(itu, 1); wr.put(n28a, 28); wr.put(n28b, 28); wr.put(ir, 1); wr.put(irpt, 3);
        wr.put(nexch, 13); wr.put(i3, 3);
    }
}

void Packer::pack77_4(const Words& ww)
{
    const auto& w = ww.w;
    static const Str c = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
    int iflip = 0;
    i3 = -1;
    if (ww.nwords != 2 && ww.nwords != 3) return;
    Str call1 = pad(w[1], 13);
    if (call1[0] == '<') call1 = pad(sub(w[1], 2, lenTrim(w[1]) - 1), 13);
    Str call2 = pad(w[2], 13);
    if (call2[0] == '<') call2 = pad(sub(w[2], 2, lenTrim(w[2]) - 1), 13);
    Str bcall1, bcall2;
    const bool ok1 = chkcall(call1, bcall1);
    const bool ok2 = chkcall(call2, bcall2);
    if (eq(call1, bcall1) && eq(call2, bcall2) && ok1 && ok2) return;
    int icq = 0;
    if (eq(w[1], "CQ") || (ok1 && ok2)) {
        if (eq(w[1], "CQ") && lenTrim(w[2]) <= 4) return;
        i3 = 4;
        n3 = 0;
        if (eq(w[1], "CQ")) icq = 1;
    }

    int n10 = 0, n12 = 0, n22 = 0;
    Str c11(11, ' ');     // left undefined in the Fortran when no branch below runs
    if (icq == 1) {
        iflip = 0;
        n12 = 0;
        c11 = adjustr(sub(call2, 1, 11));
        saveHashCall(h, w[2], n10, n12, n22);
    } else if (at(w[1], 1) == '<') {
        iflip = 0;
        i3 = 4;
        if (!saveHashCall(h, w[1], n10, n12, n22)) pending = true;   // too short to hash: n12 stays unset
        c11 = adjustr(sub(call2, 1, 11));
    } else if (at(w[2], 1) == '<') {
        iflip = 1;
        i3 = 4;
        if (!saveHashCall(h, w[2], n10, n12, n22)) pending = true;
        c11 = adjustr(sub(call1, 1, 11));
    } else {
        pending = true;          // n12 and c11 were never set; kept by pack77 only when i3 >= 0 here
    }
    long long n58 = 0;
    for (int i = 1; i <= 11; ++i) n58 = n58 * 38 + idx(c, at(c11, i)) - 1;
    int nrpt = 0;
    if (eq(w[3], "RRR")) nrpt = 1;
    if (eq(w[3], "RR73")) nrpt = 2;
    if (eq(w[3], "73")) nrpt = 3;
    if (icq == 1) {
        iflip = 0;
        nrpt = 0;
    }
    Writer wr{c77};
    wr.put(n12, 12); wr.put(n58, 58); wr.put(iflip, 1); wr.put(nrpt, 2); wr.put(icq, 1); wr.put(i3, 3);
    for (char& ch : c77)
        if (ch == '*') ch = '0';      // 1458-1460: clean up any illegal chars
}

void Packer::pack77_5(const Words& ww)
{
    const auto& w = ww.w;
    const int nwords = ww.nwords;
    auto isGrid6 = [](const Str& g0) {     // 1477-1483: exactly 6 characters
        const Str g = pad(g0, 6);
        return lenTrim(g) == 6 && g[0] >= 'A' && g[0] <= 'R' && g[1] >= 'A' && g[1] <= 'R' && isDigit(g[2]) &&
               isDigit(g[3]) && g[4] >= 'A' && g[4] <= 'X' && g[5] >= 'A' && g[5] <= 'X';
    };
    if (nwords < 4 || nwords > 5) return;
    if (at(w[1], 1) != '<' || at(w[2], 1) != '<') return;
    int nx = -1;
    listReadInt(w[size_t(nwords - 1)], nx);
    if (nx < 520001 || nx > 594095) return;
    if (!isGrid6(sub(w[size_t(nwords)], 1, 6))) return;

    i3 = 5;
    n3 = 0;
    int n10, n12, n22, n10a, n12a;
    saveHashCall(h, w[1], n10, n12, n22);
    int i2 = idx(w[1], '>');
    Str c13 = pad(sub(w[1], 2, i2 - 1), 13);
    n12 = ihashcall(c13, 12);
    saveHashCall(h, w[2], n10a, n12a, n22);
    i2 = idx(w[2], '>');
    c13 = pad(sub(w[2], 2, i2 - 1), 13);
    n22 = ihashcall(c13, 22);

    int ir = 0;
    if (pad(w[3], 2) == "R ") ir = 1;
    const int irpt = nx / 10000 - 52;
    int iserial = nx % 10000;
    if (iserial > 2047) iserial = 2047;
    const Str grid6 = sub(w[size_t(nwords)], 1, 6);
    const int j1 = (grid6[0] - 'A') * 18 * 10 * 10 * 24 * 24;
    const int j2 = (grid6[1] - 'A') * 10 * 10 * 24 * 24;
    const int j3 = (grid6[2] - '0') * 10 * 24 * 24;
    const int j4 = (grid6[3] - '0') * 24 * 24;
    const int j5 = (grid6[4] - 'A') * 24;
    const int j6 = grid6[5] - 'A';
    const int igrid6 = j1 + j2 + j3 + j4 + j5 + j6;
    Writer wr{c77};
    wr.put(n12, 12); wr.put(n22, 22); wr.put(ir, 1); wr.put(irpt, 3); wr.put(iserial, 11); wr.put(igrid6, 25);
    wr.put(i3, 3);
}

void Packer::pack77(const Str& msg0, int i3Hint, int n3Hint)
{
    Str msg = pad(msg0, 37);
    if (msg.compare(0, 3, "$DX") == 0) {
        // dxbase is blank in ft8code
        const int i1 = idx(msg, ' ');
        msg = pad(" " + msg.substr(size_t(i1)), 37);
    }
    i3 = -1;
    n3 = -1;
    Words ww;
    // one of the pack77_xx calls; true when pack77 keeps its result ("go to 900")
    auto run = [&](const auto& routine, bool orN3 = false) {
        pending = false;
        routine();
        const bool kept = i3 >= 0 || (orN3 && n3 >= 1);
        if (kept && pending) g_undefined = true;
        pending = false;
        return kept;
    };
    bool toTelemetry = false;
    if (i3Hint == 0 && n3Hint == 5) {
        toTelemetry = true;
    } else {
        split77(msg, ww);
    }

    bool go100 = false;
    if (!toTelemetry) {
        if (msg.compare(0, 3, "CQ ") == 0 || msg.compare(0, 3, "DE ") == 0 || msg.compare(0, 4, "QRZ ") == 0) {
            go100 = true;
        } else {
            if (run([&] { pack77_01(ww); }, true)) return;
            if (run([&] { pack77_03(ww); })) return;
            if (ww.nwords >= 2) go100 = true;
        }
    }

    if (!go100) {
        // 5: telemetry
        const int i0 = idx(msg, ' ');
        const Str word = i0 >= 1 ? msg.substr(0, size_t(i0 - 1)) : Str();
        const Str c18 = adjustr(pad(word, 18));
        int ntel[3] = {-99, -99, -99};
        bool err = false;
        for (int k = 0; k < 3 && !err; ++k) err = !zRead6(c18.substr(size_t(6 * k), 6), ntel[k]);
        if (!err && ntel[0] >= (1 << 23)) {
            // go to 800
            i3 = 0;
            n3 = 0;
            const Str t = packtext77(msg.substr(0, 13));
            c77.replace(0, 71, t);
            Writer wr{c77, 71};
            wr.put(n3, 3); wr.put(i3, 3);
            return;
        }
        if (ntel[0] >= 0 && ntel[1] >= 0 && ntel[2] >= 0) {
            i3 = 0;
            n3 = 5;
            Writer wr{c77};
            wr.put(ntel[0], 23); wr.put(ntel[1], 24); wr.put(ntel[2], 24); wr.put(n3, 3); wr.put(i3, 3);
            return;
        }
    }

    // 100
    if (run([&] { pack77_06(ww, i3Hint, n3Hint); })) return;
    if (run([&] { pack77_1(ww); })) return;
    if (run([&] { pack77_3(ww); })) return;
    if (run([&] { pack77_4(ww); })) return;
    if (run([&] { pack77_5(ww); })) return;

    // 800: free text
    i3 = 0;
    n3 = 0;
    const Str t = packtext77(msg.substr(0, 13));
    c77.replace(0, 71, t);
    Writer wr{c77, 71};
    wr.put(n3, 3); wr.put(i3, 3);
}

// --- unpack28 (836-917) -------------------------------------------------------

Str unpack28(const HashTable& h, int n28In, bool& success)
{
    static const Str c1 = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const Str c2 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    static const Str c3 = "0123456789";
    static const Str c4 = " ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    success = true;
    int n28 = n28In;
    Str c13;
    bool toTail = false;                 // "go to 900"
    if (n28 < kNtokens) {
        if (n28 == 0) c13 = "DE           ";
        if (n28 == 1) c13 = "QRZ          ";
        if (n28 == 2) c13 = "CQ           ";
        if (n28 <= 2) {
            toTail = true;
        } else if (n28 <= 1002) {
            const Str d = std::to_string(n28 - 3);
            c13 = pad("CQ_" + Str(3 - d.size(), '0') + d, 13);
            toTail = true;
        } else if (n28 <= 532443) {
            int n = n28 - 1003;
            const int i1 = n / (27 * 27 * 27);
            n -= 27 * 27 * 27 * i1;
            const int i2 = n / (27 * 27);
            n -= 27 * 27 * i2;
            const int i3 = n / 27;
            const int i4 = n - 27 * i3;
            c13 = Str() + c4[size_t(i1)] + c4[size_t(i2)] + c4[size_t(i3)] + c4[size_t(i4)];
            c13 = adjustl(pad(c13, 13));
            c13 = pad("CQ_" + c13.substr(0, 10), 13);
            toTail = true;
        }
    }
    if (!toTail) {
        n28 -= kNtokens;
        if (n28 < kMax22) {
            c13 = pad(hash22(h, n28), 13);   // 22-bit hash of a callsign
            toTail = true;
        } else {
            int n = n28 - kMax22;
            const int i1 = n / (36 * 10 * 27 * 27 * 27);
            n -= 36 * 10 * 27 * 27 * 27 * i1;
            const int i2 = n / (10 * 27 * 27 * 27);
            n -= 10 * 27 * 27 * 27 * i2;
            const int i3 = n / (27 * 27 * 27);
            n -= 27 * 27 * 27 * i3;
            const int i4 = n / (27 * 27);
            n -= 27 * 27 * i4;
            const int i5 = n / 27;
            const int i6 = n - 27 * i5;
            // (i1 can reach 37 for a malformed n28; the Fortran then reads past c1)
            auto pick = [](const Str& s, int i) {
                if (i >= 0 && i < int(s.size())) return s[size_t(i)];
                g_undefined = true;
                return '?';
            };
            c13 = Str() + pick(c1, i1) + pick(c2, i2) + pick(c3, i3) + pick(c4, i4) + pick(c4, i5) + pick(c4, i6);
            c13 = adjustl(pad(c13, 13));
            if (!callok(c13)) {
                c13 = pad("QU1RK", 13);
                success = false;
            }
        }
    }
    // 910
    c13 = pad(c13, 13);
    const int i0 = idx(c13, ' ');
    if (i0 != 0 && i0 < lenTrim(c13)) {
        c13 = pad("QU1RK", 13);
        success = false;
    }
    return c13;
}

// --- unpack77 (269-701) -------------------------------------------------------

Str unpack77(HashTable& h, const Str& c77, bool& ok)
{
    ok = true;
    Str msg(37, ' ');
    constexpr int nrx = 0;   // a to-be-transmitted message; mycall13 and dxcall13 are blank in ft8code
    (void)nrx;
    for (char ch : c77) {
        if (ch != '0' && ch != '1') {
            ok = false;
            return "failed unpack";
        }
    }
    Reader r6{c77, 71};
    const int n3 = int(r6.get(3));
    int i3 = int(r6.get(3));

    auto setMsg = [&](const Str& s) { msg = pad(s, 37); };
    bool ret = false;

    if (i3 == 0 && n3 == 0) {
        // 0.0 free text
        msg = pad(unpacktext77(c77.substr(0, 71)), 37);
        msg = adjustl(msg);
        if (msg[0] == ' ') {
            ok = false;
            return msg;
        }
    } else if (i3 == 0 && n3 == 1) {
        // 0.1 DXpedition mode
        Reader r{c77};
        const int n28a = int(r.get(28)), n28b = int(r.get(28)), n10 = int(r.get(10)), n5 = int(r.get(5));
        const int irpt = 2 * n5 - 30;
        Str crpt = fmtI32(irpt);
        if (irpt >= 0) crpt[0] = '+';
        bool s;
        const Str call1 = unpack28(h, n28a, s);
        if (!s || n28a <= 2) ok = false;
        const Str call2 = unpack28(h, n28b, s);
        if (!s || n28b <= 2) ok = false;
        const Str call3 = hash10(h, n10);
        setMsg(rtrim(call1) + " RR73; " + rtrim(call2) + " " + rtrim(call3) + " " + crpt);
    } else if (i3 == 0 && n3 == 2) {
        ok = false;
    } else if (i3 == 0 && (n3 == 3 || n3 == 4)) {
        // 0.3 / 0.4 ARRL Field Day
        Reader r{c77};
        const int n28a = int(r.get(28)), n28b = int(r.get(28)), ir = int(r.get(1)), intx = int(r.get(4)),
                  nclass = int(r.get(3));
        int isec = int(r.get(7));
        if (isec > 86 || isec < 1) {
            ok = false;
            isec = 1;
        }
        bool s;
        const Str call1 = unpack28(h, n28a, s);
        if (!s || n28a <= 2) ok = false;
        const Str call2 = unpack28(h, n28b, s);
        if (!s || n28b <= 2) ok = false;
        int ntx = intx + 1;
        if (n3 == 4) ntx += 16;
        Str cntx = std::to_string(ntx);
        cntx = Str(2 - cntx.size(), ' ') + cntx;
        cntx += char('A' + nclass);
        const Str sec = pad(kSec[isec - 1], 3);
        if (ir == 0 && ntx < 10) setMsg(rtrim(call1) + " " + rtrim(call2) + cntx + " " + sec);
        if (ir == 1 && ntx < 10) setMsg(rtrim(call1) + " " + rtrim(call2) + " R" + cntx + " " + sec);
        if (ir == 0 && ntx >= 10) setMsg(rtrim(call1) + " " + rtrim(call2) + " " + cntx + " " + sec);
        if (ir == 1 && ntx >= 10) setMsg(rtrim(call1) + " " + rtrim(call2) + " R " + cntx + " " + sec);
    } else if (i3 == 0 && n3 == 5) {
        // 0.5 telemetry
        Reader r{c77};
        const int t1 = int(r.get(23)), t2 = int(r.get(24)), t3 = int(r.get(24));
        char buf[32];
        std::snprintf(buf, sizeof buf, "%06X%06X%06X", t1, t2, t3);
        Str m = buf;
        for (int i = 0; i < 18; ++i) {
            if (m[size_t(i)] != '0') break;
            m[size_t(i)] = ' ';
        }
        msg = adjustl(pad(m, 37));
    } else if (i3 == 0 && n3 == 6) {
        // 0.6 WSPR
        const int j48 = c77[47] - '0', j49 = c77[48] - '0', j50 = c77[49] - '0';
        int itype;
        if (j50 == 1) itype = 2;
        else if (j49 == 0) itype = 1;
        else if (j48 == 0) itype = 3;
        else {
            itype = -1;
            ok = false;
        }
        if (itype == 1) {
            Reader r{c77};
            const int n28 = int(r.get(28)), igrid4 = int(r.get(15));
            int idbm = int(r.get(5));
            idbm = nint(float(idbm) * 10.0f / 3.0f);
            if (idbm < 0 || idbm > 60) ok = false;
            bool s;
            const Str call1 = unpack28(h, n28, s);
            if (!s) ok = false;
            Str grid4(4, ' ');
            if (!toGrid4(igrid4, grid4)) ok = false;
            const Str d = std::to_string(idbm);
            const Str crpt = Str(d.size() < 3 ? 3 - d.size() : 0, ' ') + d;
            setMsg(rtrim(call1) + " " + grid4 + " " + rtrim(adjustl(crpt)));
            if (ok) {
                int a, b, c;
                saveHashCall(h, call1, a, b, c);
            }
        } else if (itype == 2) {
            Reader r{c77};
            const int n28 = int(r.get(28));
            int npfx = int(r.get(16));
            int idbm = int(r.get(5));
            idbm = nint(float(idbm) * 10.0f / 3.0f);
            if (idbm < 0 || idbm > 60) ok = false;
            bool s;
            const Str call1 = unpack28(h, n28, s);
            if (!s) ok = false;
            const Str d = std::to_string(idbm);
            const Str crpt = Str(3 - d.size(), ' ') + d;
            static const Str a2 = "0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ";
            constexpr int nzzz = 46656;
            Str cpfx = "   ";
            if (npfx < nzzz) {
                for (int i = 3; i >= 1; --i) {
                    const int j = npfx % 36;
                    cpfx[size_t(i - 1)] = a2[size_t(j)];
                    npfx /= 36;
                    if (npfx == 0) break;
                }
                setMsg(rtrim(adjustl(cpfx)) + "/" + rtrim(call1) + " " + rtrim(adjustl(crpt)));
                const Str call1a = rtrim(adjustl(cpfx)) + "/" + rtrim(call1);
                int a, b, c;
                saveHashCall(h, call1a, a, b, c);
            } else {
                npfx -= nzzz;
                if (npfx <= 35) {
                    cpfx[0] = a2[size_t(npfx)];
                } else if (npfx > 35 && npfx <= 1295) {
                    cpfx[0] = a2[size_t(npfx / 36)];
                    cpfx[1] = a2[size_t(npfx % 36)];
                } else if (npfx > 1295 && npfx <= 12959) {
                    cpfx[0] = a2[size_t(npfx / 360)];
                    cpfx[1] = a2[size_t((npfx / 10) % 36)];
                    cpfx[2] = a2[size_t(npfx % 10)];
                } else {
                    ok = false;
                    return msg;
                }
                setMsg(rtrim(call1) + "/" + rtrim(adjustl(cpfx)) + " " + rtrim(adjustl(crpt)));
                const Str call1a = rtrim(call1) + "/" + rtrim(adjustl(cpfx));
                int a, b, c;
                saveHashCall(h, call1a, a, b, c);
            }
        } else if (itype == 3) {
            Reader r{c77};
            const int n22 = int(r.get(22)), igrid6 = int(r.get(25));
            const int n28 = n22 + 2063592;
            bool s;
            const Str call1 = unpack28(h, n28, s);
            if (!s) ok = false;
            Str grid6;
            if (!toGrid(igrid6, grid6)) ok = false;
            setMsg(rtrim(call1) + " " + grid6);
        }
    } else if (i3 == 0 && n3 > 6) {
        ok = false;
    } else if (i3 == 1 || i3 == 2) {
        // Type 1 (standard) or Type 2 ("/P")
        Reader r{c77};
        const int n28a = int(r.get(28)), ipa = int(r.get(1)), n28b = int(r.get(28)), ipb = int(r.get(1)),
                  ir = int(r.get(1)), igrid4 = int(r.get(15));
        i3 = int(r.get(3));
        bool s;
        Str call1 = unpack28(h, n28a, s);
        if (!s) ok = false;
        Str call2 = unpack28(h, n28b, s);
        if (!s) ok = false;
        if (call1.compare(0, 3, "CQ_") == 0) call1[2] = ' ';
        if (idx(call1, '<') <= 0) {
            const int i = idx(call1, ' ');
            if (i >= 4 && ipa == 1 && i3 == 1) call1.replace(size_t(i - 1), 2, "/R");
            if (i >= 4 && ipa == 1 && i3 == 2) call1.replace(size_t(i - 1), 2, "/P");
        }
        if (idx(call2, '<') <= 0) {
            const int i = idx(call2, ' ');
            if (i >= 4 && ipb == 1 && i3 == 1) call2.replace(size_t(i - 1), 2, "/R");
            if (i >= 4 && ipb == 1 && i3 == 2) call2.replace(size_t(i - 1), 2, "/P");
            if (i >= 4) {
                // only hash the "from" call
                int a, b, c;
                saveHashCall(h, call2, a, b, c);
            }
        }
        const Str c1t = rtrim(call1), c2t = rtrim(call2);
        if (igrid4 <= kMaxGrid4) {
            Str grid4(4, ' ');
            if (!toGrid4(igrid4, grid4)) ok = false;
            if (ir == 0) setMsg(c1t + " " + c2t + " " + grid4);
            if (ir == 1) setMsg(c1t + " " + c2t + " R " + grid4);
            if (msg.compare(0, 3, "CQ ") == 0 && ir == 1) ok = false;
        } else {
            const int irpt = igrid4 - kMaxGrid4;
            if (irpt == 1) setMsg(c1t + " " + c2t);
            if (irpt == 2) setMsg(c1t + " " + c2t + " RRR");
            if (irpt == 3) setMsg(c1t + " " + c2t + " RR73");
            if (irpt == 4) setMsg(c1t + " " + c2t + " 73");
            if (irpt >= 5) {
                int isnr = irpt - 35;
                if (isnr > 50) isnr -= 101;
                Str crpt = fmtI32(isnr);
                if (crpt[0] == ' ') crpt[0] = '+';
                if (ir == 0) setMsg(c1t + " " + c2t + " " + crpt);
                if (ir == 1) setMsg(c1t + " " + c2t + " R" + crpt);
            }
            if (msg.compare(0, 3, "CQ ") == 0 && irpt >= 2) ok = false;
        }
    } else if (i3 == 3) {
        // Type 3: ARRL RTTY Contest
        Reader r{c77};
        const int itu = int(r.get(1)), n28a = int(r.get(28)), n28b = int(r.get(28)), ir = int(r.get(1)),
                  irpt = int(r.get(3)), nexch = int(r.get(13));
        r.get(3);
        const Str crpt = Str("5") + char('0' + irpt + 2) + "9";
        bool s;
        const Str call1 = unpack28(h, n28a, s);
        if (!s) ok = false;
        const Str call2 = unpack28(h, n28b, s);
        if (!s) ok = false;
        int imult = 0, nserial = 0;
        if (nexch > 8000) imult = nexch - 8000;
        if (nexch < 8000) nserial = nexch;
        const Str c1t = rtrim(call1), c2t = rtrim(call2);
        const Str tu = itu ? "TU; " : "";
        const Str rr = ir ? " R " : " ";
        if (imult >= 1 && imult <= 171) {
            setMsg(tu + c1t + " " + c2t + rr + crpt + " " + pad(kMult[imult - 1], 3));
        } else if (nserial >= 1 && nserial <= 7999) {
            Str cs = std::to_string(nserial);
            cs = Str(4 - cs.size(), '0') + cs;
            setMsg(tu + c1t + " " + c2t + rr + crpt + " " + cs);
        }
    } else if (i3 == 4) {
        // Type 4: one nonstandard call and one hashed call
        Reader r{c77};
        const int n12 = int(r.get(12));
        long long n58 = r.get(58);
        const int iflip = int(r.get(1)), nrpt = int(r.get(2)), icq = int(r.get(1));
        static const Str c = " 0123456789ABCDEFGHIJKLMNOPQRSTUVWXYZ/";
        Str c11(11, ' ');
        for (int i = 11; i >= 1; --i) {
            c11[size_t(i - 1)] = c[size_t(n58 % 38)];
            n58 /= 38;
        }
        const Str call3 = pad(hash12(h, n12), 13);
        Str call1, call2;
        if (iflip == 0) {
            call1 = call3;
            call2 = pad(adjustl(c11) + "  ", 13);
            int a, b, cc;
            saveHashCall(h, call2, a, b, cc);
        } else {
            call1 = pad(adjustl(c11), 13);
            call2 = call3;
        }
        const Str c1t = rtrim(call1), c2t = rtrim(call2);
        if (icq == 0) {
            if (nrpt == 0) setMsg(c1t + " " + c2t);
            if (nrpt == 1) setMsg(c1t + " " + c2t + " RRR");
            if (nrpt == 2) setMsg(c1t + " " + c2t + " RR73");
            if (nrpt == 3) setMsg(c1t + " " + c2t + " 73");
        } else {
            setMsg("CQ " + c2t);
        }
    } else if (i3 == 5) {
        // Type 5: EU VHF contest
        Reader r{c77};
        const int n12 = int(r.get(12)), n22 = int(r.get(22)), ir = int(r.get(1)), irpt = int(r.get(3)),
                  iserial = int(r.get(11)), igrid6 = int(r.get(25));
        if (igrid6 < 0 || igrid6 > 18662399) {
            ok = false;
            return msg;
        }
        Str call1 = hash12(h, n12);
        // 683: unguarded in the Fortran; hashmy12 is a SAVEd variable that stays 0 and
        // mycall13 is blank, so a 12-bit hash of 0 prints "<>"
        constexpr int hashmy12 = 0;
        if (n12 == hashmy12) call1 = "<>";
        const Str call2 = hash22(h, n22);
        const int nrs = 52 + irpt;
        char buf[16];
        std::snprintf(buf, sizeof buf, "%2d%04d", nrs, iserial);
        Str grid6(6, ' ');
        if (!toGrid6(igrid6, grid6)) ok = false;
        if (ir == 0) setMsg(rtrim(call1) + " " + rtrim(call2) + " " + buf + " " + grid6);
        if (ir == 1) setMsg(rtrim(call1) + " " + rtrim(call2) + " R " + buf + " " + grid6);
    } else if (i3 >= 6) {
        ok = false;
    }
    (void)ret;
    if (msg.compare(0, 4, "CQ <") == 0) ok = false;
    return msg;
}

} // namespace

Ft8Pack77Result ft8Pack77(const std::string& message)
{
    // fmtmsg (lib/fmtmsg.f90): upper case, collapse runs of blanks
    Str msg = pad(message, 37);
    int iz = 37;
    for (int i = 1; i <= iz; ++i) {
        char& c = msg[size_t(i - 1)];
        if (c >= 'a' && c <= 'z') c = char(c - 'a' + 'A');
        if (c != ' ') iz = i;
    }
    for (int iter = 1; iter <= 37; ++iter) {
        const int ib2 = idxs(msg.substr(0, size_t(iz)), "  ");
        if (ib2 < 1) break;
        msg = pad(msg.substr(0, size_t(ib2)) + msg.substr(size_t(ib2 + 1)), 37);
        --iz;
    }

    // genft8
    g_undefined = false;
    Packer p;
    p.pack77(msg, -1, -1);
    Ft8Pack77Result res;
    res.i3 = p.i3;
    res.n3 = p.n3;
    res.c77 = p.c77;
    bool ok = false;
    const Str sent = unpack77(p.h, p.c77, ok);
    res.ok = ok;
    res.undefined = g_undefined;
    res.bits.assign(77, 0);
    if (ok) {
        for (int i = 0; i < 77; ++i) res.bits[size_t(i)] = p.c77[size_t(i)] - '0';
        res.echo = rtrim(sent);
        res.tones = ft8Tones(res.bits);
    } else {
        res.echo = "*** bad message ***";
        res.tones.assign(79, 0);
    }
    return res;
}

std::vector<int> ft8Tones(const std::vector<int>& bits77)
{
    if (int(bits77.size()) != kFt4MessageBits) return {};
    for (int b : bits77)
        if (b != 0 && b != 1) return {};
    const std::vector<int> cw = ft4Codeword(bits77);   // encode174_91: CRC-14 + LDPC parity
    if (cw.size() != 174) return {};
    // genft8.f90: Costas 7x7 pattern and the Gray map of 3-bit groups to tones
    static constexpr int icos7[7] = {3, 1, 4, 0, 6, 5, 2};
    static constexpr int graymap[8] = {0, 1, 3, 2, 5, 6, 4, 7};
    std::vector<int> tone(79, 0);
    for (int i = 0; i < 7; ++i) {
        tone[size_t(i)] = icos7[i];
        tone[size_t(36 + i)] = icos7[i];
        tone[size_t(72 + i)] = icos7[i];
    }
    int k = 7;
    for (int j = 1; j <= 58; ++j) {
        const int i = 3 * j - 3;       // 0-based codeword index of 3*j-2
        if (j == 30) k += 7;
        const int indx = cw[size_t(i)] * 4 + cw[size_t(i + 1)] * 2 + cw[size_t(i + 2)];
        tone[size_t(k)] = graymap[indx];
        ++k;
    }
    return tone;
}

std::string ft8Pack77TypeName(int i3, int n3)
{
    if (i3 == 0) {
        if (n3 == 0) return "Free text";
        if (n3 == 1) return "DXpedition mode";
        if (n3 == 2) return "EU VHF Contest";
        if (n3 == 3 || n3 == 4) return "ARRL Field Day";
        if (n3 == 5) return "Telemetry";
        if (n3 >= 6) return "Undefined type";
        return "";
    }
    if (i3 == 1) return "Standard msg";
    if (i3 == 2) return "EU VHF Contest";
    if (i3 == 3) return "ARRL RTTY Roundup";
    if (i3 == 4) return "Nonstandard call";
    if (i3 == 5) return "EU VHF Contest";
    if (i3 >= 6) return "Undefined type";
    return "";
}

} // namespace AetherSDR

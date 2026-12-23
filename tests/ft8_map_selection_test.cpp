#include "models/Ft8MapSelection.h"

#include <cstdio>

// The map's station selection (Ft8MapSelection): the age-out and the Display panel's "Show".
// Pure functions of their arguments.

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* name)
{
    if (ok) {
        std::printf("[PASS] %s\n", name);
    } else {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    }
}

} // namespace

int main()
{
    const qint64 now = 10'000'000;
    const qint64 min = 60'000;
    check(Ft8MapSelection::windowMs(2) == 2 * min, "two minutes is 120000 ms");
    check(!Ft8MapSelection::expired(now - 2 * min, now, 2), "heard exactly the age ago: still shown");
    check(Ft8MapSelection::expired(now - 2 * min - 1, now, 2), "heard just past the age: gone");
    check(!Ft8MapSelection::expired(now - 5 * min, now, 10), "a longer age keeps a station a shorter one drops");
    check(Ft8MapSelection::expired(now - 5 * min, now, 4), "a shorter age drops it");
    check(Ft8MapSelection::expired(now - 29 * min - 1, now, 1) && !Ft8MapSelection::expired(now - 29 * min, now, 30),
          "the bounds 1 and 30 minutes");

    check(Ft8MapSelection::shown(QStringLiteral("all"), false, false), "all: a plain station is shown");
    check(!Ft8MapSelection::shown(QStringLiteral("highlighted"), false, true),
          "highlighted: an unmatched CQ is hidden");
    check(Ft8MapSelection::shown(QStringLiteral("highlighted"), true, false),
          "highlighted: a matched station is shown, CQ or not");
    check(!Ft8MapSelection::shown(QStringLiteral("cq"), true, false), "cq: a matched non-CQ is hidden");
    check(Ft8MapSelection::shown(QStringLiteral("cq"), false, true), "cq: an unmatched CQ is shown");
    check(Ft8MapSelection::shown(QStringLiteral("nonsense"), false, false), "an unknown value shows all");

    const auto tok = [](int snr) { return QString::fromLatin1(Ft8MapSelection::snrToken(snr)); };
    check(tok(10) == "color.map.snr.strong" && tok(0) == "color.map.snr.strong", "0 dB and better: strong");
    check(tok(-1) == "color.map.snr.good" && tok(-10) == "color.map.snr.good", "-1 and -10: good");
    check(tok(-11) == "color.map.snr.fair" && tok(-15) == "color.map.snr.fair", "-11 and -15: fair");
    check(tok(-16) == "color.map.snr.weak" && tok(-20) == "color.map.snr.weak", "-16 and -20: weak");
    check(tok(-21) == "color.map.snr.faint" && tok(-999) == "color.map.snr.faint", "-21 and not reported: faint");

    const auto mine = [](qint64 at, double len = 15.0) { return Ft8MapSelection::ofMyOver(at, 1000005, len); };
    check(mine(1000005) && mine(1000004) && !mine(1000003), "my over: from the start of its slot, a second early at most");
    check(mine(1000022) && mine(1000033) && !mine(1000034), "...to the end of the slot after it, for a time of decoding");
    check(mine(1000018, 7.5) && !mine(1000019, 7.5), "...in FT4's slots too");
    check(!Ft8MapSelection::ofMyOver(5, 0, 15.0), "no over yet: no report is of it");
    return failures == 0 ? 0 : 1;
}

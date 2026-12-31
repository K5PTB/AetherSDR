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

    return failures == 0 ? 0 : 1;
}

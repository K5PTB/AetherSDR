// MaidenheadLocator's initial bearing, which the FT8 tool's Az column shows:
// due north/east/south/west, a long-haul bearing against a hand calculation
// (London to New York, 288.3 degrees) and the same through two grid squares
// (EM13 to FN31, whose centres are 33.5N 97W and 41.5N 73W, 60.1 degrees).

#include "core/MaidenheadLocator.h"

#include <cmath>
#include <cstdio>

using namespace AetherSDR;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

bool near(double a, double b, double tol) { return std::fabs(a - b) <= tol; }

} // namespace

int main()
{
    check(near(MaidenheadLocator::bearingDeg(0, 0, 10, 0), 0.0, 1e-6), "due north is 0");
    check(near(MaidenheadLocator::bearingDeg(0, 0, 0, 10), 90.0, 1e-6), "due east is 90");
    check(near(MaidenheadLocator::bearingDeg(10, 0, 0, 0), 180.0, 1e-6), "due south is 180");
    check(near(MaidenheadLocator::bearingDeg(0, 10, 0, 0), 270.0, 1e-6), "due west is 270");
    check(near(MaidenheadLocator::bearingDeg(51.5, -0.1, 40.7, -74.0), 288.3, 0.1),
          "London to New York is 288.3");

    double km = 0, bearing = 0;
    check(MaidenheadLocator::gridDistance(QStringLiteral("EM13"), QStringLiteral("FN31"), km, bearing),
          "EM13 to FN31 resolves");
    check(near(bearing, 60.1, 0.2), "EM13 to FN31 bearing is 60.1");
    check(km > 2000 && km < 2400, "EM13 to FN31 is about 2200 km");
    return g_failures ? 1 : 0;
}

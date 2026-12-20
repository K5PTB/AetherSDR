#include "models/Ft8FoxWaveform.h"

#include <QFile>
#include <QString>
#include <QStringList>

#include <cmath>
#include <numbers>
#include <cstdio>
#include <map>
#include <vector>

// The Fox waveform (sprint item 15) against WSJT-X 3.0.2's own foxgen. The golden data, tests/ft8_foxgen_golden.txt,
// was made by calling the real foxgen (lib/ft8/foxgen.f90, from the built libwsjt_fort.a) from a Fortran harness
// (~/ft8-jt9-probe/foxgen-harness/foxgen_dump.f90): four cases, the channel tones of each signal, and the 48 kHz output
// at the first 40 and last 40 samples and every 2003rd. Nothing here touches a radio.

namespace {

using namespace AetherSDR;
namespace FW = AetherSDR::Ft8FoxWaveform;

int g_failed = 0;

void check(bool ok, const QString& what)
{
    if (!ok) {
        std::fprintf(stderr, "ft8_fox_waveform_test: FAIL %s\n", qPrintable(what));
        ++g_failed;
    }
}

struct Case {
    int nslots = 0;
    int nfreq = 0;
    std::vector<std::vector<int>> tones;
    double peak = 0, rms = 0;
    std::map<int, double> samples;   // 1-based index
};

std::vector<Case> loadGolden()
{
    std::vector<Case> cases;
    QFile f(QStringLiteral(FT8_FOXGEN_GOLDEN));
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return cases;
    Case* cur = nullptr;
    while (!f.atEnd()) {
        const QStringList w = QString::fromLatin1(f.readLine()).trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (w.isEmpty()) continue;
        if (w[0] == QLatin1String("case")) {
            cases.emplace_back();
            cur = &cases.back();
            cur->nslots = w[3].toInt();
            cur->nfreq = w[5].toInt();
        } else if (!cur) {
            continue;
        } else if (w[0] == QLatin1String("tones")) {
            std::vector<int> t;
            for (QChar c : w[2]) t.push_back(c.digitValue());
            cur->tones.push_back(t);
        } else if (w[0] == QLatin1String("peak")) {
            cur->peak = w[1].toDouble();
        } else if (w[0] == QLatin1String("rms")) {
            cur->rms = w[1].toDouble();
        } else if (w[0] == QLatin1String("s")) {
            cur->samples[w[1].toInt()] = w[2].toDouble();
        }
    }
    return cases;
}

void testGolden()
{
    const std::vector<Case> cases = loadGolden();
    check(cases.size() == 4, "the golden file has four cases");
    for (size_t ci = 0; ci < cases.size(); ++ci) {
        const Case& c = cases[ci];
        const QString name = QStringLiteral("case %1 (%2 slots, %3 Hz)").arg(ci + 1).arg(c.nslots).arg(c.nfreq);
        check(int(c.tones.size()) == c.nslots, name + ": one tone list per slot");
        const std::vector<float> w = FW::wave48k(c.tones, c.nfreq);
        check(int(w.size()) == FW::kSamples48, name + ": 606720 samples");
        if (int(w.size()) != FW::kSamples48) continue;
        double maxErr = 0, sumsq = 0, peak = 0;
        for (const auto& [idx, want] : c.samples) maxErr = std::max(maxErr, std::fabs(double(w[size_t(idx - 1)]) - want));
        for (float v : w) {
            sumsq += double(v) * v;
            peak = std::max(peak, double(std::fabs(v)));
        }
        const double rms = std::sqrt(sumsq / double(w.size()));
        std::printf("%s: %zu golden samples, max error %.3g, peak %.9f, rms %.6f (golden %.6f)\n", qPrintable(name),
                    c.samples.size(), maxErr, peak, rms, c.rms);
        check(c.samples.size() > 300, name + ": the golden samples were read");
        check(maxErr < 2e-4, name + QStringLiteral(": every golden sample within 2e-4 (worst %1)").arg(maxErr));
        check(std::fabs(peak - 1.0) < 1e-6, name + ": the peak is 1");
        check(std::fabs(rms - c.rms) < 5e-4, name + ": the rms is the Fortran's (its own sum is in single precision)");
        // 24 kHz is every second sample
        const std::vector<float> w24 = FW::wave24k(c.tones, c.nfreq);
        check(w24.size() == w.size() / 2 && w24[1000] == w[2000] && w24.back() == w[w.size() - 2],
              name + ": the 24 kHz wave is every second sample");
    }
}

// A single Fox signal peaks at the level of one ordinary signal, and more signals never raise the peak (the rms
// falls instead): the Fox cannot overdrive the level policy.
void testPeakNeverAboveOneSignal()
{
    const std::vector<Case> cases = loadGolden();
    if (cases.size() < 3) return;
    double lastRms = 10;
    for (size_t i : {size_t(0), size_t(1), size_t(2)}) {
        const std::vector<float> w = FW::wave24k(cases[i].tones, cases[i].nfreq);
        double peak = 0, sumsq = 0;
        for (float v : w) {
            peak = std::max(peak, double(std::fabs(v)));
            sumsq += double(v) * v;
        }
        check(peak <= 1.0 + 1e-6, "the peak of a sum is at most that of one signal");
        const double rms = std::sqrt(sumsq / double(w.size()));
        check(rms < lastRms, "more signals, lower average");
        lastRms = rms;
    }
}

void testRefusals()
{
    const std::vector<int> ok(79, 0);
    check(FW::wave48k({}, 500).empty(), "no signals: nothing");
    check(FW::wave48k({ok, ok, ok, ok, ok, ok}, 500).empty(), "six signals: nothing");
    check(FW::wave48k({std::vector<int>(78, 0)}, 500).empty(), "a short tone list: nothing");
    std::vector<int> bad = ok;
    bad[3] = 8;
    check(FW::wave48k({bad}, 500).empty(), "a tone of 8: nothing");
    check(FW::wave48k({ok}, 10).empty(), "an offset of 10 Hz: nothing");
}

// The FFT against the textbook transform, and forward then inverse.
void testDft()
{
    using Cx = std::complex<double>;
    for (int n : {1, 2, 3, 5, 6, 10, 15, 30, 75, 128, 300}) {
        std::vector<Cx> x(static_cast<size_t>(n));
        for (int i = 0; i < n; ++i) x[size_t(i)] = Cx(std::sin(0.37 * i + 1), std::cos(1.3 * i * i));
        const std::vector<Cx> y = FW::dft(x, false);
        double err = 0;
        for (int k = 0; k < n; ++k) {
            Cx s = 0;
            for (int j = 0; j < n; ++j) s += x[size_t(j)] * std::polar(1.0, -2.0 * std::numbers::pi * double(j) * k / n);
            err = std::max(err, std::abs(s - y[size_t(k)]));
        }
        check(err < 1e-9, QStringLiteral("dft length %1 matches the textbook transform (%2)").arg(n).arg(err));
        const std::vector<Cx> z = FW::dft(y, true);
        double back = 0;
        for (int i = 0; i < n; ++i) back = std::max(back, std::abs(z[size_t(i)] / double(n) - x[size_t(i)]));
        check(back < 1e-9, QStringLiteral("dft length %1 inverts").arg(n));
    }
    check(FW::dft(std::vector<Cx>(7), false).empty(), "a length with another prime factor is refused");
}

} // namespace

int main()
{
    testDft();
    testRefusals();
    testGolden();
    testPeakNeverAboveOneSignal();
    if (g_failed != 0) {
        std::fprintf(stderr, "ft8_fox_waveform_test: %d failed\n", g_failed);
        return 1;
    }
    std::puts("ft8_fox_waveform_test: ok");
    return 0;
}

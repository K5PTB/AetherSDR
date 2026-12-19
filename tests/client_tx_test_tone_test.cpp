// ClientTxTestTone: the single tone, the two-tone stimulus (each tone at the
// level, the splatter/IMD test), and setFrequencyHz() returning it to one tone so
// a caller that sets a frequency never inherits a second tone left by another.

#include "core/ClientTxTestTone.h"

#include <cmath>
#include <cstdio>
#include <vector>

using AetherSDR::ClientTxTestTone;

namespace {

int g_failures = 0;

void check(bool ok, const char* what)
{
    std::printf("%s %s\n", ok ? "[ OK ]" : "[FAIL]", what);
    if (!ok) { ++g_failures; }
}

constexpr double kRate = 24000.0;
constexpr int kFrames = 24000;   // one second: every whole-Hz tone is an exact bin

// Amplitude of the sine at `hz` in a mono buffer (single-bin DFT).
double amplitudeAt(const std::vector<float>& x, double hz)
{
    double re = 0.0, im = 0.0;
    for (size_t n = 0; n < x.size(); ++n) {
        const double ph = 2.0 * M_PI * hz * double(n) / kRate;
        re += x[n] * std::cos(ph);
        im -= x[n] * std::sin(ph);
    }
    return 2.0 * std::hypot(re, im) / double(x.size());
}

double dbOf(double amp) { return 20.0 * std::log10(std::max(amp, 1e-12)); }

std::vector<float> runFloat(ClientTxTestTone& tone)
{
    std::vector<float> stereo(size_t(kFrames) * 2, 0.5f);   // input the tone must replace
    tone.process(stereo.data(), kFrames, 2);
    std::vector<float> mono(kFrames);
    for (int f = 0; f < kFrames; ++f) { mono[size_t(f)] = stereo[size_t(f) * 2]; }
    return mono;
}

std::vector<float> runInt16(ClientTxTestTone& tone)
{
    std::vector<int16_t> stereo(size_t(kFrames) * 2, 1000);
    tone.process(stereo.data(), kFrames, 2);
    std::vector<float> mono(kFrames);
    for (int f = 0; f < kFrames; ++f) { mono[size_t(f)] = stereo[size_t(f) * 2] / 32767.0f; }
    return mono;
}

float peakOf(const std::vector<float>& x)
{
    float p = 0.0f;
    for (float v : x) { p = std::max(p, std::fabs(v)); }
    return p;
}

}  // namespace

int main()
{
    ClientTxTestTone tone;
    tone.prepare(kRate);
    tone.setEnabled(true);

    // One tone at -20 dBFS.
    tone.setFrequencyHz(1000.0f);
    tone.setLevelDb(-20.0f);
    tone.reset();
    auto one = runFloat(tone);
    check(tone.secondFrequencyHz() == 0.0f, "single: no second frequency");
    check(std::fabs(dbOf(amplitudeAt(one, 1000.0)) + 20.0) < 0.1, "single: 1000 Hz at -20 dBFS");
    check(dbOf(amplitudeAt(one, 1900.0)) < -80.0, "single: nothing at 1900 Hz");

    // Two tones, each at -12 dBFS: both present at the level, the sum peaks ~6 dB over it.
    tone.setTwoTone(700.0f, 1900.0f);
    tone.setLevelDb(-12.0f);
    tone.reset();
    auto two = runFloat(tone);
    check(tone.frequencyHz() == 700.0f && tone.secondFrequencyHz() == 1900.0f, "two-tone: both frequencies kept");
    check(std::fabs(dbOf(amplitudeAt(two, 700.0)) + 12.0) < 0.1, "two-tone: 700 Hz at -12 dBFS");
    check(std::fabs(dbOf(amplitudeAt(two, 1900.0)) + 12.0) < 0.1, "two-tone: 1900 Hz at -12 dBFS");
    check(dbOf(amplitudeAt(two, 500.0)) < -80.0 && dbOf(amplitudeAt(two, 2100.0)) < -80.0,
          "two-tone: no products of its own at 2f1-f2 or 2f2-f1");
    const double each = std::pow(10.0, -12.0 / 20.0);
    const float peak = peakOf(two);
    check(peak > 1.9 * each && peak <= 2.0 * each + 1e-4, "two-tone: the sum peaks at twice one tone (+6 dB)");

    // The int16 path carries the same two tones.
    tone.reset();
    auto twoInt = runInt16(tone);
    check(std::fabs(dbOf(amplitudeAt(twoInt, 700.0)) + 12.0) < 0.1
              && std::fabs(dbOf(amplitudeAt(twoInt, 1900.0)) + 12.0) < 0.1,
          "two-tone: int16 path, both tones at -12 dBFS");

    // A frequency set afterwards is one tone again: the second is gone.
    tone.setFrequencyHz(1000.0f);
    tone.reset();
    auto back = runFloat(tone);
    check(tone.secondFrequencyHz() == 0.0f, "setFrequencyHz clears the second frequency");
    check(dbOf(amplitudeAt(back, 1900.0)) < -80.0 && std::fabs(dbOf(amplitudeAt(back, 1000.0)) + 12.0) < 0.1,
          "setFrequencyHz: one tone at 1000 Hz, nothing at 1900 Hz");

    // Disabled: the input passes untouched.
    tone.setEnabled(false);
    std::vector<float> in(size_t(kFrames) * 2, 0.25f);
    tone.process(in.data(), kFrames, 2);
    check(in.front() == 0.25f && in.back() == 0.25f, "disabled: input unchanged");

    std::printf(g_failures ? "\n%d check(s) FAILED\n" : "\nAll checks passed\n", g_failures);
    return g_failures ? 1 : 0;
}

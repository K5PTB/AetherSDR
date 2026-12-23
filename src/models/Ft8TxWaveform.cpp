// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxWaveform.h"

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

// lib/ft2/gfsk_pulse.f90
double gfskPulse(double b, double t)
{
    const double c = kTwoPi / 2.0 * std::sqrt(2.0 / std::log(2.0));
    return 0.5 * (std::erf(c * b * (t + 0.5)) - std::erf(c * b * (t - 0.5)));
}

double symbolSeconds(Ft8Mode mode)
{
    return mode == Ft8Mode::Ft8 ? 0.16 : 0.048;
}

// 3 * nsps frequency-smoothing pulse (gen_ft8wave.f90:20-24, gen_ft4wave.f90:17-21).
std::vector<double> makePulse(int nsps, double bt)
{
    std::vector<double> pulse(3 * nsps);
    for (int i = 1; i <= 3 * nsps; ++i) {
        const double tt = (i - 1.5 * nsps) / double(nsps);
        pulse[i - 1] = gfskPulse(bt, tt);
    }
    return pulse;
}

} // namespace

int ft8TxToneCount(Ft8Mode mode)
{
    return mode == Ft8Mode::Ft8 ? kFt8TxFt8Tones : kFt8TxFt4Tones;
}

double ft8TxDurationSeconds(Ft8Mode mode)
{
    return mode == Ft8Mode::Ft8 ? 79 * 0.16 : 105 * 0.048;
}

int ft8TxSamplesPerSymbol(Ft8Mode mode, double sampleRate)
{
    if (!(sampleRate > 0.0)) return 0;
    return int(std::lround(sampleRate * symbolSeconds(mode)));
}

int ft8TxSampleCount(Ft8Mode mode, double sampleRate)
{
    const int nsps = ft8TxSamplesPerSymbol(mode, sampleRate);
    return nsps * (mode == Ft8Mode::Ft8 ? 79 : 105);
}

std::vector<float> ft8TxWaveform(Ft8Mode mode, const std::vector<int>& tones,
                                 double sampleRate, double f0Hz)
{
    const int nsym = ft8TxToneCount(mode);
    const int nsps = ft8TxSamplesPerSymbol(mode, sampleRate);
    const int maxTone = mode == Ft8Mode::Ft8 ? 7 : 3;
    if (nsps <= 0 || int(tones.size()) != nsym || !std::isfinite(f0Hz)) return {};
    for (int t : tones)
        if (t < 0 || t > maxTone) return {};

    const bool ft8 = mode == Ft8Mode::Ft8;
    const std::vector<double> pulse = makePulse(nsps, ft8 ? 2.0 : 1.0);

    // Smoothed frequency waveform, (nsym + 2) * nsps samples, hmod = 1
    // (gen_ft8wave.f90:30-43, gen_ft4wave.f90:23-30).
    const double dphiPeak = kTwoPi / double(nsps);
    std::vector<double> dphi(size_t(nsym + 2) * nsps, 0.0);
    for (int j = 0; j < nsym; ++j) {
        const int ib = j * nsps;
        for (int i = 0; i < 3 * nsps; ++i)
            dphi[ib + i] += dphiPeak * pulse[i] * tones[j];
    }
    if (ft8) {
        // Dummy symbols before and after, carrying the first / last tone.
        for (int i = 0; i < 2 * nsps; ++i)
            dphi[i] += dphiPeak * tones[0] * pulse[nsps + i];
        for (int i = 0; i < 2 * nsps; ++i)
            dphi[size_t(nsym) * nsps + i] += dphiPeak * tones[nsym - 1] * pulse[i];
    }

    // Audio: shift up by f0 and integrate the phase. FT8 drops the leading
    // dummy symbol (j starts at nsps); FT4 keeps all (nsym + 2) symbols.
    const double dt = 1.0 / sampleRate;
    const int first = ft8 ? nsps : 0;
    const int count = ft8 ? nsym * nsps : (nsym + 2) * nsps;
    std::vector<float> wave(count);
    double phi = 0.0;
    for (int k = 0; k < count; ++k) {
        wave[k] = float(std::sin(phi));
        phi = std::fmod(phi + dphi[first + k] + kTwoPi * f0Hz * dt, kTwoPi);
    }

    // Envelope. FT8: nramp = nint(nsps / 8) samples at each end. FT4: the whole
    // first and last symbol.
    const int nramp = ft8 ? int(std::lround(nsps / 8.0)) : nsps;
    const int k1 = count - nramp;
    for (int i = 0; i < nramp; ++i) {
        const double up = (1.0 - std::cos(kTwoPi * i / (2.0 * nramp))) / 2.0;
        const double down = (1.0 + std::cos(kTwoPi * i / (2.0 * nramp))) / 2.0;
        wave[i] = float(wave[i] * up);
        wave[k1 + i] = float(wave[k1 + i] * down);
    }
    return wave;
}

std::vector<float> ft8FoxWaveform(const std::vector<std::vector<int>>& signalTones, double sampleRate, double f0Hz)
{
    if (signalTones.empty() || signalTones.size() > size_t(kFt8FoxMaxSignals)) return {};
    std::vector<float> sum;
    double f0 = f0Hz;
    for (const std::vector<int>& tones : signalTones) {
        const std::vector<float> one = ft8TxWaveform(Ft8Mode::Ft8, tones, sampleRate, f0);
        if (one.empty()) return {};
        sum.resize(one.size());
        for (size_t i = 0; i < one.size(); ++i) sum[i] += one[i];
        f0 += kFt8FoxSpacingHz;
    }
    float peak = 0;
    for (float v : sum) peak = std::max(peak, std::abs(v));
    if (peak > 0) {
        for (float& v : sum) v /= peak;
    }
    return sum;
}

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxWaveform.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace AetherSDR::Ft8FoxWaveform {

namespace {

using Cx = std::complex<double>;

// Decimation in time for n = r * m, r in {5, 3, 2}: the r interleaved sub-transforms of length m, then the
// radix-r butterflies with the twiddles of the whole length. `tw` is e^{-2 pi i k / N} (conjugated for the inverse),
// `step` = N / n.
void fftRec(const Cx* in, Cx* out, int n, int stride, const std::vector<Cx>& tw, int step)
{
    if (n == 1) {
        out[0] = in[0];
        return;
    }
    const int r = n % 5 == 0 ? 5 : (n % 3 == 0 ? 3 : 2);
    const int m = n / r;
    for (int q = 0; q < r; ++q) fftRec(in + q * stride, out + q * m, m, stride * r, tw, step * r);
    const int total = int(tw.size());
    Cx tmp[5];
    for (int k = 0; k < m; ++k) {
        for (int q = 0; q < r; ++q) tmp[q] = out[k + q * m] * tw[size_t((long long)q * k * step % total)];
        for (int p = 0; p < r; ++p) {
            Cx sum = tmp[0];
            for (int q = 1; q < r; ++q) sum += tmp[q] * tw[size_t((long long)p * q * m * step % total)];
            out[k + p * m] = sum;
        }
    }
}

} // namespace

std::vector<Cx> dft(const std::vector<Cx>& x, bool inverse)
{
    const int n = int(x.size());
    std::vector<Cx> out(static_cast<size_t>(std::max(n, 0)));
    if (n <= 0) return out;
    int rest = n;
    for (int p : {2, 3, 5})
        while (rest % p == 0) rest /= p;
    if (rest != 1) return {};
    std::vector<Cx> tw(static_cast<size_t>(n));
    const double w = 2.0 * std::numbers::pi / double(n);
    for (int k = 0; k < n; ++k) tw[size_t(k)] = std::polar(1.0, (inverse ? w : -w) * double(k));
    fftRec(x.data(), out.data(), n, 1, tw, 1);
    return out;
}

std::vector<float> wave48k(const std::vector<std::vector<int>>& tones, int nfreq)
{
    const int nslots = int(tones.size());
    if (nslots < 1 || nslots > kMaxSlots || nfreq < 50 || nfreq > 3000) return {};
    for (const auto& t : tones) {
        if (int(t.size()) != kSymbols) return {};
        for (int v : t)
            if (v < 0 || v > 7) return {};
    }

    // foxgen.f90:46-67. phi is double; xphi=phi is a REAL: the sine of the single-precision phase, summed in single.
    std::vector<float> wave(size_t(kSamples48), 0.0f);
    const double dt = 1.0 / 48000.0;
    const double twopi = 8.0 * std::atan(1.0);
    for (int n = 0; n < nslots; ++n) {
        const double f0 = double(nfreq) + kSlotSpacingHz * double(n);
        double phi = 0.0;
        size_t k = 0;
        for (int j = 0; j < kSymbols; ++j) {
            const double f = f0 + kToneSpacingHz * double(tones[size_t(n)][size_t(j)]);
            const double dphi = twopi * f * dt;
            for (int ii = 0; ii < kSps48; ++ii) {
                phi += dphi;
                wave[k] += std::sin(float(phi));
                ++k;
            }
        }
    }
    float peak1 = 0.0f;
    for (float v : wave) peak1 = std::max(peak1, std::fabs(v));
    if (peak1 <= 0.0f) return {};
    for (float& v : wave) v /= peak1;

    // foxfilt.f90, width = 50.0
    const double width = 50.0;
    const double df = 48000.0 / double(kFftSize);
    const double fa = double(nfreq) - 0.5 * kToneSpacingHz;
    const double fb = double(nfreq) + 7.5 * kToneSpacingHz + double(nslots - 1) * kSlotSpacingHz;
    const int ia2 = int(std::lround(fa / df));
    const int ib1 = int(std::lround(fb / df));
    const int ia1 = std::max(1, int(std::lround(double(ia2) - width / df)));
    const int ib2 = std::min(kFftSize / 2 - 1, int(std::lround(double(ib1) + width / df)));

    std::vector<Cx> x(size_t(kFftSize), Cx(0.0, 0.0));
    for (int i = 0; i < kSamples48; ++i) x[size_t(i)] = Cx(double(wave[size_t(i)]), 0.0);
    std::vector<Cx> spec = dft(x, false);
    std::vector<Cx> filt(size_t(kFftSize), Cx(0.0, 0.0));
    const double pi = 4.0 * std::atan(1.0);
    for (int i = ia1; i <= ib2; ++i) {
        double fil = 1.0;
        if (i <= ia2) fil = (1.0 + std::cos(pi * df * double(i - ia2) / width)) / 2.0;
        // The Fortran's second loop (ib1..ib2) overwrites a bin that both loops reach only when the bands touch.
        if (i >= ib1) fil = (1.0 + std::cos(pi * df * double(i - ib1) / width)) / 2.0;
        const Cx v = spec[size_t(i)] * fil;
        filt[size_t(i)] = v;
        filt[size_t(kFftSize - i)] = std::conj(v);
    }
    const std::vector<Cx> back = dft(filt, true);
    std::vector<float> out(static_cast<size_t>(kSamples48));
    float peak3 = 0.0f;
    for (int i = 0; i < kSamples48; ++i) {
        out[size_t(i)] = float(back[size_t(i)].real() / double(kFftSize));
        peak3 = std::max(peak3, std::fabs(out[size_t(i)]));
    }
    if (peak3 <= 0.0f) return {};
    for (float& v : out) v /= peak3;
    return out;
}

std::vector<float> wave24k(const std::vector<std::vector<int>>& tones, int nfreq)
{
    const std::vector<float> w = wave48k(tones, nfreq);
    std::vector<float> out;
    out.reserve(w.size() / 2);
    for (size_t i = 0; i < w.size(); i += 2) out.push_back(w[i]);
    return out;
}

} // namespace AetherSDR::Ft8FoxWaveform

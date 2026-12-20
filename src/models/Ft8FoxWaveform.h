// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 15, transmit: the Fox's multi-signal waveform. A port of WSJT-X 3.0.2's
// lib/ft8/foxgen.f90 and lib/ft8/foxfilt.f90 (called from MainWindow::foxTxSequencer, mainwindow.cpp:14917-14929).
// Pure: no Qt objects, no state, nothing here touches a radio or an audio device.
//
// A Fox sends up to five FT8 signals at once, signal n (1-based) with tone 0 at nfreq + 60 * (n - 1) Hz. foxgen
// makes them at 48 kHz as plain continuous-phase FSK (no Gaussian pulse, no ramp: sin(phase) at the tone
// frequency, accumulated in single precision as the Fortran does), sums them, scales the sum to a peak of 1,
// filters it (a 614400-point FFT, pass band from nfreq - 3.125 Hz to nfreq + 46.875 Hz + 60 Hz per further signal,
// raised-cosine edges 50 Hz wide, everything outside zeroed), and scales it to a peak of 1 again. A single
// unit-amplitude signal also peaks at 1, so the Fox's sum never exceeds the level of one ordinary FT8 signal.
//
// SuperFox (foxgen's bSuperFox branch) is not ported: it is out of this tool.

#include <complex>
#include <vector>

namespace AetherSDR::Ft8FoxWaveform {

constexpr int kMaxSlots = 5;            // foxcom's cmsg(5)
constexpr int kSymbols = 79;            // NN
constexpr int kSps48 = 4 * 1920;        // NSPS: samples per symbol at 48 kHz
constexpr int kSamples48 = kSymbols * kSps48;   // 606720 = NWAVE of foxfilt
constexpr int kFftSize = 614400;        // NFFT
constexpr double kSlotSpacingHz = 60.0; // fstep
constexpr double kToneSpacingHz = 6.25; // dfreq

// foxgen's output at 48 kHz, kSamples48 samples, peak exactly 1 (before any level). `tones` holds one list of 79
// channel tones (0..7) per signal, 1 to 5 of them. Empty when the input is not usable (no signals, more than five,
// a list that is not 79 long, a tone outside 0..7, nfreq outside 50..3000).
std::vector<float> wave48k(const std::vector<std::vector<int>>& tones, int nfreq);

// The same at 24 kHz (every second sample): the filter leaves nothing above nfreq + 60 * (slots - 1) + 100 Hz, so
// nothing aliases. kSamples48 / 2 samples. This is what the transmit audio path plays.
std::vector<float> wave24k(const std::vector<std::vector<int>>& tones, int nfreq);

// A complex DFT of any length whose prime factors are 2, 3 and 5 (the FFT foxfilt needs, 614400 = 2^13 * 3 * 5^2).
// Exposed for the test. `inverse` uses e^{+i...}; neither direction scales.
std::vector<std::complex<double>> dft(const std::vector<std::complex<double>>& x, bool inverse);

} // namespace AetherSDR::Ft8FoxWaveform

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the FT8 / FT4 audio waveform
// for a list of channel tones. A port of WSJT-X 3.0.2's lib/ft8/gen_ft8wave.f90
// and lib/ft4/gen_ft4wave.f90 (with lib/ft2/gfsk_pulse.f90). Pure: no Qt
// objects, no state, nothing here touches a radio or an audio device.
//
// GFSK with a Gaussian-smoothed frequency pulse (BT 2.0 for FT8, 1.0 for FT4),
// one pulse spanning three symbols. Tone n sits n * (fs / nsps) Hz above f0
// (6.25 Hz for FT8, 20.833 Hz for FT4 at any rate that divides into whole
// samples per symbol).
//
// FT8: 79 tones, 0.16 s each, 12.64 s. The first and last nramp = nsps / 8
//   samples carry WSJT-X's raised-cosine ramp.
// FT4: 103 tones (the sync and data symbols; ft4code also prints the two R
//   ramp symbols at either end, which are NOT tones). The wave is 105 symbols,
//   5.04 s: gen_ft4wave runs the phase over (nsym + 2) symbols and ramps the
//   whole first and the whole last symbol.

#include "Ft8Mode.h"

#include <vector>

namespace AetherSDR {

constexpr int kFt8TxFt8Tones = 79;
constexpr int kFt8TxFt4Tones = 103;

// Tones in a transmission (79 or 103).
int ft8TxToneCount(Ft8Mode mode);

// Audio duration in seconds: 12.64 (FT8) or 5.04 (FT4).
double ft8TxDurationSeconds(Ft8Mode mode);

// Samples per symbol at sampleRate (0.16 s or 0.048 s), rounded to whole
// samples; 0 when sampleRate is not positive.
int ft8TxSamplesPerSymbol(Ft8Mode mode, double sampleRate);

// Samples in the transmission at sampleRate: 79 * nsps (FT8), 105 * nsps (FT4).
int ft8TxSampleCount(Ft8Mode mode, double sampleRate);

// The waveform: unit-amplitude float samples at sampleRate, tone 0 at f0Hz.
// Empty when tones.size() does not match the mode, a tone is outside 0..7
// (FT8) or 0..3 (FT4), or sampleRate / f0Hz is not usable.
std::vector<float> ft8TxWaveform(Ft8Mode mode, const std::vector<int>& tones,
                                 double sampleRate, double f0Hz);

// A Fox's over: 1 to 5 FT8 signals at once, 60 Hz apart from f0Hz up (foxgen.f90), together no louder than one: the sum
// is scaled to a peak of 1. foxgen makes its signals with plain FSK and filters the sum; these are the ordinary ones,
// which need no filter. Empty like ft8TxWaveform.
constexpr int kFt8FoxMaxSignals = 5;
constexpr double kFt8FoxSpacingHz = 60.0;
std::vector<float> ft8FoxWaveform(const std::vector<std::vector<int>>& signalTones, double sampleRate, double f0Hz);

} // namespace AetherSDR

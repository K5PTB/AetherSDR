// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once

#include "GeneratedTxSource.h"
#include "models/Ft8TxWaveform.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace AetherSDR {

// FT8 / FT4 transmit audio, made one sample at a time for AudioEngine's paced
// pump (GeneratedTxSource), in the WsprBeacon pattern: the control thread
// prepares the channel tones, the audio thread consumes them without locks or
// allocation. The samples are WSJT-X's (lib/ft8/gen_ft8wave.f90,
// lib/ft4/gen_ft4wave.f90): the GFSK frequency pulse summed over the three
// symbols that overlap each sample, the phase integrated at f0 + tone spacing,
// and the raised-cosine ramp at each end. models/Ft8TxWaveform's ft8TxWaveform()
// makes the same samples in one go; tests/ft8_tx_generator_test holds the two to
// each other, sample for sample, so the on-the-fly arithmetic cannot drift from
// the reference.
//
// Tone 0 is f0 (WSJT-X's Tx audio offset). After the message the source holds
// silence until stop(), so an external DAX source cannot leak into the queued
// unkey. A tune carrier (startTune) is a constant tone at f0 until stop().
class Ft8TxGenerator : public GeneratedTxSource {
public:
    static constexpr int kSampleRate = 24000;
    static constexpr int kMaxTones = kFt8TxFt4Tones;

    // Control thread. Builds the two pulse tables for sampleRate (24 kHz in the
    // engine; anything else is accepted for tests).
    void prepare(double sampleRate);

    // Control thread. `tones` has ft8TxToneCount(mode) entries, each 0..7 (FT8)
    // or 0..3 (FT4); anything else is refused (returns false, nothing starts).
    // `preRollFrames` of silence precede the message. `messageSkipFrames` starts
    // that far into it for a missed slot boundary, truncating the head as
    // WSJT-X does (Modulator.cpp:102, m_ic = (mstr - delay_ms) * m_frameRate /
    // 1000); it is clamped one frame short of the end so a nonsense skip cannot
    // start an already-complete transmission.
    bool start(Ft8TxMode mode, const std::vector<int>& tones, double f0Hz, float levelDb,
               int preRollFrames, int messageSkipFrames = 0);
    // A constant tone at f0Hz after preRollFrames of silence; never completes.
    void startTune(double f0Hz, float levelDb, int preRollFrames);
    // A Fox over (item 15): a waveform made ahead of the over (Ft8FoxWaveform::wave24k, peak 1, so it plays at the
    // peak level one ordinary signal has at `levelDb`). `count` samples at 24 kHz, at most kMaxWaveSamples (an FT8
    // over); the audio thread plays them as they are. The samples are copied into one of three buffers taken in
    // turn, so a buffer is never written while the audio thread plays it (an over lasts 12.64 s, a start happens
    // at most every 15 s). `messageSkipFrames` starts that far into it, as start() does. False (nothing starts)
    // for another rate, a count that is not 1 .. kMaxWaveSamples, or a sample that is not finite.
    bool startWave(const float* samples, int count, float levelDb, int preRollFrames, int messageSkipFrames = 0);
    static constexpr int kMaxWaveSamples = 79 * 3840;     // 12.64 s at 24 kHz

    void stop() noexcept override;
    uint64_t generation() const noexcept override { return m_version.load(std::memory_order_acquire); }
    void stopIfCurrent(uint64_t generation) noexcept
    {
        if (generation != 0 && generation == m_version.load(std::memory_order_acquire)) { stop(); }
    }
    bool isActive() const noexcept override;
    // The message has been emitted (never true for a tune carrier).
    bool isComplete() const noexcept override;
    int sampleRate() const noexcept override { return m_sampleRate; }
    // The lag a frame survives before the pump gives up on it, and how much a
    // catch-up tick may emit: one second and half a symbol for FT8 (the decoder
    // starts a slot up to 1 s late, Ft8ModeInfo::lateStartMs), halved for FT4.
    int64_t maxRecoverableLagFrames() const noexcept override;
    int maxCatchUpFrames() const noexcept override;

    // Frames of the message emitted so far, counting the skipped head: how far
    // through the over the audio has got. Relaxed; for status only.
    int64_t messageFramesDone() const noexcept { return m_framesDone.load(std::memory_order_relaxed); }
    // Frames in a whole message at the prepared rate for `mode`.
    int64_t messageFrames(Ft8TxMode mode) const noexcept;

    void process(float* interleaved, int frames, int channels) noexcept override;

private:
    struct Table {
        int nsps = 0;
        int nramp = 0;
        int count = 0;                  // samples in the message
        std::vector<double> pulse;      // 3 * nsps
    };
    const Table& table(Ft8TxMode mode) const noexcept
    {
        return mode == Ft8TxMode::Ft8 ? m_ft8 : m_ft4;
    }
    void beginPendingTransmission() noexcept;
    bool beginProcess() noexcept;
    float nextFrameSample() noexcept;
    // The frequency deviation, radians per sample, of message sample k: the
    // pulse of each of the three overlapping symbols weighted by its tone.
    static double deviation(const Table& t, bool ft8, int nsym, const int8_t* tones, int64_t k) noexcept;

    int m_sampleRate{kSampleRate};
    Table m_ft8;
    Table m_ft4;

    // Written by the control thread, read by the audio thread after the version
    // changes.
    std::array<std::atomic<int8_t>, kMaxTones> m_pendingTones{};
    std::atomic<int> m_pendingMode{0};
    std::atomic<bool> m_pendingTune{false};
    std::atomic<double> m_pendingF0Hz{1500.0};
    std::atomic<float> m_pendingLevelDb{-20.0f};
    std::atomic<int> m_pendingPreRollFrames{0};
    std::atomic<int> m_pendingSkipFrames{0};
    std::atomic<bool> m_pendingWave{false};
    std::atomic<int> m_pendingWaveIndex{0};
    std::atomic<int> m_pendingWaveCount{0};
    std::array<std::unique_ptr<float[]>, 3> m_waveBuffers;   // allocated by the control thread, before any start
    unsigned m_waveTurn{0};
    std::atomic<uint64_t> m_version{0};
    std::atomic<bool> m_active{false};
    std::atomic<bool> m_complete{false};
    std::atomic<int64_t> m_framesDone{0};
    std::atomic<int64_t> m_lagFrames{kSampleRate};
    std::atomic<int> m_catchUpFrames{kSampleRate / 100};

    // Audio thread only.
    const float* m_wave{nullptr};   // a Fox over's samples, when m_waveCount > 0
    int m_waveCount{0};
    uint64_t m_cachedVersion{0};
    Ft8TxMode m_mode{Ft8TxMode::Ft8};
    bool m_tune{false};
    std::array<int8_t, kMaxTones> m_tones{};
    double m_f0Hz{1500.0};
    double m_amplitude{0.1};
    double m_phase{0.0};
    double m_phasePerSample{0.0};   // 2 * pi * f0 / sampleRate
    int m_preRollRemaining{0};
    int64_t m_k{0};                 // next message sample
};

} // namespace AetherSDR

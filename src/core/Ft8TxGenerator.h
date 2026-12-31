// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once

#include "GeneratedTxSource.h"
#include "models/Ft8Mode.h"

#include <array>
#include <atomic>
#include <cstdint>
#include <memory>
#include <vector>

namespace AetherSDR {

// FT8/FT4 transmit audio for AudioEngine's paced pump: plays one over's waveform (Ft8TxWaveform) after a
// silent lead-in, or a tune carrier. The control thread starts it; the pump's thread reads it without locks
// or allocation.
//
// After the message it holds silence until stop(), so that no other audio reaches the radio before the unkey.
class Ft8TxGenerator final : public GeneratedTxSource {
public:
    static constexpr int kSampleRate = 24000;
    static constexpr int kMaxFrames = 79 * 3840;   // 12.64 s, an FT8 message

    Ft8TxGenerator();

    // Control thread. Plays `waveform` (kSampleRate, peak 1) at levelDb below full scale, after preRollFrames of
    // silence. skipFrames starts that far into it for a late start, dropping the head as WSJT-X does
    // (Modulator.cpp:102). False, and nothing starts, for an empty, too long or non-finite waveform.
    bool start(Ft8Mode mode, const std::vector<float>& waveform, float levelDb, int preRollFrames,
               int skipFrames = 0);
    // A steady tone at f0Hz; it never completes.
    void startTune(double f0Hz, float levelDb, int preRollFrames);

    void stop() noexcept override;
    // Every start has its own number, so an old over's cleanup can't stop the over that replaced it.
    uint64_t generation() const noexcept { return m_version.load(std::memory_order_acquire); }
    void stopIfCurrent(uint64_t generation) noexcept
    {
        if (generation != 0 && generation == m_version.load(std::memory_order_acquire)) { stop(); }
    }
    bool isActive() const noexcept override { return m_active.load(std::memory_order_acquire); }
    // The current over's message has been played out. By its number, so an over ending as the next one starts
    // can't end that one too.
    bool isComplete() const noexcept { return isActive() && m_completed.load(std::memory_order_acquire) == generation(); }
    // How far the audio has got, the skipped head included. For the status line.
    int framesDone() const noexcept { return m_framesDone.load(std::memory_order_relaxed); }
    int messageFrames() const noexcept { return m_pendingFrames.load(std::memory_order_relaxed); }

    int sampleRate() const noexcept override { return kSampleRate; }
    // The pump gives an over up when it is 1 s behind (FT4: 0.5 s), and catches up by half a symbol at a time.
    int64_t maxRecoverableLagFrames() const noexcept override { return m_lagFrames.load(std::memory_order_relaxed); }
    int maxCatchUpFrames() const noexcept override { return m_catchUpFrames.load(std::memory_order_relaxed); }

    void process(float* interleaved, int frames, int channels) noexcept override;

private:
    void begin(int buffer, int frames, int skip, double f0Hz, float levelDb, int preRollFrames, bool ft4) noexcept;
    void takePending() noexcept;
    float nextSample() noexcept;

    // The buffers are filled in turn, so the one being played is never written: a start would have to come round
    // to it within one process() call.
    std::array<std::unique_ptr<float[]>, 3> m_buffers;
    unsigned m_turn{0};

    // Written by the control thread, read by the pump's when the version has changed.
    std::atomic<int> m_pendingBuffer{-1};       // -1: a tune carrier
    std::atomic<int> m_pendingFrames{0};
    std::atomic<int> m_pendingSkip{0};
    std::atomic<int> m_pendingPreRoll{0};
    std::atomic<double> m_pendingF0Hz{1500.0};
    std::atomic<float> m_pendingLevelDb{-60.0f};
    std::atomic<uint64_t> m_version{0};
    std::atomic<bool> m_active{false};
    std::atomic<uint64_t> m_completed{0};       // the version whose message has been played out
    std::atomic<int> m_framesDone{0};
    std::atomic<int64_t> m_lagFrames{kSampleRate};
    std::atomic<int> m_catchUpFrames{kSampleRate / 100};

    // The pump's thread only.
    uint64_t m_playing{0};
    const float* m_wave{nullptr};               // null: a tune carrier
    int m_frames{0};
    int m_next{0};
    int m_preRoll{0};
    double m_amplitude{0.0};
    double m_phase{0.0};
    double m_phaseStep{0.0};
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxGenerator.h"

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {
constexpr double kTwoPi = 6.283185307179586476925286766559;
}

Ft8TxGenerator::Ft8TxGenerator()
{
    for (auto& buffer : m_buffers) { buffer = std::make_unique<float[]>(size_t(kMaxFrames)); }
}

void Ft8TxGenerator::begin(int buffer, int frames, int skip, double f0Hz, float levelDb, int preRollFrames,
                           bool ft4) noexcept
{
    m_pendingBuffer.store(buffer, std::memory_order_relaxed);
    m_pendingFrames.store(frames, std::memory_order_relaxed);
    m_pendingSkip.store(skip, std::memory_order_relaxed);
    m_pendingPreRoll.store(std::max(0, preRollFrames), std::memory_order_relaxed);
    m_pendingF0Hz.store(f0Hz, std::memory_order_relaxed);
    m_pendingLevelDb.store(std::clamp(levelDb, -60.0f, 0.0f), std::memory_order_relaxed);
    m_lagFrames.store(ft4 ? kSampleRate / 2 : kSampleRate, std::memory_order_relaxed);
    m_catchUpFrames.store(buffer < 0 ? kSampleRate / 100 : ft4 ? 576 : 1920, std::memory_order_relaxed);
    m_framesDone.store(skip, std::memory_order_relaxed);
    m_version.fetch_add(1, std::memory_order_release);
    m_active.store(true, std::memory_order_release);
}

bool Ft8TxGenerator::start(Ft8Mode mode, const std::vector<float>& waveform, float levelDb, int preRollFrames,
                           int skipFrames)
{
    const int frames = int(std::min<size_t>(waveform.size(), size_t(kMaxFrames) + 1));
    if (frames < 1 || frames > kMaxFrames || !std::isfinite(levelDb)
        || !std::all_of(waveform.begin(), waveform.end(), [](float v) { return std::isfinite(v); })) {
        return false;
    }
    m_active.store(false, std::memory_order_release);
    const int buffer = int(m_turn++ % m_buffers.size());
    std::copy(waveform.begin(), waveform.end(), m_buffers[size_t(buffer)].get());
    begin(buffer, frames, std::clamp(skipFrames, 0, frames - 1), 0.0, levelDb, preRollFrames, mode == Ft8Mode::Ft4);
    return true;
}

void Ft8TxGenerator::startTune(double f0Hz, float levelDb, int preRollFrames)
{
    m_active.store(false, std::memory_order_release);
    begin(-1, 0, 0, std::isfinite(f0Hz) ? f0Hz : 1500.0, std::isfinite(levelDb) ? levelDb : -60.0f, preRollFrames, false);
}

void Ft8TxGenerator::stop() noexcept
{
    m_active.store(false, std::memory_order_release);
}

void Ft8TxGenerator::takePending() noexcept
{
    m_playing = m_version.load(std::memory_order_acquire);
    const int buffer = m_pendingBuffer.load(std::memory_order_relaxed);
    m_wave = buffer < 0 ? nullptr : m_buffers[size_t(buffer)].get();
    m_frames = m_pendingFrames.load(std::memory_order_relaxed);
    m_next = m_pendingSkip.load(std::memory_order_relaxed);
    m_preRoll = m_pendingPreRoll.load(std::memory_order_relaxed);
    m_amplitude = std::pow(10.0, double(m_pendingLevelDb.load(std::memory_order_relaxed)) / 20.0);
    m_phase = 0.0;
    m_phaseStep = kTwoPi * m_pendingF0Hz.load(std::memory_order_relaxed) / kSampleRate;
}

float Ft8TxGenerator::nextSample() noexcept
{
    if (m_preRoll > 0) {
        --m_preRoll;
        return 0.0f;
    }
    if (m_wave == nullptr) {
        const float sample = float(std::sin(m_phase) * m_amplitude);
        m_phase = std::fmod(m_phase + m_phaseStep, kTwoPi);
        return sample;
    }
    if (m_next >= m_frames) { return 0.0f; }
    return float(double(m_wave[m_next++]) * m_amplitude);
}

void Ft8TxGenerator::process(float* interleaved, int frames, int channels) noexcept
{
    if (interleaved == nullptr || frames <= 0 || channels < 1 || channels > 2 || !isActive()) { return; }
    if (m_version.load(std::memory_order_acquire) != m_playing) { takePending(); }
    for (int frame = 0; frame < frames; ++frame) {
        const float sample = nextSample();
        for (int channel = 0; channel < channels; ++channel) { interleaved[frame * channels + channel] = sample; }
    }
    if (m_wave != nullptr) {
        m_framesDone.store(m_next, std::memory_order_relaxed);
        if (m_next >= m_frames) { m_completed.store(m_playing, std::memory_order_release); }
    }
}

} // namespace AetherSDR

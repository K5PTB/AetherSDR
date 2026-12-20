// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxGenerator.h"

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {

constexpr double kTwoPi = 6.283185307179586476925286766559;

// A frame is never more than one over of samples; this only bounds the loop that
// brings the phase up to a late start's first sample.
constexpr int64_t kMaxSkipFrames = 1 << 24;

} // namespace

void Ft8TxGenerator::prepare(double sampleRate)
{
    const double rate = sampleRate > 0.0 ? sampleRate : double(kSampleRate);
    m_sampleRate = int(std::lround(rate));
    for (const Ft8TxMode mode : {Ft8TxMode::Ft8, Ft8TxMode::Ft4}) {
        Table t;
        t.nsps = ft8TxSamplesPerSymbol(mode, m_sampleRate);
        t.nramp = ft8TxRampSamples(mode, m_sampleRate);
        t.count = mode == Ft8TxMode::Ft8 ? kFt8TxFt8Tones * t.nsps : (kFt8TxFt4Tones + 2) * t.nsps;
        t.pulse = ft8TxPulse(mode, m_sampleRate);
        (mode == Ft8TxMode::Ft8 ? m_ft8 : m_ft4) = std::move(t);
    }
}

int64_t Ft8TxGenerator::messageFrames(Ft8TxMode mode) const noexcept
{
    return table(mode).count;
}

bool Ft8TxGenerator::start(Ft8TxMode mode, const std::vector<int>& tones, double f0Hz,
                           float levelDb, int preRollFrames, int messageSkipFrames)
{
    const Table& t = table(mode);
    const int maxTone = mode == Ft8TxMode::Ft8 ? 7 : 3;
    if (t.nsps <= 0 || int(tones.size()) != ft8TxToneCount(mode) || !std::isfinite(f0Hz)) {
        return false;
    }
    for (const int tone : tones) {
        if (tone < 0 || tone > maxTone) { return false; }
    }
    m_active.store(false, std::memory_order_release);
    for (size_t i = 0; i < tones.size(); ++i) {
        m_pendingTones[i].store(static_cast<int8_t>(tones[i]), std::memory_order_relaxed);
    }
    m_pendingMode.store(mode == Ft8TxMode::Ft8 ? 0 : 1, std::memory_order_relaxed);
    m_pendingTune.store(false, std::memory_order_relaxed);
    m_pendingWave.store(false, std::memory_order_relaxed);
    m_pendingF0Hz.store(std::clamp(f0Hz, 200.0, 4000.0), std::memory_order_relaxed);
    m_pendingLevelDb.store(std::clamp(levelDb, -60.0f, 0.0f), std::memory_order_relaxed);
    m_pendingPreRollFrames.store(std::max(0, preRollFrames), std::memory_order_relaxed);
    m_pendingSkipFrames.store(
        static_cast<int>(std::clamp<int64_t>(messageSkipFrames, 0, t.count - 1)),
        std::memory_order_relaxed);
    const bool ft8 = mode == Ft8TxMode::Ft8;
    m_lagFrames.store(ft8 ? m_sampleRate : m_sampleRate / 2, std::memory_order_relaxed);
    m_catchUpFrames.store(t.nsps / 2, std::memory_order_relaxed);
    m_complete.store(false, std::memory_order_relaxed);
    m_framesDone.store(0, std::memory_order_relaxed);
    m_version.fetch_add(1, std::memory_order_release);
    m_active.store(true, std::memory_order_release);
    return true;
}

bool Ft8TxGenerator::startWave(const float* samples, int count, float levelDb, int preRollFrames,
                               int messageSkipFrames)
{
    if (samples == nullptr || count < 1 || count > kMaxWaveSamples || m_sampleRate != kSampleRate) {
        return false;
    }
    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(samples[i])) { return false; }
    }
    if (!m_waveBuffers[0]) {
        for (auto& b : m_waveBuffers) { b = std::make_unique<float[]>(size_t(kMaxWaveSamples)); }
    }
    m_active.store(false, std::memory_order_release);
    const int index = int(m_waveTurn++ % m_waveBuffers.size());
    std::copy(samples, samples + count, m_waveBuffers[size_t(index)].get());
    m_pendingWave.store(true, std::memory_order_relaxed);
    m_pendingWaveIndex.store(index, std::memory_order_relaxed);
    m_pendingWaveCount.store(count, std::memory_order_relaxed);
    m_pendingTune.store(false, std::memory_order_relaxed);
    m_pendingMode.store(0, std::memory_order_relaxed);
    m_pendingF0Hz.store(1500.0, std::memory_order_relaxed);
    m_pendingLevelDb.store(std::clamp(levelDb, -60.0f, 0.0f), std::memory_order_relaxed);
    m_pendingPreRollFrames.store(std::max(0, preRollFrames), std::memory_order_relaxed);
    m_pendingSkipFrames.store(std::clamp(messageSkipFrames, 0, count - 1), std::memory_order_relaxed);
    m_lagFrames.store(m_sampleRate, std::memory_order_relaxed);
    m_catchUpFrames.store(m_ft8.nsps / 2, std::memory_order_relaxed);
    m_complete.store(false, std::memory_order_relaxed);
    m_framesDone.store(0, std::memory_order_relaxed);
    m_version.fetch_add(1, std::memory_order_release);
    m_active.store(true, std::memory_order_release);
    return true;
}

void Ft8TxGenerator::startTune(double f0Hz, float levelDb, int preRollFrames)
{
    m_active.store(false, std::memory_order_release);
    m_pendingTune.store(true, std::memory_order_relaxed);
    m_pendingWave.store(false, std::memory_order_relaxed);
    m_pendingF0Hz.store(std::clamp(std::isfinite(f0Hz) ? f0Hz : 1500.0, 200.0, 4000.0),
                        std::memory_order_relaxed);
    m_pendingLevelDb.store(std::clamp(levelDb, -60.0f, 0.0f), std::memory_order_relaxed);
    m_pendingPreRollFrames.store(std::max(0, preRollFrames), std::memory_order_relaxed);
    m_pendingSkipFrames.store(0, std::memory_order_relaxed);
    m_lagFrames.store(m_sampleRate, std::memory_order_relaxed);
    m_catchUpFrames.store(m_sampleRate / 100, std::memory_order_relaxed);
    m_complete.store(false, std::memory_order_relaxed);
    m_framesDone.store(0, std::memory_order_relaxed);
    m_version.fetch_add(1, std::memory_order_release);
    m_active.store(true, std::memory_order_release);
}

void Ft8TxGenerator::stop() noexcept
{
    m_active.store(false, std::memory_order_release);
    m_complete.store(false, std::memory_order_relaxed);
    m_framesDone.store(0, std::memory_order_relaxed);
}

bool Ft8TxGenerator::isActive() const noexcept
{
    return m_active.load(std::memory_order_acquire);
}

bool Ft8TxGenerator::isComplete() const noexcept
{
    return m_complete.load(std::memory_order_acquire);
}

int64_t Ft8TxGenerator::maxRecoverableLagFrames() const noexcept
{
    return m_lagFrames.load(std::memory_order_relaxed);
}

int Ft8TxGenerator::maxCatchUpFrames() const noexcept
{
    return std::max(1, m_catchUpFrames.load(std::memory_order_relaxed));
}

// gen_ft8wave.f90:30-43 and gen_ft4wave.f90:23-30, for one sample. In the
// reference's array, symbol j's pulse starts at j * nsps and runs 3 * nsps
// samples; FT8 also carries a dummy symbol before the first tone and after the
// last (they take that tone), and drops the first symbol of the array from the
// audio, so audio sample k is array sample k + nsps. FT4 keeps the whole array
// and has no dummy symbols.
double Ft8TxGenerator::deviation(const Table& t, bool ft8, int nsym, const int8_t* tones,
                                 int64_t k) noexcept
{
    const int64_t m = k + (ft8 ? t.nsps : 0);
    const int64_t s = m / t.nsps;
    double sum = 0.0;
    for (int64_t j = s - 2; j <= s; ++j) {
        int tone;
        if (j >= 0 && j < nsym) { tone = tones[j]; }
        else if (ft8 && j == -1) { tone = tones[0]; }
        else if (ft8 && j == nsym) { tone = tones[nsym - 1]; }
        else { continue; }
        sum += double(tone) * t.pulse[size_t(m - j * t.nsps)];
    }
    return kTwoPi / double(t.nsps) * sum;
}

void Ft8TxGenerator::beginPendingTransmission() noexcept
{
    m_tune = m_pendingTune.load(std::memory_order_relaxed);
    m_mode = m_pendingMode.load(std::memory_order_relaxed) == 0 ? Ft8TxMode::Ft8 : Ft8TxMode::Ft4;
    for (size_t i = 0; i < m_tones.size(); ++i) {
        m_tones[i] = m_pendingTones[i].load(std::memory_order_relaxed);
    }
    m_f0Hz = m_pendingF0Hz.load(std::memory_order_relaxed);
    m_amplitude = std::pow(10.0, double(m_pendingLevelDb.load(std::memory_order_relaxed)) / 20.0);
    m_preRollRemaining = m_pendingPreRollFrames.load(std::memory_order_relaxed);
    m_phasePerSample = kTwoPi * m_f0Hz / double(m_sampleRate);
    m_phase = 0.0;
    m_k = 0;
    m_wave = nullptr;
    m_waveCount = 0;
    if (!m_tune && m_pendingWave.load(std::memory_order_relaxed)) {
        // A Fox over: the samples are played as they are, from the start the late start asks for.
        m_wave = m_waveBuffers[size_t(m_pendingWaveIndex.load(std::memory_order_relaxed))].get();
        m_waveCount = m_pendingWaveCount.load(std::memory_order_relaxed);
        m_k = std::clamp<int64_t>(m_pendingSkipFrames.load(std::memory_order_relaxed), 0, m_waveCount - 1);
        m_framesDone.store(m_k, std::memory_order_relaxed);
    } else if (!m_tune) {
        // A late start begins mid-message, so the phase must be what the whole
        // waveform has reached by then: the same recurrence as the reference.
        const Table& t = table(m_mode);
        const bool ft8 = m_mode == Ft8TxMode::Ft8;
        const int nsym = ft8TxToneCount(m_mode);
        const int64_t skip = std::clamp<int64_t>(
            m_pendingSkipFrames.load(std::memory_order_relaxed), 0,
            std::min<int64_t>(t.count - 1, kMaxSkipFrames));
        for (int64_t k = 0; k < skip; ++k) {
            m_phase = std::fmod(m_phase + deviation(t, ft8, nsym, m_tones.data(), k)
                                    + m_phasePerSample, kTwoPi);
        }
        m_k = skip;
        m_framesDone.store(skip, std::memory_order_relaxed);
    }
    m_complete.store(false, std::memory_order_release);
    m_cachedVersion = m_version.load(std::memory_order_acquire);
}

bool Ft8TxGenerator::beginProcess() noexcept
{
    if (!isActive()) {
        return false;
    }
    if (m_version.load(std::memory_order_acquire) != m_cachedVersion) {
        beginPendingTransmission();
    }
    return true;
}

float Ft8TxGenerator::nextFrameSample() noexcept
{
    if (m_preRollRemaining > 0) {
        --m_preRollRemaining;
        return 0.0f;
    }
    if (m_tune) {
        const float sample = static_cast<float>(std::sin(m_phase) * m_amplitude);
        m_phase += m_phasePerSample;
        if (m_phase >= kTwoPi) { m_phase -= kTwoPi; }
        return sample;
    }
    if (m_waveCount > 0) {
        if (m_k >= m_waveCount) {
            return 0.0f;
        }
        const float sample = static_cast<float>(double(m_wave[m_k]) * m_amplitude);
        ++m_k;
        if (m_k >= m_waveCount) {
            m_complete.store(true, std::memory_order_release);
        }
        return sample;
    }
    const Table& t = table(m_mode);
    if (m_k >= t.count) {
        return 0.0f;
    }
    const bool ft8 = m_mode == Ft8TxMode::Ft8;
    double sample = std::sin(m_phase);
    // The envelope: raised cosine up over the first nramp samples and down over
    // the last nramp (gen_ft8wave.f90:60-68, gen_ft4wave.f90:49-57).
    const int64_t down = t.count - t.nramp;
    if (m_k < t.nramp) {
        sample *= (1.0 - std::cos(kTwoPi * double(m_k) / (2.0 * t.nramp))) / 2.0;
    }
    if (m_k >= down) {
        sample *= (1.0 + std::cos(kTwoPi * double(m_k - down) / (2.0 * t.nramp))) / 2.0;
    }
    m_phase = std::fmod(m_phase + deviation(t, ft8, ft8TxToneCount(m_mode), m_tones.data(), m_k)
                            + m_phasePerSample, kTwoPi);
    ++m_k;
    if (m_k >= t.count) {
        m_complete.store(true, std::memory_order_release);
    }
    return static_cast<float>(sample * m_amplitude);
}

void Ft8TxGenerator::process(float* interleaved, int frames, int channels) noexcept
{
    if (interleaved == nullptr || frames <= 0 || channels < 1 || channels > 2
        || !beginProcess()) {
        return;
    }
    for (int frame = 0; frame < frames; ++frame) {
        const float sample = nextFrameSample();
        interleaved[frame * channels] = sample;
        if (channels == 2) {
            interleaved[frame * channels + 1] = sample;
        }
    }
    if (!m_tune) {
        m_framesDone.store(m_k, std::memory_order_relaxed);
    }
}

} // namespace AetherSDR

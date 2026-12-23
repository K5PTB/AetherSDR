// FT8/FT4 tool, transmit: the FT8 / FT4 audio source the paced pump drives (core/Ft8TxGenerator).
// It makes WSJT-X's waveform one sample at a time; models/Ft8TxWaveform makes the same waveform
// whole. The two are held to each other sample for sample here, so the on-the-fly arithmetic
// cannot drift. Nothing is keyed: the pump test runs an AudioEngine with no radio and no device.
#include "core/AudioEngine.h"
#include "core/DaxTxFeedCounters.h"
#include "core/Ft8TxGenerator.h"
#include "core/WsprBeacon.h"
#include "models/Ft8TxWaveform.h"
#include "TxTestAuthority.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

// A reproducible tone sequence that exercises every tone and every transition.
std::vector<int> tones(Ft8TxMode mode, uint32_t seed)
{
    const int n = ft8TxToneCount(mode);
    const int modulus = mode == Ft8TxMode::Ft8 ? 8 : 4;
    std::vector<int> t;
    t.resize(size_t(n));
    uint32_t x = seed;
    for (int i = 0; i < n; ++i) {
        x = x * 1664525u + 1013904223u;
        t[size_t(i)] = int((x >> 16) % uint32_t(modulus));
    }
    // the first and last tone are the ones the dummy symbols copy: make them non-zero
    t.front() = modulus - 1;
    t.back() = modulus - 2;
    return t;
}

std::vector<float> drain(Ft8TxGenerator& g, int64_t frames, int channels = 1)
{
    std::vector<float> out(size_t(frames) * channels, 0.0f);
    int64_t done = 0;
    while (done < frames) {
        const int block = int(std::min<int64_t>(frames - done, 4096));
        g.process(out.data() + size_t(done) * channels, block, channels);
        done += block;
    }
    return out;
}

double maxDiff(const std::vector<float>& a, size_t aOffset, const std::vector<float>& b, size_t bOffset,
               size_t count, double scale)
{
    double worst = 0;
    for (size_t i = 0; i < count; ++i) {
        worst = std::max(worst, std::abs(double(a[aOffset + i]) - double(b[bOffset + i]) * scale));
    }
    return worst;
}

void matchesTheReference()
{
    for (const Ft8TxMode mode : {Ft8TxMode::Ft8, Ft8TxMode::Ft4}) {
        const char* name = mode == Ft8TxMode::Ft8 ? "FT8" : "FT4";
        for (const double f0 : {1500.0, 214.7, 2987.3}) {
            Ft8TxGenerator g;
            g.prepare(24000);
            const std::vector<int> t = tones(mode, uint32_t(f0 * 10));
            const std::vector<float> ref = ft8TxWaveform(mode, t, 24000, f0);
            check(!ref.empty() && int64_t(ref.size()) == g.messageFrames(mode), "reference has the generator's length");
            const float levelDb = -3.0f;
            const double amplitude = std::pow(10.0, double(levelDb) / 20.0);
            check(g.start(mode, t, f0, levelDb, 0), "start accepts a valid frame");
            const std::vector<float> out = drain(g, int64_t(ref.size()));
            const double worst = maxDiff(out, 0, ref, 0, ref.size(), amplitude);
            std::printf("    %s f0=%.1f: max |generator - reference| = %.3g over %zu samples\n", name, f0, worst, ref.size());
            check(worst < 2e-6, "generator == ft8TxWaveform sample for sample");
            check(g.isComplete() && g.isActive(), "complete after exactly the message length, still active");
            const std::vector<float> after = drain(g, 64);
            check(std::all_of(after.begin(), after.end(), [](float v) { return v == 0.0f; }),
                  "silence after the message until stop()");
            // the ramps: first sample 0, first and last 2 ms of the message are well under the peak
            check(out.front() == 0.0f, "the message starts at zero");
            const size_t twoMs = 48;
            const double headPeak = *std::max_element(out.begin(), out.begin() + twoMs);
            const double tailPeak = *std::max_element(out.end() - twoMs, out.end());
            const double mid = *std::max_element(out.begin() + out.size() / 2, out.begin() + out.size() / 2 + 4800);
            check(headPeak < 0.25 * mid && tailPeak < 0.25 * mid, "raised-cosine ramp at both ends");
            check(std::abs(mid - amplitude) < 1e-3, "full-scale level is the requested dBFS");
        }
    }
}

void lateStartAndPreRoll()
{
    for (const Ft8TxMode mode : {Ft8TxMode::Ft8, Ft8TxMode::Ft4}) {
        Ft8TxGenerator g;
        g.prepare(24000);
        const std::vector<int> t = tones(mode, 99);
        const std::vector<float> ref = ft8TxWaveform(mode, t, 24000, 1234.5);
        const double amplitude = std::pow(10.0, -20.0 / 20.0);

        // pre-roll: exact silence, then the message, whose first sample is 0 and whose
        // frames-done counter has not moved until the message begins
        g.start(mode, t, 1234.5, -20.0f, 1000);
        std::vector<float> head = drain(g, 1000);
        check(std::all_of(head.begin(), head.end(), [](float v) { return v == 0.0f; })
                  && g.messageFramesDone() == 0, "pre-roll is exact silence");
        std::vector<float> first = drain(g, 500);
        check(maxDiff(first, 0, ref, 0, 500, amplitude) < 2e-6 && g.messageFramesDone() == 500,
              "the message follows the pre-roll sample for sample");

        // a late start skips the head and keeps the phase of the whole waveform (Modulator.cpp:102)
        for (const int skip : {1, 4800, 72000, 100000}) {
            Ft8TxGenerator late;
            late.prepare(24000);
            late.start(mode, t, 1234.5, -20.0f, 0, skip);
            const int64_t n = 5000;
            const std::vector<float> out = drain(late, n);
            check(maxDiff(out, 0, ref, size_t(skip), size_t(n), amplitude) < 2e-6,
                  "a late start is the tail of the same waveform, phase included");
            check(late.messageFramesDone() == skip + n, "frames-done counts the skipped head");
        }

        // a skip past the end is clamped to the last frame: it can never start "complete"
        Ft8TxGenerator clamped;
        clamped.prepare(24000);
        clamped.start(mode, t, 1500.0, -20.0f, 0, 10'000'000);
        const std::vector<float> one = drain(clamped, 1);
        check(clamped.messageFramesDone() == g.messageFrames(mode), "an absurd skip is clamped to the last frame");
        check(clamped.isComplete(), "and that frame completes the message");
        (void)one;
    }
}

void refusesBadFrames()
{
    Ft8TxGenerator g;
    g.prepare(24000);
    check(!g.start(Ft8TxMode::Ft8, std::vector<int>(78, 0), 1500, -20.0f, 0) && !g.isActive(), "FT8 needs 79 tones");
    check(!g.start(Ft8TxMode::Ft8, std::vector<int>(103, 0), 1500, -20.0f, 0) && !g.isActive(), "FT8 refuses FT4's 103");
    check(!g.start(Ft8TxMode::Ft4, std::vector<int>(79, 0), 1500, -20.0f, 0) && !g.isActive(), "FT4 refuses FT8's 79");
    std::vector<int> t = tones(Ft8TxMode::Ft8, 1);
    t[10] = 8;
    check(!g.start(Ft8TxMode::Ft8, t, 1500, -20.0f, 0) && !g.isActive(), "FT8 tone 8 is refused");
    t[10] = -1;
    check(!g.start(Ft8TxMode::Ft8, t, 1500, -20.0f, 0) && !g.isActive(), "a negative tone is refused");
    t = tones(Ft8TxMode::Ft4, 1);
    t[5] = 4;
    check(!g.start(Ft8TxMode::Ft4, t, 1500, -20.0f, 0) && !g.isActive(), "FT4 tone 4 is refused");
    check(!g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 1), std::nan(""), -20.0f, 0) && !g.isActive(),
          "a non-finite frequency is refused");
    check(g.generation() == 0, "a refused frame does not bump the generation");
    // a refused start after a good one leaves the good one's state to stop(), not half-replaced
    check(g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 2), 1500, -20.0f, 0) && g.generation() == 1, "a good frame starts");
    check(!g.start(Ft8TxMode::Ft8, std::vector<int>(3, 0), 1500, -20.0f, 0) && g.generation() == 1,
          "a refused frame changes nothing");
}

void stopAndGeneration()
{
    Ft8TxGenerator g;
    g.prepare(24000);
    g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 3), 1500, -20.0f, 0);
    const uint64_t first = g.generation();
    check(first != 0 && g.isActive(), "started");
    std::vector<float> junk(256, 1234.0f);
    g.stop();
    check(!g.isActive() && !g.isComplete(), "stop() deactivates");
    g.process(junk.data(), 128, 2);
    check(junk[0] == 1234.0f, "an inactive source leaves the buffer alone");
    g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 3), 1500, -20.0f, 0);
    check(g.generation() == first + 1, "every start is a new generation");
    g.stopIfCurrent(first);
    check(g.isActive(), "an old owner's stopIfCurrent cannot stop a replacement frame");
    g.stopIfCurrent(0);
    check(g.isActive(), "generation 0 never matches");
    g.stopIfCurrent(g.generation());
    check(!g.isActive(), "the current owner's stopIfCurrent stops it");

    // the mid-over halt: a restart after stop plays from the beginning
    g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 3), 1500, -20.0f, 0);
    drain(g, 50000);
    g.stop();
    g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 3), 1500, -20.0f, 0);
    drain(g, 10);
    check(g.messageFramesDone() == 10 && !g.isComplete(), "a new frame after a halt starts at its own beginning");

    // stereo duplicates
    Ft8TxGenerator s;
    s.prepare(24000);
    s.start(Ft8TxMode::Ft4, tones(Ft8TxMode::Ft4, 4), 1500, -6.0f, 0, 5000);
    const std::vector<float> st = drain(s, 300, 2);
    bool same = true;
    for (int i = 0; i < 300; ++i) same = same && st[size_t(2 * i)] == st[size_t(2 * i + 1)];
    check(same && std::any_of(st.begin(), st.end(), [](float v) { return v != 0.0f; }), "stereo is the mono sample twice");
    float scratch[4] = {7, 7, 7, 7};
    s.process(nullptr, 10, 1);
    s.process(scratch, 0, 1);
    s.process(scratch, 2, 3);
    check(scratch[0] == 7.0f, "bad arguments change nothing");
}

void pumpLimits()
{
    Ft8TxGenerator g;
    g.prepare(24000);
    g.start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 5), 1500, -20.0f, 0);
    check(g.sampleRate() == 24000 && g.maxRecoverableLagFrames() == 24000 && g.maxCatchUpFrames() == 1920,
          "FT8: pump lag limit 1 s, catch-up half a symbol");
    g.start(Ft8TxMode::Ft4, tones(Ft8TxMode::Ft4, 5), 1500, -20.0f, 0);
    check(g.maxRecoverableLagFrames() == 12000 && g.maxCatchUpFrames() == 576, "FT4: 0.5 s, half a symbol");
    check(g.messageFrames(Ft8TxMode::Ft8) == 303360 && g.messageFrames(Ft8TxMode::Ft4) == 105 * 1152,
          "12.64 s and 5.04 s at 24 kHz");
}

void tuneCarrier()
{
    Ft8TxGenerator g;
    g.prepare(24000);
    g.startTune(1500.0, -20.0f, 240);
    std::vector<float> pre = drain(g, 240);
    check(std::all_of(pre.begin(), pre.end(), [](float v) { return v == 0.0f; }), "tune: the Tx delay is silence");
    // 1500 Hz at 24 kHz is exactly 16 samples a cycle; one second is 1500 cycles
    const std::vector<float> tone = drain(g, 24000);
    int cycles = 0;
    for (size_t i = 1; i < tone.size(); ++i) cycles += (tone[i - 1] <= 0.0f && tone[i] > 0.0f);
    check(cycles >= 1499 && cycles <= 1501, "tune: a steady 1500 Hz carrier");
    const float peak = *std::max_element(tone.begin(), tone.end());
    check(std::abs(peak - 0.1f) < 2e-3f, "tune: at the requested level (-20 dBFS)");
    drain(g, 24000 * 20);
    check(g.isActive() && !g.isComplete(), "tune: never completes on its own");
    g.stop();
    check(!g.isActive(), "tune: stop() ends it");
    check(g.maxRecoverableLagFrames() == 24000, "tune: lag limit 1 s");
}

void pumpThroughTheEngine()
{
    TxTestAuthority authority;
    AudioEngine engine;
    engine.setDaxTxAudioRoute(0x4a000001U, DaxTxAudioPermit::confirmed(0x4a000001U));
    engine.setTransmitting(true);
    engine.setRadioTransmitting(true, /*ownedByUs=*/true);
    int packets = 0;
    QObject::connect(&engine, &AudioEngine::txPacketReady, [&packets](const QByteArray&) { ++packets; });

    engine.ft8TxGenerator()->start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 6), 1500.0, -20.0f, 0);
    engine.startFt8Pump(authority.context);
    QEventLoop loop;
    QTimer::singleShot(250, &loop, &QEventLoop::quit);
    loop.exec();
    check(packets >= 40 && packets <= 50, "the FT8 source rides the same paced pump: real-time VITA-49 packets");
    check(engine.ft8TxGenerator()->messageFramesDone() > 5000 && engine.ft8TxGenerator()->messageFramesDone() < 7000,
          "and is consumed at the wall clock's pace (250 ms of 24 kHz)");

    // one pump, one source: the WSPR beacon cannot take the pump from a running FT8 over
    TxTestAuthority other;
    engine.wsprBeacon()->start(WsprBeacon::Symbols{}, 1500.0, -20.0f, 0);
    engine.startWsprPump(other.context);
    engine.stopFt8PumpIfCurrent(authority.context);
    const int atStop = packets;
    QTimer::singleShot(100, &loop, &QEventLoop::quit);
    loop.exec();
    check(packets == atStop, "a second source is refused while one is pumped (the FT8 context still owns the pump)");
    engine.wsprBeacon()->stop();

    // external DAX audio is fenced out while FT8 is on the air, and counted as such
    const QByteArray pcm(128 * 2 * sizeof(float), '\0');
    engine.ft8TxGenerator()->start(Ft8TxMode::Ft8, tones(Ft8TxMode::Ft8, 6), 1500.0, -20.0f, 0);
    engine.feedDaxTxAudio(pcm, authority.context);
    engine.ft8TxGenerator()->stop();
    const QJsonObject feed = engine.daxTxFeedDiagnostics();
    check(feed.value("last_drop").toString() == QLatin1String("ft8_active"),
          "audio fed while the FT8 source is sending is dropped and counted as ft8_active");
    engine.stopGeneratedPump();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    matchesTheReference();
    lateStartAndPreRoll();
    refusesBadFrames();
    stopAndGeneration();
    pumpLimits();
    tuneCarrier();
    pumpThroughTheEngine();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

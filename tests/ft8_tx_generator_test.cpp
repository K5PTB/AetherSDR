// The FT8/FT4 audio source on the generated-audio pump (core/Ft8TxGenerator): it plays Ft8TxWaveform's samples, with a
// lead-in, a late start and a tune carrier, and shares the pump with nothing else. No radio, audio device or socket.
#include "TxTestAuthority.h"
#include "core/AudioEngine.h"
#include "core/DaxTxFeedCounters.h"
#include "core/Ft8TxGenerator.h"
#include "core/backends/flex/FlexTxAudio.h"
#include "core/WsprBeacon.h"
#include "models/Ft8TxWaveform.h"

#include <QCoreApplication>
#include <QEventLoop>
#include <QJsonObject>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <limits>
#include <vector>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

std::vector<float> wave(Ft8Mode mode, int first = 0)
{
    std::vector<int> tones(size_t(ft8TxToneCount(mode)));
    for (size_t i = 0; i < tones.size(); ++i) tones[i] = int(i * 3 + size_t(first)) % (mode == Ft8Mode::Ft4 ? 4 : 8);
    return ft8TxWaveform(mode, tones, Ft8TxGenerator::kSampleRate, 1500.0);
}

std::vector<float> drain(Ft8TxGenerator& g, int frames, int channels = 1)
{
    std::vector<float> out(size_t(frames) * size_t(channels), 9.0f);
    for (int done = 0; done < frames;) {
        const int block = std::min(frames - done, 4096);
        g.process(out.data() + size_t(done) * size_t(channels), block, channels);
        done += block;
    }
    return out;
}

bool silent(const std::vector<float>& v)
{
    return std::all_of(v.begin(), v.end(), [](float x) { return x == 0.0f; });
}

// out[0..n) is w[from..from+n) at `gain`.
bool plays(const std::vector<float>& out, const std::vector<float>& w, size_t from, double gain)
{
    for (size_t i = 0; i < out.size(); ++i) {
        if (std::abs(double(out[i]) - double(w[from + i]) * gain) > 1e-6) return false;
    }
    return true;
}

void playsTheWaveform()
{
    for (const Ft8Mode mode : {Ft8Mode::Ft8, Ft8Mode::Ft4}) {
        const std::vector<float> w = wave(mode);
        Ft8TxGenerator g;
        check(!w.empty() && g.start(mode, w, -20.0f, 1000), "a waveform starts");
        check(silent(drain(g, 1000)) && g.framesDone() == 0, "the lead-in is silence");
        const std::vector<float> out = drain(g, int(w.size()) - 1);
        check(plays(out, w, 0, 0.1) && !g.isComplete(), "then the message at the level asked for");
        drain(g, 1);
        check(g.isComplete() && g.isActive() && g.framesDone() == int(w.size()), "complete after its last sample, and still active");
        check(silent(drain(g, 500)), "silence after it until stop()");
    }
}

void lateStart()
{
    const std::vector<float> w = wave(Ft8Mode::Ft8);
    Ft8TxGenerator g;
    g.start(Ft8Mode::Ft8, w, 0.0f, 100, 66000);
    check(silent(drain(g, 100)) && g.framesDone() == 66000, "a late start keeps its lead-in");
    check(plays(drain(g, 5000), w, 66000, 1.0), "and drops the head of the message");
    g.start(Ft8Mode::Ft8, w, 0.0f, 0, 10'000'000);
    drain(g, 1);
    check(g.isComplete(), "a skip past the end leaves one sample: it never starts complete");
}

void refusesBadWaveforms()
{
    Ft8TxGenerator g;
    std::vector<float> w = wave(Ft8Mode::Ft8);
    check(!g.start(Ft8Mode::Ft8, {}, -20.0f, 0) && !g.isActive(), "an empty waveform is refused");
    check(!g.start(Ft8Mode::Ft8, std::vector<float>(size_t(Ft8TxGenerator::kMaxFrames) + 1, 0.0f), -20.0f, 0), "one that is too long too");
    check(!g.start(Ft8Mode::Ft8, w, std::nanf(""), 0), "and a level that is no number");
    w[5000] = std::numeric_limits<float>::infinity();
    check(!g.start(Ft8Mode::Ft8, w, -20.0f, 0) && g.generation() == 0, "and a sample that is not finite");
    w = wave(Ft8Mode::Ft8);
    g.start(Ft8Mode::Ft8, w, -20.0f, 0);
    check(!g.start(Ft8Mode::Ft8, {}, -20.0f, 0) && g.isActive() && g.generation() == 1, "a refusal leaves the over in progress alone");
}

void stopAndGeneration()
{
    const std::vector<float> w = wave(Ft8Mode::Ft4);
    Ft8TxGenerator g;
    g.start(Ft8Mode::Ft4, w, 0.0f, 0);
    const uint64_t first = g.generation();
    drain(g, 20000);
    g.stop();
    std::vector<float> untouched(8, 7.0f);
    g.process(untouched.data(), 4, 2);
    check(!g.isActive() && !g.isComplete() && untouched[0] == 7.0f, "stopped, it leaves the buffer alone");
    g.start(Ft8Mode::Ft4, w, 0.0f, 0);
    check(plays(drain(g, 3000), w, 0, 1.0), "the next over starts at its beginning");
    g.stopIfCurrent(first);
    g.stopIfCurrent(0);
    check(g.isActive(), "an old over's cleanup can't stop the new one");
    g.stopIfCurrent(g.generation());
    check(!g.isActive(), "its own can");
    g.start(Ft8Mode::Ft4, w, 0.0f, 0, 5000);
    const std::vector<float> stereo = drain(g, 300, 2);
    bool same = true;
    for (size_t i = 0; i < 300; ++i) same = same && stereo[2 * i] == w[5000 + i] && stereo[2 * i + 1] == w[5000 + i];
    check(same, "stereo is the same sample twice");
    float scratch[4] = {7, 7, 7, 7};
    g.process(nullptr, 10, 1);
    g.process(scratch, 0, 1);
    g.process(scratch, 1, 3);
    check(scratch[0] == 7.0f, "bad arguments change nothing");
}

// A new over begun while the old one's last samples are being played must not count as complete.
void anEndingOverDoesNotEndTheNext()
{
    const std::vector<float> w = wave(Ft8Mode::Ft4);
    Ft8TxGenerator g;
    g.start(Ft8Mode::Ft4, w, 0.0f, 0);
    drain(g, int(w.size()));
    check(g.isComplete(), "(the first over has played out)");
    g.start(Ft8Mode::Ft4, w, 0.0f, 0);
    check(!g.isComplete(), "the next one is not complete before the pump has touched it");
    drain(g, 10);
    check(!g.isComplete(), "nor after its first samples");
    // Four starts without the pump in between: the last one is what plays.
    for (int first = 1; first <= 4; ++first) g.start(Ft8Mode::Ft4, wave(Ft8Mode::Ft4, first), 0.0f, 0);
    check(plays(drain(g, 4000), wave(Ft8Mode::Ft4, 4), 0, 1.0), "the last of several starts is the one that plays");
}

void pumpLimits()
{
    Ft8TxGenerator g;
    g.start(Ft8Mode::Ft8, wave(Ft8Mode::Ft8), -20.0f, 0);
    check(g.sampleRate() == 24000 && g.maxRecoverableLagFrames() == 24000 && g.maxCatchUpFrames() == 1920
              && g.messageFrames() == 303360, "FT8: 12.64 s, a lag limit of 1 s, half a symbol to catch up");
    g.start(Ft8Mode::Ft4, wave(Ft8Mode::Ft4), -20.0f, 0);
    check(g.maxRecoverableLagFrames() == 12000 && g.maxCatchUpFrames() == 576 && g.messageFrames() == 120960,
          "FT4: 5.04 s, 0.5 s, half a symbol");
}

void tuneCarrier()
{
    Ft8TxGenerator g;
    g.startTune(1500.0, -20.0f, 240);
    check(silent(drain(g, 240)), "tune: the Tx delay is silence");
    const std::vector<float> tone = drain(g, 24000);
    int cycles = 0;
    for (size_t i = 1; i < tone.size(); ++i) cycles += tone[i - 1] <= 0.0f && tone[i] > 0.0f;
    check(cycles >= 1499 && cycles <= 1501, "tune: a steady 1500 Hz carrier");
    check(std::abs(*std::max_element(tone.begin(), tone.end()) - 0.1f) < 2e-3f, "tune: at the level asked for");
    drain(g, 24000 * 20);
    check(g.isActive() && !g.isComplete(), "tune: it never completes");
    g.stop();
    check(!g.isActive(), "tune: stop() ends it");
}

void pumpThroughTheEngine()
{
    TxTestAuthority authority;
    AudioEngine engine;
    const auto output = std::make_shared<FlexTxAudio>(std::make_shared<ReceiveDataEpoch>(), nullptr);
    engine.setTxAudioSession({output, {}});
    engine.setDaxTxAudioRoute(0x4a000001U, DaxTxAudioPermit::confirmed(0x4a000001U));
    engine.setTransmitting(true);
    engine.setRadioTransmitting(true, /*ownedByUs=*/true);
    int packets = 0;
    QObject::connect(output.get(), &FlexTxAudio::packetReady, [&packets](const QByteArray&) { ++packets; });

    engine.ft8TxGenerator()->start(Ft8Mode::Ft8, wave(Ft8Mode::Ft8), -20.0f, 0);
    check(engine.startFt8Pump(authority.context), "the FT8 source gets the free pump");
    QEventLoop loop;
    QTimer::singleShot(250, &loop, &QEventLoop::quit);
    loop.exec();
    check(packets >= 40 && packets <= 50, "the FT8 source rides the same paced pump: real-time VITA-49 packets");
    check(engine.ft8TxGenerator()->framesDone() > 5000 && engine.ft8TxGenerator()->framesDone() < 7000,
          "and is consumed at the wall clock's pace (250 ms of 24 kHz)");

    // one pump, one source: the WSPR beacon cannot take the pump from a running FT8 over
    TxTestAuthority other;
    engine.wsprBeacon()->start(WsprBeacon::Symbols{}, 1500.0, -20.0f, 0);
    const bool beaconPumped = engine.startWsprPump(other.context);
    engine.stopGeneratedPumpIfCurrent(authority.context);
    const int atStop = packets;
    QTimer::singleShot(100, &loop, &QEventLoop::quit);
    loop.exec();
    check(!beaconPumped, "a second source is told that it is refused");
    check(packets == atStop, "a second source is refused while one is pumped (the FT8 context still owns the pump)");
    engine.wsprBeacon()->stop();

    // external DAX audio is fenced out while FT8 is on the air, and counted as such
    const QByteArray pcm(128 * 2 * sizeof(float), '\0');
    engine.ft8TxGenerator()->start(Ft8Mode::Ft8, wave(Ft8Mode::Ft8), -20.0f, 0);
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
    playsTheWaveform();
    lateStart();
    refusesBadWaveforms();
    stopAndGeneration();
    anEndingOverDoesNotEndTheNext();
    pumpLimits();
    tuneCarrier();
    pumpThroughTheEngine();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

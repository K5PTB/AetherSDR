// FT8/FT4 tool: the transmit chain end to end, off the air. Ft8TxEncoder (ft8code,
// Ft4Encode for FT4) -> Ft8TxWaveform -> a 16-bit 12 kHz .wav with noise -> WSJT-X's own
// jt9 decoder in file mode. Each message must come back unchanged, within 3 Hz
// of the tone-0 frequency. Never touches a radio or an audio device.
//
// The decoder half SKIPs (exit 77, ctest: skipped, unless a check before it failed) when ~/wsjtx/build-jt9 has no
// jt9 / ft8code. LDPC repairs a single wrong tone and a decoder
// tolerates BT 1 against 2, so the golden-sample check is what pins the shape
// of the waveform; the decode proves the whole chain interoperates.
#include "models/Ft8TxEncoder.h"
#include "models/Ft8TxWaveform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QString>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <random>
#include <vector>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const QString& what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", qPrintable(what));
    if (!ok) ++failures;
}

constexpr double kRate = 12000.0;
constexpr double kF0 = 1500.0;
constexpr double kStart = 0.5;          // WSJT-X's FT8 / FT4 start offset in the slot
constexpr double kSignal = 0.1;         // peak amplitude, noise sigma 0.11: about 0 dB in 2.5 kHz

bool writeWav(const QString& path, const std::vector<int16_t>& pcm)
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    auto le32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto le16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    const uint32_t dataLen = uint32_t(pcm.size()) * 2;
    f.write("RIFF"); le32(36 + dataLen); f.write("WAVEfmt "); le32(16);
    le16(1); le16(1); le32(uint32_t(kRate)); le32(uint32_t(kRate) * 2); le16(2); le16(16);
    f.write("data"); le32(dataLen);
    f.write(reinterpret_cast<const char*>(pcm.data()), qint64(dataLen));
    return true;
}


// Golden samples from WSJT-X 3.0.2's own gen_ft8wave / gen_ft4wave (lib/ft8,
// lib/ft4, called from a throwaway Fortran main linked against the built
// libwsjt_fort.a): tones of "K1ABC K5PTB -12", 12 kHz, f0 1500 Hz, every
// 4001st (FT8) / 2003rd (FT4) sample. Single-precision phase accumulation in
// Fortran against our double: they agree to about 1e-4.
struct Golden { int index; float value; };
const char* kGoldenFt8Tones = "3140652032247523505732712617461430633140652471647232104642616523623210653140652";
const char* kGoldenFt4Tones = "0132100223021333231022230111111221023033011223131220220112203132222310231020200021331221201303223033201";
const Golden kGoldenFt8[] = {
    {0, 0.000000f}, {4001, 0.185482f}, {8002, 0.998824f}, {12003, -0.694349f},
    {16004, -0.039079f}, {20005, 0.228954f}, {24006, 0.989695f}, {28007, 0.300945f},
    {32008, 0.791547f}, {36009, -0.593314f}, {40010, -0.995315f}, {44011, -0.932233f},
    {48012, -0.735088f}, {52013, 0.990043f}, {56014, -0.960913f}, {60015, -0.554535f},
    {64016, -0.005357f}, {68017, 0.580183f}, {72018, -0.998485f}, {76019, 0.711027f},
    {80020, -0.657328f}, {84021, -0.873006f}, {88022, -0.563372f}, {92023, -0.608550f},
    {96024, 0.356070f}, {100025, 0.980590f}, {104026, -0.179795f}, {108027, 0.417862f},
    {112028, -0.526000f}, {116029, 0.977639f}, {120030, -0.981250f}, {124031, 0.171728f},
    {128032, 0.308235f}, {132033, -0.630057f}, {136034, 0.783955f}, {140035, 0.870328f},
    {144036, 0.442564f}, {148037, 0.756988f},
};
const Golden kGoldenFt4[] = {
    {0, 0.000000f}, {2003, -0.930014f}, {4006, -1.000000f}, {6009, 0.456888f},
    {8012, 0.308515f}, {10015, -0.812517f}, {12018, 0.990963f}, {14021, -0.822868f},
    {16024, -0.904061f}, {18027, -0.884453f}, {20030, -0.142266f}, {22033, 0.687596f},
    {24036, -0.006300f}, {26039, 0.968711f}, {28042, 0.943193f}, {30045, -0.641596f},
    {32048, 0.000703f}, {34051, -0.634307f}, {36054, 0.828203f}, {38057, 0.992829f},
    {40060, 0.305637f}, {42063, -0.902428f}, {44066, 1.000000f}, {46069, -0.706930f},
    {48072, 0.695551f}, {50075, 0.999937f}, {52078, -1.000000f}, {54081, 0.879812f},
    {56084, -0.621932f}, {58087, 0.557210f}, {60090, 0.764032f},
};

std::vector<int> toneVector(const char* digits)
{
    std::vector<int> t;
    for (const char* p = digits; *p; ++p) t.push_back(*p - '0');
    return t;
}

template <size_t N>
double worstError(const std::vector<float>& wave, const Golden (&table)[N])
{
    double worst = 0;
    for (const Golden& g : table) {
        if (size_t(g.index) >= wave.size()) return 1e9;
        worst = std::max(worst, double(std::abs(wave[size_t(g.index)] - g.value)));
    }
    return worst;
}

struct Decode { QString message; int freq = 0; };

// jt9 -8 (FT8) or -5 (FT4), file mode: "HHMMSS snr dt freq mode message".
std::vector<Decode> runJt9(const QString& jt9, const QString& mode, const QString& wav,
                           const QString& workDir)
{
    QProcess p;
    p.setWorkingDirectory(workDir);
    const bool ft8 = mode == "FT8";
    p.start(jt9, {ft8 ? "-8" : "-5", "-d", "3", "-p", ft8 ? "15" : "7.5", wav});
    if (!p.waitForFinished(60000)) { p.kill(); return {}; }
    static const QRegularExpression re(R"(^\d{6}\s+-?\d+\s+-?[\d.]+\s+(\d+)\s+\S\s+(.*?)\s*$)");
    std::vector<Decode> out;
    for (const QString& line : QString::fromLatin1(p.readAllStandardOutput()).split('\n')) {
        const auto m = re.match(line);
        if (m.hasMatch()) out.push_back({m.captured(2), m.captured(1).toInt()});
    }
    return out;
}

// Encode, synthesise, add noise, decode. Returns true when the message came
// back.
bool roundTrip(const QString& dir, const QString& mode, const QString& message, int serial,
               const QString& work, QString* why)
{
    const Ft8TxEncoding e = Ft8TxEncoder::encode(mode, message, dir);
    if (!e.ok) { *why = "encoder: " + e.error; return false; }
    const bool ft8 = mode == "FT8";
    const std::vector<float> wave =
        ft8TxWaveform(ft8 ? Ft8TxMode::Ft8 : Ft8TxMode::Ft4, e.tones, kRate, kF0);
    if (wave.empty()) { *why = "empty waveform"; return false; }

    const double seconds = ft8 ? 15.0 : 7.5;
    std::vector<int16_t> pcm(size_t(seconds * kRate));
    std::mt19937 rng(1234 + serial);
    std::normal_distribution<double> noise(0.0, 0.11);
    const long first = long(kStart * kRate);
    for (size_t i = 0; i < pcm.size(); ++i) {
        double v = noise(rng);
        const long k = long(i) - first;
        if (k >= 0 && k < long(wave.size())) v += kSignal * wave[size_t(k)];
        pcm[i] = int16_t(std::lround(std::clamp(v, -1.0, 1.0) * 20000.0));
    }
    // jt9 takes the time stamp from the file name.
    const QString wav = QString("%1/201201_00%2%3.wav").arg(work).arg(serial, 2, 10, QChar('0')).arg("00");
    if (!writeWav(wav, pcm)) { *why = "cannot write wav"; return false; }
    const std::vector<Decode> got = runJt9(dir + "/jt9", mode, wav, work);
    QFile::remove(wav);
    for (const Decode& d : got) {
        if (d.message == e.message && std::abs(d.freq - int(kF0)) <= 3) return true;
    }
    *why = got.empty() ? QString("no decode")
                       : QString("decoded \"%1\" at %2 Hz").arg(got.front().message).arg(got.front().freq);
    return false;
}
} // namespace

int main()
{
    // The waveform against WSJT-X's own generator: needs no tools.
    {
        const std::vector<float> w8 = ft8TxWaveform(Ft8TxMode::Ft8, toneVector(kGoldenFt8Tones), kRate, kF0);
        const std::vector<float> w4 = ft8TxWaveform(Ft8TxMode::Ft4, toneVector(kGoldenFt4Tones), kRate, kF0);
        const double e8 = worstError(w8, kGoldenFt8);
        const double e4 = worstError(w4, kGoldenFt4);
        std::printf("      worst sample error: FT8 %.2e, FT4 %.2e\n", e8, e4);
        check(e8 < 2e-3, "FT8 waveform matches gen_ft8wave sample for sample");
        check(e4 < 2e-3, "FT4 waveform matches gen_ft4wave sample for sample");
    }

    const QString dir = QDir::homePath() + "/wsjtx/build-jt9";
    for (const char* tool : {"jt9", "ft8code"}) {
        if (!QFileInfo(dir + "/" + tool).isExecutable()) {
            std::printf("SKIP: %s not in %s\n", tool, qPrintable(dir));
            return failures ? 1 : 77;   // the golden-sample checks above still count
        }
    }

    // The waveform's own properties, no decoder needed.
    check(std::abs(ft8TxDurationSeconds(Ft8TxMode::Ft8) - 12.64) < 1e-9, "FT8 lasts 12.64 s");
    check(std::abs(ft8TxDurationSeconds(Ft8TxMode::Ft4) - 5.04) < 1e-9, "FT4 lasts 5.04 s");
    check(ft8TxSampleCount(Ft8TxMode::Ft8, 12000) == 151680, "FT8 is 151680 samples at 12 kHz");
    check(ft8TxSampleCount(Ft8TxMode::Ft4, 12000) == 60480, "FT4 is 60480 samples at 12 kHz");
    check(ft8TxSampleCount(Ft8TxMode::Ft8, 24000) == 303360, "FT8 is 303360 samples at 24 kHz");
    check(ft8TxWaveform(Ft8TxMode::Ft8, std::vector<int>(78, 0), kRate, kF0).empty(),
          "a wrong tone count gives no waveform");
    check(ft8TxWaveform(Ft8TxMode::Ft4, std::vector<int>(103, 4), kRate, kF0).empty(),
          "an out-of-range FT4 tone gives no waveform");
    {
        const std::vector<float> w =
            ft8TxWaveform(Ft8TxMode::Ft8, std::vector<int>(79, 0), kRate, kF0);
        float peak = 0;
        for (float v : w) peak = std::max(peak, std::abs(v));
        check(w.size() == 151680 && peak > 0.99f && peak <= 1.0f, "unit amplitude");
        check(std::abs(w[0]) < 0.01f && std::abs(w.back()) < 0.05f, "ramped at both ends");
        const std::vector<float> w24 =
            ft8TxWaveform(Ft8TxMode::Ft8, std::vector<int>(79, 0), 24000.0, kF0);
        check(w24.size() == 303360, "24 kHz output has twice the samples");
    }

    QTemporaryDir work;
    if (!work.isValid()) { std::printf("FAIL: no temp dir\n"); return 1; }

    struct Case { const char* mode; const char* message; };
    const Case cases[] = {
        {"FT8", "CQ K5PTB EM13"},
        {"FT8", "K1ABC K5PTB -12"},
        {"FT8", "K1ABC K5PTB RR73"},
        {"FT8", "TNX BOB 73 GL"},
        {"FT4", "CQ K5PTB EM13"},
        {"FT4", "K1ABC K5PTB -12"},
        {"FT4", "K1ABC K5PTB RR73"},
        {"FT4", "TNX BOB 73 GL"},
    };
    int serial = 0;
    for (const Case& c : cases) {
        QString why;
        const bool ok = roundTrip(dir, c.mode, c.message, ++serial, work.path(), &why);
        check(ok, QString("%1 \"%2\" decodes at 1500 Hz%3").arg(c.mode, c.message,
                                                               ok ? "" : " (" + why + ")"));
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

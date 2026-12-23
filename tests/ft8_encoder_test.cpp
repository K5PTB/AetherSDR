// FT8/FT4 transmit, from a message to audio samples: the packer and the tones against WSJT-X's ft8code and ft4code
// (data/ft8_encoder_golden.tsv, see tools/ft8-encoder), the messages that are refused, and the waveform against
// samples of WSJT-X's gen_ft8wave and gen_ft4wave. With an installed WSJT-X 3.0.0 to 3.0.2, jt9 also decodes what was
// made; without one, exit 77. Nothing here opens a radio, an audio device or a socket.
#include "models/Ft4Encode.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8Pack77.h"
#include "models/Ft8TxEncoder.h"
#include "models/Ft8TxWaveform.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtEndian>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <random>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const QString& what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", qPrintable(what));
    if (!ok) { ++failures; }
}

QString digits(const std::vector<int>& values)
{
    QString s;
    for (int v : values) { s += QChar(u'0' + v); }
    return s;
}

void packsAsWsjtx()
{
    QFile f(QStringLiteral(AETHER_SOURCE_DIR "/tests/data/ft8_encoder_golden.tsv"));
    check(f.open(QIODevice::ReadOnly | QIODevice::Text), "(the golden messages open)");
    int rows = 0;
    int wrong = 0;
    while (!f.atEnd()) {
        const QString line = QString::fromLatin1(f.readLine()).remove(u'\n');
        const QStringList want = line.split(u'\t');
        if (want.size() != 8) { continue; }   // the two comment lines
        ++rows;
        const Ft8Pack77Result r = ft8Pack77(want[0].toStdString());
        const QStringList got{want[0], QString::number(r.i3), r.i3 == 0 ? QString::number(r.n3) : QString(),
                              QString::fromStdString(ft8Pack77TypeName(r.i3, r.n3)), QString::fromStdString(r.echo),
                              digits(r.bits), digits(r.tones), digits(ft4Tones(r.bits))};
        if (r.undefined || got != want) {
            if (++wrong <= 5) { std::printf("  differs: %s\n", qPrintable(want[0])); }
        }
    }
    check(rows > 450 && wrong == 0,
          QStringLiteral("%1 messages of every type pack to WSJT-X's bits and tones, FT8 and FT4").arg(rows));
}

void asWrittenOrNotAtAll()
{
    const auto encode = [](const char* message, Ft8Mode mode = Ft8Mode::Ft8) {
        return Ft8TxEncoder::encode(mode, QString::fromUtf8(message));
    };
    const Ft8TxEncoding cq = encode("  cq  k1abc fn42 ");
    check(cq.ok && cq.message == QLatin1String("CQ K1ABC FN42") && cq.tones.size() == 79 && cq.i3 == 1 && cq.n3 == -1
              && cq.typeName == QLatin1String("Standard msg"),
          "a message is sent in upper case with single spaces: 79 tones");
    const Ft8TxEncoding cq4 = encode("CQ K1ABC FN42", Ft8Mode::Ft4);
    check(cq4.ok && cq4.tones.size() == 103 && *std::max_element(cq4.tones.begin(), cq4.tones.end()) <= 3, "FT4: 103 tones of four");
    check(encode("TNX BOB 73 GL").ok && encode("PJ4/K1ABC <W9XYZ> RRR").ok, "free text and a compound call are sent");
    for (const char* bad : {"", "THIS FREE TEXT IS TOO LONG", "K1ABC/QRP W9XYZ FN42", "K1ABC W9XYZ -11 WITH SOMETHING MORE ADDED TO IT",
                            "GR\xc3\x9c\xc3\x9f" "E", "HI @ THERE", "<...> DM79"}) {
        const Ft8TxEncoding e = encode(bad);
        check(!e.ok && e.tones.empty() && !e.error.isEmpty(), QStringLiteral("refused: \"%1\" (%2)").arg(QString::fromUtf8(bad), e.error));
    }
    check(encode("K1ABC W9XYZ -11 WITH SOMETHING MORE ADDED TO IT").error.contains(QLatin1String("too long")),
          "...a message over 37 characters says so");
    check(encode("THIS IS TOO LONG").error.contains(QLatin1String("THIS IS TOO L\"")), "...and says what would have been received");
}

// Every 4001st (FT8) and 2003rd (FT4) sample of WSJT-X 3.0.2's own gen_ft8wave and gen_ft4wave, 12 kHz, 1500 Hz.
struct Sample { int index; float value; };
const char* kFt8Tones = "3140652032247523505732712617461430633140652471647232104642616523623210653140652";
const char* kFt4Tones = "0132100223021333231022230111111221023033011223131220220112203132222310231020200021331221201303223033201";
const Sample kFt8Wave[] = {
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
const Sample kFt4Wave[] = {
    {0, 0.000000f}, {2003, -0.930014f}, {4006, -1.000000f}, {6009, 0.456888f},
    {8012, 0.308515f}, {10015, -0.812517f}, {12018, 0.990963f}, {14021, -0.822868f},
    {16024, -0.904061f}, {18027, -0.884453f}, {20030, -0.142266f}, {22033, 0.687596f},
    {24036, -0.006300f}, {26039, 0.968711f}, {28042, 0.943193f}, {30045, -0.641596f},
    {32048, 0.000703f}, {34051, -0.634307f}, {36054, 0.828203f}, {38057, 0.992829f},
    {40060, 0.305637f}, {42063, -0.902428f}, {44066, 1.000000f}, {46069, -0.706930f},
    {48072, 0.695551f}, {50075, 0.999937f}, {52078, -1.000000f}, {54081, 0.879812f},
    {56084, -0.621932f}, {58087, 0.557210f}, {60090, 0.764032f},
};

template <size_t N>
double worst(const std::vector<float>& wave, const Sample (&samples)[N])
{
    double w = 0;
    for (const Sample& s : samples) {
        if (size_t(s.index) >= wave.size()) { return 1e9; }
        w = std::max(w, double(std::abs(wave[size_t(s.index)] - s.value)));
    }
    return w;
}

std::vector<int> tones(const char* text)
{
    std::vector<int> t;
    for (const char* p = text; *p; ++p) { t.push_back(*p - '0'); }
    return t;
}

void waveformAsWsjtx()
{
    const auto ft8 = ft8TxWaveform(Ft8Mode::Ft8, tones(kFt8Tones), 12000, 1500);
    const auto ft4 = ft8TxWaveform(Ft8Mode::Ft4, tones(kFt4Tones), 12000, 1500);
    check(ft8.size() == 151680 && worst(ft8, kFt8Wave) < 2e-3, "the FT8 waveform is WSJT-X's, 12.64 s");
    check(ft4.size() == 60480 && worst(ft4, kFt4Wave) < 2e-3, "the FT4 waveform is WSJT-X's, 5.04 s");
    // The first and last quarter of the ramps: at most sin^2(pi / 8) = 0.146 of full level.
    const auto quiet = [](const std::vector<float>& wave, int ramp) {
        const auto low = [](float v) { return std::abs(v) < 0.15f; };
        return std::all_of(wave.begin(), wave.begin() + ramp / 4, low) && std::all_of(wave.end() - ramp / 4, wave.end(), low);
    };
    check(quiet(ft8, 240) && quiet(ft4, 576), "...and rises and falls slowly, so it doesn't click");
    check(ft8TxWaveform(Ft8Mode::Ft8, tones(kFt8Tones), 24000, 1500).size() == 303360, "at 24 kHz, twice the samples");
    check(ft8TxWaveform(Ft8Mode::Ft8, std::vector<int>(78, 0), 12000, 1500).empty()
              && ft8TxWaveform(Ft8Mode::Ft4, std::vector<int>(103, 4), 12000, 1500).empty(),
          "a wrong number of tones, or a tone the mode doesn't have, gives no waveform");
}

// The message in one slot of noise at about 0 dB, as jt9 decodes it: "message @ Hz", or empty.
QString decoded(const QString& jt9, Ft8Mode mode, const QString& message, const QString& folder)
{
    const bool ft4 = mode == Ft8Mode::Ft4;
    const auto wave = ft8TxWaveform(mode, Ft8TxEncoder::encode(mode, message).tones, 12000, 1500);
    std::mt19937 random(1234);
    std::normal_distribution<double> noise(0.0, 0.11);
    QByteArray pcm;
    for (int i = 0; i < Ft8ModeInfo::slotSamples(mode); ++i) {
        const int k = i - 6000;   // both modes start half a second into the slot
        const double v = noise(random) + (k >= 0 && k < int(wave.size()) ? 0.1 * wave[size_t(k)] : 0.0);
        const qint16 s = qToLittleEndian(qint16(std::lround(std::clamp(v, -1.0, 1.0) * 20000.0)));
        pcm.append(reinterpret_cast<const char*>(&s), 2);
    }
    const auto u32 = [](quint32 v) { v = qToLittleEndian(v); return QByteArray(reinterpret_cast<const char*>(&v), 4); };
    QFile wav(folder + QStringLiteral("/261201_000000.wav"));
    if (!wav.open(QIODevice::WriteOnly)) { return {}; }
    wav.write("RIFF" + u32(36 + quint32(pcm.size())) + "WAVEfmt " + u32(16) + QByteArray("\x01\x00\x01\x00", 4) + u32(12000)
              + u32(24000) + QByteArray("\x02\x00\x10\x00", 4) + "data" + u32(quint32(pcm.size())) + pcm);
    wav.close();
    QProcess p;
    p.setWorkingDirectory(folder);
    p.start(jt9, {ft4 ? "-5" : "-8", "-d", "3", "-p", ft4 ? "7.5" : "15", wav.fileName()});
    p.waitForFinished(60000);
    static const QRegularExpression row(QStringLiteral(R"(^\d{6}\s+-?\d+\s+-?[\d.]+\s+(\d+)\s+\S\s+(.*?)\s*$)"),
                                        QRegularExpression::MultilineOption);
    const auto m = row.match(QString::fromLatin1(p.readAllStandardOutput()).remove(u'\r'));
    return m.hasMatch() ? QStringLiteral("%1 @ %2").arg(m.captured(2), m.captured(1)) : QString();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    packsAsWsjtx();
    asWrittenOrNotAtAll();
    waveformAsWsjtx();

    QString jt9;
    for (const QString& c : QStringList{qEnvironmentVariable("AETHER_FT8_JT9")} + ft8DefaultJt9Candidates()) {
        if (QFileInfo(c).isFile() && Ft8Jt9Version::detect(c).supported()) {
            jt9 = c;
            break;
        }
    }
    if (jt9.isEmpty()) {
        std::printf("SKIP: no WSJT-X %s to decode with\n", qPrintable(Ft8Jt9Version::supportedText()));
        return failures ? 1 : 77;
    }
    QTemporaryDir folder;
    for (const char* message : {"CQ K1ABC FN42", "W9XYZ K1ABC RR73", "TNX BOB 73 GL"}) {
        for (Ft8Mode mode : {Ft8Mode::Ft8, Ft8Mode::Ft4}) {
            const QString got = decoded(jt9, mode, QString::fromLatin1(message), folder.path());
            static const QRegularExpression hz(QStringLiteral(" @ (149[7-9]|150[0-3])$"));
            check(got.startsWith(QLatin1String(message) + QLatin1String(" @ ")) && hz.match(got).hasMatch(),
                  QStringLiteral("jt9 decodes %1 \"%2\": %3").arg(Ft8ModeInfo::name(mode), QLatin1String(message), got));
        }
    }
    return failures ? 1 : 0;
}

// Ft8CodecDecoder: a decoder on wsjt-codec's interface. This program is also the stand-in decoder: started with "-a" it
// reads the frames, writes what it got to $FT8_FAKE_LOG and answers as wsjt-codec does live (or as a decoder that takes
// whole slots, with $FT8_FAKE_WHOLE set).
//
// ft8_codec_decoder_test live <program> <secondsAhead> <wav>...: plays the slots in real time, on UTC, and prints the
// decodes; "replay" instead of "live" sends them as recordings.
#include "models/Ft8CodecDecoder.h"
#include "models/Ft8ReplayFile.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QEventLoop>
#include <QFile>
#include <QJsonDocument>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtEndian>

#include <cstdio>
#include <functional>

using namespace AetherSDR;

namespace {

int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? " OK " : "FAIL", what);
    if (!ok) ++failures;
}

// ---- the stand-in -----------------------------------------------------------

int fakeCodec()
{
    const bool whole = qEnvironmentVariableIsSet("FT8_FAKE_WHOLE");
    QFile in, log(qEnvironmentVariable("FT8_FAKE_LOG"));
    if (!in.open(stdin, QIODevice::ReadOnly)) return 1;
    if (!log.fileName().isEmpty() && !log.open(QIODevice::WriteOnly | QIODevice::Append)) return 1;
    const auto say = [](const QByteArray& line) { std::printf("%s\n", line.constData()); std::fflush(stdout); };
    const auto read = [&in](qint64 n) {
        QByteArray all;
        while (all.size() < n) {
            const QByteArray part = in.read(n - all.size());
            if (part.isEmpty()) break;
            all += part;
        }
        return all;
    };
    if (read(8) != QByteArray("WSJT\x00\x01\x0c\x00", 8)) return 1;
    say(whole ? R"({"v":1,"t":"ready","modes":["FT8"],"encodes":[],"protocol":1,"decoder":"fakedec","version":"0.1"})"
              : R"({"v":1,"t":"ready","modes":["FT8","FT4"],"encodes":[],"protocol":1})");
    QByteArray label;
    qint64 samples = 0;
    int run = 0;   // samples since the last control frame, for the log
    const auto flushRun = [&] {
        if (run) log.write("audio " + QByteArray::number(run) + "\n");
        run = 0;
        log.flush();
    };
    const auto pass = [&](int n, bool last) {
        const QByteArray at = "\"period_end\":\"" + label + "\"";
        if (!whole) say("{\"v\":1,\"t\":\"busy\",\"busy\":true,\"mode\":\"FT8\"," + at + ",\"nzhsym\":" + QByteArray::number(n) + "}");
        say("{\"v\":1,\"t\":\"decode\",\"mode\":\"FT8\",\"time\":\"" + label
            + "\",\"snr\":-7,\"dt\":0.25,\"freq\":1234,\"message\":\"CQ K1ABC FN42\",\"ap\":" + (last ? "2" : "0")
            + ",\"pass\":" + QByteArray::number(whole ? 1 : n) + "}");
        if (last) say(whole ? "{\"v\":1,\"t\":\"decode_finished\",\"time\":\"" + label + "\",\"decodes\":1}"
                            : "{\"v\":1,\"t\":\"decode_finished\"," + at + ",\"decoded\":1}");
        if (!whole && last) say(R"({"v":1,"t":"busy","busy":false})");
    };
    for (;;) {
        const QByteArray head = read(5);
        if (head.size() < 5) break;
        const QByteArray body = read(qFromLittleEndian<quint32>(head.constData() + 1));
        if (head.at(0) == 1) {
            const qint64 before = samples;
            samples += body.size() / 2;
            run += int(body.size() / 2);
            const auto crossed = [&](qint64 at) { return before < at && samples >= at; };
            if (whole) {
                if (samples >= 180000) { pass(50, true); samples = 0; }
            } else {
                if (crossed(41 * 3456)) pass(41, false);
                if (crossed(50 * 3456)) pass(50, true);
            }
            continue;
        }
        flushRun();
        log.write(body + "\n");
        log.flush();
        const QJsonObject o = QJsonDocument::fromJson(body).object();
        const QString t = o.value(QLatin1String("t")).toString();
        if (o.contains(QLatin1String("utc"))) label = o.value(QLatin1String("utc")).toString().remove(QLatin1Char(':')).toLatin1();
        if (t == QLatin1String("discontinuity")) samples = 0;
        if (t == QLatin1String("halt")) break;
        if (o.value(QLatin1String("mycall")).toString() == QLatin1String("CRASH")) return 7;
    }
    flushRun();
    return 0;
}

// ---- the test's side --------------------------------------------------------

struct Rig {
    Ft8CodecDecoder decoder;
    Ft8DecoderSettings settings;
    Ft8QsoState qso;
    QStringList events;     // "start 41", "decode 41", "end 41", "end 50 last", "idle", "problem ..."
    QVector<Ft8DecodedMessage> messages;
    QString logPath;

    explicit Rig(const QString& log) : logPath(log)
    {
        settings.program = QCoreApplication::applicationFilePath();
        settings.myCall = QStringLiteral("K1ABC");
        settings.myGrid = QStringLiteral("FN42");
        decoder.setSettings(settings);
        decoder.setQsoSource([this] { return qso; });
        QObject::connect(&decoder, &Ft8Decoder::passStarted, [this](const Ft8DecoderSlot&, int p) { events << QStringLiteral("start %1").arg(p); });
        QObject::connect(&decoder, &Ft8Decoder::decoded, [this](const Ft8DecoderSlot&, int p, const Ft8DecodedMessage& m) {
            events << QStringLiteral("decode %1").arg(p);
            messages << m;
        });
        QObject::connect(&decoder, &Ft8Decoder::passFinished, [this](const Ft8DecoderSlot&, int p, int n, bool last) {
            events << QStringLiteral("end %1 (%2)%3").arg(p).arg(n).arg(last ? QStringLiteral(" last") : QString());
        });
        QObject::connect(&decoder, &Ft8Decoder::idle, [this] { events << QStringLiteral("idle"); });
        QObject::connect(&decoder, &Ft8Decoder::problem, [this](const QString& w) { events << QStringLiteral("problem ") + w; });
    }
    bool waitFor(const std::function<bool()>& done, int ms = 5000)
    {
        const qint64 end = QDateTime::currentMSecsSinceEpoch() + ms;
        while (!done() && QDateTime::currentMSecsSinceEpoch() < end) {
            QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
            QThread::msleep(1);
        }
        return done();
    }
    bool up() { return decoder.start() && waitFor([this] { return decoder.isRunning(); }); }
    void feed(int samples)
    {
        const std::vector<qint16> block(4800, 1);
        for (int left = samples; left > 0; left -= 4800) decoder.feed(block.data(), std::min(left, 4800));
    }
    QStringList log()   // everything the stand-in got, once it has gone
    {
        decoder.stop();
        QStringList out;
        waitFor([&] {
            QFile f(logPath);
            if (f.open(QIODevice::ReadOnly)) out = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
            return !out.isEmpty() && out.last().contains(QLatin1String("halt"));
        });
        QFile::remove(logPath);
        return out;
    }
};

Ft8DecoderSlot slotAt(int n, Ft8Mode mode = Ft8Mode::Ft8, bool recorded = false)
{
    return {1780000005000LL / 15000 * 15000 + n * 15000LL, mode, 14.074, QStringLiteral("20m"), recorded};
}

void testLive(const QString& log)
{
    Rig r(log);
    check(r.up(), "live: the decoder answers");
    r.decoder.beginSlot(slotAt(0));
    r.feed(150000);
    r.waitFor([&] { return r.events.contains(QStringLiteral("decode 41")); });
    r.qso.dxCall = QStringLiteral("W1AW");      // answered between the passes
    r.qso.progress = 2;
    r.feed(30000);
    r.waitFor([&] { return r.events.contains(QStringLiteral("idle")); });
    check(r.events == QStringList({"start 41", "decode 41", "end 41 (1)", "start 50", "decode 50", "end 50 (1) last", "idle"}),
          "live: an early pass, the final one, then idle");
    check(r.messages.size() == 2 && r.messages.at(1).message == QLatin1String("CQ K1ABC FN42") && r.messages.at(1).ap == QLatin1String("a2")
              && r.messages.at(1).dt == 0.2 && r.messages.at(1).line.mid(6).startsWith(QLatin1String("  -7  0.2 1234 ~  CQ K1ABC FN42")),
          "live: the line reads as jt9's");
    r.decoder.beginSlot(slotAt(1));
    r.feed(60000);
    r.decoder.dropSlot();                       // we transmit
    r.feed(120000);
    r.decoder.beginSlot(slotAt(2));
    r.feed(1000);
    const QStringList got = r.log();
    const QStringList mid = got.filter(QStringLiteral("W1AW"));
    check(got.value(0).contains(QLatin1String("discontinuity")) && got.value(1).contains(QLatin1String("\"mode\":\"FT8\""))
              && got.value(1).contains(QLatin1String("\"live_audio\":true")), "live: the first slot carries every setting");
    check(mid.size() == 1 && mid.first().contains(QLatin1String("\"qso_progress_state\":2")) && !mid.first().contains(QLatin1String("mode\"")),
          "live: a new DX call reaches the next pass");
    check(got.filter(QStringLiteral("\"mode\"")).size() == 1, "live: later slots don't set the mode up again");
    check(got.contains(QStringLiteral("audio 60000")) && got.filter(QRegularExpression(QStringLiteral("^audio "))).size() == 4,
          "live: nothing of a slot we transmit in follows");
}

void testReplay(const QString& log)
{
    Rig r(log);
    r.up();
    r.decoder.beginSlot(slotAt(0, Ft8Mode::Ft8, true));
    r.qso.dxCall = QStringLiteral("W1AW");
    const std::vector<qint16> file(180000, 1);
    r.decoder.feed(file.data(), int(file.size()));
    check(r.decoder.isBusy(), "replay: busy as soon as the file is handed over");
    r.waitFor([&] { return r.events.contains(QStringLiteral("idle")); });
    check(r.events.first() == QLatin1String("start 50") && r.events.filter(QStringLiteral("end ")) == QStringList({"end 50 (2) last"}),
          "replay: one pass");
    const QString sent = r.log().join(QLatin1Char('\n'));
    check(sent.contains(QLatin1String("\"live_audio\":false")) && !sent.contains(QLatin1String("W1AW")), "replay: sent as a file, without the QSO");
}

void testWholeSlots(const QString& log)
{
    qputenv("FT8_FAKE_WHOLE", "1");
    Rig r(log);
    r.settings.program = QCoreApplication::applicationDirPath() + QStringLiteral("/fakedec");   // asked anew: it answers otherwise
    QFile::remove(r.settings.program);
    QFile::copy(QCoreApplication::applicationFilePath(), r.settings.program);
    r.decoder.setSettings(r.settings);
    check(r.up() && Ft8CodecInfo::known(r.settings.program).text() == QLatin1String("fakedec 0.1"), "whole slots: the decoder answers, with its version");
    check(r.decoder.passSeconds(Ft8Mode::Ft8) == QVector<double>({14.4}), "whole slots: one look at a slot");
    r.decoder.beginSlot(slotAt(0));
    r.feed(100000);
    r.decoder.dropSlot();
    r.feed(80000);
    r.decoder.beginSlot(slotAt(1));
    r.feed(168000);
    check(!r.decoder.isBusy(), "whole slots: nothing before 14.4 s");
    r.feed(9600);
    check(r.decoder.isBusy(), "whole slots: decoding from 14.4 s");
    r.waitFor([&] { return r.events.contains(QStringLiteral("idle")); });
    check(r.events == QStringList({"start 50", "decode 50", "end 50 (1) last", "idle"}), "whole slots: one pass, then idle");
    r.decoder.beginSlot(slotAt(2, Ft8Mode::Ft4));
    r.decoder.beginSlot(slotAt(3, Ft8Mode::Ft4));
    check(r.events.filter(QStringLiteral("doesn't decode FT4")).size() == 1, "whole slots: a mode it lacks is reported once");
    check(r.log().filter(QRegularExpression(QStringLiteral("^audio "))) == QStringList({"audio 180000"}), "whole slots: one full slot, none of the dropped one");
    check(!r.log().join(QLatin1Char('\n')).contains(QLatin1String("threads")) && r.log().filter(QStringLiteral("multithreaded_ft8")).isEmpty(),
          "whole slots: a decoder without the multithreaded one picks its own threads");
    qunsetenv("FT8_FAKE_WHOLE");
    QFile::remove(r.settings.program);
}

void testTrouble(const QString& log)
{
    Rig r(log);
    r.settings.myCall = QStringLiteral("CRASH");
    r.decoder.setSettings(r.settings);
    r.up();
    r.decoder.beginSlot(slotAt(0));
    r.feed(4800);
    r.waitFor([&] { return !r.decoder.isRunning(); });
    check(!r.decoder.isRunning() && r.events.filter(QStringLiteral("exited unexpectedly (code 7)")).size() == 1, "a crash is reported once");
    Rig other(log);
    other.settings.program = QStringLiteral("/bin/cat");
    other.decoder.setSettings(other.settings);
    check(!other.decoder.start() && other.events.value(0).contains(QLatin1String("neither")), "another program is refused");
    check(ft8IsJt9(QString()) && ft8IsJt9(QStringLiteral("/x/jt9.exe")) && !ft8IsJt9(QStringLiteral("/x/wsjt-codec")), "jt9 is told by its name");
    QFile::remove(log);
}

// ---- by hand, with a real decoder --------------------------------------------

int play(const QStringList& a)
{
    const bool live = a.at(1) == QLatin1String("live");
    Rig r({});
    r.settings.program = a.at(2);
    r.settings.myCall = QStringLiteral("K5PTB");
    r.settings.myGrid = QStringLiteral("EM13");
    r.settings.multithread.enabled = qEnvironmentVariableIsSet("FT8_MT");
    const Ft8Mode mode = qEnvironmentVariableIsSet("FT8_FT4") ? Ft8Mode::Ft4 : Ft8Mode::Ft8;
    r.decoder.setSettings(r.settings);
    qint64 start = 0;
    const auto now = [&] { return double(QDateTime::currentMSecsSinceEpoch() - start) / 1000; };
    QObject::connect(&r.decoder, &Ft8Decoder::decoded, [&](const Ft8DecoderSlot& s, int p, const Ft8DecodedMessage& m) {
        std::printf("D %06d %d %.1f %s\n", Ft8ModeInfo::nutc(s.startMs), p, live ? double(QDateTime::currentMSecsSinceEpoch() - s.startMs) / 1000 : now(), qPrintable(m.line));
    });
    QObject::connect(&r.decoder, &Ft8Decoder::passFinished, [&](const Ft8DecoderSlot& s, int p, int n, bool last) {
        std::printf("P %06d %d %.1f %d%s\n", Ft8ModeInfo::nutc(s.startMs), p, live ? double(QDateTime::currentMSecsSinceEpoch() - s.startMs) / 1000 : now(), n, last ? " last" : "");
    });
    QObject::connect(&r.decoder, &Ft8Decoder::problem, [](const QString& w) { std::printf("! %s\n", qPrintable(w)); });
    if (!r.up()) return 1;
    const qint64 slotMs = Ft8ModeInfo::slotMs(mode);
    start = live ? (QDateTime::currentMSecsSinceEpoch() / slotMs + 1) * slotMs : QDateTime::currentMSecsSinceEpoch();
    for (int i = 3; i < a.size(); ++i) {
        Ft8ReplayFile file;
        QString why;
        if (!Ft8Replay::load(a.at(i), mode, &file, &why)) { std::printf("! %s\n", qPrintable(why)); return 1; }
        file.samples.resize(size_t(Ft8ModeInfo::slotSamples(mode)));
        const qint64 at = live ? start + (i - 3) * slotMs : file.nameMs;
        if (live) r.waitFor([&] { return QDateTime::currentMSecsSinceEpoch() >= at; }, 20000);
        std::printf("S %06d %s\n", Ft8ModeInfo::nutc(at), qPrintable(file.name));
        r.decoder.beginSlot({at, mode, 14.074, QStringLiteral("20m"), !live});
        if (!live) {
            r.decoder.feed(file.samples.data(), int(file.samples.size()));
            r.waitFor([&] { return !r.decoder.isBusy(); }, 30000);
            continue;
        }
        for (int k = 0; k < int(file.samples.size()); k += 1200) {
            r.waitFor([&] { return QDateTime::currentMSecsSinceEpoch() >= at + (k + 1200) / 12; }, 1000);
            r.decoder.feed(file.samples.data() + k, 1200);
        }
    }
    r.waitFor([] { return false; }, live ? 4000 : 100);
    return 0;
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    const QStringList args = app.arguments();
    if (args.size() > 3 && (args.at(1) == QLatin1String("live") || args.at(1) == QLatin1String("replay"))) return play(args);
    if (args.contains(QStringLiteral("-a"))) return fakeCodec();
    if (args.contains(QStringLiteral("-v"))) { std::printf("wsjt-codec 3.3.0-test (revision 000000)\n"); return 0; }

    const Ft8CodecInfo info = Ft8CodecInfo::detect(app.applicationFilePath());   // before the log: it runs the stand-in
    check(info.text() == QLatin1String("wsjt-codec 3.3.0-test") && info.streams && info.multithread && info.decodes(Ft8Mode::Ft4),
          "wsjt-codec is known by its answer");
    QTemporaryDir dir;
    const QString log = dir.filePath(QStringLiteral("log"));
    qputenv("FT8_FAKE_LOG", log.toLocal8Bit());
    testLive(log);
    testReplay(log);
    testWholeSlots(log);
    testTrouble(log);
    std::printf("%d failure(s)\n", failures);
    return failures ? 1 : 0;
}

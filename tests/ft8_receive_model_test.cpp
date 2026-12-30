// The FT8/FT4 tool's receive model and decoder.
//   - slots: which slot audio belongs to, late starts, gaps, mode changes, records and saved files, with a
//     stand-in decoder (Ft8Decoder), so it needs no WSJT-X;
//   - replay files: names, mode rule, folders;
//   - the jt9 releases accepted, and the multithreaded gate;
//   - with an installed WSJT-X of a supported release: two committed synthetic slots and two off-air slots
//     decoded through the model's real receive path, and two decoders side by side. Without one, exit 77.
// Nothing here opens a radio, an audio device or a socket. AETHER_FT8_JT9 names a jt9 to use instead of the
// installed one.
#include "core/DecoderPcmAdapter.h"
#include "models/Ft8Decoder.h"
#include "models/Ft8Jt9Decoder.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8ReplayFile.h"
#include "models/Ft8Saver.h"
#include "models/RadioModel.h"

#include "TestSettingsProfile.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QMap>
#include <QProcess>
#include <QRegularExpression>
#include <QSharedMemory>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QTimeZone>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>

#ifdef Q_OS_UNIX
#include <unistd.h>
#endif

namespace AetherSDR {
class Ft8ReceiveModelTestAccess {
public:
    // 12 kHz audio as the resampler hands it on, heard from `captureMs`.
    static void feed(Ft8ReceiveModel& model, const std::vector<float>& samples, qint64 captureMs)
    {
        model.ingest(samples.data(), int(samples.size()), captureMs, captureMs, false);
    }
    static void pcm(Ft8ReceiveModel& model, const DecoderPcmBlock& block) { model.onPcm(block); }
};
} // namespace AetherSDR

using namespace AetherSDR;

namespace {

int failures = 0;
// A part needing an installed WSJT-X was skipped: exit 77 when nothing failed.
bool g_skippedWsjtx = false;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

bool waitFor(const std::function<bool()>& done, int ms = 3000)
{
    QElapsedTimer t;
    t.start();
    while (!done() && t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
    return done();
}

void settle(int ms = 150) { waitFor([] { return false; }, ms); }

QString readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.readAll()) : QString();
}

// ---- slots, with a stand-in decoder -------------------------------------------------------------------

class FakeDecoder final : public Ft8Decoder {
public:
    bool start() override { m_running = true; emit runningChanged(true); return true; }
    void stop() override { if (!m_running) return; m_running = false; emit runningChanged(false); }
    bool isRunning() const override { return m_running; }
    bool isBusy() const override { return false; }
    QString workingFolder() const override { return {}; }
    void setSettings(const Ft8DecoderSettings& s) override { settings = s; }
    Ft8MultithreadSettings effectiveMultithread() const override { return settings.multithread; }
    QVector<double> passSeconds(Ft8Mode) const override { return {12.0}; }
    void beginSlot(const Ft8DecoderSlot& s) override { begun.append(s); fed.append(0); dropped.append(false); }
    void feed(const qint16*, int count) override { if (!fed.isEmpty()) fed.last() += count; }
    void dropSlot() override { if (!dropped.isEmpty()) dropped.last() = true; }
    void discard() override { ++discards; }
    // A pass of the slot begun last, with one decode.
    void pass(const char* message, bool last)
    {
        const Ft8DecoderSlot slot = begun.last();
        emit passStarted(slot, 50);
        if (message) {
            Ft8DecodedMessage m;
            m.snr = -7;
            m.dt = 0.3;
            m.hz = 1234;
            m.message = QString::fromLatin1(message);
            m.line = QStringLiteral("120000  -7  0.3 1234 ~  ") + m.message;
            emit decoded(slot, 50, m);
        }
        emit passFinished(slot, 50, message ? 1 : 0, last);
        emit idle();
    }

    Ft8DecoderSettings settings;
    QList<Ft8DecoderSlot> begun;
    QList<int> fed;
    QList<bool> dropped;
    int discards = 0;

private:
    bool m_running = false;
};

struct FakeRig {
    RadioModel radio;
    FakeDecoder* decoder = new FakeDecoder;
    Ft8ReceiveModel model{radio, std::unique_ptr<Ft8Decoder>(decoder)};
    QTemporaryDir dir;
    Ft8ToolConfig cfg;
    explicit FakeRig(const char* mode = "FT8")
    {
        cfg.station.myCall = QStringLiteral("K1ABC");
        cfg.station.myGrid = QStringLiteral("FN42");
        cfg.decoder.mode = QString::fromLatin1(mode);
        cfg.saving.allTxt = Ft8ToolConfig::Saving::AllTxt::Disabled;
        cfg.saving.saveDir = dir.path();
        model.setConfig(cfg);
        model.start();
    }
    // `ms` of silence heard from `from`, in 100 ms blocks as the radio delivers it.
    void hear(qint64 from, int ms)
    {
        const std::vector<float> block(1200, 0.0f);
        for (int at = 0; at < ms; at += 100) Ft8ReceiveModelTestAccess::feed(model, block, from + at);
    }
    QStringList saved() const { return QDir(dir.path()).entryList({QStringLiteral("*.wav")}, QDir::Files, QDir::Name); }
};

constexpr qint64 kSlot0 = 1'800'000'000'000;   // a multiple of 15 s

void slotAssembly()
{
    {
        FakeRig r;
        check(r.model.isRunning() && r.decoder->settings.myCall == QLatin1String("K1ABC")
                  && r.decoder->settings.lowHz == r.cfg.waterfall.startHz && r.decoder->settings.highHz == r.cfg.waterfall.endHz,
              "slots: the decoder gets the station and the decode range");
        r.hear(kSlot0, 30000);
        check(r.decoder->begun.size() == 2 && r.decoder->begun[0].startMs == kSlot0 && r.decoder->begun[1].startMs == kSlot0 + 15000
                  && r.decoder->fed == QList<int>({180000, 180000}) && !r.decoder->dropped.contains(true),
              "slots: 30 s of FT8 audio is two whole slots");
        check(!r.decoder->begun[0].recorded, "slots: live audio is not marked recorded");
    }
    {
        FakeRig r("FT4");
        r.hear(kSlot0, 15000);
        check(r.decoder->begun.size() == 2 && r.decoder->begun[1].startMs == kSlot0 + 7500 && r.decoder->begun[1].mode == Ft8Mode::Ft4
                  && r.decoder->fed == QList<int>({90000, 90000}),
              "slots: FT4 slots are 7.5 s");
    }
    {
        FakeRig r;
        r.hear(kSlot0 + 1000, 14000);
        r.hear(kSlot0 + 15000 + 1100, 13900);
        const QVector<Ft8SlotRecord> recs = r.model.slotRecords();
        check(r.decoder->dropped == QList<bool>({false, true}) && recs.size() == 2 && recs[0].decoded && !recs[1].decoded
                  && recs[1].skipReason == QLatin1String("late"),
              "slots: a first sample 1.0 s in is decoded, 1.1 s in is late");
    }
    {
        FakeRig r;
        r.hear(kSlot0, 5000);
        DecoderPcmBlock gap;
        gap.samples = QVector<float>(2400, 0.0f);
        gap.discontinuity = true;
        gap.captureMs = kSlot0 + 6000;
        Ft8ReceiveModelTestAccess::pcm(r.model, gap);
        r.hear(kSlot0 + 15000, 15000);
        check(r.decoder->dropped == QList<bool>({true, false}) && r.model.slotRecords().first().skipReason == QLatin1String("gap"),
              "slots: a gap drops its slot, and the next one is clean");
    }
    {
        FakeRig r;
        r.hear(kSlot0, 5000);
        r.cfg.decoder.mode = QStringLiteral("FT4");
        r.model.setConfig(r.cfg);
        r.hear(kSlot0 + 7500, 7500);
        check(r.decoder->discards == 1 && r.decoder->begun.last().mode == Ft8Mode::Ft4
                  && r.model.slotRecords().first().skipReason == QLatin1String("mode change"),
              "slots: a new mode drops the slot in progress and starts the next in that mode");
    }
}

void decodesAndRecords()
{
    FakeRig r;
    QList<Ft8Decode> got;
    QObject::connect(&r.model, &Ft8ReceiveModel::decoded, [&](const Ft8Decode& d) { got << d; });
    QSignalSpy final(&r.model, &Ft8ReceiveModel::slotDecodesFinal);
    r.hear(kSlot0, 14900);
    r.decoder->pass("CQ W1AW FN31", false);
    check(final.isEmpty(), "decodes: a slot is not final before its last pass");
    r.decoder->pass(nullptr, true);
    check(got.size() == 1 && got[0].message == QLatin1String("CQ W1AW FN31") && got[0].snr == -7 && got[0].hz == 1234
              && got[0].slotStartMs == kSlot0 && got[0].mode == QLatin1String("FT8") && !got[0].replayed,
          "decodes: a decode carries its slot, level and offset");
    const Ft8SlotRecord rec = r.model.slotRecords().first();
    check(final.count() == 1 && rec.decodes == 1 && rec.stages.size() == 2, "decodes: the slot's record counts both passes");
}

void savedSlots()
{
    using Wav = Ft8ToolConfig::Saving::Wav;
    const auto run = [](Wav wav, const char* firstDecode) {
        auto r = std::make_unique<FakeRig>();
        r->cfg.saving.wav = wav;
        r->model.setConfig(r->cfg);
        QObject::connect(&r->model, &Ft8ReceiveModel::decoded, [m = &r->model](const Ft8Decode& d) { m->saveDecode(d); });
        r->hear(kSlot0, 15000);
        r->decoder->pass(firstDecode, true);
        r->hear(kSlot0 + 15000, 15000);
        r->decoder->pass(nullptr, true);
        r->hear(kSlot0 + 30000, 200);   // the second slot has ended
        settle(300);                    // the writer thread
        return r->saved().size();
    };
    check(run(Wav::None, "CQ W1AW FN31") == 0, "saving: None keeps nothing");
    check(run(Wav::All, "CQ W1AW FN31") == 2, "saving: All keeps every slot");
    check(run(Wav::Decoded, "CQ W1AW FN31") == 1, "saving: Decoded keeps only the slot with a decode");
}

// ---- replay files, releases, and WSJT-X's jt9 ----------------------------------------------------------

void replayFiles()
{
    qint64 ms = 0;
    check(Ft8Replay::parseName(QStringLiteral("261210_120000.wav"), &ms)
              && ms == QDateTime(QDate(2026, 12, 10), QTime(12, 0, 0), QTimeZone::UTC).toMSecsSinceEpoch(),
          "the slot time comes from the file name (yyMMdd_hhmmss, UTC, 20yy)");
    check(!Ft8Replay::parseName(QStringLiteral("261310_120000.wav"), &ms) && !Ft8Replay::parseName(QStringLiteral("cq.wav"), &ms)
              && !Ft8Replay::parseName(QStringLiteral("261210_120000.wav.bak"), &ms),
          "a bad date or name is refused");
    // Ft8Saver::wavFileName's own output (the FT4 :07.5 slot is named :08) is what is read back.
    const qint64 ft4Slot = QDateTime(QDate(2026, 12, 10), QTime(12, 0, 7, 500), QTimeZone::UTC).toMSecsSinceEpoch();
    check(Ft8Replay::parseName(Ft8Saver::wavFileName(ft4Slot), &ms)
              && ms == QDateTime(QDate(2026, 12, 10), QTime(12, 0, 8), QTimeZone::UTC).toMSecsSinceEpoch(),
          "an FT4 slot's file reads back as :08 (the name the saver wrote)");

    QString rule;
    check(Ft8Replay::modeForSamples(180000, Ft8Mode::Ft4, &rule) == Ft8Mode::Ft8 && rule.contains(QLatin1String("FT8")),
          "mode rule: 180000 samples is a 15 s slot, FT8, whatever the current mode");
    check(Ft8Replay::modeForSamples(72576, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft4 && Ft8Replay::modeForSamples(90000, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft4,
          "mode rule: 72576 (FT4's saved length) and 90000 samples are FT4");
    check(Ft8Replay::modeForSamples(120000, Ft8Mode::Ft4, &rule) == Ft8Mode::Ft4 && rule.contains(QLatin1String("ambiguous"))
              && Ft8Replay::modeForSamples(120000, Ft8Mode::Ft8, &rule) == Ft8Mode::Ft8,
          "mode rule: any other length is ambiguous and keeps the current mode, and the rule says so");

    QTemporaryDir dir;
    const std::vector<qint16> pcm(180000, 7);
    for (const char* name : {"261210_120000.wav", "261210_120015.wav", "261210_120030.wav", "notes.wav"}) {
        QFile f(dir.filePath(QLatin1String(name)));
        f.open(QIODevice::WriteOnly);
        f.write(Ft8Saver::wavBytes(pcm));
    }
    std::vector<qint16> back;
    QString why;
    check(Ft8Replay::readWav(dir.filePath(QStringLiteral("261210_120000.wav")), &back, &why) && back == pcm, "a saved .wav reads back sample for sample");
    {
        QFile f(dir.filePath(QStringLiteral("261210_999999.wav")));
        f.open(QIODevice::WriteOnly);
        f.write("RIFFxxxxWAVE");
    }
    check(!Ft8Replay::readWav(dir.filePath(QStringLiteral("261210_999999.wav")), &back, &why) && !why.isEmpty(), "a file that is not 12 kHz PCM is refused");
    QFile::remove(dir.filePath(QStringLiteral("261210_999999.wav")));
    check(Ft8Replay::filesFor(dir.path(), false, &why).size() == 3, "a folder is every yyMMdd_hhmmss.wav in it, and nothing else");
    check(Ft8Replay::filesFor(dir.filePath(QStringLiteral("261210_120015.wav")), false, &why).size() == 1, "a file is itself");
    const QStringList rest = Ft8Replay::filesFor(dir.filePath(QStringLiteral("261210_120015.wav")), true, &why);
    check(rest.size() == 2 && rest.first().endsWith(QLatin1String("120015.wav")) && rest.last().endsWith(QLatin1String("120030.wav")),
          "--all: the file and the ones after it (WSJT-X's Decode remaining files in directory)");
    check(Ft8Replay::filesFor(dir.filePath(QStringLiteral("notes.wav")), false, &why).isEmpty() && !why.isEmpty()
              && Ft8Replay::filesFor(dir.filePath(QStringLiteral("nope.wav")), false, &why).isEmpty(),
          "a name that is not a slot's, or a missing file, is refused");
}

// The multithreaded decoder needs a jt9 from WSJT-X 3.0.2: below that, or unknown, a stored "on" is kept in
// the config but the model does not act on it.
// RFC #8044 condition 1: a jt9 from any release but the supported ones, or of a release that cannot be read,
// is refused at start, with a message naming its release and the supported ones, and is never launched. (The "jt9"
// here is a script that does nothing, its release fixed by the cache: were the gate to fail, launching it is harmless.)
void versionGate()
{
    using V = Ft8Jt9Version;
    QTemporaryDir dir;
#ifdef Q_OS_WIN
    const QString exe = dir.filePath(QStringLiteral("fake-jt9.bat"));
    const QByteArray body = "@exit /b 0\r\n";
#else
    const QString exe = dir.filePath(QStringLiteral("fake-jt9"));
    const QByteArray body = "#!/bin/sh\nexit 0\n";
#endif
    {
        QFile f(exe);
        check(f.open(QIODevice::WriteOnly) && f.write(body) == body.size(), "(version gate: the stand-in jt9 is written)");
        f.close();
        f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    }
    check(QFileInfo(exe).isExecutable(), "(version gate: the stand-in jt9 is executable)");
    struct Case {
        V version;
        const char* says;
    };
    for (const Case& c : {Case{{2, 7, 0}, "WSJT-X 2.7.0"}, Case{{3, 3, 0}, "WSJT-X 3.3.0"}, Case{{3, 0, 3}, "WSJT-X 3.0.3"},
                          Case{{3, 1, 0}, "WSJT-X 3.1.0"}, Case{{3, 2, 1}, "WSJT-X 3.2.1"}, Case{{}, "could not be read"}}) {
        V::setCachedForTest(exe, c.version);
        RadioModel radio;
        Ft8ReceiveModel model(radio);
        Ft8ToolConfig cfg;
        cfg.decoder.jt9Path = exe;
        model.setConfig(cfg);
        QStringList said;
        QObject::connect(&model, &Ft8ReceiveModel::statusChanged, [&said](const QString& t) { said << t; });
        const bool started = model.start();
        const QString text = said.join(QLatin1Char('\n'));
        check(!started && !model.isRunning() && text.contains(QLatin1String(c.says))
                  && text.contains(QLatin1String("supports WSJT-X 3.0.0, 3.0.1, 3.0.2 and 3.2.0"))
                  && text.contains(QLatin1String("official package")),
              qPrintable(QStringLiteral("version gate: %1 is refused, saying so").arg(QLatin1String(c.says))));
    }
    V::clearCache();
}

// A 3.2.0 jt9 whose control words are not the ones we know says so and quits (3.2.0-rc1's lib/jt9a.f90): the window
// tells the operator that, not just that jt9 exited.
void incompatibleJt9()
{
#ifndef Q_OS_WIN
    QTemporaryDir dir;
    const QString exe = dir.filePath(QStringLiteral("fake-jt9"));
    QFile f(exe);
    check(f.open(QIODevice::WriteOnly)
              && f.write("#!/bin/sh\necho ' jt9a: Incompatible shared-memory protocol version.'\nexit 0\n") > 0,
          "(the stand-in jt9 is written)");
    f.close();
    f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    Ft8Jt9Version::setCachedForTest(exe, {3, 2, 0, 2});
    RadioModel radio;
    Ft8ReceiveModel model(radio);
    Ft8ToolConfig cfg;
    cfg.decoder.jt9Path = exe;
    model.setConfig(cfg);
    QStringList said;
    QObject::connect(&model, &Ft8ReceiveModel::statusChanged, [&said](const QString& t) { said << t; });
    check(model.start(), "3.2.0-rc2 is accepted");
    settle(1500);
    const QString text = said.join(QLatin1Char('\n'));
    check(!model.isRunning() && text.contains(QLatin1String("from WSJT-X 3.2.0-rc2, but its interface"))
              && !text.contains(QLatin1String("exited unexpectedly")),
          "an incompatible jt9: decoding stops, and the message says why");
    Ft8Jt9Version::clearCache();
#endif
}

void multithreadGate()
{
    using V = Ft8Jt9Version;
    RadioModel radio;
    Ft8ReceiveModel model(radio);
    Ft8ToolConfig cfg;
    cfg.decoder.multithread.enabled = true;
    cfg.decoder.multithread.threads = 4;

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-300");
    V::setCachedForTest(cfg.decoder.jt9Path, {3, 0, 0});
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "jt9 3.0.0 does not apply a stored multithreaded \"on\"");
    check(model.config().decoder.multithread.enabled && model.config().decoder.multithread.threads == 4,
          "the stored \"on\" is not overwritten");
    check(model.stageSeconds().size() == 3, "the standard three-stage schedule on 3.0.0");

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-unknown");
    V::setCachedForTest(cfg.decoder.jt9Path, {});
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "an unknown jt9 version does not apply it either");

    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-302");
    V::setCachedForTest(cfg.decoder.jt9Path, {3, 0, 2});
    model.setConfig(cfg);
    check(model.effectiveMultithread().enabled && model.effectiveMultithread().threads == 4, "jt9 3.0.2 applies it");
    check(model.stageSeconds().size() == 1, "the one-stage multithreaded schedule (Normal start) on 3.0.2");

    cfg.decoder.multithread.enabled = false;
    model.setConfig(cfg);
    check(!model.effectiveMultithread().enabled, "off stays off on 3.0.2");
}

// A run that ends without its destructors: what a crash of AetherSDR leaves behind, in a process of its own.
QString runKey(qint64 pid) { return QStringLiteral("aethersdr-ft8-%1-1").arg(pid); }

#ifdef Q_OS_UNIX
[[noreturn]] void crashedRun(const QString& runsFolder)
{
    QCoreApplication::setApplicationName(QStringLiteral("ft8-crash"));
    const qint64 pid = ::getpid();
    QDir().mkpath(QStringLiteral("%1/261210_120000-%2-1").arg(runsFolder).arg(pid));
    auto* memory = new QSharedMemory(QSharedMemory::legacyNativeKey(runKey(pid)));
    const bool ok = memory->create(4096);
    std::printf("%lld %d\n", static_cast<long long>(pid), ok ? 1 : 0);
    std::fflush(stdout);
    ::_exit(0);
}
#endif

void crashedRunIsCleanedUp(const char* self)
{
#ifdef Q_OS_UNIX
    QProcess crash;
    crash.start(QString::fromLocal8Bit(self), {QStringLiteral("--crash"), Ft8Jt9Decoder::runsFolder()});
    crash.waitForFinished(10000);
    const QList<QByteArray> said = crash.readAllStandardOutput().trimmed().split(' ');
    check(said.size() == 2 && said[1] == "1", "(a run ended without cleaning up)");
    if (said.size() != 2) { return; }
    const qint64 pid = said[0].toLongLong();
    const QString folder = QStringLiteral("%1/261210_120000-%2-1").arg(Ft8Jt9Decoder::runsFolder()).arg(pid);
    // Something of the user's, behind a link named like a dead run.
    QTemporaryDir precious;
    QFile keep(precious.filePath(QStringLiteral("keep.txt")));
    check(keep.open(QIODevice::WriteOnly) && keep.write("x") == 1, "(a file that must survive)");
    keep.close();
    const QString link = QStringLiteral("%1/261210_120001-%2-1").arg(Ft8Jt9Decoder::runsFolder()).arg(pid);
    check(QFile::link(precious.path(), link), "(a link to its folder, among the runs)");

    // Any start will do; this "jt9" exits at once.
    QTemporaryDir dir;
    const QString exe = dir.filePath(QStringLiteral("fake-jt9"));
    QFile f(exe);
    check(f.open(QIODevice::WriteOnly) && f.write("#!/bin/sh\nexit 0\n") > 0, "(the stand-in jt9 is written)");
    f.close();
    f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    Ft8Jt9Version::setCachedForTest(exe, {3, 0, 2});
    RadioModel radio;
    Ft8ReceiveModel model(radio);
    Ft8ToolConfig cfg;
    cfg.decoder.jt9Path = exe;
    model.setConfig(cfg);
    model.start();
    settle(800);
    QSharedMemory left(QSharedMemory::legacyNativeKey(runKey(pid)));
    check(!left.attach(), "a start frees the shared memory that a crashed run left behind");
    check(!QFileInfo::exists(folder), "...and removes its folder");
    check(keep.exists(), "...but never follows a link out of the runs' folder");
    QFile::remove(link);
    model.stop();
    Ft8Jt9Version::clearCache();
#else
    (void)self;   // Windows frees it with the process
#endif
}

struct Rig {
    RadioModel radio;
    Ft8ReceiveModel model{radio};
    QTemporaryDir dir;
    QList<Ft8Decode> decodes;
    Ft8ToolConfig cfg;
    explicit Rig(const QString& jt9)
    {
        cfg.station.myCall = QStringLiteral("K5PTB");
        cfg.station.myGrid = QStringLiteral("EM10");
        cfg.decoder.jt9Path = jt9;
        cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
        cfg.saving.saveDir = dir.filePath(QStringLiteral("wav"));
        cfg.saving.wav = Ft8ToolConfig::Saving::Wav::None;
        cfg.saving.allTxt = Ft8ToolConfig::Saving::AllTxt::NoSplit;
        cfg.saving.removeOld = false;
        model.setConfig(cfg);
        QObject::connect(&model, &Ft8ReceiveModel::decoded, [this](const Ft8Decode& d) { decodes.append(d); });
    }
    QString allTxt() const { return readAll(QDir(Ft8Saver::allTxtDir(cfg.saving)).filePath(QStringLiteral("ALL.TXT"))); }
};

// RFC #8044 condition 4: each decoder is its own. A second model in the process (a second AetherSDR window's worth)
// never stops the first's jt9: with one fixed shared-memory key, the second start told the first's jt9 to quit. Each
// jt9 needs a 48 MB block, and macOS allows 100 MB in all (WSJT-X's installer settings), so a second decoder runs
// only where there is room (not while another AetherSDR or WSJT-X is decoding); without room it is refused, and the
// first must still run. A decoder stopped and started again at once starts, after its last jt9 has gone.
void twoDecodersApart(const QString& jt9)
{
    Rig a(jt9);
    Rig b(jt9);
    check(a.model.start(), "decoders: the first starts");
    settle(1000);
    check(a.model.isRunning(), "decoders: (the first is running)");
    QStringList refused;
    QObject::connect(&b.model, &Ft8ReceiveModel::statusChanged, [&](const QString& t) { refused << t; });
    b.model.start();
    settle(1500);
    check(a.model.isRunning(), "decoders: a second decoder starting never stops the first");
    const bool both = b.model.isRunning();
    if (both) {
        check(a.model.outputDir() != b.model.outputDir(), "decoders: each has its own run folder");
        const QStringList slot{QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")};
        QSignalSpy aDone(&a.model, &Ft8ReceiveModel::replayFinished);
        QSignalSpy bDone(&b.model, &Ft8ReceiveModel::replayFinished);
        QString why;
        check(a.model.startReplay(slot, &why) && b.model.startReplay(slot, &why), "decoders: both replay a slot");
        check(waitFor([&] { return aDone.count() == 1 && bDone.count() == 1; }, 120000), "decoders: both replays finish");
        std::printf("      decoders: %d and %d decodes\n", int(a.decodes.size()), int(b.decodes.size()));
        check(!a.decodes.isEmpty() && a.decodes.size() == b.decodes.size(), "decoders: each decodes the slot, the same decodes");
    } else {
        // Only the system's shared-memory limit may refuse it, never a name the first one holds.
        check(!refused.join(QLatin1Char(' ')).contains(QLatin1String("already exists")), "decoders: the second has its own memory");
        std::printf("      decoders: no room for a second 48 MB block here (another decoder is running): the side-by-side "
                    "replay was not run\n");
    }
    b.model.stop();
    const int before = int(a.decodes.size());
    a.model.stop();
    check(a.model.start(), "decoders: one stopped and started again at once starts");
    check(waitFor([&] { return a.model.isRunning(); }, 5000), "decoders: ...and runs, once its last jt9 has gone");
    const QStringList again{QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")};
    QSignalSpy done(&a.model, &Ft8ReceiveModel::replayFinished);
    QString why;
    check(a.model.startReplay(again, &why), "decoders: the restarted decoder replays a slot");
    check(waitFor([&] { return done.count() == 1; }, 120000) && int(a.decodes.size()) > before,
          "decoders: ...and decodes it");
    a.model.stop();
}

// A mode chosen while files are replayed is the mode afterwards.
void modeDuringReplay(const QString& jt9)
{
    Rig rig(jt9);
    if (!rig.model.start()) { g_skippedWsjtx = true; return; }
    check(waitFor([&] { return rig.model.isRunning(); }, 8000), "(running)");
    QSignalSpy finished(&rig.model, &Ft8ReceiveModel::replayFinished);
    QString why;
    check(rig.model.startReplay({QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")}, &why), "(a replay starts)");
    rig.cfg.decoder.mode = QStringLiteral("FT4");
    rig.model.setConfig(rig.cfg);
    check(waitFor([&] { return finished.count() == 1; }, 60000) && !rig.decodes.isEmpty(), "the replay goes on");
    check(rig.model.mode() == Ft8Mode::Ft4, "a mode chosen during a replay is the mode after it");
}

void replayThroughTheModel(const QString& jt9)
{
    Rig rig(jt9);
    QObject::connect(&rig.model, &Ft8ReceiveModel::decoded, [&](const Ft8Decode& d) { rig.model.saveDecode(d); });

    QString why;
    check(!rig.model.startReplay({}, &why), "replay: nothing to replay is refused");
    check(!rig.model.startReplay({QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay/261210_120000.wav")}, &why)
              && why.contains(QLatin1String("not running")),
          "replay: refused while the model is not running (Start first)");
    if (!rig.model.start()) {
        std::printf("SKIP: the model did not start (shared memory or jt9 unavailable): %s\n", qPrintable(why));
        g_skippedWsjtx = true;
        return;
    }
    QSignalSpy changed(&rig.model, &Ft8ReceiveModel::replayChanged);
    QSignalSpy finished(&rig.model, &Ft8ReceiveModel::replayFinished);
    QSignalSpy levels(&rig.model, &Ft8ReceiveModel::inputLevel);   // the input meter reads replayed audio too
    QSignalSpy passes(&rig.model, &Ft8ReceiveModel::stageFinished);
    const QString dirPath = QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_replay");
    const QStringList files = Ft8Replay::filesFor(dirPath, true, &why);
    check(files.size() == 2, "the two committed fixtures are found");
    check(rig.model.startReplay(files, &why), "replay starts");
    check(rig.model.isReplaying() && rig.model.replayText().startsWith(QLatin1String("Replay")), "isReplaying, and the clock text says Replay");
    check(!rig.model.startReplay(files, &why) && why.contains(QLatin1String("already")), "a second replay is refused while one runs");
    check(waitFor([&] { return finished.count() == 1; }, 180000), "the replay finishes");

    {
        // One reading per 3456 samples ingested: the FT8 file is 15 s (52 full blocks), the FT4 one 7.5 s (26 of 3456 samples).
        bool sane = true;
        for (const QList<QVariant>& l : levels)
            sane = sane && l.at(0).toFloat() >= 0.0f && l.at(1).toFloat() >= l.at(0).toFloat() - 0.01f;
        std::printf("      %d input level readings from the replay\n", int(levels.count()));
        check(levels.count() == 52 + 26 && sane,
              "the model emits inputLevel once per 3456 samples of replayed audio");
    }
    check(!rig.model.isReplaying() && changed.count() >= 2 && !changed.last().first().toBool(), "replayChanged(false) at the end");
    std::printf("      %d decode passes for 2 replayed slots\n", int(passes.count()));
    check(passes.count() == 2, "a replayed slot is one disk-data decode request at its end, as WSJT-X's File > Open (jt9 runs the passes)");
    check(rig.model.mode() == Ft8Mode::Ft8, "the model's mode is back to the configured one");
    const auto wanted = [&](const char* msg, int hz, int slotUtc) {
        for (const Ft8Decode& d : rig.decodes)
            if (d.message == QLatin1String(msg) && std::abs(d.hz - hz) <= 3 && d.slotUtc == slotUtc && d.replayed) return true;
        return false;
    };
    check(wanted("CQ K1ABC FN42", 1000, 120000), "FT8: the message comes back at its offset, stamped from the file name, flagged replayed");
    check(wanted("CQ W1AW FN31", 1500, 120008), "FT4: the message comes back (mode from the sample count), stamped :08");
    const bool allReplayed = std::all_of(rig.decodes.cbegin(), rig.decodes.cend(), [](const Ft8Decode& d) { return d.replayed; });
    check(!rig.decodes.isEmpty() && allReplayed, "every decode of the replay is flagged replayed");
    for (const Ft8Decode& d : rig.decodes)
        if (d.message.startsWith(QLatin1String("CQ K1ABC"))) check(d.snr >= -2 && d.snr <= 14, "the SNR is about what the fixture was made with");

    settle(500);   // the writer thread
    const QString all = rig.allTxt();
    check(all.contains(QLatin1String("261210_120000")) && all.contains(QRegularExpression(QStringLiteral("261210_120000 +0\\.000 Rx FT8 .*CQ K1ABC FN42"))),
          "ALL.TXT has the FT8 line with the file's time stamp");
    check(all.contains(QRegularExpression(QStringLiteral("261210_120008 +0\\.000 Rx FT4 .*CQ W1AW FN31"))), "...and the FT4 line, stamped :08 as the file is named");
    const QVector<Ft8SlotRecord> recs = rig.model.slotRecords();
    check(recs.size() == 2 && recs[0].replayed && recs[0].decoded && recs[0].mode == QLatin1String("FT8") && recs[1].mode == QLatin1String("FT4")
              && recs[0].decodes >= 1 && recs[1].decodes >= 1 && !recs[0].stages.isEmpty() && recs[0].slotUtc == 120000,
          "slotRecords: both slots, decoded, with their stages and decode counts");
    check(rig.model.config().decoder.mode == QLatin1String("FT8"), "the settings were not touched by the FT4 file");

    rig.model.stop();
}

// Decode parity on real signals: two busy off-air 20 m slots, replayed through the
// model, must give exactly what WSJT-X's jt9 gives run on the same files: every message, SNR, DT and frequency. A
// replayed file is one disk-data decode (WSJT-X File > Open; jt9 runs the FT8 passes itself). Sent pass by pass without
// that flag, jt9's wall-clock bail-out dropped about 6% of the decodes and moved SNRs.
void offAirParity(const QString& jt9)
{
    const QString dirPath = QStringLiteral(AETHER_SOURCE_DIR "/tests/fixtures/ft8_offair");
    QString why;
    const QStringList files = Ft8Replay::filesFor(dirPath, true, &why);
    check(files.size() == 2, "parity: the two off-air slots are found");
    if (files.size() != 2) return;

    // jt9 directly, both files in one process (it keeps its hash table across them, as the window's jt9 does).
    QTemporaryDir work;
    QProcess p;
    p.setWorkingDirectory(work.path());
    QStringList args{QStringLiteral("-8"), QStringLiteral("-d"), QStringLiteral("3"), QStringLiteral("-L"), QStringLiteral("100"),
                     QStringLiteral("-H"), QStringLiteral("3100"), QStringLiteral("-f"), QStringLiteral("1500"), QStringLiteral("-F"),
                     QStringLiteral("20"), QStringLiteral("-c"), QStringLiteral("K5PTB"), QStringLiteral("-G"), QStringLiteral("EM10")};
    args << files;
    p.start(jt9, args);
    check(p.waitForFinished(120000), "parity: jt9 ran on the files");
    QMap<QString, QString> direct;   // "utc message" -> "snr dt hz"
    static const QRegularExpression line(QStringLiteral("^(\\d{6})\\s+(-?\\d+)\\s+(-?\\d+\\.\\d)\\s+(\\d+)\\s+~\\s+(.*?)\\s*(?:a\\d)?\\s*$"));
    for (const QString& l : QString::fromLocal8Bit(p.readAllStandardOutput()).split(QLatin1Char('\n'))) {
        const QRegularExpressionMatch m = line.match(l.trimmed());
        if (!m.hasMatch()) continue;
        const QString msg = m.captured(5).simplified();
        const double dt = m.captured(3).toDouble() + 0.0;   // "-0.0" and "0.0" are one DT
        direct.insert(m.captured(1) + QLatin1Char(' ') + msg,
                      QStringLiteral("%1 %2 %3").arg(m.captured(2).toInt()).arg(QString::number(dt == 0.0 ? 0.0 : dt, 'f', 1))
                          .arg(m.captured(4).toInt()));
    }

    // The window's path.
    Rig rig(jt9);
    rig.cfg.decoder.depth = 3;
    rig.cfg.decoder.enableAp = true;   // jt9's file mode always has AP on
    rig.model.setConfig(rig.cfg);
    if (!rig.model.start()) {
        std::printf("SKIP: the model did not start for the parity check\n");
        g_skippedWsjtx = true;
        return;
    }
    QSignalSpy finished(&rig.model, &Ft8ReceiveModel::replayFinished);
    check(rig.model.startReplay(files, &why), "parity: the replay starts");
    check(waitFor([&] { return finished.count() == 1; }, 180000), "parity: the replay finishes");
    rig.model.stop();
    QMap<QString, QString> ours;
    for (const Ft8Decode& d : rig.decodes)
        ours.insert(QStringLiteral("%1 %2").arg(d.slotUtc, 6, 10, QLatin1Char('0')).arg(d.message.simplified()),
                    QStringLiteral("%1 %2 %3").arg(d.snr).arg(QString::number(std::abs(d.dt) < 0.05 ? 0.0 : d.dt, 'f', 1)).arg(d.hz));
    QStringList diff;
    for (auto it = direct.cbegin(); it != direct.cend(); ++it)
        if (ours.value(it.key()) != it.value()) diff << QStringLiteral("jt9 %1 [%2] ours [%3]").arg(it.key(), it.value(), ours.value(it.key()));
    for (auto it = ours.cbegin(); it != ours.cend(); ++it)
        if (!direct.contains(it.key())) diff << QStringLiteral("only ours %1 [%2]").arg(it.key(), it.value());
    std::printf("      parity: jt9 %d decodes, ours %d, %d difference(s)\n", int(direct.size()), int(ours.size()), int(diff.size()));
    for (int i = 0; i < std::min<int>(diff.size(), 10); ++i) std::printf("        %s\n", qPrintable(diff[i]));
    check(direct.size() >= 90 && diff.isEmpty(),
          "parity: the window's decodes of two off-air slots equal jt9's, message, SNR, DT and frequency");
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
#ifdef Q_OS_UNIX
    if (argc == 3 && QByteArray(argv[1]) == "--crash") { crashedRun(QString::fromLocal8Bit(argv[2])); }
#endif
    TestSettingsProfile settings(QStringLiteral("ft8-receive-model-test"));
    QApplication app(argc, argv);
    slotAssembly();
    decodesAndRecords();
    savedSlots();
    replayFiles();
    versionGate();
    incompatibleJt9();
    multithreadGate();
    crashedRunIsCleanedUp(argv[0]);
    QString jt9;
    for (const QString& c : QStringList{qEnvironmentVariable("AETHER_FT8_JT9")} + ft8DefaultJt9Candidates()) {
        if (QFileInfo(c).isFile() && QFileInfo(c).isExecutable() && Ft8Jt9Version::detect(c).supported()) {
            jt9 = c;
            break;
        }
    }
    if (!jt9.isEmpty()) {
        std::printf("      jt9 %s (WSJT-X %s)\n", qPrintable(QDir::toNativeSeparators(jt9)),
                    qPrintable(Ft8Jt9Version::detect(jt9).text()));
        modeDuringReplay(jt9);
        replayThroughTheModel(jt9);
        twoDecodersApart(jt9);
        offAirParity(jt9);
    } else {
        std::printf("SKIP: no jt9 of WSJT-X %s is installed: its parts did not run\n", qPrintable(Ft8Jt9Version::supportedText()));
        g_skippedWsjtx = true;
    }
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : (g_skippedWsjtx ? 77 : 0);
}

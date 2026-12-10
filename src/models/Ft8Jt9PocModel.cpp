#include "Ft8Jt9PocModel.h"

#include "BandSettings.h"
#include "DecoderAudioModel.h"
#include "Ft8Jt9DecData.h"
#include "Ft8Message.h"
#include "Ft8StageSchedule.h"
#include "Ft8Saver.h"
#include "RadioModel.h"
#include "SliceModel.h"
#include "TransmitModel.h"
#include "core/AppSettings.h"
#include "core/DecoderPcmAdapter.h"
#include "core/Resampler.h"
#include "core/dsp/FftwPlannerLock.h"

#include <fftw3.h>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QPointer>
#include <QProcess>
#include <QRegularExpression>
#include <QSharedMemory>
#include <QTextStream>
#include <QThread>
#include <QThreadPool>
#include <QTimeZone>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstring>
#include <map>
#include <mutex>
#include <numbers>
#include <utility>
#include <vector>

Q_LOGGING_CATEGORY(lcFt8Poc, "aether.ft8poc", QtInfoMsg)

namespace AetherSDR {

namespace {

constexpr int kRate = 12000;
constexpr int kMaxSlotSamples = 15 * kRate;   // FT8's slot, the longer one: 180000
constexpr int kHsym = 3456;                // one 0.288 s step (WSJT-X)
// The stages (hsym steps) come from ft8StageSchedule(): 41, 47, 50 for the standard
// FT8 decoder, fewer and later ones with the multithreaded decoder, 21 for FT4.
// The slot length, late-start guard and the rest of what depends on the mode: Ft8ModeInfo.
constexpr int kDayMs = 24 * 60 * 60 * 1000;   // the .wav cleanup's period
const QString kKey = QStringLiteral("aethersdr-ft8-poc");

qint64 nowMs() { return QDateTime::currentMSecsSinceEpoch(); }

QString slotText(int nutc) { return QStringLiteral("%1").arg(nutc, 6, 10, QChar('0')); }

template <size_t N> void pad(char (&dst)[N], const QString& s)
{
    const QByteArray b = s.toLatin1();
    std::memset(dst, ' ', N);
    std::memcpy(dst, b.constData(), std::min<size_t>(N, size_t(b.size())));
}

// The waterfall's FFT, on the UI thread with the rest of the model. FFTW's
// planner is process-global and not thread-safe, so planning and destruction
// take fftwPlannerMutex(); like TuningEstimator, only with try_lock, because a
// blocking lock here could freeze the window for seconds while another thread
// plans (#5895). A busy lock skips the line (or, at destruction, leaks the plan).
struct Spectrogram {
    fftw_plan plan = nullptr;
    std::vector<double> window, in;
    std::vector<std::complex<double>> out;
    std::vector<float> history;   // 12 kHz samples not yet consumed by a hop

    Spectrogram()
        : window(Ft8Jt9PocModel::kSpecFft), in(Ft8Jt9PocModel::kSpecFft),
          out(Ft8Jt9PocModel::kSpecFft / 2 + 1)
    {
        const int n = Ft8Jt9PocModel::kSpecFft;
        for (int i = 0; i < n; ++i)
            window[size_t(i)] = 0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n);
    }
    ~Spectrogram()
    {
        if (!plan) return;
        std::unique_lock<std::mutex> lock(fftwPlannerMutex(), std::try_to_lock);
        if (lock.owns_lock()) fftw_destroy_plan(plan);
    }
    bool ensurePlan()
    {
        if (plan) return true;
        std::unique_lock<std::mutex> lock(fftwPlannerMutex(), std::try_to_lock);
        if (!lock.owns_lock()) return false;
        plan = fftw_plan_dft_r2c_1d(Ft8Jt9PocModel::kSpecFft, in.data(),
                                    reinterpret_cast<fftw_complex*>(out.data()),
                                    FFTW_ESTIMATE | FFTW_UNALIGNED);
        return plan != nullptr;
    }
    // Appends samples; calls emitLine(samplesStillBuffered, dB) per hop.
    template <typename F> void feed(const float* x, int n, F&& emitLine)
    {
        history.insert(history.end(), x, x + n);
        const size_t fft = size_t(Ft8Jt9PocModel::kSpecFft);
        size_t at = 0;
        while (history.size() - at >= fft) {
            if (ensurePlan()) {
                for (size_t i = 0; i < fft; ++i) in[i] = double(history[at + i]) * window[i];
                fftw_execute_dft_r2c(plan, in.data(), reinterpret_cast<fftw_complex*>(out.data()));
                QVector<float> db(Ft8Jt9PocModel::kSpecBins);
                const double scale = 4.0 / double(fft);   // full-scale sine on a bin = 0 dB
                for (int k = 0; k < Ft8Jt9PocModel::kSpecBins; ++k)
                    db[k] = float(20.0 * std::log10(std::max(std::abs(out[size_t(k)]) * scale, 1e-10)));
                emitLine(int(history.size() - at - fft), db);
            }
            at += size_t(Ft8Jt9PocModel::kSpecHop);
        }
        history.erase(history.begin(), history.begin() + qsizetype(at));
    }
};

} // namespace

struct Ft8Jt9PocModel::Impl {
    RadioModel& radio;
    std::unique_ptr<DecoderAudioModel> audio;
    QPointer<SliceModel> slice;
    QString sessionGrid;   // a UDP Location request; this run of the program only

    QSharedMemory shm{QSharedMemory::legacyNativeKey(kKey)};
    QProcess proc;
    bool running = false;
    QString runDir;

    std::unique_ptr<Resampler> resampler;   // 24 kHz -> 12 kHz
    QByteArray resampled;
    Spectrogram spectrogram;

    // The slot being filled, WSJT-X Detector style: samples are appended from
    // the moment the clock enters the slot.
    std::vector<qint16> slotAudio = std::vector<qint16>(kMaxSlotSamples, 0);
    Ft8Mode mode = Ft8Mode::Ft8;   // the config's mode; setConfig() changes it between slots
    qint64 slotIndex = -1;
    qint64 slotStartMs = 0;
    int nutc = 0;
    int kin = 0;
    int nextStage = 0;
    bool skipSlot = false;
    // The transmit engine has asked the radio to key (setTxActive): the slot is ours.
    bool txActive = false;
    double dialMhz = 0.0;
    QString band;
    // This slot's stages (from the config at the slot start), and band-change state
    // for the multithreaded decoder's lbandchanged.
    std::vector<Ft8Stage> stages = ft8StageSchedule({});
    QString lastBand;
    bool bandChanged = false;
    bool busyLast = false;   // the running stage is its slot's last

    // jt9 state
    bool busy = false;
    int busyStage = 0;
    int busyNutc = 0;
    Ft8Mode busyMode = Ft8Mode::Ft8;
    qint64 busySlotStartMs = 0;
    QString busyBand;
    double busyDialMhz = 0.0;
    double busyTrigger = 0.0, busyStart = 0.0;
    int busyDecodes = 0;
    // Stages whose sample count arrived while jt9 was busy. They run late, in
    // order: skipping the 13.5 s stage would leave ft8_decode's dd1 holding the
    // 11.8 s snapshot, which the 14.4 s stage copies (11.8-13.5 s become silence).
    // jt9 bounds a late 13.5 s stage itself (it bails at 14.3 s by the clock).
    std::vector<std::pair<int, double>> pending;

    Ft8PocConfig config = Ft8PocConfig::load();
    QFile decFile, stageFile;
    QTextStream decOut, stageOut;

    // Saving. One writer thread takes the ALL.TXT lines and the slots' .wav files in order, so
    // a file is never deleted before it is written, and the GUI thread and the decode stages
    // never wait on the disk. A slot's .wav is queued when the slot ends (WSJT-X saves the
    // period's audio and may delete it later); under "Save decoded" it goes when the slot had no
    // decodes, which is known once stage 50 has finished (or, failing that, two slots later).
    struct SlotSave {
        QString dir;
        Ft8PocConfig::Saving::Wav mode = Ft8PocConfig::Saving::Wav::None;
        int decodes = 0;
        bool audioQueued = false;
        bool decodesDone = false;
    };
    std::map<qint64, SlotSave> saves;   // by slot start
    QThreadPool writer;
    QTimer* cleanupTimer = nullptr;

    explicit Impl(RadioModel& r) : radio(r)
    {
        writer.setMaxThreadCount(1);
        mode = Ft8ModeInfo::fromName(config.decoder.mode);
        stages = ft8StageSchedule(mode, config.decoder.multithread);
    }

    dec_data_t* dd() { return static_cast<dec_data_t*>(shm.data()); }

    void toJt9(int n, int istart, int idone)
    {
        if (!shm.isAttached()) return;
        shm.lock();
        dd()->ipc[0] = n;
        if (istart >= 0) dd()->ipc[1] = istart;
        if (idone >= 0) dd()->ipc[2] = idone;
        shm.unlock();
    }

    void resetSlot()
    {
        resampler.reset();
        spectrogram.history.clear();
        slotIndex = -1;
        kin = 0;
        nextStage = 0;
        pending.clear();
        busy = false;
    }
};

Ft8Jt9PocModel::Ft8Jt9PocModel(RadioModel& radio, QObject* parent)
    : QObject(parent), m(std::make_unique<Impl>(radio))
{
    qRegisterMetaType<Ft8PocDecode>();
    Impl& d = *m;
    d.audio = std::make_unique<DecoderAudioModel>(radio, DecoderAudioModel::Consumer::Ft8);
    connect(d.audio.get(), &DecoderAudioModel::pcmReady, this, &Ft8Jt9PocModel::onPcm);
    connect(d.audio.get(), &DecoderAudioModel::sourceReset, this, [this] {
        m->resampler.reset();
        m->spectrogram.history.clear();
        m->skipSlot = true;   // the slot in progress has a gap or another source
    });
    connect(d.audio.get(), &DecoderAudioModel::routeStatusChanged, this, [this] {
        qCInfo(lcFt8Poc) << "audio route status" << int(m->audio->routeStatus())
                         << "(0 inactive, 1 shared RX mix, 2 DAX unavailable, 3 DAX/native)";
    });
    d.cleanupTimer = new QTimer(this);
    d.cleanupTimer->setInterval(kDayMs);
    connect(d.cleanupTimer, &QTimer::timeout, this, &Ft8Jt9PocModel::removeOldFiles);
    connect(&radio, &RadioModel::sliceRemoved, this, [this](int id) {
        if (m->slice && m->slice->sliceId() == id) setSlice(nullptr);
    });

    connect(&d.proc, &QProcess::readyReadStandardOutput, this, &Ft8Jt9PocModel::onStdout);
    connect(&d.proc, &QProcess::readyReadStandardError, this, [this] {
        const QByteArray err = m->proc.readAllStandardError().trimmed();
        if (!err.isEmpty()) qCWarning(lcFt8Poc).noquote() << "jt9 stderr:" << QString::fromLocal8Bit(err);
    });
    connect(&d.proc, &QProcess::finished, this, [this](int code, QProcess::ExitStatus status) {
        if (!m->running) return;   // stop() asked for it
        qCWarning(lcFt8Poc) << "jt9 exited" << code << status;
        stop();
        emit statusChanged(tr("jt9 exited unexpectedly (code %1). Stopped.").arg(code));
    });
}

Ft8Jt9PocModel::~Ft8Jt9PocModel()
{
    stop();
    m->audio.reset();
}

bool Ft8Jt9PocModel::isRunning() const { return m->running; }
SliceModel* Ft8Jt9PocModel::slice() const { return m->slice; }
QString Ft8Jt9PocModel::outputDir() const { return m->runDir; }

Ft8Mode Ft8Jt9PocModel::mode() const { return m->mode; }

QVector<double> Ft8Jt9PocModel::stageSeconds() const
{
    QVector<double> out;
    for (const Ft8Stage& st : ft8StageSchedule(m->mode, m->config.decoder.multithread))
        out.append(double(st.hsym) * kHsym / kRate);
    return out;
}

const Ft8PocConfig& Ft8Jt9PocModel::config() const { return m->config; }

void Ft8Jt9PocModel::setConfig(const Ft8PocConfig& config)
{
    Impl& d = *m;
    d.config = config;
    d.config.normalize();
    const Ft8Mode mode = Ft8ModeInfo::fromName(d.config.decoder.mode);
    if (mode == d.mode) return;
    // A new mode: the slot in progress is dropped and the next one starts clean. jt9 keeps
    // running (WSJT-X does not restart it either: nmode goes in with each decode). A stage
    // already with jt9 finishes under the mode it started in.
    d.mode = mode;
    d.slotIndex = -1;
    d.kin = 0;
    d.nextStage = 0;
    d.pending.clear();
    d.skipSlot = true;
    d.stages = ft8StageSchedule(d.mode, d.config.decoder.multithread);
    for (auto it = d.saves.begin(); it != d.saves.end();)   // as stop() does: the slot in progress is not saved
        it = it->second.audioQueued ? std::next(it) : d.saves.erase(it);
}

QString Ft8Jt9PocModel::radioCallsign() const { return m->radio.callsign(); }

QString Ft8Jt9PocModel::radioGpsGrid() const { return m->radio.gpsGrid(); }

bool Ft8Jt9PocModel::isTransmitting() const { return m->radio.transmitModel().isTransmitting(); }

// The radio reports its transmit state a few hundred ms after the key, and a late start (up to 75% into
// the slot) can key close to the first decode stage; the engine's own request is the earlier word.
// Once set, the slot in progress is skipped (skipSlot stays set to the slot's end), and so is the next one
// if it is still on when that slot starts, exactly as for a radio-reported transmission.
void Ft8Jt9PocModel::setTxActive(bool on) { m->txActive = on; if (on) m->skipSlot = true; }

QString Ft8Jt9PocModel::myCall() const { return m->config.station.myCall; }

void Ft8Jt9PocModel::setSessionGrid(const QString& grid) { m->sessionGrid = grid.trimmed(); }

bool Ft8Jt9PocModel::isDecoding() const { return m->busy; }

QString Ft8Jt9PocModel::myGrid() const
{
    if (!m->sessionGrid.isEmpty()) return m->sessionGrid.left(6).toUpper();
    QString grid;
    if (m->config.station.autoGrid) grid = m->radio.gpsGrid().trimmed();
    if (grid.isEmpty()) grid = m->config.station.myGrid;
    return grid.left(6).toUpper();
}

QString Ft8Jt9PocModel::defaultJt9Path()
{
    return QStringLiteral("/Applications/wsjtx.app/Contents/MacOS/jt9");
}

QString Ft8Jt9PocModel::jt9Path() const
{
    const QString& path = m->config.decoder.jt9Path;
    return path.isEmpty() ? defaultJt9Path() : path;
}

bool Ft8Jt9PocModel::start()
{
    Impl& d = *m;
    if (d.running) return true;

    const QString jt9 = jt9Path();
    if (!QFileInfo(jt9).isExecutable()) {
        emit statusChanged(tr("jt9 not found at %1. Install WSJT-X 3.0, or set its path in FT8 Settings.").arg(jt9));
        return false;
    }

    d.runDir = QDir::tempPath() + QStringLiteral("/aethersdr-ft8-poc/")
        + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyMMdd_hhmmss"));
    QDir().mkpath(d.runDir + QStringLiteral("/data"));
    QDir().mkpath(d.runDir + QStringLiteral("/temp"));
    d.decFile.setFileName(d.runDir + QStringLiteral("/decodes.tsv"));
    d.stageFile.setFileName(d.runDir + QStringLiteral("/stages.tsv"));
    if (d.decFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        d.decOut.setDevice(&d.decFile);
        d.decOut << "slot\tstage\tt_s\tline\n";
    }
    if (d.stageFile.open(QIODevice::WriteOnly | QIODevice::Text)) {
        d.stageOut.setDevice(&d.stageFile);
        d.stageOut << "slot\tstage\ttrigger_s\tstart_s\tdone_s\tdecodes\tdial_mhz\n";
    }

    // Shared memory, as WSJT-X main.cpp:378-410 sets it up.
    for (int tries = 3; tries && d.shm.attach(); --tries) {   // orphaned jt9
        d.toJt9(0, 999, -1);
        d.shm.detach();
        QThread::sleep(1);
    }
    if (!d.shm.create(int(sizeof(dec_data_t)))) {
        const QString why = d.shm.errorString();
        qCWarning(lcFt8Poc).noquote() << "shared memory not created:" << why;
        emit statusChanged(tr("Shared memory (%1 MB) not available: %2. On macOS jt9 needs "
                              "kern.sysv.shmmax raised, as WSJT-X's installer does.")
                           .arg(sizeof(dec_data_t) / 1000000).arg(why));
        d.decFile.close();
        d.stageFile.close();
        return false;
    }
    d.shm.lock();
    std::memset(d.shm.data(), 0, sizeof(dec_data_t));
    d.shm.unlock();
    d.toJt9(0, 0, 0);

    // jt9, with WSJT-X's arguments (mainwindow.cpp:1110-1134).
    QProcessEnvironment penv = QProcessEnvironment::systemEnvironment();
    penv.insert(QStringLiteral("OMP_STACKSIZE"), QStringLiteral("10M"));
    d.proc.setProcessEnvironment(penv);
    const int fftThreads = std::min(std::max(QThread::idealThreadCount() - 1, 1), 3);
    d.proc.start(jt9, {QStringLiteral("-s"), kKey, QStringLiteral("-w"), QStringLiteral("1"),
                       QStringLiteral("-m"), QString::number(fftThreads),
                       QStringLiteral("-e"), QFileInfo(jt9).absolutePath(),
                       QStringLiteral("-a"), d.runDir + QStringLiteral("/data"),
                       QStringLiteral("-t"), d.runDir + QStringLiteral("/temp"),
                       // The read-only data jt9 ships with (ALLCALL7.TXT, which the
                       // multithreaded decoder opens), as WSJT-X 3.0.2 passes it
                       // (mainwindow.cpp:1133). jt9 3.0.0 accepts -r as well.
                       QStringLiteral("-r"), QFileInfo(jt9).absolutePath()});
    if (!d.proc.waitForStarted(5000)) {
        emit statusChanged(tr("jt9 did not start: %1").arg(d.proc.errorString()));
        d.shm.detach();
        d.decFile.close();
        d.stageFile.close();
        return false;
    }

    d.resetSlot();
    d.running = true;
    removeOldFiles();                  // at start, then once a day
    d.cleanupTimer->start();
    d.audio->setSlice(d.slice);
    d.audio->setEnabled(d.slice != nullptr);
    qCInfo(lcFt8Poc).noquote() << QStringLiteral("jt9 running (%1), depth %2, mycall '%3', grid '%4'; output in %5")
        .arg(jt9).arg(d.config.decoder.depth).arg(myCall(), myGrid(), d.runDir);
    emit runningChanged(true);
    emit statusChanged(d.slice ? tr("Listening. Decodes start with the next full slot.")
                               : tr("Running, but there is no active slice."));
    return true;
}

void Ft8Jt9PocModel::stop()
{
    Impl& d = *m;
    if (!d.running) return;
    d.running = false;
    if (d.audio) d.audio->setEnabled(false);
    if (d.proc.state() != QProcess::NotRunning) {
        d.toJt9(0, 999, -1);
        if (!d.proc.waitForFinished(3000)) d.proc.kill();
    }
    if (d.shm.isAttached()) d.shm.detach();
    d.resetSlot();
    d.cleanupTimer->stop();
    // Slots whose audio is already queued are settled with the decodes so far; the one in
    // progress is not saved.
    for (auto it = d.saves.begin(); it != d.saves.end();) {
        if (!it->second.audioQueued) { it = d.saves.erase(it); continue; }
        it->second.decodesDone = true;
        const qint64 slotStartMs = (it++)->first;
        resolveSave(slotStartMs);
    }
    d.decFile.close();
    d.stageFile.close();
    qCInfo(lcFt8Poc) << "stopped";
    emit runningChanged(false);
    emit statusChanged(tr("Stopped."));
}

void Ft8Jt9PocModel::setSlice(SliceModel* slice)
{
    m->slice = slice;
    m->audio->setSlice(slice);
    m->audio->setEnabled(m->running && slice != nullptr);
}

void Ft8Jt9PocModel::onPcm(const DecoderPcmBlock& block)
{
    Impl& d = *m;
    if (!d.running || block.samples.isEmpty()) return;
    if (block.discontinuity) d.skipSlot = true;

    if (!d.resampler)
        d.resampler = std::make_unique<Resampler>(DecoderPcmBlock::kSampleRateHz, kRate, 16384);
    const int n = d.resampler->process(block.samples.constData(), int(block.samples.size()), d.resampled);
    const float* out = reinterpret_cast<const float*>(d.resampled.constData());

    const qint64 now = nowMs();
    // The waterfall sees every sample, decoded slot or not.
    d.spectrogram.feed(out, n, [&](int buffered, const QVector<float>& db) {
        emit spectrumLine(now - qint64(buffered) * 1000 / kRate, db);
    });

    const qint64 slotMs = Ft8ModeInfo::slotMs(d.mode);
    const qint64 index = Ft8ModeInfo::slotIndex(now, d.mode);
    if (index != d.slotIndex) {
        // The slot that just ended: its audio goes to the writer (a slot with a gap, a late start
        // or a transmission was never entered, or was dropped).
        if (d.slotIndex >= 0) {
            const auto it = d.saves.find(d.slotStartMs);
            if (it != d.saves.end()) {
                if (d.skipSlot || index != d.slotIndex + 1) {
                    d.saves.erase(it);
                } else {
                    it->second.audioQueued = true;
                    // FT4 saves 21 * 3456 samples, FT8 the whole slot.
                    std::vector<qint16> audio(d.slotAudio.begin(),
                                              d.slotAudio.begin() + Ft8ModeInfo::saveSamples(d.mode));
                    queueWrite([dir = it->second.dir, startMs = d.slotStartMs, audio = std::move(audio)] {
                        return Ft8Saver::writeWav(dir, startMs, audio);
                    });
                    resolveSave(d.slotStartMs);
                }
            }
            // A slot whose stage 50 never finished is settled now, with what it had.
            while (!d.saves.empty() && d.saves.begin()->first <= index * slotMs - 2 * slotMs) {
                const qint64 startMs = d.saves.begin()->first;
                d.saves.begin()->second.decodesDone = true;
                if (!d.saves.begin()->second.audioQueued) d.saves.erase(d.saves.begin());
                else resolveSave(startMs);
            }
        }
        // New slot (WSJT-X's Detector resets kin here too).
        d.slotIndex = index;
        d.slotStartMs = index * slotMs;
        d.nutc = Ft8ModeInfo::nutc(d.slotStartMs);
        d.kin = 0;
        d.nextStage = 0;
        if (!d.pending.empty()) {
            qCInfo(lcFt8Poc).noquote() << slotText(d.nutc) << d.pending.size()
                                       << "queued stage(s) of the previous slot dropped";
            d.pending.clear();
        }
        d.dialMhz = d.slice ? d.slice->frequency() : 0.0;
        d.band = BandSettings::bandForFrequency(d.dialMhz);
        d.stages = ft8StageSchedule(d.mode, d.config.decoder.multithread);
        if (!d.lastBand.isEmpty() && d.band != d.lastBand) d.bandChanged = true;
        d.lastBand = d.band;
        const bool late = now - d.slotStartMs > Ft8ModeInfo::lateStartMs(d.mode);
        const bool tx = d.txActive || d.radio.transmitModel().isTransmitting();
        d.skipSlot = late || tx;
        if (!d.skipSlot && d.config.saving.wav != Ft8PocConfig::Saving::Wav::None) {
            Impl::SlotSave save;
            save.dir = Ft8Saver::saveDir(d.config.saving);
            save.mode = d.config.saving.wav;
            d.saves[d.slotStartMs] = save;
        }
        if (d.skipSlot) {
            qCInfo(lcFt8Poc).noquote() << slotText(d.nutc) << "not decoded:"
                << (tx ? QStringLiteral("transmitting")
                       : QStringLiteral("first audio %1 ms into the slot").arg(now - d.slotStartMs));
        }
        emit slotStarted(d.nutc, d.band, d.dialMhz, !d.skipSlot);
    }
    if (d.txActive || d.radio.transmitModel().isTransmitting()) d.skipSlot = true;

    const int take = std::min(n, Ft8ModeInfo::slotSamples(d.mode) - d.kin);
    for (int i = 0; i < take; ++i) {
        const float v = std::clamp(out[i] * 32767.0f, -32768.0f, 32767.0f);
        d.slotAudio[size_t(d.kin + i)] = qint16(std::lrint(v));
    }
    d.kin += take;

    // WSJT-X triggers on the sample count (dataSink's m_ihsym), not the clock.
    while (d.nextStage < int(d.stages.size()) && d.kin >= d.stages[size_t(d.nextStage)].hsym * kHsym) {
        const int stage = d.stages[size_t(d.nextStage++)].hsym;
        if (d.skipSlot) continue;
        const double trigger = (now - d.slotStartMs) / 1000.0;
        if (!d.busy) {
            startStage(stage, trigger);
        } else {
            d.pending.emplace_back(stage, trigger);
            qCInfo(lcFt8Poc).noquote() << slotText(d.nutc) << "stage" << stage
                                       << "queued: jt9 still busy with stage" << d.busyStage;
        }
    }
}

void Ft8Jt9PocModel::startStage(int stage, double triggerS)
{
    Impl& d = *m;
    const Ft8Mode mode = d.mode;
    const bool ft8 = mode == Ft8Mode::Ft8;
    const int nsamp = std::min(stage * kHsym, Ft8ModeInfo::slotSamples(mode));
    auto& pr = d.dd()->params;
    d.shm.lock();
    std::memcpy(d.dd()->d2, d.slotAudio.data(), size_t(nsamp) * sizeof(qint16));
    std::memset(d.dd()->d2 + nsamp, 0, size_t(kMaxSlotSamples - nsamp) * sizeof(qint16));
    std::memset(&pr, 0, sizeof pr);
    // jt9 file-mode defaults (jt9.f90:337-362) except where WSJT-X live differs.
    pr.nutc = d.nutc;
    pr.ndiskdat = false;
    pr.ntrperiod = Ft8ModeInfo::trPeriod(mode);
    pr.nQSOProgress = 0;
    pr.nfqso = d.config.decoder.rxOffsetHz;   // the Rx offset: jt9 favours decodes near it
    pr.nftx = 1500;
    pr.newdat = true;
    pr.npts8 = stage * Ft8ModeInfo::nsps(mode) / 16;
    pr.nfa = d.config.waterfall.startHz;   // WSJT-X decodes the Wide Graph's span
    pr.nfSplit = 2700;
    pr.nfb = d.config.waterfall.endHz;
    pr.ntol = 20;
    pr.kin = nsamp;
    pr.nzhsym = stage;
    pr.nagain = false;
    pr.ndepth = d.config.decoder.depth;
    pr.lft8apon = ft8 && d.config.decoder.enableAp;
    pr.lapcqonly = true;   // WSJT-X sets it when nothing was sent in 300 s: always, receive only
    pr.napwid = ft8 ? 50 : 0;   // FT8 only (mainwindow.cpp:5472)
    pr.ntxmode = Ft8ModeInfo::jt9Mode(mode);   // nmode 8 (FT8), 5 (FT4); ntxmode follows it (:5469)
    pr.nmode = Ft8ModeInfo::jt9Mode(mode);
    pr.dttol = 3.0f;
    pr.n2pass = 2;
    pr.nranera = 6;
    pr.naggressive = 0;
    // Single decode adds 32 (mainwindow.cpp:5496); only FST4 reads it (lib/decoder.f90:138, 1209).
    pr.nexp_decode = d.config.transmit.singleDecode ? 32 : 0;
    pr.b_even_seq = (d.nutc % 10) == 0;
    pr.b_superfox = false;
    pr.yymmdd = -1;
    pr.lmultift8 = false;
    // The multithreaded decoder's block, on every stage while it is on (an early stage
    // runs the standard decoder with it: lmultift8 false, two cycles).
    Ft8Stage info;
    info.hsym = stage;
    for (const Ft8Stage& st : d.stages)
        if (st.hsym == stage) info = st;
    d.busyLast = !d.stages.empty() && stage == d.stages.back().hsym;
    if (ft8 && d.config.decoder.multithread.enabled) {
        ft8FillMultithreadParams(pr, d.config.decoder.multithread, info, d.dialMhz, myCall(), d.bandChanged);
        d.bandChanged = false;
    }
    pad(pr.datetime, QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyyy-MMM-dd hh:mm")));
    const QString call = myCall();
    pad(pr.mycall, call);
    pad(pr.mybcall, Ft8Message::baseCall(call));
    pad(pr.hiscall, QString());
    pad(pr.hisbcall, QString());
    pad(pr.mygrid, myGrid());
    pad(pr.hisgrid, QString());
    d.shm.unlock();

    d.busy = true;
    d.busyStage = stage;
    d.busyNutc = d.nutc;
    d.busyMode = mode;
    d.busySlotStartMs = d.slotStartMs;
    d.busyBand = d.band;
    d.busyDialMhz = d.dialMhz;
    d.busyTrigger = triggerS;
    d.busyStart = (nowMs() - d.slotStartMs) / 1000.0;
    d.busyDecodes = 0;
    d.toJt9(stage, 1, -1);
    emit decodingChanged(true);
}

void Ft8Jt9PocModel::finishStage()
{
    Impl& d = *m;
    const double done = (nowMs() - d.busySlotStartMs) / 1000.0;
    d.stageOut << d.busyNutc << '\t' << d.busyStage << '\t' << d.busyTrigger << '\t' << d.busyStart << '\t'
               << done << '\t' << d.busyDecodes << '\t' << QString::number(d.busyDialMhz, 'f', 6) << '\n';
    d.stageOut.flush();
    qCInfo(lcFt8Poc).noquote() << QStringLiteral("%1 stage %2: %3 decodes, started %4 s, done %5 s")
        .arg(slotText(d.busyNutc)).arg(d.busyStage).arg(d.busyDecodes)
        .arg(d.busyStart, 0, 'f', 2).arg(done, 0, 'f', 2);
    d.toJt9(d.busyStage, -1, 1);   // decodeDone(): we saw it finish
    d.busy = false;
    emit decodingChanged(false);
    if (d.busyLast) {   // the slot's last stage: its decode count is final
        const auto it = d.saves.find(d.busySlotStartMs);
        if (it != d.saves.end()) it->second.decodesDone = true;
        resolveSave(d.busySlotStartMs);
    }
    emit stageFinished(d.busyNutc, d.busyStage, d.busyDecodes, d.busyStart, done);
    // pending is cleared at every slot boundary, so all of it is this slot's.
    if (!d.pending.empty()) {
        const auto [stage, trigger] = d.pending.front();
        d.pending.erase(d.pending.begin());
        startStage(stage, trigger);
    }
}

void Ft8Jt9PocModel::queueWrite(std::function<QString()> job)
{
    m->writer.start([this, job = std::move(job)] {
        const QString why = job();
        if (why.isEmpty()) return;
        qCWarning(lcFt8Poc).noquote() << "saving failed:" << why;
        QMetaObject::invokeMethod(this, [this, why] { emit statusChanged(tr("Saving failed: %1").arg(why)); },
                                  Qt::QueuedConnection);
    });
}

// Once a slot's audio is queued and its decode count is final, the .wav stays or goes.
void Ft8Jt9PocModel::resolveSave(qint64 slotStartMs)
{
    const auto it = m->saves.find(slotStartMs);
    if (it == m->saves.end() || !it->second.audioQueued || !it->second.decodesDone) return;
    const Impl::SlotSave save = it->second;
    m->saves.erase(it);
    if (!Ft8Saver::keepWav(save.mode, save.decodes))
        queueWrite([dir = save.dir, slotStartMs] { return Ft8Saver::removeWav(dir, slotStartMs); });
}

void Ft8Jt9PocModel::removeOldFiles()
{
    if (!m->config.saving.removeOld) return;
    queueWrite([dir = Ft8Saver::saveDir(m->config.saving)] {
        const int n = Ft8Saver::removeOld(dir, Ft8Saver::kRemoveAfterDays);
        if (n > 0) qCInfo(lcFt8Poc) << "removed" << n << "saved .wav file(s) older than 30 days from" << dir;
        return QString();
    });
}

void Ft8Jt9PocModel::saveDecode(const Ft8PocDecode& decode)
{
    Impl& d = *m;
    const auto it = d.saves.find(decode.slotStartMs);
    if (it != d.saves.end()) ++it->second.decodes;
    const QString name = Ft8Saver::allTxtFileName(d.config.saving.allTxt, decode.slotStartMs);
    if (name.isEmpty()) return;
    queueWrite([dir = Ft8Saver::allTxtDir(d.config.saving), name,
                line = Ft8Saver::allTxtLine(decode.slotStartMs, decode.dialMhz, decode.raw, decode.mode)] {
        return Ft8Saver::appendLine(dir, name, line);
    });
}

void Ft8Jt9PocModel::onStdout()
{
    Impl& d = *m;
    while (d.proc.canReadLine()) {
        const QString line = QString::fromLatin1(d.proc.readLine()).trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith(QStringLiteral("<DecodeFinished>"))) {
            if (d.busy) finishStage();
            continue;
        }
        if (!d.busy) continue;   // a late line after stop/reset
        ++d.busyDecodes;
        const double t = (nowMs() - d.busySlotStartMs) / 1000.0;
        d.decOut << d.busyNutc << '\t' << d.busyStage << '\t' << QString::number(t, 'f', 2) << '\t' << line << '\n';
        d.decOut.flush();
        qCInfo(lcFt8Poc).noquote() << d.busyStage << line;

        Ft8PocDecode dec;
        dec.mode = Ft8ModeInfo::name(d.busyMode);
        dec.slotUtc = d.busyNutc;
        dec.slotStartMs = d.busySlotStartMs;
        dec.dialMhz = d.busyDialMhz;
        dec.stage = d.busyStage;
        dec.arrivalS = t;
        dec.band = d.busyBand;
        dec.raw = line;
        Ft8ModeInfo::Line parsed;
        if (Ft8ModeInfo::parseLine(line, &parsed)) {
            dec.snr = parsed.snr;
            dec.dt = parsed.dt;
            dec.hz = parsed.hz;
            dec.message = parsed.message;
            dec.ap = parsed.ap;
        } else {
            dec.message = line;
        }
        emit decoded(dec);
    }
}

} // namespace AetherSDR

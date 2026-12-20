// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Jt9PocModel.h"

#include "BandSettings.h"
#include "DecoderAudioModel.h"
#include "Ft8Contest.h"
#include "Ft8Jt9DecData.h"
#include "Ft8Jt9Version.h"
#include "Ft8Message.h"
#include "Ft8ReplayFile.h"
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

#include <QCoreApplication>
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
#include <array>
#include <cmath>
#include <complex>
#include <cstring>
#include <map>
#include <mutex>
#include <numbers>
#include <utility>
#include <vector>

Q_LOGGING_CATEGORY(lcFt8Poc, "aether.ft8ft4", QtInfoMsg)

namespace AetherSDR {

namespace {

constexpr int kRate = 12000;
constexpr int kMaxSlotSamples = 15 * kRate;   // FT8's slot, the longer one: 180000
constexpr int kHsym = 3456;                // one 0.288 s step (WSJT-X)
// The stages (hsym steps) come from ft8StageSchedule(): 41, 47, 50 for the standard
// FT8 decoder, fewer and later ones with the multithreaded decoder, 21 for FT4.
// The slot length, late-start guard and the rest of what depends on the mode: Ft8ModeInfo.
constexpr int kDayMs = 24 * 60 * 60 * 1000;   // the .wav cleanup's period
// The shared-memory key's stem. Each run adds this process's id and a run count, so two AetherSDR instances, or a
// run that starts while the last one's jt9 is still exiting, never share a decoder (RFC #8044 condition 4).
const QString kKeyStem = QStringLiteral("aethersdr-ft8");

// A stopped run's jt9 and its shared memory, until the jt9 has exited: it was told to quit (ipc[1] = 999), which it
// sees within 10 ms when idle (jt9a.f90) or after the decode in progress. Nothing here waits on the GUI thread; a
// jt9 still there after 3 s is killed. The memory is released only after the jt9 has gone, so the segment is
// removed with it (a detach while jt9 is attached would leave it behind on macOS and Linux).
class Jt9Reaper {
public:
    static void reap(std::unique_ptr<QProcess> proc, std::unique_ptr<QSharedMemory> shm)
    {
        QProcess* p = proc.release();
        QSharedMemory* s = shm.release();
        p->disconnect();                                  // the model's handlers are for the running decoder only
        if (p->state() == QProcess::NotRunning) {
            release(s);
            p->deleteLater();
            return;
        }
        pending().push_back({p, s});
        QObject::connect(p, &QProcess::finished, p, [p] { finish(p); });
        QTimer::singleShot(3000, p, [p] {
            if (p->state() != QProcess::NotRunning) p->kill();
        });
    }
    // A jt9 of an earlier run is still exiting: its memory is not released yet.
    static bool busy() { return !pending().empty(); }
    // Runs fn (in ctx's thread, unless ctx is gone) once no jt9 is still exiting: at once if none is. A new run waits
    // for this, so the system's shared-memory room (macOS: 100 MB, two decoders' worth, WSJT-X's included) is never
    // asked for a new block while the last run's is still held.
    static void whenIdle(QObject* ctx, std::function<void()> fn)
    {
        if (!busy()) {
            QTimer::singleShot(0, ctx, std::move(fn));
            return;
        }
        waiters().push_back({QPointer<QObject>(ctx), std::move(fn)});
    }
    // At shutdown (the model's destructor): the jt9s still exiting get up to a second each, then are killed. This is
    // the one wait on the GUI thread, made only as the program ends, like its other shutdown joins.
    static void finishAll()
    {
        while (!pending().empty()) {
            QProcess* p = pending().front().proc;
            if (p->state() != QProcess::NotRunning && !p->waitForFinished(1000)) {
                p->kill();
                p->waitForFinished(1000);
            }
            finish(p);
        }
    }

private:
    struct Entry {
        QProcess* proc;
        QSharedMemory* shm;
    };
    static std::vector<Entry>& pending()
    {
        static std::vector<Entry> list;
        return list;
    }
    struct Waiter {
        QPointer<QObject> ctx;
        std::function<void()> fn;
    };
    static std::vector<Waiter>& waiters()
    {
        static std::vector<Waiter> list;
        return list;
    }
    static void release(QSharedMemory* s)
    {
        if (!s) return;
        if (s->isAttached()) s->detach();
        delete s;
    }
    static void finish(QProcess* p)
    {
        auto& list = pending();
        const auto it = std::find_if(list.begin(), list.end(), [p](const Entry& e) { return e.proc == p; });
        if (it == list.end()) return;
        release(it->shm);
        list.erase(it);
        p->disconnect();
        p->deleteLater();
        if (list.empty()) {
            std::vector<Waiter> ready;
            ready.swap(waiters());
            for (Waiter& w : ready) {
                if (w.ctx) QTimer::singleShot(0, w.ctx.data(), std::move(w.fn));
            }
        }
    }
};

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

    // This run's decoder: created at start, handed to Jt9Reaper at stop.
    std::unique_ptr<QSharedMemory> shm;
    std::unique_ptr<QProcess> proc;
    int runCount = 0;                       // runs of this model: part of each run's key and folder
    bool running = false;
    bool startDeferred = false;             // start() waits for an earlier run's jt9 to exit (Jt9Reaper::whenIdle)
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
    // The input level's block (WSJT-X's symspec): the last samples written to the slot buffer, up to kHsym.
    std::array<qint16, kHsym> levelBlock{};
    int levelFill = 0;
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
    bool busyReplay = false;   // the stage is a replayed file's
    // Stages whose sample count arrived while jt9 was busy. They run late, in
    // order: skipping the 13.5 s stage would leave ft8_decode's dd1 holding the
    // 11.8 s snapshot, which the 14.4 s stage copies (11.8-13.5 s become silence).
    // jt9 bounds a late 13.5 s stage itself (it bails at 14.3 s by the clock).
    std::vector<std::pair<int, double>> pending;

    // A replay of saved slot files (automation support). While it is on, the live audio is not
    // decoded; each file is fed through ingest() as if its slot had just been heard, and the
    // stage schedule, jt9 and everything after it are the live path's.
    struct Replay {
        enum class Phase { Idle, Waiting, Decoding };
        Phase phase = Phase::Idle;
        QStringList files;
        int index = 0;             // the file being (or next to be) decoded
        qint64 nameMs = 0;         // its time stamp: the slot's, and the clock's origin
        qint64 realStartMs = 0;    // wall clock when it was fed
        Ft8Mode savedMode = Ft8Mode::Ft8;
        QString current;           // its file name
        int decodes = 0;
        int done = 0;
        QString notes;             // the mode rule of each file, one per line
        bool active() const { return phase != Phase::Idle; }
    } replay;
    QVector<Ft8SlotRecord> records;

    // The model's clock: the wall clock, or during a replay the file's time stamp plus the real time
    // since it was fed, so a replayed slot's stage times read like a live one's.
    qint64 clockMs() const
    {
        return replay.phase == Replay::Phase::Decoding ? replay.nameMs + (nowMs() - replay.realStartMs) : nowMs();
    }
    // The slot in progress will not be decoded, for `reason` (kept for the first one given).
    void markSkip(const QString& reason)
    {
        skipSlot = true;
        if (slotIndex < 0 || records.isEmpty() || records.last().slotStartMs != slotStartMs) return;
        Ft8SlotRecord& r = records.last();
        if (r.decoded) { r.decoded = false; r.skipReason = reason; }
    }
    Ft8SlotRecord* recordFor(qint64 startMs)
    {
        for (qsizetype i = records.size() - 1; i >= 0; --i)
            if (records[i].slotStartMs == startMs) return &records[i];
        return nullptr;
    }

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

    dec_data_t* dd() { return static_cast<dec_data_t*>(shm->data()); }

    void toJt9(int n, int istart, int idone)
    {
        if (!shm || !shm->isAttached()) return;
        shm->lock();
        dd()->ipc[0] = n;
        if (istart >= 0) dd()->ipc[1] = istart;
        if (idone >= 0) dd()->ipc[2] = idone;
        shm->unlock();
    }

    void resetSlot()
    {
        resampler.reset();
        spectrogram.history.clear();
        slotIndex = -1;
        kin = 0;
        levelFill = 0;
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
        m->markSkip(QStringLiteral("gap"));   // the slot in progress has a gap or another source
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

}

Ft8Jt9PocModel::~Ft8Jt9PocModel()
{
    stop();
    Jt9Reaper::finishAll();
    m->audio.reset();
}

bool Ft8Jt9PocModel::isRunning() const { return m->running; }
SliceModel* Ft8Jt9PocModel::slice() const { return m->slice; }
QString Ft8Jt9PocModel::outputDir() const { return m->runDir; }

Ft8Mode Ft8Jt9PocModel::mode() const { return m->mode; }

QVector<double> Ft8Jt9PocModel::stageSeconds() const
{
    QVector<double> out;
    for (const Ft8Stage& st : ft8StageSchedule(m->mode, effectiveMultithread()))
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
    d.markSkip(QStringLiteral("mode change"));
    d.mode = mode;
    d.slotIndex = -1;
    d.kin = 0;
    d.nextStage = 0;
    d.pending.clear();
    d.skipSlot = true;
    d.stages = ft8StageSchedule(d.mode, effectiveMultithread());
    for (auto it = d.saves.begin(); it != d.saves.end();)   // as stop() does: the slot in progress is not saved
        it = it->second.audioQueued ? std::next(it) : d.saves.erase(it);
}

QString Ft8Jt9PocModel::radioCallsign() const { return m->radio.callsign(); }

QString Ft8Jt9PocModel::radioGpsGrid() const { return m->radio.gpsGrid(); }

// WSJT-X's symspec (lib/symspec.f90:63-75) over one block of the slot buffer's int16 values.
void Ft8Jt9PocModel::applyRxGain(float* x, int n, int gainDb)
{
    if (gainDb == 0) return;
    const float g = std::pow(10.0f, float(gainDb) / 20.0f);
    for (int i = 0; i < n; ++i) x[i] *= g;
}

void Ft8Jt9PocModel::blockLevel(const qint16* x, int n, float* pxDb, float* pxMaxDb)
{
    double sq = 0.0;
    int peak = 0;
    for (int i = 0; i < n; ++i) {
        const int v = std::abs(int(x[i]));
        sq += double(v) * v;
        peak = std::max(peak, v);
    }
    *pxDb = sq > 0.0 && n > 0 ? float(10.0 * std::log10(sq / n)) : 0.0f;
    *pxMaxDb = peak > 0 ? float(20.0 * std::log10(double(peak))) : 0.0f;
}

bool Ft8Jt9PocModel::isTransmitting() const { return m->radio.transmitModel().isTransmitting(); }

// The radio reports its transmit state a few hundred ms after the key, and a late start (up to 75% into
// the slot) can key close to the first decode stage; the engine's own request is the earlier word.
// Once set, the slot in progress is skipped (skipSlot stays set to the slot's end), and so is the next one
// if it is still on when that slot starts, exactly as for a radio-reported transmission.
void Ft8Jt9PocModel::setTxActive(bool on)
{
    m->txActive = on;
    // Keyed at a slot start, the audio is still 50-80 ms into the slot before, which was heard whole: only the slot
    // the clock is in is marked here; a new one is marked when its first audio arrives while txActive (onAudio).
    if (on && m->clockMs() < m->slotStartMs + Ft8ModeInfo::slotMs(m->mode)) m->markSkip(QStringLiteral("transmitting"));
}

bool Ft8Jt9PocModel::isTxActive() const { return m->txActive; }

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
    return ft8PickJt9(ft8DefaultJt9Candidates());
}

Ft8MultithreadSettings Ft8Jt9PocModel::effectiveMultithread() const
{
    Ft8MultithreadSettings mt = m->config.decoder.multithread;
    // The stored "on" is kept in the config and ignored here, not overwritten.
    if (mt.enabled && !Ft8Jt9Version::detect(jt9Path()).supportsMultithread()) mt.enabled = false;
    return mt;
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
    // An earlier run's jt9 is still exiting (normally ~10 ms; 3 s at most): start once it has, so the new block of
    // shared memory is never asked for while the old one is held. Nothing waits here.
    if (Jt9Reaper::busy()) {
        if (!d.startDeferred) {
            d.startDeferred = true;
            Jt9Reaper::whenIdle(this, [this] {
                if (!m->startDeferred) return;   // stopped meanwhile
                m->startDeferred = false;
                start();
            });
        }
        return true;
    }

    const QString jt9 = jt9Path();
    if (!QFileInfo(jt9).isExecutable()) {
        emit statusChanged(tr("jt9 not found at %1. Install WSJT-X 3.0.2 (on Linux, the official package from the "
                              "WSJT-X website), or set its path in FT8 Settings, then close and reopen the window.").arg(jt9));
        return false;
    }
    // Read the jt9's release now (cached), not in the middle of a slot. Only the releases checked are run.
    const Ft8Jt9Version jt9Version = Ft8Jt9Version::detect(jt9);
    if (!jt9Version.supported()) {
        const QString which = jt9Version.valid() ? tr("This jt9 is from WSJT-X %1").arg(jt9Version.text())
                                                 : tr("This jt9's WSJT-X version could not be read");
        emit statusChanged(tr("%1; the FT8 window supports WSJT-X %2. Install one of those (on Linux, the official "
                              "package from the WSJT-X website), or set its jt9 in FT8 Settings, then close and reopen "
                              "the window.").arg(which, Ft8Jt9Version::supportedText()));
        return false;
    }
    if (d.config.decoder.multithread.enabled && !jt9Version.supportsMultithread()) {
        emit statusChanged(jt9Version.valid()
            ? tr("Multithreaded decoder off: this jt9 is WSJT-X %1 and needs 3.0.2 or later.").arg(jt9Version.text())
            : tr("Multithreaded decoder off: this jt9's WSJT-X version is unknown and it needs 3.0.2 or later."));
    }

    // This run's key and folder: this process's id and run count, so no other instance and no earlier run shares them.
    const QString run = QStringLiteral("%1-%2").arg(QCoreApplication::applicationPid()).arg(++d.runCount);
    const QString key = kKeyStem + QLatin1Char('-') + run;
    d.runDir = QDir::tempPath() + QStringLiteral("/aethersdr-ft8-poc/")
        + QDateTime::currentDateTimeUtc().toString(QStringLiteral("yyMMdd_hhmmss")) + QLatin1Char('-') + run;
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

    // Shared memory, as WSJT-X main.cpp:378-410 sets it up. The key is this run's own, so there is no orphaned jt9
    // to clear from it first (WSJT-X's fixed key needs that, with a sleep).
    d.shm = std::make_unique<QSharedMemory>(QSharedMemory::legacyNativeKey(key));
    if (!d.shm->create(int(sizeof(dec_data_t)))) {
        const QString why = d.shm->errorString();
        d.shm.reset();
        qCWarning(lcFt8Poc).noquote() << "shared memory not created:" << why;
        emit statusChanged(tr("Shared memory (%1 MB) not available: %2. On macOS jt9 needs "
                              "kern.sysv.shmmax raised, as WSJT-X's installer does. Close and reopen the window to try again.")
                           .arg(sizeof(dec_data_t) / 1000000).arg(why));
        d.decFile.close();
        d.stageFile.close();
        return false;
    }
    d.shm->lock();
    std::memset(d.shm->data(), 0, sizeof(dec_data_t));
    d.shm->unlock();
    d.toJt9(0, 0, 0);

    // jt9, with WSJT-X's arguments (mainwindow.cpp:1110-1134).
    QProcessEnvironment penv = QProcessEnvironment::systemEnvironment();
    penv.insert(QStringLiteral("OMP_STACKSIZE"), QStringLiteral("10M"));
    d.proc = std::make_unique<QProcess>();
    QProcess* proc = d.proc.get();
    connect(proc, &QProcess::readyReadStandardOutput, this, &Ft8Jt9PocModel::onStdout);
    connect(proc, &QProcess::readyReadStandardError, this, [this, proc] {
        const QByteArray err = proc->readAllStandardError().trimmed();
        if (!err.isEmpty()) qCWarning(lcFt8Poc).noquote() << "jt9 stderr:" << QString::fromLocal8Bit(err);
    });
    connect(proc, &QProcess::finished, this, [this, proc](int code, QProcess::ExitStatus status) {
        if (!m->running || m->proc.get() != proc) return;   // stop() asked for it, or an earlier run's
        qCWarning(lcFt8Poc) << "jt9 exited" << code << status;
        stop();
        emit statusChanged(tr("jt9 exited unexpectedly (code %1). Decoding stopped: close and reopen the window to restart it.").arg(code));
    });
    // A start that fails later than start() itself (no waitForStarted on the GUI thread).
    connect(proc, &QProcess::errorOccurred, this, [this, proc](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart || !m->running || m->proc.get() != proc) return;
        const QString why = proc->errorString();
        stop();
        emit statusChanged(tr("jt9 did not start: %1. Close and reopen the window to try again.").arg(why));
    });
    proc->setProcessEnvironment(penv);
    const int fftThreads = std::min(std::max(QThread::idealThreadCount() - 1, 1), 3);
    proc->start(jt9, {QStringLiteral("-s"), key, QStringLiteral("-w"), QStringLiteral("1"),
                       QStringLiteral("-m"), QString::number(fftThreads),
                       QStringLiteral("-e"), QFileInfo(jt9).absolutePath(),
                       QStringLiteral("-a"), d.runDir + QStringLiteral("/data"),
                       QStringLiteral("-t"), d.runDir + QStringLiteral("/temp"),
                       // The read-only data jt9 ships with (ALLCALL7.TXT, which the
                       // multithreaded decoder opens), as WSJT-X 3.0.2 passes it
                       // (mainwindow.cpp:1133). jt9 3.0.0 accepts -r as well.
                       QStringLiteral("-r"), QFileInfo(jt9).absolutePath()});
    if (proc->state() == QProcess::NotRunning) {   // refused at once (a failure later comes as errorOccurred)
        emit statusChanged(tr("jt9 did not start: %1. Close and reopen the window to try again.").arg(proc->errorString()));
        Jt9Reaper::reap(std::move(d.proc), std::move(d.shm));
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
    // Listening is routine and says nothing; only a missing slice is a problem worth a word.
    if (!d.slice) {
        emit statusChanged(tr("Running, but there is no active slice."));
    }
    return true;
}

void Ft8Jt9PocModel::stop()
{
    Impl& d = *m;
    d.startDeferred = false;   // a start waiting for an earlier jt9 is called off
    if (!d.running) return;
    cancelReplay();
    d.running = false;
    if (d.audio) d.audio->setEnabled(false);
    // jt9 is told to quit and left to exit on its own; the reaper releases the memory once it has.
    d.toJt9(0, 999, -1);
    if (d.proc) Jt9Reaper::reap(std::move(d.proc), std::move(d.shm));
    d.shm.reset();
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
    emit inputLevel(0.0f, 0.0f);   // WSJT-X's setValue(0, 0) when it stops
    emit runningChanged(false);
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
    if (d.replay.active()) return;   // the radio's audio is not decoded while files are
    if (block.discontinuity) d.markSkip(QStringLiteral("gap"));

    if (!d.resampler)
        d.resampler = std::make_unique<Resampler>(DecoderPcmBlock::kSampleRateHz, kRate, 16384);
    const int n = d.resampler->process(block.samples.constData(), int(block.samples.size()), d.resampled);
    applyRxGain(reinterpret_cast<float*>(d.resampled.data()), n, d.config.decoder.rxGainDb);
    const float* out = reinterpret_cast<const float*>(d.resampled.constData());

    // Slot, lateness and the waterfall's time stamps go by when the audio was heard
    // (block.captureMs); processing time is only for the stage triggers and the slot record.
    const qint64 processed = nowMs();
    const qint64 captureEnd = block.captureMs + qint64(n) * 1000 / kRate;
    // The waterfall sees every sample, decoded slot or not.
    d.spectrogram.feed(out, n, [&](int buffered, const QVector<float>& db) {
        emit spectrumLine(captureEnd - qint64(buffered) * 1000 / kRate, db);
    });
    ingest(out, n, block.captureMs, processed, false);
}

// The receive path after the resampler: slot assembly, the stage schedule and jt9. Live audio and a
// replayed file come through here alike. `captureMs` is when the first sample was heard, the time the
// slot is judged by (a replay passes the file's time stamp, which is never "late"); `processedMs` is
// when it reached us, kept for the slot record (a replay passes its virtual clock).
void Ft8Jt9PocModel::ingest(const float* out, int n, qint64 captureMs, qint64 processedMs, bool replayed)
{
    Impl& d = *m;
    const qint64 slotMs = Ft8ModeInfo::slotMs(d.mode);
    const Ft8ModeInfo::FirstAudio heard = Ft8ModeInfo::judgeFirstAudio(captureMs, d.mode);
    const qint64 index = heard.index;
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
        d.slotStartMs = replayed ? d.replay.nameMs : heard.slotStartMs;   // a replay keeps the file's stamp (FT4 :08)
        d.nutc = Ft8ModeInfo::nutc(d.slotStartMs);
        d.kin = 0;
        d.levelFill = 0;
        d.nextStage = 0;
        if (!d.pending.empty()) {
            qCInfo(lcFt8Poc).noquote() << slotText(d.nutc) << d.pending.size()
                                       << "queued stage(s) of the previous slot dropped";
            d.pending.clear();
        }
        d.dialMhz = d.slice ? d.slice->frequency() : 0.0;
        d.band = BandSettings::bandForFrequency(d.dialMhz);
        d.stages = ft8StageSchedule(d.mode, effectiveMultithread());
        if (!d.lastBand.isEmpty() && d.band != d.lastBand) d.bandChanged = true;
        d.lastBand = d.band;
        const bool late = !replayed && heard.late;
        const bool tx = d.txActive || d.radio.transmitModel().isTransmitting();
        d.skipSlot = late || tx;
        // A replayed slot's audio is not the receive stream's: it is never saved as a .wav.
        if (!d.skipSlot && !replayed && d.config.saving.wav != Ft8PocConfig::Saving::Wav::None) {
            Impl::SlotSave save;
            save.dir = Ft8Saver::saveDir(d.config.saving);
            save.mode = d.config.saving.wav;
            d.saves[d.slotStartMs] = save;
        }
        Ft8SlotRecord rec;
        rec.slotUtc = d.nutc;
        rec.slotStartMs = d.slotStartMs;
        rec.mode = Ft8ModeInfo::name(d.mode);
        rec.band = d.band;
        rec.dialMhz = d.dialMhz;
        rec.decoded = !d.skipSlot;
        rec.skipReason = tx ? QStringLiteral("transmitting") : late ? QStringLiteral("late") : QString();
        rec.replayed = replayed;
        rec.captureMs = captureMs;
        rec.processedMs = processedMs;
        d.records.append(rec);
        while (d.records.size() > kMaxSlotRecords) d.records.removeFirst();
        if (d.skipSlot) {
            qCInfo(lcFt8Poc).noquote() << slotText(d.nutc) << "not decoded:"
                << (tx ? QStringLiteral("transmitting")
                       : QStringLiteral("first audio %1 ms into the slot").arg(captureMs - d.slotStartMs));
        }
        emit slotStarted(d.nutc, d.band, d.dialMhz, !d.skipSlot);
    }
    if (d.txActive || d.radio.transmitModel().isTransmitting()) d.markSkip(QStringLiteral("transmitting"));

    const int take = std::min(n, Ft8ModeInfo::slotSamples(d.mode) - d.kin);
    for (int i = 0; i < take; ++i) {
        const float v = std::clamp(out[i] * 32767.0f, -32768.0f, 32767.0f);
        d.slotAudio[size_t(d.kin + i)] = qint16(std::lrint(v));
    }
    // The input level meter: one reading per kHsym samples, as symspec makes it.
    for (int i = 0; i < take; ++i) {
        d.levelBlock[size_t(d.levelFill++)] = d.slotAudio[size_t(d.kin + i)];
        if (d.levelFill == kHsym) {
            float px = 0.0f, pxMax = 0.0f;
            blockLevel(d.levelBlock.data(), kHsym, &px, &pxMax);
            d.levelFill = 0;
            emit inputLevel(px, pxMax);
        }
    }
    d.kin += take;

    // WSJT-X triggers on the sample count (dataSink's m_ihsym), not the clock.
    while (d.nextStage < int(d.stages.size()) && d.kin >= d.stages[size_t(d.nextStage)].hsym * kHsym) {
        const int stage = d.stages[size_t(d.nextStage++)].hsym;
        if (d.skipSlot) continue;
        // A replayed file is one decode request, at the end of its slot, flagged as disk data: WSJT-X's early
        // decodes are live only (mainwindow.cpp:2376-2380, `!m_diskData`), and for disk data jt9 itself runs the
        // FT8 passes 41, 47 and 50 (jt9a.f90:58-71), without the wall-clock bail-out a live pass has
        // (ft8_decode.f90:141). Sent pass by pass without the flag, a fast replay's subtraction stopped at random.
        if (replayed && d.nextStage < int(d.stages.size())) continue;
        const double trigger = (d.clockMs() - d.slotStartMs) / 1000.0;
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
    if (!d.shm || !d.shm->isAttached()) return;   // no decoder running
    const Ft8Mode mode = d.mode;
    const bool ft8 = mode == Ft8Mode::Ft8;
    const bool replay = d.replay.phase == Impl::Replay::Phase::Decoding;
    const int nsamp = std::min(stage * kHsym, Ft8ModeInfo::slotSamples(mode));
    auto& pr = d.dd()->params;
    d.shm->lock();
    std::memcpy(d.dd()->d2, d.slotAudio.data(), size_t(nsamp) * sizeof(qint16));
    std::memset(d.dd()->d2 + nsamp, 0, size_t(kMaxSlotSamples - nsamp) * sizeof(qint16));
    std::memset(&pr, 0, sizeof pr);
    // jt9 file-mode defaults (jt9.f90:337-362) except where WSJT-X live differs.
    pr.nutc = d.nutc;
    pr.ndiskdat = replay;   // a replayed file is disk data (WSJT-X File > Open): jt9 runs the FT8 passes itself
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
    // WSJT-X sets it when nothing was sent in 300 s: always, receive only. Disk data turns it off
    // (mainwindow.cpp:5387-5388); the replay's yymmdd is the file name's (:5565 area, read_wav_file).
    pr.lapcqonly = !replay;
    pr.napwid = ft8 ? 50 : 0;   // FT8 only (mainwindow.cpp:5472)
    pr.ntxmode = Ft8ModeInfo::jt9Mode(mode);   // nmode 8 (FT8), 5 (FT4); ntxmode follows it (:5469)
    pr.nmode = Ft8ModeInfo::jt9Mode(mode);
    pr.dttol = 3.0f;
    pr.n2pass = 2;
    pr.nranera = 6;
    pr.naggressive = 0;
    // nexp_decode follows the special operating activity (mainwindow.cpp:5492-5495: 1 for a 4-character grid
    // exchange, 2 EU VHF, 3 Field Day, 4 FT Roundup); Single decode adds 32 (:5496), which only FST4 reads
    // (lib/decoder.f90:138, 1209).
    // Fox and Hound are FT8's (nexp_decode 6 and 7): a Fox listens at nfqso 200 (:5439), a Hound only below 1000 Hz
    // unless "Rx All Freqs" is on (:5437, 5568).
    const Ft8SpecOp op = Ft8Contest::forMode(Ft8Contest::activity(d.config.contest), !ft8);
    pr.nexp_decode = Ft8Contest::nexpDecode(op, d.config.transmit.singleDecode);
    if (op == Ft8SpecOp::Fox) pr.nfqso = 200;
    if (op == Ft8SpecOp::Hound && !d.config.fox.rxAll) pr.nfb = 1000;
    pr.b_even_seq = (d.nutc % 10) == 0;
    pr.b_superfox = false;
    pr.yymmdd = replay ? int(QDateTime::fromMSecsSinceEpoch(d.slotStartMs, QTimeZone::UTC).toString(QStringLiteral("yyMMdd")).toInt()) : -1;
    pr.lmultift8 = false;
    // The multithreaded decoder's block, on every stage while it is on (an early stage
    // runs the standard decoder with it: lmultift8 false, two cycles).
    Ft8Stage info;
    info.hsym = stage;
    for (const Ft8Stage& st : d.stages)
        if (st.hsym == stage) info = st;
    d.busyLast = !d.stages.empty() && stage == d.stages.back().hsym;
    const Ft8MultithreadSettings mt = effectiveMultithread();
    if (ft8 && mt.enabled) {
        ft8FillMultithreadParams(pr, mt, info, d.dialMhz, myCall(), d.bandChanged);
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
    d.shm->unlock();

    d.busy = true;
    d.busyStage = stage;
    d.busyNutc = d.nutc;
    d.busyMode = mode;
    d.busySlotStartMs = d.slotStartMs;
    d.busyBand = d.band;
    d.busyDialMhz = d.dialMhz;
    d.busyTrigger = triggerS;
    d.busyStart = (d.clockMs() - d.slotStartMs) / 1000.0;
    d.busyReplay = replay;
    d.busyDecodes = 0;
    d.toJt9(stage, 1, -1);
    emit decodingChanged(true);
}

void Ft8Jt9PocModel::finishStage()
{
    Impl& d = *m;
    const double done = (d.clockMs() - d.busySlotStartMs) / 1000.0;
    d.stageOut << d.busyNutc << '\t' << d.busyStage << '\t' << d.busyTrigger << '\t' << d.busyStart << '\t'
               << done << '\t' << d.busyDecodes << '\t' << QString::number(d.busyDialMhz, 'f', 6) << '\n';
    d.stageOut.flush();
    qCDebug(lcFt8Poc).noquote() << QStringLiteral("%1 stage %2: %3 decodes, started %4 s, done %5 s")
        .arg(slotText(d.busyNutc)).arg(d.busyStage).arg(d.busyDecodes)
        .arg(d.busyStart, 0, 'f', 2).arg(done, 0, 'f', 2);
    d.toJt9(d.busyStage, -1, 1);   // decodeDone(): we saw it finish
    d.busy = false;
    if (Ft8SlotRecord* rec = d.recordFor(d.busySlotStartMs)) {
        rec->stages.append({d.busyStage, d.busyStart, done, d.busyDecodes});
        rec->decodes += d.busyDecodes;
    }
    if (d.busyReplay) d.replay.decodes += d.busyDecodes;
    emit decodingChanged(false);
    if (d.busyLast) {   // the slot's last stage: its decode count is final
        const auto it = d.saves.find(d.busySlotStartMs);
        if (it != d.saves.end()) it->second.decodesDone = true;
        resolveSave(d.busySlotStartMs);
    }
    emit stageFinished(d.busyNutc, d.busyStage, d.busyDecodes, d.busyStart, done);
    if (d.busyLast) emit slotDecodesFinal(d.busySlotStartMs);
    // pending is cleared at every slot boundary, so all of it is this slot's.
    if (!d.pending.empty()) {
        const auto [stage, trigger] = d.pending.front();
        d.pending.erase(d.pending.begin());
        startStage(stage, trigger);
        return;
    }
    // A replayed file's last stage is done: the next file, or the end.
    if (d.busyReplay && d.busyLast) {
        ++d.replay.done;
        d.replay.phase = Impl::Replay::Phase::Waiting;
        advanceReplay();
    } else if (d.replay.phase == Impl::Replay::Phase::Waiting) {
        advanceReplay();   // a live stage that was running when the replay was asked for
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
    // A simulated decode is never written: not to ALL.TXT, and it is not a decode of the slot's .wav.
    if (!decode.toAllTxt()) return;
    const auto it = d.saves.find(decode.slotStartMs);
    if (it != d.saves.end()) ++it->second.decodes;
    const QString name = Ft8Saver::allTxtFileName(d.config.saving.allTxt, decode.slotStartMs);
    if (name.isEmpty()) return;
    queueWrite([dir = Ft8Saver::allTxtDir(d.config.saving), name,
                line = Ft8Saver::allTxtLine(decode.slotStartMs, decode.dialMhz, decode.raw, decode.mode)] {
        return Ft8Saver::appendLine(dir, name, line);
    });
}

void Ft8Jt9PocModel::saveTransmitted(const QString& message, int txHz, double dialMhz)
{
    Impl& d = *m;
    const qint64 now = nowMs();   // the wall clock: a replay never transmits
    const QString name = Ft8Saver::allTxtFileName(d.config.saving.allTxt, now);
    if (name.isEmpty() || message.trimmed().isEmpty()) return;
    queueWrite([dir = Ft8Saver::allTxtDir(d.config.saving), name,
                line = Ft8Saver::allTxtTxLine(now, dialMhz, txHz, message.trimmed(), Ft8ModeInfo::name(d.mode))] {
        return Ft8Saver::appendLine(dir, name, line);
    });
}

void Ft8Jt9PocModel::onStdout()
{
    Impl& d = *m;
    while (d.proc && d.proc->canReadLine()) {
        const QString line = QString::fromLatin1(d.proc->readLine()).trimmed();
        if (line.isEmpty()) continue;
        if (line.startsWith(QStringLiteral("<DecodeFinished>"))) {
            if (d.busy) finishStage();
            continue;
        }
        if (!d.busy) continue;   // a late line after stop/reset
        ++d.busyDecodes;
        const double t = (d.clockMs() - d.busySlotStartMs) / 1000.0;
        d.decOut << d.busyNutc << '\t' << d.busyStage << '\t' << QString::number(t, 'f', 2) << '\t' << line << '\n';
        d.decOut.flush();
        qCDebug(lcFt8Poc).noquote() << d.busyStage << line;

        Ft8PocDecode dec;
        dec.mode = Ft8ModeInfo::name(d.busyMode);
        dec.slotUtc = d.busyNutc;
        dec.slotStartMs = d.busySlotStartMs;
        dec.dialMhz = d.busyDialMhz;
        dec.stage = d.busyStage;
        dec.arrivalS = t;
        dec.band = d.busyBand;
        dec.raw = line;
        dec.replayed = d.busyReplay;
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

// ---- automation support: replay -----------------------------------------------------------------

bool Ft8Jt9PocModel::isReplaying() const { return m->replay.active(); }

QString Ft8Jt9PocModel::replayText() const
{
    const Impl::Replay& r = m->replay;
    if (!r.active()) return QString();
    return tr("Replay %1 (%2 of %3)").arg(r.current.isEmpty() ? tr("starting") : r.current)
        .arg(std::min(r.index + 1, int(r.files.size()))).arg(r.files.size());
}

QVector<Ft8SlotRecord> Ft8Jt9PocModel::slotRecords() const { return m->records; }

bool Ft8Jt9PocModel::startReplay(const QStringList& files, QString* error)
{
    Impl& d = *m;
    auto refuse = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    if (!d.running) return refuse(tr("FT8 is not running: close and reopen the window to start decoding"));
    if (d.replay.active()) return refuse(tr("a replay is already running"));
    if (files.isEmpty()) return refuse(tr("no files to replay"));
    if (d.txActive || d.radio.transmitModel().isTransmitting()) return refuse(tr("transmitting"));
    for (const QString& f : files) {
        qint64 ms = 0;
        if (!Ft8Replay::parseName(QFileInfo(f).fileName(), &ms))
            return refuse(tr("%1: the name is not yyMMdd_hhmmss.wav").arg(QFileInfo(f).fileName()));
    }
    d.replay = Impl::Replay();
    d.replay.files = files;
    d.replay.savedMode = d.mode;
    d.replay.phase = Impl::Replay::Phase::Waiting;
    // The slot in progress is dropped (its audio is not saved): live decoding resumes with a clean slot.
    d.markSkip(QStringLiteral("replay"));
    for (auto it = d.saves.begin(); it != d.saves.end();)
        it = it->second.audioQueued ? std::next(it) : d.saves.erase(it);
    d.pending.clear();
    d.slotIndex = -1;
    d.kin = 0;
    d.nextStage = 0;
    emit replayChanged(true, replayText());
    advanceReplay();
    return true;
}

void Ft8Jt9PocModel::cancelReplay()
{
    Impl& d = *m;
    if (!d.replay.active()) return;
    d.pending.clear();
    finishReplay(tr("cancelled"));
}

// Waits for jt9 to be free, then feeds the next file; at the end of the list finishes.
void Ft8Jt9PocModel::advanceReplay()
{
    Impl& d = *m;
    while (d.replay.phase == Impl::Replay::Phase::Waiting && !d.busy) {
        if (d.replay.index >= d.replay.files.size()) {
            finishReplay(QString());
            return;
        }
        const QString path = d.replay.files.at(d.replay.index);
        Ft8ReplayFile file;
        QString why;
        if (!Ft8Replay::load(path, d.replay.savedMode, &file, &why)) {
            qCWarning(lcFt8Poc).noquote() << "replay:" << why;
            emit statusChanged(tr("Replay: %1").arg(why));
            d.replay.notes += why + QLatin1Char('\n');
            ++d.replay.index;
            continue;
        }
        d.replay.current = file.name;
        d.replay.notes += QStringLiteral("%1: %2\n").arg(file.name, file.modeRule);
        d.replay.nameMs = file.nameMs;
        d.replay.realStartMs = nowMs();
        // The file's own mode, for this file only (the settings are not touched).
        d.mode = file.mode;
        d.slotIndex = -1;
        d.kin = 0;
        d.nextStage = 0;
        d.pending.clear();
        d.replay.phase = Impl::Replay::Phase::Decoding;
        ++d.replay.index;
        emit replayChanged(true, replayText());
        std::vector<float> samples(file.samples.size());
        for (size_t i = 0; i < samples.size(); ++i) samples[i] = float(file.samples[i]) / 32767.0f;
        // The slot's grid: a file stamped :08 (FT4) belongs to the slot that began at :07.5.
        ingest(samples.data(), int(samples.size()), file.nameMs, d.clockMs(), true);
        if (d.skipSlot || !d.busy) {
            // Nothing was started (the radio is transmitting): this file is done, undecoded.
            qCWarning(lcFt8Poc).noquote() << "replay:" << file.name << "was not decoded";
            d.pending.clear();
            ++d.replay.done;
            d.replay.phase = Impl::Replay::Phase::Waiting;
        }
    }
}

void Ft8Jt9PocModel::finishReplay(const QString& why)
{
    Impl& d = *m;
    const int files = d.replay.done;
    const int decodes = d.replay.decodes;
    const QString notes = d.replay.notes + (why.isEmpty() ? QString() : why);
    d.mode = d.replay.savedMode;
    d.replay = Impl::Replay();
    // Live audio resumes with a clean slot (as setConfig does for a new mode).
    d.resampler.reset();
    d.spectrogram.history.clear();
    d.slotIndex = -1;
    d.kin = 0;
    d.nextStage = 0;
    d.pending.clear();
    d.skipSlot = true;
    emit replayChanged(false, QString());
    emit replayFinished(files, decodes, notes.trimmed());
}

// ---- automation support: simulated decodes ------------------------------------------------------

bool Ft8Jt9PocModel::injectDecode(const Injection& inj, QString* error)
{
    Impl& d = *m;
    auto refuse = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    const QString message = inj.message.simplified().toUpper();
    if (message.isEmpty() || message.size() > 37) return refuse(tr("a message is 1 to 37 characters"));
    for (const QChar c : message)
        if (c.unicode() < 32 || c.unicode() > 126) return refuse(tr("a message is printable ASCII"));
    if (d.replay.active()) return refuse(tr("replaying files"));
    const qint64 slotMs = Ft8ModeInfo::slotMs(d.mode);
    const qint64 nowT = nowMs();
    const qint64 thisStart = Ft8ModeInfo::slotStart(nowT, d.mode);
    Injection clean = inj;
    clean.message = message;
    if (clean.hz < 0) clean.hz = d.config.decoder.rxOffsetHz;
    if (!inj.nextSlot) {
        deliverInjection(clean, thisStart, d.mode, nowT);
        return true;
    }
    // The next slot's first decode stage is when jt9 would print it (plus a little for jt9's own run).
    const qint64 nextStart = thisStart + slotMs;
    const QVector<double> stages = stageSeconds();
    const qint64 at = nextStart + qint64((stages.isEmpty() ? 11.8 : stages.first()) * 1000.0) + 300;
    const Ft8Mode mode = d.mode;
    QTimer::singleShot(int(std::max<qint64>(0, at - nowT)), this, [this, clean, nextStart, mode] {
        if (m->replay.active() || m->mode != mode) return;   // the world changed under it
        deliverInjection(clean, nextStart, mode, nowMs());
    });
    return true;
}

// Builds the line jt9 would print and hands it on as a simulated decode.
void Ft8Jt9PocModel::deliverInjection(const Injection& inj, qint64 slotStartMs, Ft8Mode mode, qint64 nowT)
{
    Impl& d = *m;
    const int nutc = Ft8ModeInfo::nutc(slotStartMs);
    const QString line = QStringLiteral("%1%2%3%4 %5  %6")
        .arg(nutc, 6, 10, QChar('0')).arg(inj.snr, 4).arg(inj.dt, 5, 'f', 1).arg(inj.hz, 5)
        .arg(QLatin1Char(Ft8ModeInfo::lineMark(mode))).arg(inj.message);
    Ft8PocDecode dec;
    dec.mode = Ft8ModeInfo::name(mode);
    dec.slotUtc = nutc;
    dec.slotStartMs = slotStartMs;
    const Ft8SlotRecord* rec = d.recordFor(slotStartMs);
    dec.dialMhz = rec ? rec->dialMhz : (d.slice ? d.slice->frequency() : 0.0);
    dec.band = rec ? rec->band : BandSettings::bandForFrequency(dec.dialMhz);
    dec.stage = 0;   // not a jt9 stage
    dec.arrivalS = double(nowT - slotStartMs) / 1000.0;
    dec.snr = inj.snr;
    dec.dt = inj.dt;
    dec.hz = inj.hz;
    dec.message = inj.message;
    dec.raw = line;
    dec.simulated = true;
    qCDebug(lcFt8Poc).noquote() << "simulated decode:" << line;
    emit decoded(dec);
}

} // namespace AetherSDR

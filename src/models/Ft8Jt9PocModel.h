// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): decode the active slice's receive audio
// with WSJT-X's jt9, driven through jt9's shared-memory interface exactly as
// WSJT-X 3.0.0 drives it (three staged decodes per 15 s slot). Receive only:
// there is no transmit path here. Started and stopped from Tools -> FT8/FT4.
//
// Settings (call, grid, decoder depth/AP, jt9 path, decode range) come from
// Ft8PocConfig, loaded at construction and replaced with setConfig(); each stage
// reads the current config, the jt9 path only at start().
//
// Output, besides the signals: log category aether.ft8ft4, and decodes.tsv and
// stages.tsv in $TMPDIR/aethersdr-ft8-poc/<start time>/ (same columns as
// ~/ft8-jt9-probe). Those two are the debugging record; the operator's own files
// (the slots' .wav and ALL.TXT, config().saving) are written by Ft8Saver on a
// writer thread of its own, so saving never waits for, or delays, a decode stage.

#include "Ft8Mode.h"
#include "Ft8PocConfig.h"

#include <QMetaType>
#include <QStringList>
#include <QObject>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>

namespace AetherSDR {

class RadioModel;
class SliceModel;
struct DecoderPcmBlock;
struct Ft8DecodedMessage;
struct Ft8DecoderSettings;
struct Ft8DecoderSlot;

struct Ft8PocDecode {
    QString mode = QStringLiteral("FT8");   // "FT8" or "FT4": the mode of the slot it was decoded in
    int slotUtc = 0;       // hhmmss of the slot start
    qint64 slotStartMs = 0;   // the slot start, ms since the epoch (UTC)
    int stage = 0;         // 41, 47 or 50 (FT8), 21 (FT4)
    double dialMhz = 0;    // the slice frequency at the slot start (0: no slice)
    double arrivalS = 0;   // seconds into the slot when jt9 printed it
    int snr = 0;           // dB, jt9's 2500 Hz reference
    double dt = 0;         // s
    int hz = 0;            // audio offset
    QString message;
    QString ap;            // a-priori tag (a1..a7), empty if none
    QString band;          // from the slice frequency at the slot start
    QString raw;           // jt9's line as printed
    // Where it came from (automation support, item 17). A live decode has neither flag.
    bool replayed = false;    // from a saved .wav (File > Open); never spotted
    bool simulated = false;   // injected by the automation bridge; reaches no file, spot, map or upload

    // Where a decode may go. One table, so every sink asks the same question (item 17).
    bool toAllTxt() const { return !simulated; }          // a replayed decode is written, with its file's stamp
    bool toPskReporter() const { return !simulated && !replayed; }
    bool toUdpDecode() const { return !simulated; }       // a replayed one goes as off-air and not new
    bool toMap() const { return !simulated; }             // the map and the waterfall's call labels
};

// One slot as the model saw it, for the automation snapshot ("get ft8 slots").
struct Ft8SlotRecord {
    struct Stage {
        int stage = 0;
        double startS = 0;
        double doneS = 0;
        int decodes = 0;
    };
    int slotUtc = 0;
    qint64 slotStartMs = 0;
    QString mode;
    QString band;
    double dialMhz = 0;
    bool decoded = true;        // false: the slot was skipped
    QString skipReason;         // "late", "transmitting", "gap", "mode change" (empty when decoded)
    QVector<Stage> stages;
    int decodes = 0;
    bool replayed = false;
    // The slot's first audio: when it was heard (the producer's clock, what the slot and "late" are
    // judged by) and when the model processed it, ms since the epoch; a replay has its file's stamp
    // and the virtual clock. The lag is the difference: a stalled GUI thread shows up here, not as a
    // late slot.
    qint64 captureMs = 0;
    qint64 processedMs = 0;
    qint64 lagMs() const { return processedMs - captureMs; }
};

class Ft8Jt9PocModel final : public QObject {
    Q_OBJECT
public:
    // The waterfall's spectrum lines: 3840-point Hann FFTs of the 12 kHz audio
    // jt9 gets, every 0.16 s, bins 0..kSpecBins-1 at kSpecBinHz (0-3200 Hz).
    static constexpr int kSpecFft = 3840;
    static constexpr int kSpecHop = 1920;
    static constexpr double kSpecBinHz = 12000.0 / kSpecFft;   // 3.125 Hz
    static constexpr int kSpecBins = 1025;

    explicit Ft8Jt9PocModel(RadioModel& radio, QObject* parent = nullptr);
    ~Ft8Jt9PocModel() override;

    // Launch jt9 and start decoding the slice. Returns false (and emits a
    // status) when shared memory or jt9 cannot be brought up.
    bool start();
    void stop();
    bool isRunning() const;

    void setSlice(SliceModel* slice);
    SliceModel* slice() const;
    QString outputDir() const;
    QString jt9Path() const;  // the jt9 program in use: the configured path or the platform default
    // The platform default jt9 (the settings window's Tx Macros check finds ft8code beside it).
    // The platform's usual install of jt9: the first of the stock locations that exists, else the first
    // (macOS /Applications/wsjtx.app, Windows %ProgramFiles%\wsjtx\bin and C:\WSJT\wsjtx\bin, Linux
    // /usr/bin and /usr/local/bin).
    static QString defaultJt9Path();
    // The multithreaded decoder settings the model acts on: the configured ones, with "on" ignored (the
    // stored value stays in the config) unless the jt9 in use is from WSJT-X 3.0.2 or later. 3.0.0's
    // live multithreaded decoder fails; an unknown version gates like an old one.
    Ft8MultithreadSettings effectiveMultithread() const;
    QString myCall() const;   // the configured call, as given to jt9
    // The radio's GPS grid when AutoGrid is set and the radio has one, else
    // the configured grid.
    QString myGrid() const;
    // A UDP Location request: a grid used for this session only, over both the configured grid and
    // the radio's (WSJT-X's "dynamic grid", Configuration::set_location). Empty clears it.
    void setSessionGrid(const QString& grid);
    // A jt9 decode stage is running (WSJT-X's "decoding" flag).
    bool isDecoding() const;

    // The radio's own callsign and GPS grid: only suggestions for the settings
    // window's empty fields, never used to decode.
    QString radioCallsign() const;
    QString radioGpsGrid() const;
    // The radio is transmitting (the band selector is ignored then).
    bool isTransmitting() const;
    // The transmit engine (Ft8TxController::transmittingChanged) has keyed or is about to: from now the
    // slot in progress is not decoded, without waiting for the radio's own transmit report.
    void setTxActive(bool on);
    bool isTxActive() const;   // the transmit engine has asked the radio to key

    // A decode that is shown (the window calls it for every decode that passes "Reduce false
    // decodes", as WSJT-X writes ALL.TXT; a simulated decode is never written, whoever calls): appends its ALL.TXT line and counts it for the slot's
    // .wav under "Save decoded". The file work is queued on the writer thread.
    void saveDecode(const Ft8PocDecode& decode);
    // A message sent, to ALL.TXT as WSJT-X writes it when the over is keyed (Ft8Saver::allTxtTxLine): the time is now.
    void saveTransmitted(const QString& message, int txHz, double dialMhz);

    // The mode the model decodes in: the config's decoder.mode, as of the last setConfig().
    Ft8Mode mode() const;
    // When jt9 decodes in a slot under the current settings, in seconds from the slot
    // start (11.8, 13.5, 14.4 for the standard FT8 decoder, 6.05 for FT4; see Ft8StageSchedule.h).
    QVector<double> stageSeconds() const;
    const Ft8PocConfig& config() const;
    // Takes effect at the next stage (the jt9 path at the next start()). A new decoder.mode drops
    // the slot in progress and starts the next one in that mode; jt9 is not restarted.
    void setConfig(const Ft8PocConfig& config);

    // ---- automation support (sprint item 17) ----
    // Decode saved slot .wav files through the receive path (stage schedule, jt9, everything after it)
    // as WSJT-X's File > Open does. The live audio is not decoded while it runs. Refused (false, `error`
    // says why) when the model is not running, a replay is already going, or the radio is transmitting.
    bool startReplay(const QStringList& files, QString* error = nullptr);
    void cancelReplay();
    bool isReplaying() const;
    QString replayText() const;   // "Replay 261210_120000.wav (1 of 3)"; empty when not replaying
    // A simulated decode (never reaches ALL.TXT, PSK Reporter, UDP, the map or a real log). `nextSlot`:
    // delivered when the next slot's first decode stage would print it.
    struct Injection {
        QString message;
        int snr = -10;
        double dt = 0.0;
        int hz = -1;              // -1: the Rx offset, where auto sequencing listens
        bool nextSlot = false;
    };
    bool injectDecode(const Injection& injection, QString* error = nullptr);
    // The last slots, oldest first (at most kMaxSlotRecords).
    QVector<Ft8SlotRecord> slotRecords() const;
    static constexpr int kMaxSlotRecords = 100;
    // The input level of one block of samples, WSJT-X's symspec: *pxDb = 10 log10(mean square), *pxMaxDb =
    // 20 log10(peak), each 0 for silence. The model reports one block per kHsym (3456) samples.
    static void blockLevel(const qint16* x, int n, float* pxDb, float* pxMaxDb);
    // The window's Rx gain (Ft8PocConfig::Decoder::rxGainDb) on live audio, in place: x times 10^(dB/20).
    static void applyRxGain(float* x, int n, int gainDb);

signals:
    void replayChanged(bool on, const QString& text);
    void replayFinished(int files, int decodes, const QString& note);
    void runningChanged(bool running);
    void decodingChanged(bool decoding);
    void statusChanged(const QString& text);
    void slotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding);
    void decoded(const AetherSDR::Ft8PocDecode& decode);
    void stageFinished(int slotUtc, int stage, int decodes, double startS, double doneS);
    // A slot's last decode pass is done: its decodes are final (the map's Live view switches to them).
    void slotDecodesFinal(qint64 slotStartMs);
    // One line in dB, kSpecBins long; utcMs is when its newest sample was heard.
    void spectrumLine(qint64 utcMs, const QVector<float>& db);
    // The input level meter's reading, every 0.288 s while audio is ingested (live or replayed): the block's
    // mean level and its peak, in dB. 0, 0 when decoding stops.
    void inputLevel(float pxDb, float pxMaxDb);

private:
    void onPcm(const DecoderPcmBlock& block);
    void ingest(const float* samples, int n, qint64 captureMs, qint64 processedMs, bool replayed);
    void advanceReplay();
    void finishReplay(const QString& why);
    void deliverInjection(const Injection& injection, qint64 slotStartMs, Ft8Mode mode, qint64 nowMs);
    Ft8DecoderSettings decoderSettings() const;
    void onDecoderRunning(bool on);
    void onDecoded(const Ft8DecoderSlot& slot, int pass, const Ft8DecodedMessage& message);
    void onPassFinished(const Ft8DecoderSlot& slot, int pass, int decodes, bool last);
    void onDecoderIdle();
    // Saving: run `job` on the writer thread, and report a failure on the GUI thread.
    void queueWrite(std::function<QString()> job);
    void resolveSave(qint64 slotStartMs);
    void removeOldFiles();

    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace AetherSDR

Q_DECLARE_METATYPE(AetherSDR::Ft8PocDecode)

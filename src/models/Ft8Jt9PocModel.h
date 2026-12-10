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
// Output, besides the signals: log category aether.ft8poc, and decodes.tsv and
// stages.tsv in $TMPDIR/aethersdr-ft8-poc/<start time>/ (same columns as
// ~/ft8-jt9-probe). Those two are the debugging record; the operator's own files
// (the slots' .wav and ALL.TXT, config().saving) are written by Ft8Saver on a
// writer thread of its own, so saving never waits for, or delays, a decode stage.

#include "Ft8Mode.h"
#include "Ft8PocConfig.h"

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QVector>
#include <functional>
#include <memory>

namespace AetherSDR {

class RadioModel;
class SliceModel;
struct DecoderPcmBlock;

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
    static QString defaultJt9Path();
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

    // A decode that is shown (the window calls it for every decode that passes "Reduce false
    // decodes", as WSJT-X writes ALL.TXT): appends its ALL.TXT line and counts it for the slot's
    // .wav under "Save decoded". The file work is queued on the writer thread.
    void saveDecode(const Ft8PocDecode& decode);

    // The mode the model decodes in: the config's decoder.mode, as of the last setConfig().
    Ft8Mode mode() const;
    // When jt9 decodes in a slot under the current settings, in seconds from the slot
    // start (11.8, 13.5, 14.4 for the standard FT8 decoder, 6.05 for FT4; see Ft8StageSchedule.h).
    QVector<double> stageSeconds() const;
    const Ft8PocConfig& config() const;
    // Takes effect at the next stage (the jt9 path at the next start()). A new decoder.mode drops
    // the slot in progress and starts the next one in that mode; jt9 is not restarted.
    void setConfig(const Ft8PocConfig& config);

signals:
    void runningChanged(bool running);
    void decodingChanged(bool decoding);
    void statusChanged(const QString& text);
    void slotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding);
    void decoded(const AetherSDR::Ft8PocDecode& decode);
    void stageFinished(int slotUtc, int stage, int decodes, double startS, double doneS);
    // One line in dB, kSpecBins long; utcMs is when its newest sample was heard.
    void spectrumLine(qint64 utcMs, const QVector<float>& db);

private:
    void onPcm(const DecoderPcmBlock& block);
    void onStdout();
    void startStage(int stage, double triggerS);
    void finishStage();
    // Saving: run `job` on the writer thread, and report a failure on the GUI thread.
    void queueWrite(std::function<QString()> job);
    void resolveSave(qint64 slotStartMs);
    void removeOldFiles();

    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace AetherSDR

Q_DECLARE_METATYPE(AetherSDR::Ft8PocDecode)

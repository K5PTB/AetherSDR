#pragma once
// FT8 PoC (local branch poc/ft8-jt9): decode the active slice's receive audio
// with WSJT-X's jt9, driven through jt9's shared-memory interface exactly as
// WSJT-X 3.0.0 drives it (three staged decodes per 15 s slot). Receive only:
// there is no transmit path here. Started and stopped from Tools -> FT8/FT4.
//
// Optional environment overrides:
//   AETHER_FT8_JT9=<path>   jt9 (default: the one inside /Applications/wsjtx.app)
//   AETHER_FT8_MYCALL=<c>   my call for a-priori decoding (default: the radio's callsign)
//   AETHER_FT8_MYGRID=<g>   my grid (default: the window's My grid field, then
//                           the radio's GPS grid, then the FreeDV Reporter grid)
//   AETHER_FT8_DEPTH=1..3   Fast / Normal / Deep (default 2)
//
// Output, besides the signals: log category aether.ft8poc, and decodes.tsv and
// stages.tsv in $TMPDIR/aethersdr-ft8-poc/<start time>/ (same columns as
// ~/ft8-jt9-probe).

#include <QMetaType>
#include <QObject>
#include <QString>
#include <QVector>
#include <memory>

namespace AetherSDR {

class RadioModel;
class SliceModel;
struct DecoderPcmBlock;

struct Ft8PocDecode {
    int slotUtc = 0;       // hhmmss of the slot start
    qint64 slotStartMs = 0;   // the slot start, ms since the epoch (UTC)
    int stage = 0;         // 41, 47 or 50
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
    static constexpr const char* kMyGridKey = "Ft8PocMyGrid";   // AppSettings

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
    QString myCall() const;   // what start() gave jt9, else what it would give
    QString myGrid() const;

signals:
    void runningChanged(bool running);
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

    struct Impl;
    std::unique_ptr<Impl> m;
};

} // namespace AetherSDR

Q_DECLARE_METATYPE(AetherSDR::Ft8PocDecode)

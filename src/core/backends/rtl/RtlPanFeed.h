#pragma once

#include "core/backends/SpectrumCoverage.h"
#include "core/backends/rtl/RtlPanGeometry.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <functional>
#include <memory>

namespace AetherSDR::rtl {

// The spectrum and waterfall of an RTL-SDR for a radio that sends none. The dongle is a
// second receiver beside the radio: nothing it hears is played, measured or decoded, and
// nothing here can reach the radio. It reads the dongle itself, apart from RtlSdrBackend,
// which makes a dongle the radio.
class RtlPanFeed : public QObject {
    Q_OBJECT

public:
    static constexpr float kNoDataDb = -150.0f;
    static constexpr int kFramesPerSecond = 15;
    static constexpr int kRetryMs = 5000;
    static constexpr int kMaxRetries = 10;
    // An IF output and a coupler carry the transmitter's own signal; the picture waits this
    // long after it.
    static constexpr int kAfterTransmitMs = 300;

    explicit RtlPanFeed(QObject* parent = nullptr);
    ~RtlPanFeed() override;

    // False in a build without librtlsdr.
    [[nodiscard]] static bool available();

    void start(const RtlPanSetup& setup);
    void stop();
    void setView(const RtlPanView& view);
    // Asked at every frame: whether the radio transmits, whoever keyed it.
    std::function<bool()> onAir;

    [[nodiscard]] bool live() const { return m_live; }
    // Empty when none was chosen.
    [[nodiscard]] QString name() const { return m_chosen ? m_name : QString(); }
    [[nodiscard]] QString status() const { return m_status; }
    [[nodiscard]] QString detail() const { return m_detail; }
    [[nodiscard]] const RtlPanSetup& setup() const { return m_setup; }

    // A spectrum from the dongle, `centerHz` in its middle, as the view sees it. Empty when
    // the two do not meet. `whole` gets all of it that is usable, for the waterfall's sides.
    [[nodiscard]] static QByteArray acrossView(const RtlPanSetup& setup, const RtlPanView& view, const QByteArray& frame,
                                               double centerHz, double rateHz, SpectrumCoverage* whole);

signals:
    void frameReady(const QByteArray& bins, const AetherSDR::SpectrumCoverage& coverage);
    // live(), name() or status() changed.
    void changed();

private:
    friend struct RtlPanFeedTestAccess;
    class Capture;
    class Dial;

    void open();
    void openUsb();
    void openServer();
    void begin(std::unique_ptr<Capture> capture);
    void release();
    void retune();
    void onFrame(const QByteArray& frame, double centerHz, double rateHz);
    void onEnded(const QString& why);
    void set(bool live, const QString& status, const QString& detail = {});

    RtlPanSetup m_setup;
    RtlPanView m_view;
    QString m_name;
    bool m_chosen = false;
    bool m_live = false;
    bool m_wasLive = false;
    QElapsedTimer m_sinceAir;
    int m_retries = 0;
    QString m_status;
    QString m_detail;
    QTimer m_retryTimer;
    quint64 m_session = 0;                     // what a queued frame of an ended capture is told by
    std::optional<std::uint32_t> m_centerHz;
    std::unique_ptr<Capture> m_capture;
    std::unique_ptr<Dial> m_dial;
};

}  // namespace AetherSDR::rtl

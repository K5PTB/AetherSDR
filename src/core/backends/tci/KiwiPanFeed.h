#pragma once

#include "core/KiwiSdrClient.h"
#include "core/backends/SpectrumCoverage.h"

#include <QElapsedTimer>
#include <QObject>
#include <QPointer>
#include <QTimer>

namespace AetherSDR::tci {

// The spectrum and waterfall of a KiwiSDR for a radio that sends none. Only the waterfall
// rows are asked for: the receiver sends no audio, and its S-meter, squelch and AGC go
// nowhere. The view follows the radio; nothing here can reach the radio.
//
// It has its own connection, so it takes one of the receiver's user places while it is on.
class KiwiPanFeed : public QObject {
    Q_OBJECT

public:
    struct Receiver {
        QString name;
        QString endpoint;
        QString password;
        QString callsign;
        KiwiSdrProtocol::KiwiSdrReceiverFamily family = KiwiSdrProtocol::KiwiSdrReceiverFamily::Kiwi;
    };

    static constexpr int kPoints = 1024;
    static constexpr float kNoDataDbm = -150.0f;
    // Tuning moves the view many times a second; a public receiver gets this many at most.
    static constexpr int kViewIntervalMs = 100;
    static constexpr int kStaleMs = 5000;
    static constexpr int kRetryMs = 5000;
    static constexpr int kMaxRetries = 10;

    explicit KiwiPanFeed(QString panId, QObject* parent = nullptr);

    void start(const Receiver& receiver);
    void stop();
    // The part of the band on screen, in Hz.
    void setView(double centerHz, double widthHz);

    // Chosen, and not given up on.
    [[nodiscard]] bool active() const { return !m_client.isNull(); }
    // Rows are arriving for what is on screen.
    [[nodiscard]] bool live() const { return m_live; }
    [[nodiscard]] QString name() const { return m_receiver.name; }
    // Why there is no picture, in a few words, translated; empty when none was asked for.
    [[nodiscard]] QString status() const { return m_status; }
    // The same in full, when there is more to say.
    [[nodiscard]] QString detail() const { return m_detail; }

    // A row, lowMhz..highMhz, as `points` levels across the view. Empty when they do not overlap.
    [[nodiscard]] static QVector<float> acrossView(const QVector<float>& row, double lowMhz, double highMhz,
                                                   double viewLowMhz, double viewHighMhz, int points);

signals:
    void frameReady(const QByteArray& bins, const AetherSDR::SpectrumCoverage& coverage);
    // active(), live() or status() changed.
    void changed();

private:
    void onState(KiwiSdrClient::State state, const QString& detail);
    void onRow(const QVector<float>& row, double lowMhz, double highMhz);
    void sendView();
    void release();
    void giveUp(const QString& why);
    void endFull();
    void set(bool live, const QString& status, const QString& detail = {});

    const QString m_panId;
    Receiver m_receiver;
    QPointer<KiwiSdrClient> m_client;
    double m_centerMhz = 0.0;
    double m_widthMhz = 0.0;
    bool m_live = false;
    bool m_wasLive = false;
    int m_retries = 0;
    QString m_status;
    QString m_detail;
    QTimer m_viewTimer, m_staleTimer, m_retryTimer;
};

}  // namespace AetherSDR::tci

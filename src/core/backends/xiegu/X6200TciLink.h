#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <vector>

class QWebSocket;

namespace AetherSDR::xiegu {

// One QWebSocket to the radio's TCI server (ws://HOST:50001/), on the owner's
// thread. M1 asks for RX audio only: the audio format, `audio_start`, and
// `audio_stop` on close. A send-path whitelist keeps it that way; nothing that
// tunes, changes mode or keys (trx, vfo, modulation, drive, ...) can be sent.
class X6200TciLink : public QObject {
    Q_OBJECT

public:
    static constexpr quint32 kSampleRateHz = 24000;

    explicit X6200TciLink(QObject* parent = nullptr);
    ~X6200TciLink() override;

    void open(const QUrl& url);
    // Sends audio_stop when open, then closes. Reports no link loss.
    void close();

    [[nodiscard]] static bool isAllowedText(const QString& text);

signals:
    // Mono 24 kHz float32, one TCI RX-audio frame.
    void rxAudio(const std::vector<float>& mono);
    void linkLost(const QString& reason);

private:
    void send(const QString& text);
    void onBinary(const QByteArray& frame);
    void lose(const QString& reason);

    QWebSocket* m_socket = nullptr;
    bool m_closing = false;
    bool m_lost = false;
};

}  // namespace AetherSDR::xiegu

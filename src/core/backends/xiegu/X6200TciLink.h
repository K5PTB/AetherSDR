#pragma once

#include <QObject>
#include <QString>
#include <QUrl>

#include <optional>
#include <vector>

class QWebSocket;

namespace AetherSDR::xiegu {

// One QWebSocket to the radio's TCI server (ws://HOST:50001/), on the owner's
// thread. It asks for RX audio (the audio format, `audio_start`, `audio_stop` on
// close) and, from M2, carries four requests: frequency, mode, filter and AGC.
// Those are only ever built by OpenX6Protocol and go through one send path guarded
// by a pattern whitelist; nothing that keys or drives (trx, drive, tune, rit_*,
// xit_*, cw_*, ...) can be sent. TCI replies are NOT a truth path: they are never
// parsed into the model (the Panel's `state` is, Constitution II).
class X6200TciLink : public QObject {
    Q_OBJECT

public:
    static constexpr quint32 kSampleRateHz = 24000;

    explicit X6200TciLink(QObject* parent = nullptr);
    ~X6200TciLink() override;

    void open(const QUrl& url);
    // Sends audio_stop when open, then closes. Reports no link loss.
    void close();

    // The exact set of texts send() will put on the wire.
    [[nodiscard]] static bool isAllowedText(const QString& text);

    // Each builds its command through OpenX6Protocol and sends it; false when the
    // value is out of the radio's range or the socket is not open.
    bool requestFrequency(qint64 hz);
    bool requestMode(int radioMode);
    bool requestFilter(int loHz, int hiHz);
    bool requestAgc(int radioAgc);

signals:
    // Mono 24 kHz float32, one TCI RX-audio frame.
    void rxAudio(const std::vector<float>& mono);
    void linkLost(const QString& reason);

private:
    bool send(const QString& text);
    bool sendRequest(const std::optional<QString>& text);
    void onBinary(const QByteArray& frame);
    void lose(const QString& reason);

    QWebSocket* m_socket = nullptr;
    bool m_closing = false;
    bool m_lost = false;
};

}  // namespace AetherSDR::xiegu

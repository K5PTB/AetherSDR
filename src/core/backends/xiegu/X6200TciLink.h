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
// close), from M2 carries four requests (frequency, mode, filter and AGC) and, from
// M3, key/unkey, drive and TX audio. The texts are only ever built by OpenX6Protocol
// and go through one send path guarded by an anchored pattern whitelist: the only
// keying text is `trx:0,true,tci;` (and `trx:0,false;`), the only drive text is
// `drive:0,N;`; nothing else that keys (tune, rit_*, xit_*, cw_*, ...) can be sent.
// The one binary send path is sendTxAudio, refused unless a key was requested. TCI
// replies are NOT a truth path: they are never parsed into the model (the Panel's
// `state` is, Constitution II).
class X6200TciLink : public QObject {
    Q_OBJECT

public:
    static constexpr quint32 kSampleRateHz = 24000;

    explicit X6200TciLink(QObject* parent = nullptr);
    ~X6200TciLink() override;

    void open(const QUrl& url);
    // Sends trx:0,false; when a key is outstanding, then audio_stop when open, then
    // closes. Reports no link loss.
    void close();

    // The exact set of texts send() will put on the wire.
    [[nodiscard]] static bool isAllowedText(const QString& text);

    // Each builds its command through OpenX6Protocol and sends it; false when the
    // value is out of the radio's range or the socket is not open.
    bool requestFrequency(qint64 hz);
    bool requestMode(int radioMode);
    bool requestFilter(int loHz, int hiHz);
    bool requestAgc(int radioAgc);
    bool requestRitOffset(int hz);
    // CW text: a `cw_macros:0,...;` line from tciCwMacrosCommand() (refused unless it is
    // on the whitelist), and `cw_macros_stop;`, sent whenever the socket is open.
    bool requestCwText(const QString& line);
    bool requestCwStop();
    // M3. requestKey sends trx:0,true,tci; and arms sendTxAudio; requestUnkey sends
    // trx:0,false; whenever the socket is open, keyed or not (an unkey is never
    // gated) and disarms it. requestDrive takes the radio's drive percent 0..100.
    bool requestKey();
    bool requestUnkey();
    bool requestDrive(int percent);
    // One binary TX audio frame (mono 24 kHz float32). False, nothing sent, unless
    // a key was requested and the socket is open.
    bool sendTxAudio(const std::vector<float>& mono);

signals:
    // Mono 24 kHz float32, one TCI RX-audio frame.
    void rxAudio(const std::vector<float>& mono);
    // The radio asks for this many mono samples now (a TX_CHRONO in our format).
    void txChrono(int samples);
    // A TCI trx reply: not a truth path for the TX state (the Panel's tx is); the
    // backend uses false only to learn a start was refused.
    void trxReply(bool keyed);
    // The radio's RIT offset (0 = off), on connect, on every change, and as the answer
    // to a refused change: the truth path for RIT.
    void ritOffset(int hz);
    // The radio's KEY Speed (cw_macros_speed / cw_keyer_speed), on connect and on change.
    void cwSpeed(int wpm);
    // `cw_macros_empty:0;`: this client's CW text session is over (all sent, or cut short,
    // which the radio tells with trx:0,false; first).
    void cwTextDone();
    void linkLost(const QString& reason);

private:
    bool send(const QString& text);
    bool sendRequest(const std::optional<QString>& text);
    void onBinary(const QByteArray& frame);
    void lose(const QString& reason);

    QWebSocket* m_socket = nullptr;
    bool m_closing = false;
    bool m_lost = false;
    bool m_keyRequested = false;
};

}  // namespace AetherSDR::xiegu

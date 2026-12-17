#include "core/backends/xiegu/X6200TciLink.h"

#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QLoggingCategory>
#include <QRegularExpression>
#include <QWebSocket>

namespace AetherSDR::xiegu {

Q_LOGGING_CATEGORY(lcX6200Tci, "aether.backend.x6200.tci")

namespace {
// A TCI frame is a 64-byte header and at most 16384 float samples; text is short.
constexpr qint64 kMaxIncomingMessageBytes = 256 * 1024;
}

X6200TciLink::X6200TciLink(QObject* parent)
    : QObject(parent)
{
}

X6200TciLink::~X6200TciLink()
{
    m_closing = true;
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

bool X6200TciLink::isAllowedText(const QString& text)
{
    if (text == tciAudioSampleRateCommand() || text == tciAudioSampleTypeCommand()
        || text == tciAudioChannelsCommand() || text == tciAudioStartCommand()
        || text == tciAudioStopCommand() || text == tciTrxStartCommand()
        || text == tciTrxStopCommand() || text == tciCwMacrosStopCommand()) {
        return true;
    }
    // \A..\z: `$` would also accept a trailing newline.
    static const QRegularExpression controls(QStringLiteral(
        "\\A(?:vfo:0,0,[0-9]{1,10}"
        "|modulation:0,(?:lsb|digl|usb|digu|cw|cwr|am|nfm|sam|wfm)"
        "|rx_filter_band:0,[0-9]{1,6},[0-9]{1,6}"
        "|agc_mode:0,(?:off|slow|fast|auto)"
        "|drive:0,(?:[0-9]|[1-9][0-9]|100)"
        "|rit_offset:0,(?:0|-?[1-9][0-9]{0,3})"
        // CW text: what tciCwMacrosCommand() builds, the separators as TCI's stand-ins.
        "|cw_macros:0,[A-Za-z0-9 !\"$'\\-./=?@_^~*]{1,250});\\z"));
    return controls.match(text).hasMatch();
}

bool X6200TciLink::requestFrequency(qint64 hz) { return sendRequest(tciVfoCommand(hz)); }
bool X6200TciLink::requestMode(int radioMode) { return sendRequest(tciModulationCommand(radioMode)); }
bool X6200TciLink::requestFilter(int loHz, int hiHz) { return sendRequest(tciFilterCommand(loHz, hiHz)); }
bool X6200TciLink::requestAgc(int radioAgc) { return sendRequest(tciAgcCommand(radioAgc)); }
bool X6200TciLink::requestRitOffset(int hz) { return sendRequest(tciRitOffsetCommand(hz)); }
bool X6200TciLink::requestCwText(const QString& line) { return !m_closing && send(line); }
// Never gated: like an unkey, a stop goes out whenever it can.
bool X6200TciLink::requestCwStop() { return send(tciCwMacrosStopCommand()); }

bool X6200TciLink::requestKey()
{
    if (m_closing || !send(tciTrxStartCommand())) { return false; }
    m_keyRequested = true;
    return true;
}

bool X6200TciLink::requestUnkey()
{
    // Never gated on m_keyRequested: an unkey goes out whenever it can.
    const bool sent = send(tciTrxStopCommand());
    m_keyRequested = false;
    return sent;
}

bool X6200TciLink::requestDrive(int percent) { return sendRequest(tciDriveCommand(percent)); }

bool X6200TciLink::sendTxAudio(const std::vector<float>& mono)
{
    if (!m_keyRequested || m_closing || !m_socket || !m_socket->isValid()) { return false; }
    const auto frame = encodeTciTxAudio(mono);
    if (!frame) { return false; }
    m_socket->sendBinaryMessage(*frame);
    return true;
}

bool X6200TciLink::sendRequest(const std::optional<QString>& text)
{
    return text && !m_closing && send(*text);
}

void X6200TciLink::open(const QUrl& url)
{
    if (m_socket) { return; }
    m_closing = false;
    m_lost = false;
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    m_socket->setMaxAllowedIncomingMessageSize(kMaxIncomingMessageBytes);
    connect(m_socket, &QWebSocket::connected, this, [this] {
        // The format first, then the start, so the first frame is already ours.
        send(tciAudioSampleRateCommand());
        send(tciAudioSampleTypeCommand());
        send(tciAudioChannelsCommand());
        send(tciAudioStartCommand());
    });
    connect(m_socket, &QWebSocket::textMessageReceived, this, [this](const QString& text) {
        if (m_closing) { return; }
        qCDebug(lcX6200Tci) << "reply (not a truth path):" << text.left(120);
        if (const auto keyed = parseTciTrxReply(text)) { emit trxReply(*keyed); }
        if (const auto rit = parseTciRitOffset(text)) { emit ritOffset(*rit); }
        if (const auto wpm = parseTciCwSpeed(text)) { emit cwSpeed(*wpm); }
        if (parseTciCwMacrosEmpty(text)) { emit cwTextDone(); }
    });
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &X6200TciLink::onBinary);
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
        lose(tr("The X6200 TCI connection closed."));
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this] {
        lose(tr("X6200 TCI connection error: %1").arg(m_socket->errorString()));
    });
    qCDebug(lcX6200Tci) << "opening" << url.toString();
    m_socket->open(url);
}

void X6200TciLink::close()
{
    if (m_socket && !m_closing && m_socket->isValid()) {
        if (m_keyRequested) { send(tciTrxStopCommand()); }
        send(tciAudioStopCommand());
        m_socket->flush();
    }
    m_closing = true;
    m_keyRequested = false;
    if (m_socket) { m_socket->close(); }
}

bool X6200TciLink::send(const QString& text)
{
    if (!isAllowedText(text)) {
        qWarning() << "X6200TciLink: refusing to send" << text << "(not on the whitelist)";
        return false;
    }
    if (!m_socket || !m_socket->isValid()) { return false; }
    m_socket->sendTextMessage(text);
    return true;
}

void X6200TciLink::lose(const QString& reason)
{
    if (m_closing || m_lost) { return; }
    m_lost = true;
    emit linkLost(reason);
}

void X6200TciLink::onBinary(const QByteArray& frame)
{
    if (m_closing) { return; }
    if (const auto chrono = parseTciChrono(frame)) {
        emit txChrono(static_cast<int>(*chrono));
        return;
    }
    const auto audio = parseTciAudio(frame);
    if (!audio || audio->header.type != kTciTypeRxAudio) { return; }
    // Played at the wrong rate it is an octave off; there is no resampler.
    if (audio->header.sampleRate != kSampleRateHz || audio->samples.empty()) { return; }
    emit rxAudio(audio->samples);
}

}  // namespace AetherSDR::xiegu

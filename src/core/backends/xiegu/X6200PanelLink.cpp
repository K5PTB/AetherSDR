#include "core/backends/xiegu/X6200PanelLink.h"

#include <QDateTime>
#include <QLoggingCategory>
#include <QRegularExpression>
#include <QWebSocket>

#include <algorithm>

namespace AetherSDR::xiegu {

Q_LOGGING_CATEGORY(lcX6200Panel, "aether.backend.x6200.panel")

namespace {
// The radio's own apps (ft8, wefax, spot lists) can send large text; nothing we use
// is near this, and a peer must not be able to make us buffer without bound.
constexpr qint64 kMaxIncomingMessageBytes = 1 << 20;
}

X6200PanelLink::X6200PanelLink(QObject* parent)
    : QObject(parent)
{
    m_pingTimer.setInterval(kPingIntervalMs);
    connect(&m_pingTimer, &QTimer::timeout, this, &X6200PanelLink::pingNow);
    m_livenessTimer.setSingleShot(true);
    m_livenessTimer.setInterval(kLivenessMs);
    connect(&m_livenessTimer, &QTimer::timeout, this, [this] {
        lose(tr("The X6200 Panel went silent for %1 s.").arg(kLivenessMs / 1000));
    });
}

X6200PanelLink::~X6200PanelLink()
{
    m_closing = true;
    if (m_socket) {
        m_socket->disconnect(this);
        m_socket->abort();
    }
}

bool X6200PanelLink::isAllowedText(const QString& text)
{
    // \A..\z throughout: `$` would also accept a trailing newline. Only what
    // OpenX6Protocol builds can match; never `knob`, `set band|vfo|...`,
    // `away`, `revoke` or `sessions`, and of the keys only ATU: never POWER (a hold
    // powers the radio off) or LOCK (a hold resets the baseband). `set lock` is not the
    // LOCK key: it sets the operator's frequency lock alone (remote_server.c P_LOCK,
    // main_screen_user_lock_freq, as the browser panel's LOCK button), AetherSDR's VFO lock. `tune` and
    // `key ATU` key the transmitter; the backend sends them only behind the TX
    // fence (docs/x6200-panel-controls.md sections 4 and 9).
    static const QRegularExpression allowed(QStringLiteral(
        "\\A(?:ping [0-9]{1,20}"
        "|auth [0-9a-f]{32}"
        "|pair [0-9]{6} [A-Za-z0-9 \\-_./']{1,24}"
        "|set freq [0-9]{1,10}"
        "|set mode [0-9]"
        "|set filter [0-9]{1,6} [0-9]{1,6}"
        "|set agc [0-3]"
        "|set pwr [0-9]{1,2}"
        "|set (?:rfg|sql) (?:100|[1-9]?[0-9])"
        "|set (?:pre|att|nb|nr|atu|lock) [01]"
        "|set zoom [1248]"
        "|tune 0|tune 1 [1-9][0-9]{0,9}"
        "|key ATU [01])\\z"));
    return text == QLatin1String("screen 0") || text == QLatin1String("panel 1")
        || text == QLatin1String("pair?") || text == QLatin1String("unpair")
        || text == QLatin1String("psd?")
        || text == QLatin1String("control take") || allowed.match(text).hasMatch();
}

QString X6200PanelLink::redacted(const QString& text)
{
    // Logs keep the command word only: `auth` and `pair` carry a secret or a code.
    const qsizetype sp = text.indexOf(QLatin1Char(' '));
    return sp < 0 ? text.left(16) : text.left(std::min<qsizetype>(sp, 16)) + QStringLiteral(" …");
}

void X6200PanelLink::open(const QUrl& url)
{
    if (m_socket) { return; }
    m_closing = false;
    m_lost = false;
    m_socket = new QWebSocket(QString(), QWebSocketProtocol::VersionLatest, this);
    m_socket->setMaxAllowedIncomingMessageSize(kMaxIncomingMessageBytes);
    connect(m_socket, &QWebSocket::connected, this, [this] {
        send(QStringLiteral("screen 0"));
        send(QStringLiteral("panel 1"));
        m_pingTimer.start();
        touch();
    });
    connect(m_socket, &QWebSocket::textMessageReceived, this, &X6200PanelLink::onText);
    connect(m_socket, &QWebSocket::binaryMessageReceived, this, &X6200PanelLink::onBinary);
    connect(m_socket, &QWebSocket::pong, this, [this] { touch(); });
    connect(m_socket, &QWebSocket::disconnected, this, [this] {
        lose(tr("The X6200 Panel connection closed."));
    });
    connect(m_socket, &QWebSocket::errorOccurred, this, [this] {
        lose(tr("X6200 Panel connection error: %1").arg(m_socket->errorString()));
    });
    qCDebug(lcX6200Panel) << "opening" << url.toString();
    m_socket->open(url);
    m_livenessTimer.start();   // a connect that never completes is a lost link too
}

void X6200PanelLink::close()
{
    m_closing = true;
    m_pingTimer.stop();
    m_livenessTimer.stop();
    if (m_socket) { m_socket->close(); }
}

bool X6200PanelLink::request(const std::optional<QString>& text)
{
    if (!text || m_closing || !m_socket || !m_socket->isValid() || !isAllowedText(*text)) {
        if (text && !isAllowedText(*text)) {
            qWarning() << "X6200PanelLink: refusing to send" << redacted(*text) << "(not on the whitelist)";
        }
        return false;
    }
    m_socket->sendTextMessage(*text);
    return true;
}

void X6200PanelLink::pingNow()
{
    if (m_closing || !m_socket || !m_socket->isValid()) { return; }
    const quint64 seq = ++m_pingSeq;
    m_pingSentMs.insert(seq, QDateTime::currentMSecsSinceEpoch());
    // Only the last few are kept: a pong that never comes frees its place.
    while (m_pingSentMs.size() > 8) { m_pingSentMs.remove(*std::min_element(m_pingSentMs.keyBegin(), m_pingSentMs.keyEnd())); }
    send(QStringLiteral("ping %1").arg(seq));
}

void X6200PanelLink::send(const QString& text)
{
    if (!isAllowedText(text)) {
        qWarning() << "X6200PanelLink: refusing to send" << redacted(text) << "(not on the whitelist)";
        return;
    }
    if (m_socket && m_socket->isValid()) { m_socket->sendTextMessage(text); }
}

void X6200PanelLink::touch()
{
    if (!m_closing) { m_livenessTimer.start(); }
}

void X6200PanelLink::lose(const QString& reason)
{
    if (m_closing || m_lost) { return; }
    m_lost = true;
    m_pingTimer.stop();
    m_livenessTimer.stop();
    emit linkLost(reason);
}

void X6200PanelLink::onText(const QString& text)
{
    if (m_closing) { return; }
    touch();
    const PanelLine line = classifyPanelLine(text.toUtf8());
    switch (line.kind) {
    case PanelLineKind::Hello: emit hello(line.version, line.boot); break;
    case PanelLineKind::State: emit stateReceived(*line.state); break;
    case PanelLineKind::SMeter: emit sMeter(line.dbm); break;
    case PanelLineKind::TxMeters: emit txMeters(line.watts, line.swr, line.alc); break;
    case PanelLineKind::TxState: emit txState(line.tx); break;
    case PanelLineKind::Role:
    case PanelLineKind::Ctl:
    case PanelLineKind::Modes:
    case PanelLineKind::VolMax:
    case PanelLineKind::PwrMax:
    case PanelLineKind::Err:
    case PanelLineKind::Paired:
    case PanelLineKind::PairingShown: emit info(line); break;
    case PanelLineKind::Pong: {
        const auto it = m_pingSentMs.constFind(line.pongSeq);
        if (line.pongSeq != 0 && it != m_pingSentMs.constEnd()) {
            const qint64 ms = QDateTime::currentMSecsSinceEpoch() - *it;
            m_pingSentMs.erase(it);
            emit roundTrip(static_cast<int>(std::clamp<qint64>(ms, 0, 600000)));
        }
        break;
    }
    case PanelLineKind::Other: break;
    }
}

void X6200PanelLink::onBinary(const QByteArray& frame)
{
    if (m_closing) { return; }
    touch();
    // 0xFFFC comes only from a modified firmware, as the answer to "psd?"; other marks
    // (0xFFFE, 0xFFFD) are not asked for and not parsed.
    if (frame.size() >= 2 && quint8(frame[0]) == 0xFC && quint8(frame[1]) == 0xFF) {
        if (const auto r = parseRawSpectrumFrame(frame)) { emit rawSpectrum(*r); }
        return;
    }
    if (const auto f = parseSpectrumFrame(frame)) { emit spectrum(*f); }
}

}  // namespace AetherSDR::xiegu

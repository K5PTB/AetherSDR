#include "core/backends/tci/TciClientLink.h"

#include <QLoggingCategory>
#include <QPointer>

#include <utility>

namespace AetherSDR::tci {

Q_LOGGING_CATEGORY(lcTciLink, "aether.backend.tci.link")

TciClientLink::TciClientLink(QObject* parent, std::unique_ptr<TciTransport> transport)
    : QObject(parent),
      m_transport(transport ? std::move(transport) : std::make_unique<TciWebSocketTransport>())
{
    m_ping.setInterval(kPingMs);
    connect(&m_ping, &QTimer::timeout, this, &TciClientLink::onPingTimer);
    TciTransport* const t = m_transport.get();
    connect(t, &TciTransport::opened, this, [this] {
        m_heard.start();
        m_ping.start();
        emit opened();
    });
    connect(t, &TciTransport::textReceived, this, &TciClientLink::onText);
    connect(t, &TciTransport::binaryReceived, this, &TciClientLink::onBinary);
    connect(t, &TciTransport::pong, this, [this] {
        if (!m_closing) { m_heard.start(); }
    });
    connect(t, &TciTransport::lost, this, [this](const QString& error) {
        lose(error.isEmpty() ? tr("The TCI server closed the connection.")
                             : tr("TCI connection error: %1").arg(error));
    });
}

TciClientLink::~TciClientLink()
{
    m_closing = true;
    m_transport->disconnect(this);
    m_transport->abort();
}

void TciClientLink::open(const QUrl& url)
{
    if (std::exchange(m_opening, true)) { return; }
    qCDebug(lcTciLink) << "opening" << url.toString();
    m_transport->open(url);
}

void TciClientLink::close()
{
    if (usable() && m_audioReceiver) { send(audioStopCommand(*m_audioReceiver)); }
    m_closing = true;
    m_ping.stop();
    m_transport->close();
}

bool TciClientLink::send(const QString& text)
{
    if (!isAllowedText(text)) {
        qCWarning(lcTciLink) << "refusing to send a text that is not on the whitelist:" << text.left(80);
        return false;
    }
    if (!usable()) { return false; }
    qCDebug(lcTciLink) << "send" << text;
    m_transport->sendText(text);
    return true;
}

bool TciClientLink::startAudio(int receiver)
{
    // The format first, so the first frame is already ours.
    for (const QString& text : audioFormatCommands()) {
        if (!send(text)) { return false; }
    }
    if (!send(audioStartCommand(receiver))) { return false; }
    m_audioReceiver = receiver;
    return true;
}

void TciClientLink::onPingTimer()
{
    if (m_heard.isValid() && m_heard.elapsed() > kSilentMs) {
        lose(tr("The TCI server stopped answering."));
        return;
    }
    if (usable()) { m_transport->ping(); }
}

void TciClientLink::onText(const QString& text)
{
    if (m_closing) { return; }
    m_heard.start();
    // A command can end the session (and this object's use) from within its handler.
    const QPointer<TciClientLink> alive(this);
    for (const Command& c : parseCommands(text)) {
        emit commandReceived(c);
        if (!alive || m_closing) { return; }
    }
}

void TciClientLink::onBinary(const QByteArray& frame)
{
    if (m_closing) { return; }
    m_heard.start();
    const auto audio = parseAudio(frame);
    if (audio && audio->type != kTypeRxAudio) { return; }
    // Played at the wrong rate it is an octave off, and there is no resampler here.
    if (!audio || audio->sampleRate != kSampleRateHz) {
        if (!m_formatWarned) {
            m_formatWarned = true;
            qCWarning(lcTciLink) << "audio in a format that was not asked for is dropped:" << frame.size()
                                 << "bytes," << (audio ? audio->sampleRate : 0) << "Hz";
        }
        return;
    }
    if (!audio->mono.empty()) { emit rxAudio(audio->receiver, audio->mono); }
}

void TciClientLink::lose(const QString& reason)
{
    if (m_closing || m_lost) { return; }
    m_lost = true;
    m_ping.stop();
    emit linkLost(reason);
}

}  // namespace AetherSDR::tci

#pragma once

#include <QString>
#include <QUrl>

#include <optional>

namespace AetherSDR {

// A TCI server as an operator types it: "host", "host:port", "[v6]:port", or the
// ws:// address other TCI programs show. Without a port, ExpertSDR3's 50001.
struct TciServerAddress {
    static constexpr quint16 kDefaultPort = 50001;
    QString host;
    quint16 port = kDefaultPort;

    static std::optional<TciServerAddress> parse(const QString& typed)
    {
        QString text = typed.trimmed();
        if (text.isEmpty() || text.contains(QLatin1Char('@'))) { return std::nullopt; }
        if (!text.contains(QLatin1String("://"))) { text.prepend(QLatin1String("ws://")); }
        const QUrl url(text, QUrl::StrictMode);
        const int port = url.port(kDefaultPort);
        if (!url.isValid() || url.scheme() != QLatin1String("ws") || url.host().isEmpty() || port <= 0) {
            return std::nullopt;
        }
        return TciServerAddress{url.host(), static_cast<quint16>(port)};
    }
};

}  // namespace AetherSDR

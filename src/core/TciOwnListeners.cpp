#include "core/TciOwnListeners.h"

#include <QList>
#include <QMutex>
#include <QMutexLocker>
#include <QNetworkInterface>

namespace AetherSDR::TciOwnListeners {

namespace {
QMutex& mutex()
{
    static QMutex m;
    return m;
}
QList<quint16>& ports()
{
    static QList<quint16> p;
    return p;
}
}  // namespace

void add(quint16 port)
{
    const QMutexLocker lock(&mutex());
    if (port != 0) { ports().append(port); }
}

void remove(quint16 port)
{
    const QMutexLocker lock(&mutex());
    ports().removeOne(port);
}

bool contains(const QHostAddress& address, quint16 port)
{
    {
        const QMutexLocker lock(&mutex());
        if (!ports().contains(port)) { return false; }
    }
    if (address.isLoopback()) { return true; }
    for (const QHostAddress& own : QNetworkInterface::allAddresses()) {
        // Tolerant: a dual-stack socket reports ::ffff:192.0.2.1.
        if (own.isEqual(address, QHostAddress::TolerantConversion)) { return true; }
    }
    return false;
}

}  // namespace AetherSDR::TciOwnListeners

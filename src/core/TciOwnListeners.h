#pragma once

#include <QHostAddress>
#include <QtGlobal>

// The ports on which this process's own TCI servers listen, so that the TCI client does not
// take AetherSDR for a radio: both start from port 50001. Any thread.
namespace AetherSDR::TciOwnListeners {

void add(quint16 port);
void remove(quint16 port);

// `address`: where a connected socket's peer is. TciServer listens on every interface, so
// each of this computer's addresses is it.
[[nodiscard]] bool contains(const QHostAddress& address, quint16 port);

}  // namespace AetherSDR::TciOwnListeners

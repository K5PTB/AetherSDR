// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxEncoder.h"

#include "Ft4Encode.h"
#include "Ft8Pack77.h"

#include <QCoreApplication>

#include <algorithm>

namespace AetherSDR {

namespace {

constexpr int kMaxMessageChars = 37;   // genft8's and genft4's message buffer

QString tr(const char* text) { return QCoreApplication::translate("Ft8TxEncoder", text); }

Ft8TxEncoding refuse(const QString& why)
{
    Ft8TxEncoding e;
    e.error = why;
    return e;
}

} // namespace

QString Ft8TxEncoder::normalize(const QString& message)
{
    return message.toUpper().simplified();
}

Ft8TxEncoding Ft8TxEncoder::encode(Ft8Mode mode, const QString& message)
{
    const QString text = normalize(message);
    if (text.isEmpty()) return refuse(tr("The message is empty"));
    if (text.size() > kMaxMessageChars) return refuse(tr("The message is too long"));
    if (std::any_of(text.begin(), text.end(), [](QChar c) { return c.unicode() < 0x20 || c.unicode() > 0x7e; })) {
        return refuse(tr("The message has characters that can't be sent"));
    }

    const Ft8Pack77Result packed = ft8Pack77(text.toStdString());
    if (packed.undefined || !packed.ok) return refuse(tr("\"%1\" can't be sent").arg(text));
    const QString received = normalize(QString::fromStdString(packed.echo));
    if (received != text) return refuse(tr("\"%1\" can't be sent as written: it would be received as \"%2\"").arg(text, received));

    Ft8TxEncoding e;
    e.ok = true;
    e.tones = mode == Ft8Mode::Ft4 ? ft4Tones(packed.bits) : packed.tones;
    e.message = text;
    e.i3 = packed.i3;
    e.n3 = packed.i3 == 0 ? packed.n3 : -1;
    e.typeName = QString::fromStdString(ft8Pack77TypeName(packed.i3, packed.n3));
    return e;
}

} // namespace AetherSDR

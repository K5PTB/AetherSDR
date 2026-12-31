// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: a decoder program that speaks WSJT-X 3.3's wsjt-codec protocol (doc/codec/interface.md in WSJT-X):
// a header and frames on its standard input, JSON lines on its standard output. WSJT-X's own wsjt-codec does, and
// so can another decoder; what a program can do is read from its `ready` line.

#include "Ft8Mode.h"

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QStringList>

namespace AetherSDR {

struct Ft8CodecInfo {
    QString name;                 // "wsjt-codec", or what another decoder calls itself; empty: not a codec
    QString release;              // wsjt-codec's "3.3.0-beta14"; empty when it says none
    QStringList modes;
    bool streams = false;         // takes live audio as it comes, with early passes and every control message;
                                  // otherwise it is handed one whole slot at a time
    bool multithread = false;     // has WSJT-X's multithreaded FT8 decoder

    bool valid() const { return !name.isEmpty(); }
    bool decodes(Ft8Mode mode) const { return modes.contains(Ft8ModeInfo::name(mode)); }
    QString text() const { return release.isEmpty() ? name : name + QLatin1Char(' ') + release; }

    // From the `ready` line. wsjt-codec doesn't name itself. Another decoder does, in "decoder", and takes whole
    // slots unless it says "live_audio":true.
    static Ft8CodecInfo fromReady(const QJsonObject& ready);
    // Runs the program briefly (tens of ms, 3 s at most) and reads its `ready` line. Kept until the file changes.
    static Ft8CodecInfo detect(const QString& program);
    // The answer kept from an earlier detect(); never runs anything.
    static Ft8CodecInfo known(const QString& program);
};

// jt9 is told from every other decoder by its name; only the others are asked what they are.
bool ft8IsJt9(const QString& program);

namespace Ft8CodecFrame {
QByteArray header();                              // int16, one channel, 12 kHz
QByteArray audio(const qint16* samples, int count);
QByteArray control(const QJsonObject& message);
} // namespace Ft8CodecFrame

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: a message to its channel tones, or a refusal.
//
// The packing is Ft8Pack77 (WSJT-X's pack77), the tones are ft8Tones and ft4Tones. What is added here is the rule
// that a message goes out as written or not at all: it is refused when what a receiver would read differs from the
// request (a free text cut at 13 characters, "/QRP" dropped, a word that can't be packed).
//
// Pure of radio and audio; about 20 us a message.

#include "Ft8Mode.h"

#include <QString>

#include <vector>

namespace AetherSDR {

struct Ft8TxEncoding {
    bool ok = false;
    std::vector<int> tones;   // 79 (FT8) or 103 (FT4)
    QString message;          // as sent: upper case, single spaces
    int i3 = -1;              // message type
    int n3 = -1;              // subtype; -1 unless i3 is 0
    QString typeName;         // "Standard msg", "Free text", ...
    QString error;            // set when !ok, for the operator
};

class Ft8TxEncoder {
public:
    static Ft8TxEncoding encode(Ft8Mode mode, const QString& message);

    // Upper case, runs of whitespace as one space, trimmed.
    static QString normalize(const QString& message);
};

} // namespace AetherSDR

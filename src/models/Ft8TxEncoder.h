#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: message to channel tones, by
// running WSJT-X's own ft8code / ft4code (the same folder as the jt9 in use),
// as the decoder does with jt9. The tools pack the message, add the CRC and
// the LDPC parity and print the tones; this class runs one and parses it.
//
// Why not ft8_lib: tools/ft8-agent's vendored ft8_lib has its encoder removed
// ON PURPOSE (its PROVENANCE.md: no transmit code path in that tree).
//
// A message is REFUSED (ok == false, error set, no tones) when the tool is
// missing or fails or times out (5 s), its output cannot be parsed, the tone
// count is wrong, or the tool's "Decoded" text differs from the request after
// WSJT-X's normalisation (upper case, single spaces). Packing that changes a
// message (a free text cut at 13 characters, "/QRP" dropped, an unpackable
// word) therefore never reaches the air.
//
// Tones: FT8 79. FT4 103: ft4code prints 105 channel symbols with an "R"
// ramp symbol at each end; gen_ft4wave takes the 103 between them and ramps
// the first and last symbol itself (see Ft8TxWaveform.h), so the R symbols are
// checked to be 0 and dropped.
//
// Pure of radio and audio. The parser takes captured text so it can be tested
// without the tools.

#include <QString>

#include <vector>

namespace AetherSDR {

struct Ft8TxEncoding {
    bool ok = false;
    std::vector<int> tones;   // 79 (FT8) or 103 (FT4)
    QString message;          // normalised (what WSJT-X would transmit and decode)
    int i3 = -1;              // message type
    int n3 = -1;              // subtype, -1 when the tool prints none (i3 1 and 2)
    QString typeName;         // "Standard msg", "Free text", ...
    QString error;            // set when !ok, shown to the operator
};

class Ft8TxEncoder {
public:
    // mode "FT8" or "FT4"; toolDir holds ft8code / ft4code.
    static Ft8TxEncoding encode(const QString& mode, const QString& message,
                                const QString& toolDir);

    // The part of encode() after the tool has run: parse its stdout and apply
    // the refusal checks against the requested message.
    static Ft8TxEncoding parseToolOutput(const QString& mode, const QString& requested,
                                         const QString& output);

    // Upper case, runs of whitespace collapsed to one space, trimmed.
    static QString normalise(const QString& message);
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: message to channel tones, by
// running WSJT-X's own ft8code (the same folder as the jt9 in use), as the
// decoder does with jt9. ft8code packs the message (pack77, the same for FT8
// and FT4), adds the CRC and the LDPC parity and prints the FT8 tones; this
// class runs it and parses it. FT4 takes ft8code's 77 source bits and Ft4Encode
// (our port of genft4) makes the tones, because a stock WSJT-X install ships
// ft8code but not ft4code.
//
// Why not ft8_lib: tools/ft8-agent's vendored ft8_lib has its encoder removed
// ON PURPOSE (its PROVENANCE.md: no transmit code path in that tree).
//
// A message is REFUSED (ok == false, error set, no tones) when ft8code is
// missing or fails or times out (5 s), its output cannot be parsed, the tone
// or bit count is wrong, the 77 bits disagree with the printed message type, or
// ft8code's "Decoded" text differs from the request after
// WSJT-X's normalization (upper case, single spaces). Packing that changes a
// message (a free text cut at 13 characters, "/QRP" dropped, an unpackable
// word) therefore never reaches the air.
//
// Tones: FT8 79. FT4 103 (Ft4Encode): the sync and data symbols; the two ramp
// symbols ft4code would add are handled by gen_ft4wave (see Ft8TxWaveform.h).
//
// Backends (item 19, a PROTOTYPE for comparing, setting transmit.encoder): "ft8code" (the default and the
// reference), "internal" (Ft8Pack77: an in-process port of packjt77's pack77 and genft8, no process), and
// "both" (encode both ways and refuse, with a Warning in aether.ft8ft4, when the bits, tones, type or echo differ).
// "internal" also refuses a message whose ft8code answer would depend on an unset Fortran variable
// (Ft8Pack77Result::undefined).
//
// Pure of radio and audio. The parser takes captured text so it can be tested
// without the tools.

#include <QString>

#include <vector>

namespace AetherSDR {

struct Ft8TxEncoding {
    bool ok = false;
    std::vector<int> tones;   // 79 (FT8) or 103 (FT4)
    std::vector<int> bits;    // the 77 source bits; empty when the tool printed none (an old capture)
    QString message;          // normalized (what WSJT-X would transmit and decode)
    int i3 = -1;              // message type
    int n3 = -1;              // subtype, -1 when the tool prints none (i3 1 and 2)
    QString typeName;         // "Standard msg", "Free text", ...
    QString error;            // set when !ok, shown to the operator
    // A Fox over (item 15, the message was "m1|m2|..."): the tones of each signal, and foxgen's waveform at 24 kHz
    // for the Tx offset it was made for. Empty for every other message.
    std::vector<std::vector<int>> foxTones;
    std::vector<float> foxWave;
    int foxFreq = 0;
};

enum class Ft8EncoderBackend { Ft8code, Internal, Both };

class Ft8TxEncoder {
public:
    // mode "FT8" or "FT4"; toolDir holds ft8code (unused by the Internal backend).
    static Ft8TxEncoding encode(const QString& mode, const QString& message,
                                const QString& toolDir,
                                Ft8EncoderBackend backend = Ft8EncoderBackend::Ft8code);

    // The in-process backend alone: Ft8Pack77 makes the bits, the echo and the FT8 tones; Ft4Encode the FT4 tones.
    static Ft8TxEncoding encodeInternal(const QString& mode, const QString& message);

    // What differs between two successful encodings (bits, tones, i3, n3, type name, echo); empty when
    // they agree. A missing bits vector on either side is not compared.
    static QString differences(const Ft8TxEncoding& a, const Ft8TxEncoding& b);

    // "ft8code", "internal" or "both" (transmit.encoder); anything else reads as ft8code.
    static Ft8EncoderBackend backendFromName(const QString& name);
    static QString backendName(Ft8EncoderBackend backend);

    // The part of encode() after ft8code has run: parse its stdout and apply
    // the refusal checks against the requested message. Both modes take
    // ft8code's output; FT4 builds its tones from the 77 bits it prints.
    static Ft8TxEncoding parseToolOutput(const QString& mode, const QString& requested,
                                         const QString& output);

    // Upper case, runs of whitespace collapsed to one space, trimmed.
    static QString normalize(const QString& message);

    // The tool's file name: "ft8code.exe" on Windows, "ft8code" elsewhere (WSJT-X installs it beside jt9).
    static QString toolFileName();
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: an in-process 77-bit message
// packer, a PROTOTYPE to compare with running ft8code (item 19). A port of the
// PACK side of WSJT-X 3.0.2's lib/77bit/packjt77.f90 (pack77 and the pack77_xx
// routines, pack28, the callsign hashes, packtext77) and of the UNPACK side
// needed for the "Decoded" echo that ft8code prints (unpack77, unpack28,
// unpacktext77), plus the tone part of lib/ft8/genft8.f90. Ft8TxEncoder can run
// it instead of ft8code, or beside it and refuse on any difference.
//
// ft8code is a fresh process per message, so its hash tables start empty. Each
// call here builds its own table, so the bits and the echo are those of one
// ft8code run. The ...var routines (packjt77.f90 from line 1737, the multithreaded
// decoder's copies) are not ported: their tables are always empty in ft8code.
//
// Pure: no Qt, no state, nothing here touches a radio or an audio device.

#include <string>
#include <vector>

namespace AetherSDR {

struct Ft8Pack77Result {
    int i3 = -1;                  // as pack77 leaves it
    int n3 = -1;                  // as pack77 leaves it (ft8code prints it only for i3 0)
    bool ok = false;              // unpack77 succeeded; false = genft8's "*** bad message ***"
    std::string c77;              // the 77 characters pack77 wrote ('*' where a field overflowed)
    std::string echo;             // msgsent: what unpack77 makes of the bits, trailing blanks cut
    std::vector<int> bits;        // 77 source bits, all zero when !ok (as genft8 leaves them)
    bool undefined = false;       // the Fortran read an unset variable or failed at run time: ft8code's answer is
                                  // whatever the stack held, so the result is not to be trusted or compared
    std::vector<int> tones;       // 79 tones, all zero when !ok (genft8 skips the encoding; ft8code prints zeros)
};

// fmtmsg + genft8's pack77/unpack77: message (at most 37 characters are used)
// to bits and echo.
Ft8Pack77Result ft8Pack77(const std::string& message);

// The 79 FT8 tones (genft8.f90, from get_ft8_tones_from_77bits) for 77 bits.
// Empty when bits is not 77 entries of 0/1.
std::vector<int> ft8Tones(const std::vector<int>& bits77);

// ft8code's type name for i3 (and n3 when i3 is 0): "Standard msg", "Free text", ...
std::string ft8Pack77TypeName(int i3, int n3);

} // namespace AetherSDR

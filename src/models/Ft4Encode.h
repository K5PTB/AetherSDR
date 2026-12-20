// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the FT4 channel tones from the
// 77 source-encoded message bits. A port of the tail of WSJT-X 3.0.2's
// lib/ft4/genft4.f90 (from label 2, entry get_ft4_tones_from_77bits), with
// lib/ft8/encode174_91.f90 (CRC-14 and the LDPC(174,91) parity). The message
// packing is the same pack77 as FT8, so ft8code supplies the 77 bits and
// Ft8TxEncoder checks them; WSJT-X's stock install has ft8code but no ft4code.
//
// Pure: no Qt, no state, nothing here touches a radio or an audio device.

#include <vector>

namespace AetherSDR {

constexpr int kFt4MessageBits = 77;

// The 174-bit codeword (77 bits + 14 CRC + 83 parity) for 77 message bits
// that have ALREADY been scrambled with the FT4 vector. Empty when bits is not
// 77 entries of 0/1.
std::vector<int> ft4Codeword(const std::vector<int>& scrambledBits);

// The 14 CRC bits, MSB first, over the 77 bits (lib/crc14.cpp, polynomial
// 0x2757, as encode174_91 feeds it: 77 bits, 3 zero bits, 16 zero bits).
std::vector<int> ft4Crc14Bits(const std::vector<int>& bits77);

// The 103 FT4 tones (0..3: 4 + 29 + 4 + 29 + 4 + 29 + 4, no ramp symbols) for
// the 77 source-encoded bits as pack77 produced them (unscrambled). Empty when
// bits is not 77 entries of 0/1.
std::vector<int> ft4Tones(const std::vector<int>& sourceBits);

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the IPFIX packets PSK Reporter's collector reads, laid out as
// WSJT-X v3.0.2 writes them (~/wsjtx/Network/PSKReporterIPFIX.cpp): a sender-information template
// (0x50e3) and a receiver-information options template (0x50e2) under enterprise number 30351, then
// one receiver record and the spot records, split so a UDP datagram stays inside 952 bytes.
// Pure: no sockets, no clock.

#include <QByteArray>
#include <QDateTime>
#include <QList>
#include <QString>

namespace AetherSDR::Ft8PskIpfix {

constexpr int kMaxUdpPayload = 1000 - 40 - 8;   // a 1000-byte IPv6 packet less its headers
constexpr int kMaxTcpPayload = 0xffff;

// The receiver: the station that heard the spots.
struct Receiver {
    QString callsign;
    QString locator;
    QString programInfo;   // the decoding software, e.g. "AetherSDR 26.12.2 FT8 (jt9)"
    QString antenna;
    QString rigInformation;
};

// One heard station.
struct Spot {
    QString callsign;
    QString locator;       // may be empty (a CQ without a grid)
    int snr = 0;           // dB, sent as one signed byte
    qint64 frequencyHz = 0;   // dial plus audio offset; five bytes on the wire
    QString mode;          // "FT8", "FT4"
    QDateTime time;        // UTC
};

struct Packet {
    QByteArray payload;
    int spotCount = 0;
};

// The two template sets (sender, then receiver), as sent when `includeDescriptors`.
QByteArray descriptorSets();

// The packets for `spots` (one packet with no spot records when `spots` is empty). Every packet
// carries the receiver record; only the first carries the templates. Each packet's sequence number
// is the count of spots in the packets before it, starting at `sequenceNumber`.
QList<Packet> buildPackets(const Receiver& receiver, const QList<Spot>& spots, bool includeDescriptors,
                           quint32 sequenceNumber, quint32 observationId, quint32 exportTime, int maxPayloadBytes);

} // namespace AetherSDR::Ft8PskIpfix

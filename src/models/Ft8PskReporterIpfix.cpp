// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8PskReporterIpfix.h"

namespace AetherSDR::Ft8PskIpfix {

namespace {

// PSK Reporter's enterprise-specific elements (PEN 30351); field ids are sent with the enterprise
// bit (0x8000) set.
constexpr quint32 kPen = 30351;
constexpr quint16 kSenderTemplate = 0x50e3;
constexpr quint16 kReceiverTemplate = 0x50e2;
constexpr quint16 kEnterprise = 0x8000;
constexpr quint16 kVariable = 0xffff;

// Field length limits (bytes of UTF-8).
constexpr int kCallLimit = 32;
constexpr int kLocatorLimit = 16;
constexpr int kModeLimit = 16;
constexpr int kProgramLimit = 80;
constexpr int kAntennaLimit = 128;
constexpr int kRigLimit = 128;

void be8(QByteArray& b, quint8 v) { b.append(char(v)); }
void be16(QByteArray& b, quint16 v) { b.append(char(v >> 8)); b.append(char(v & 0xff)); }
void be32(QByteArray& b, quint32 v) { be16(b, quint16(v >> 16)); be16(b, quint16(v & 0xffff)); }

// A length byte and the UTF-8, cut to `maxBytes` on a character boundary.
void lengthPrefixed(QByteArray& b, const QString& s, int maxBytes)
{
    QByteArray u = s.toUtf8();
    if (u.size() > maxBytes) {
        int n = maxBytes;
        while (n > 0 && (quint8(u[n]) & 0xc0) == 0x80) --n;
        u.truncate(n);
    }
    be8(b, quint8(u.size()));
    b.append(u);
}

// Zero-pads to a multiple of four and writes the length (padding included) at `lengthAt`.
void finish(QByteArray& b, int lengthAt = 2)
{
    b.append(QByteArray((4 - b.size() % 4) % 4, '\0'));
    b[lengthAt] = char(b.size() >> 8);
    b[lengthAt + 1] = char(b.size() & 0xff);
}

int padded(int n) { return n + (4 - n % 4) % 4; }

// One field specifier of a template: an enterprise element of fixed or variable length.
void field(QByteArray& b, quint16 id, quint16 length)
{
    be16(b, quint16(kEnterprise + id));
    be16(b, length);
    be32(b, kPen);
}

QByteArray receiverSet(const Receiver& r)
{
    QByteArray s;
    be16(s, kReceiverTemplate);
    be16(s, 0);
    lengthPrefixed(s, r.callsign, kCallLimit);
    lengthPrefixed(s, r.locator, kLocatorLimit);
    lengthPrefixed(s, r.programInfo, kProgramLimit);
    lengthPrefixed(s, r.antenna, kAntennaLimit);
    lengthPrefixed(s, r.rigInformation, kRigLimit);
    finish(s);
    return s;
}

QByteArray spotRecord(const Spot& spot)
{
    QByteArray r;
    lengthPrefixed(r, spot.callsign, kCallLimit);
    be8(r, quint8((spot.frequencyHz >> 32) & 0xff));   // frequency: five bytes
    be32(r, quint32(spot.frequencyHz & 0xffffffffu));
    be8(r, quint8(qint8(spot.snr)));
    lengthPrefixed(r, spot.mode, kModeLimit);
    lengthPrefixed(r, spot.locator, kLocatorLimit);
    be8(r, 1);   // informationSource: automatic
    be32(r, quint32(spot.time.toSecsSinceEpoch()));   // dateTimeSeconds
    return r;
}

QByteArray senderSet(const QList<QByteArray>& records)
{
    QByteArray s;
    be16(s, kSenderTemplate);
    be16(s, 0);
    for (const QByteArray& r : records) s.append(r);
    finish(s);
    return s;
}

QByteArray message(const QByteArray& sets, quint32 sequence, quint32 observation, quint32 exportTime)
{
    QByteArray m;
    be16(m, 10);   // IPFIX version
    be16(m, 0);
    be32(m, exportTime);
    be32(m, sequence);
    be32(m, observation);
    m.append(sets);
    finish(m);
    return m;
}

} // namespace

QByteArray descriptorSets()
{
    QByteArray out;
    {   // Sender information: callsign, frequency, SNR, mode, locator, source, time.
        QByteArray t;
        be16(t, 2);   // template set
        be16(t, 0);
        be16(t, kSenderTemplate);
        be16(t, 7);
        field(t, 1, kVariable);    // senderCallsign
        field(t, 5, 5);            // frequency
        field(t, 6, 1);            // sNR
        field(t, 10, kVariable);   // mode
        field(t, 3, kVariable);    // senderLocator
        field(t, 11, 1);           // informationSource
        be16(t, 150);              // dateTimeSeconds: a standard element, no enterprise
        be16(t, 4);
        finish(t);
        out.append(t);
    }
    {   // Receiver information: an options template scoped by the receiver's callsign.
        QByteArray t;
        be16(t, 3);   // options template set
        be16(t, 0);
        be16(t, kReceiverTemplate);
        be16(t, 5);   // field count
        be16(t, 1);   // scope field count
        field(t, 2, kVariable);    // receiverCallsign (the scope)
        field(t, 4, kVariable);    // receiverLocator
        field(t, 8, kVariable);    // decodingSoftware
        field(t, 9, kVariable);    // antennaInformation
        field(t, 13, kVariable);   // rigInformation
        finish(t);
        out.append(t);
    }
    return out;
}

QList<Packet> buildPackets(const Receiver& receiver, const QList<Spot>& spots, bool includeDescriptors,
                           quint32 sequenceNumber, quint32 observationId, quint32 exportTime, int maxPayloadBytes)
{
    QList<Packet> packets;
    const QByteArray receiverBytes = receiverSet(receiver);
    QByteArray base = includeDescriptors ? descriptorSets() + receiverBytes : receiverBytes;
    if (spots.isEmpty()) {
        packets.append({message(base, sequenceNumber, observationId, exportTime), 0});
        return packets;
    }

    constexpr int kHeaderBytes = 16;
    QList<QByteArray> records;
    int recordBytes = 0;
    for (const Spot& spot : spots) {
        const QByteArray record = spotRecord(spot);
        const int candidate = padded(kHeaderBytes + base.size() + padded(4 + recordBytes + record.size()));
        if (!records.isEmpty() && candidate > maxPayloadBytes) {
            packets.append({message(base + senderSet(records), sequenceNumber, observationId, exportTime),
                            int(records.size())});
            sequenceNumber += quint32(records.size());
            records.clear();
            recordBytes = 0;
            base = receiverBytes;   // the templates go in the first packet only
        }
        records.append(record);
        recordBytes += record.size();
    }
    packets.append({message(base + senderSet(records), sequenceNumber, observationId, exportTime),
                    int(records.size())});
    return packets;
}

} // namespace AetherSDR::Ft8PskIpfix

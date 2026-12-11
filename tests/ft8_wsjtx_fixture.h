#pragma once
// The synthetic WSJT-X.ini of the "Import from WSJT-X" tests (item 18): the committed text file
// (tests/data/ft8_wsjtx_import/WSJT-X.ini) plus the binary values, built here with QDataStream exactly as WSJT-X's
// operator<< writes them (models/FrequencyList.cpp:430-452 and :1436-1448, DecodeHighlightingModel.cpp:80-86,
// StationList.cpp:45-50, qt_helpers.hpp:64-70) and wrapped in a QVariant as QSettings does (QDataStream version
// Qt_4_0, a user type: quint32 127, the type name, then the payload). Never Paul's own file.

#include "models/Ft8FrequencyList.h"

#include <QBrush>
#include <QByteArray>
#include <QColor>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QList>
#include <QString>
#include <QTemporaryDir>
#include <QTimeZone>

namespace Ft8WsjtxFixture {

using AetherSDR::Ft8FrequencyItem;
using AetherSDR::Ft8FrequencyList;

// QSettings' ini escaping of a binary value: every byte as \xHH, so nothing is ambiguous.
inline QByteArray iniVariant(const QByteArray& bytes)
{
    QByteArray out = "@Variant(";
    for (unsigned char b : bytes) out += QByteArray("\\x") + QByteArray::number(b, 16).rightJustified(2, '0');
    return out + ")";
}

inline QByteArray variantBytes(const char* typeName, const QByteArray& payload)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    // QVariant::UserType (127: the stream's own number for a user type, QVariant::save), then the type name as
    // `const char*`. No null flag: QVariant::save writes it only from stream version Qt_4_2, and QSettings streams at Qt_4_0.
    s << quint32(127) << typeName;
    s.writeRawData(payload.constData(), int(payload.size()));
    return out;
}

inline QByteArray modeKey(const QString& mode)
{
    return mode == QLatin1String("All") ? QByteArray("ALL") : mode.toLatin1();
}

inline const char* regionKey(int region)
{
    static const char* keys[] = {"ALL", "R1", "R2", "R3"};
    return keys[region];
}

inline QByteArray enumPayload(const char* key)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << key;
    return out;
}

inline QByteArray frequencyPayload(const QList<Ft8FrequencyItem>& list, bool v101)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << quint32(list.size());
    for (const Ft8FrequencyItem& i : list) {
        s << quint64(i.hz) << modeKey(i.mode).constData() << regionKey(i.region);
        if (v101) s << i.start << i.end << i.description << i.source << i.preferred;
    }
    return out;
}

// WSJT-X's own default list, with the first FT8 14.074 row dropped and two rows added: an FT8 one with a start and
// an end, and an FT4 one.
inline QList<Ft8FrequencyItem> editedFrequencies(Ft8FrequencyItem* added1 = nullptr, Ft8FrequencyItem* added2 = nullptr,
                                                 Ft8FrequencyItem* dropped = nullptr)
{
    QList<Ft8FrequencyItem> list;
    bool gone = false;
    for (const Ft8FrequencyItem& i : Ft8FrequencyList::defaults()) {
        if (!gone && i.mode == QLatin1String("FT8") && i.hz == 14074000) {
            gone = true;
            if (dropped) *dropped = i;
            continue;
        }
        list.append(i);
    }
    Ft8FrequencyItem a;
    a.hz = 14080000;
    a.mode = QStringLiteral("FT8");
    a.region = 2;
    a.description = QStringLiteral("fixture row");
    a.source = QStringLiteral("test");
    a.start = QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5), QTimeZone::UTC);
    a.end = QDateTime(QDate(2026, 12, 31), QTime(23, 59, 59), QTimeZone::UTC);
    a.preferred = true;
    Ft8FrequencyItem b;
    b.hz = 7090000;
    b.mode = QStringLiteral("FT4");
    b.region = 0;
    b.description = QStringLiteral("fixture FT4");
    list.append(a);
    list.append(b);
    if (added1) *added1 = a;
    if (added2) *added2 = b;
    return list;
}

struct Highlight {
    const char* type;
    bool enabled;
    QColor fg, bg;   // invalid: no brush set
};

// DecodeHighlightingModel.cpp:34-50 ("Default 1") with changes: CQ first, MyCall in the two-colour style of "Default 2",
// Continent off, LotW with no colour at all.
inline QList<Highlight> editedHighlights()
{
    return {
        {"CQ", true, QColor(0x12, 0x34, 0x56), QColor()},
        {"MyCall", true, QColor(0xaa, 0x00, 0x00), QColor(0x00, 0xff, 0xff)},
        {"Continent", false, QColor(), QColor(0xff, 0x00, 0x63)},
        {"ContinentBand", true, QColor(), QColor(0xff, 0x99, 0xc2)},
        {"CQZone", true, QColor(), QColor(0xff, 0xbf, 0x00)},
        {"CQZoneBand", true, QColor(), QColor(0xff, 0xe4, 0x99)},
        {"ITUZone", false, QColor(), QColor(0xa6, 0xff, 0x00)},
        {"ITUZoneBand", false, QColor(), QColor(0xdd, 0xff, 0x99)},
        {"DXCC", true, QColor(), QColor(0xff, 0x00, 0xff)},
        {"DXCCBand", true, QColor(), QColor(0xff, 0xaa, 0xff)},
        {"Grid", false, QColor(), QColor(0xff, 0x80, 0x00)},
        {"GridBand", false, QColor(), QColor(0xff, 0xcc, 0x99)},
        {"Call", false, QColor(), QColor(0x00, 0xff, 0xff)},
        {"CallBand", false, QColor(), QColor(0x99, 0xff, 0xff)},
        {"LotW", true, QColor(), QColor()},
        {"Tx", true, QColor(), QColor(Qt::yellow)},
    };
}

inline QByteArray highlightPayload(const QList<Highlight>& list)
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << quint32(list.size());
    for (const Highlight& h : list)
        s << h.type << h.enabled << (h.fg.isValid() ? QBrush(h.fg) : QBrush()) << (h.bg.isValid() ? QBrush(h.bg) : QBrush());
    return out;
}

inline QByteArray stationPayload()
{
    QByteArray out;
    QDataStream s(&out, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << quint32(2);
    s << QStringLiteral("20m") << qint64(0) << QStringLiteral("Fixture dipole");
    s << QStringLiteral("2m") << qint64(116000000) << QStringLiteral("Fixture transverter");
    return out;
}

// The committed file and the binary values, in a new file under `dir`. Returns its path.
inline QString writeIni(const QTemporaryDir& dir, const QString& fixture)
{
    const QString path = dir.filePath(QStringLiteral("WSJT-X.ini"));
    QFile in(fixture);
    QFile out(path);
    if (!in.open(QIODevice::ReadOnly) || !out.open(QIODevice::WriteOnly)) return QString();
    out.write(in.readAll());
    auto line = [&](const QByteArray& key, const QByteArray& value) { out.write(key + "=" + value + "\n"); };
    out.write("\n[Configuration]\n");
    line("Region", iniVariant(variantBytes("IARURegions::Region", enumPayload("R2"))));
    line("FrequenciesForRegionModes_v2",
         iniVariant(variantBytes("FrequencyList_v2_101::FrequencyItems", frequencyPayload(editedFrequencies(), true))));
    line("DecodeHighlighting",
         iniVariant(variantBytes("DecodeHighlightingModel::HighlightItems", highlightPayload(editedHighlights()))));
    line("stations", iniVariant(variantBytes("StationList::Stations", stationPayload())));
    // The second configuration: the older frequency list (frequency, mode, region), and a highlight list cut short.
    out.write("\n[MultiSettings]\n");
    QList<Ft8FrequencyItem> older = editedFrequencies();
    line("Second\\Configuration\\FrequenciesForRegionModes",
         iniVariant(variantBytes("FrequencyList_v2::FrequencyItems", frequencyPayload(older, false))));
    QByteArray cut = highlightPayload(editedHighlights());
    cut.truncate(cut.size() / 2);
    line("Second\\Configuration\\DecodeHighlighting",
         iniVariant(variantBytes("DecodeHighlightingModel::HighlightItems", cut)));
    return path;
}

} // namespace Ft8WsjtxFixture

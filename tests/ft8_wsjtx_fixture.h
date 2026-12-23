#pragma once
// A made-up WSJT-X.ini for the tests of "Import from WSJT-X". Its binary values are written the way WSJT-X's own
// operator<< does (models/FrequencyList.cpp, DecodeHighlightingModel.cpp, StationList.cpp, qt_helpers.hpp), in a
// QVariant as QSettings stores it: stream version Qt_4_0, 127 for "a type by name", the name, the value.

#include "models/Ft8FrequencyList.h"

#include <QBrush>
#include <QByteArray>
#include <QColor>
#include <QDataStream>
#include <QDateTime>
#include <QFile>
#include <QLinearGradient>
#include <QString>
#include <QTimeZone>

#include <functional>

namespace Ft8WsjtxFixture {

// A line of the file: key=@Variant(...), every byte escaped.
inline QByteArray line(const char* key, const char* type, const std::function<void(QDataStream&)>& value, int cut = 0)
{
    QByteArray bytes;
    QDataStream s(&bytes, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << quint32(127) << type;
    value(s);
    bytes.chop(cut);
    QByteArray out = QByteArray(key) + "=\"@Variant(";
    for (const char c : std::as_const(bytes)) out += "\\x" + QByteArray::number(uchar(c), 16);
    return out + ")\"\n";
}

inline QByteArray frequencies(const char* key, bool older, const QList<AetherSDR::Ft8FrequencyItem>& list)
{
    return line(key, older ? "FrequencyList_v2::FrequencyItems" : "FrequencyList_v2_101::FrequencyItems", [&](QDataStream& s) {
        static const char* const regions[] = {"ALL", "R1", "R2", "R3"};
        s << quint32(list.size());
        for (const AetherSDR::Ft8FrequencyItem& i : list) {
            const QByteArray mode = i.mode == QLatin1String("All") ? QByteArray("ALL") : i.mode.toLatin1();
            s << quint64(i.hz) << mode.constData() << regions[i.region];
            if (!older) s << i.start << i.end << i.description << i.source << i.preferred;
        }
    });
}

struct Highlight {
    const char* type;
    bool on;
    QBrush foreground;
    QBrush background;
};

inline QByteArray highlights(const QList<Highlight>& list, int cut = 0)
{
    return line("DecodeHighlighting", "DecodeHighlightingModel::HighlightItems", [&](QDataStream& s) {
        s << quint32(list.size());
        for (const Highlight& h : list) s << h.type << h.on << h.foreground << h.background;
    }, cut);
}

inline QBrush color(const char* name) { return QBrush(QColor(QLatin1String(name))); }

inline const QList<Highlight>& standardHighlights()
{
    static const QList<Highlight> list = {
        {"MyCall", true, {}, color("#ff6666")}, {"Continent", true, {}, color("#ff0063")}, {"ContinentBand", true, {}, color("#ff99c2")},
        {"CQZone", true, {}, color("#ffbf00")}, {"CQZoneBand", true, {}, color("#ffe499")}, {"ITUZone", false, {}, color("#a6ff00")},
        {"ITUZoneBand", false, {}, color("#ddff99")}, {"DXCC", true, {}, color("#ff00ff")}, {"DXCCBand", true, {}, color("#ffaaff")},
        {"Grid", false, {}, color("#ff8000")}, {"GridBand", false, {}, color("#ffcc99")}, {"Call", false, {}, color("#00ffff")},
        {"CallBand", false, {}, color("#99ffff")}, {"LotW", false, color("#990000"), {}}, {"CQ", true, {}, color("#66ff66")},
        {"Tx", true, {}, color("#ffff00")}};
    return list;
}

// WSJT-X's list without 14.074 FT8, and with 14.080 FT8 and 7.090 FT4.
inline QList<AetherSDR::Ft8FrequencyItem> editedFrequencies()
{
    QList<AetherSDR::Ft8FrequencyItem> list = AetherSDR::Ft8FrequencyList::defaults();
    list.removeIf([](const auto& i) { return i.hz == 14074000 && i.mode == QLatin1String("FT8"); });
    list.append({14080000, QStringLiteral("FT8"), 2, QStringLiteral("test row"), QStringLiteral("a source"),
                 QDateTime(QDate(2026, 1, 2), QTime(3, 4, 5), QTimeZone::UTC), QDateTime(QDate(2026, 12, 31), QTime(23, 59, 59), QTimeZone::UTC), true});
    list.append({7090000, QStringLiteral("FT4"), 0, QString(), QString(), QDateTime(), QDateTime(), false});
    return list;
}

inline QByteArray hash(const char* key, const QVariantHash& value)
{
    QByteArray bytes;
    QDataStream s(&bytes, QIODevice::WriteOnly);
    s.setVersion(QDataStream::Qt_4_0);
    s << QVariant(value);
    QByteArray out = QByteArray(key) + "=\"@Variant(";
    for (const char c : std::as_const(bytes)) out += "\\x" + QByteArray::number(uchar(c), 16);
    return out + ")\"\n";
}

// Two configurations: "Home", the current one, and "Field".
inline QByteArray contents()
{
    QByteArray f = R"([Configuration]
MyCall=K5TST
MyGrid=EM13aa
AutoGrid=true
TxWatchdog=10
TxDelay=0.3
AutoLog=true
UDPServer=224.0.0.1
UDPServerPort=2237
UDPInterface=en7, en8
AcceptUDPRequests=true
CloudLog=true
CloudLogApiUrl=https://log.example.invalid/
CloudLogApiKey=FAKE-KEY-0000
EQSLPasswd=FAKE-PASSWORD
Macros=73 TNX, GL ES 73
Blacklist1=K1ZZZ
Blacklist3=W2YYY
HighlightOrange=true
HighlightOrangeCallsigns="K1FOO, W2BAR"
HighlightBlueCallsigns=W2BAR EM12
alert_DXCC=true
alert_CQ=false
DecodedTextFont="Courier New,12,-1,5,50,0,0,0,1,0"
SpecialOpActivity=true
SelectedActivity=7
SuperFox=true
MonitorOFF=true
Rig=A radio
CATSerialPort=/dev/example
PTTMethod=CAT
SoundInName=A sound card
window\geometry=@ByteArray(x)
SaveDir=/example/save
VHFUHF=true
)";
    f += line("Region", "IARURegions::Region", [](QDataStream& s) { s << "R2"; });
    f += frequencies("FrequenciesForRegionModes_v2", false, editedFrequencies());
    f += highlights({{"CQ", true, color("#123456"), {}}, {"MyCall", false, color("#aa0000"), color("#00FFFF")}, {"LotW", true, {}, {}}});
    f += line("stations", "StationList::Stations", [](QDataStream& s) {
        s << quint32(2) << QStringLiteral("20m") << qint64(0) << QStringLiteral("A dipole")
          << QStringLiteral("2m") << qint64(116000000) << QStringLiteral("A yagi");
    });
    f += R"(
[Common]
Mode=FT4
NDepth=1
FT8Sensitivity=9
RxFreq=abc
TxFreq=1700
SaveNone=false
SaveAll=true
actionDontSplitALLTXT=false
splitAllTxtMonthly=true
HideEU=true
HideAN=false
HighlightB4=true
JT65AP=true
DialFreq=@Variant(\0\0\0\x85\0\0\0\0\0\xd6\xbe\xa0)
)";
    f += hash("pwrBandTxMemory", {{QStringLiteral("20m"), 60}, {QStringLiteral("40m"), 75}});
    f += R"(
[MainWindow]
TxFirst=true
RespondCQ=2
FoxNslots=4

[WideGraph]
StartFreq=200
WaterfallPalette=Linrad

[MultiSettings]
CurrentName=Home
Field\Configuration\MyCall=K1ABC
Field\Configuration\TxWatchdog=3
Field\Configuration\SpecialOpActivity=true
Field\Configuration\SelectedActivity=9
Field\Common\Mode=Q65
)";
    f += "Field\\Configuration\\" + highlights(standardHighlights(), 3);
    f += "Field\\Configuration\\" + frequencies("FrequenciesForRegionModes", true, editedFrequencies());
    return f;
}

inline QString write(const QString& path, const QByteArray& text)
{
    QFile f(path);
    return f.open(QIODevice::WriteOnly) && f.write(text) == text.size() ? path : QString();
}

} // namespace Ft8WsjtxFixture

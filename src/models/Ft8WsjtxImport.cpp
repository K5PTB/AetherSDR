// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8WsjtxImport.h"

#include "models/Ft8FrequencyList.h"
#include "models/Ft8Alerts.h"

#include <QBrush>
#include <QByteArray>
#include <QColor>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIODevice>
#include <QMetaType>
#include <QPair>
#include <QSettings>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <mutex>
#include <tuple>

namespace AetherSDR {

namespace wsjtx_import_detail {

// A QVariant of one of WSJT-X's own types, as QSettings finds it in the ini file ("@Variant(...)"): the bytes after
// the type name. WSJT-X's types are not registered here: the names below are aliases of this one, so QSettings
// hands the payload over untouched and the layouts are read by hand.
struct Blob {
    QByteArray bytes;
};

QDataStream& operator>>(QDataStream& s, Blob& b)
{
    b.bytes = s.device() ? s.device()->readAll() : QByteArray();
    return s;
}

QDataStream& operator<<(QDataStream& s, const Blob& b)
{
    s.writeRawData(b.bytes.constData(), int(b.bytes.size()));
    return s;
}

} // namespace wsjtx_import_detail

namespace {

using wsjtx_import_detail::Blob;
using Item = Ft8WsjtxImport::Item;
using Secret = Ft8WsjtxImport::Secret;

QString tr(const char* text)
{
    return QCoreApplication::translate("Ft8WsjtxImport", text);
}

// The names WSJT-X's QVariants carry: the declared metatype names (Q_DECLARE_METATYPE in models/FrequencyList.hpp:180-235,
// StationList.hpp:106-107, DecodeHighlightingModel.hpp:78-79) and the names MetaDataRegistry.cpp:56-102 registers them under.
const char* const kWsjtxTypeNames[] = {
    "FrequencyList_v2_101::FrequencyItems", "FrequencyItems_v2_101", "QList<FrequencyList_v2_101::Item>",
    "FrequencyList_v2::FrequencyItems", "FrequencyItems_v2", "QList<FrequencyList_v2::Item>",
    "FrequencyList::FrequencyItems", "FrequencyItems", "QList<FrequencyList::Item>",
    "DecodeHighlightingModel::HighlightItems", "HighlightItems", "QList<DecodeHighlightingModel::HighlightInfo>",
    "StationList::Stations", "Stations", "QList<StationList::Station>",
    "IARURegions::Region",
    // Never imported (rig, CAT, PTT, audio, palettes, other modes), but named so Qt does not warn "unknown user type"
    // for each of them on every scan (Configuration.hpp, TransceiverFactory.hpp, WFPalette.hpp).
    "TransceiverFactory::DataBits", "TransceiverFactory::StopBits", "TransceiverFactory::Handshake",
    "TransceiverFactory::PTTMethod", "TransceiverFactory::SplitMode", "TransceiverFactory::TXAudioSource",
    "Configuration::DataMode", "Configuration::Type2MsgGen", "WFPalette::Colours",
};

void registerWireTypes()
{
    static std::once_flag once;
    std::call_once(once, [] {
        const QMetaType blob = QMetaType::fromType<Blob>();
        blob.id();   // registers the type itself first: an alias of an unregistered type is not found by QVariant::load
        for (const char* name : kWsjtxTypeNames) QMetaType::registerNormalizedTypedef(name, blob);
    });
}

bool blobOf(const QVariant& v, QByteArray* out)
{
    if (v.metaType() != QMetaType::fromType<Blob>()) return false;
    *out = v.value<Blob>().bytes;
    return true;
}

// ---- the QDataStream layouts ------------------------------------------------------------------

// ENUM_QDATASTREAM_OPS_IMPL (qt_helpers.hpp:64-90): an enumerator is written as its key, `os << const char*`: a
// quint32 length that counts the terminating NUL, then the bytes.
bool readEnumKey(QDataStream& s, QString* out)
{
    quint32 n = 0;
    s >> n;
    if (s.status() != QDataStream::Ok || n == 0 || n > 64) return false;
    QByteArray b(int(n), '\0');
    if (s.readRawData(b.data(), int(n)) != int(n)) return false;
    *out = QString::fromLatin1(b.constData());
    return true;
}

QString modeName(const QString& key)
{
    for (const QString& m : Ft8FrequencyList::modes())
        if (m.compare(key, Qt::CaseInsensitive) == 0) return m;
    return QStringLiteral("All");   // an unknown key reads as the first enumerator (qt_helpers.hpp:82-85)
}

// IARURegions::Region (models/IARURegions.hpp:39-44): ALL, R1, R2, R3.
bool regionOfKey(const QString& key, int* region)
{
    static const QStringList keys = {QStringLiteral("ALL"), QStringLiteral("R1"), QStringLiteral("R2"), QStringLiteral("R3")};
    const int i = int(keys.indexOf(key));
    if (i < 0) return false;
    *region = i;
    return true;
}

// The Region setting: one enumerator key.
bool parseRegion(const QByteArray& bytes, int* region)
{
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_4_0);   // QSettings' own (qsettings.cpp variantToString)
    QString key;
    return readEnumKey(s, &key) && regionOfKey(key, region);
}

// FrequencyList_v2_101::Item (models/FrequencyList.cpp:430-452): frequency (quint64), mode, region, start, end,
// description, source, preferred. FrequencyList_v2::Item (:1436-1448), the older key: frequency, mode, region.
bool parseFrequencies(const QByteArray& bytes, bool v101, QList<Ft8FrequencyItem>* out)
{
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_4_0);   // QSettings' own (qsettings.cpp variantToString)
    quint32 count = 0;
    s >> count;
    if (s.status() != QDataStream::Ok || count > 100000) return false;
    for (quint32 i = 0; i < count; ++i) {
        Ft8FrequencyItem item;
        quint64 hz = 0;
        QString modeKey, regionKey;
        s >> hz;
        if (!readEnumKey(s, &modeKey) || !readEnumKey(s, &regionKey)) return false;
        item.hz = qint64(hz);
        item.mode = modeName(modeKey);
        if (!regionOfKey(regionKey, &item.region)) item.region = 0;
        if (v101) {
            QDateTime start, end;
            s >> start >> end >> item.description >> item.source >> item.preferred;
            item.start = start.isValid() ? start.toUTC() : QDateTime();
            item.end = end.isValid() ? end.toUTC() : QDateTime();
        }
        if (s.status() != QDataStream::Ok) return false;
        out->append(item);
    }
    return true;
}

// StationList::Station (models/StationList.cpp:45-57): band, offset (qint64), antenna.
bool parseStations(const QByteArray& bytes, QList<Ft8StationItem>* out)
{
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_4_0);   // QSettings' own (qsettings.cpp variantToString)
    quint32 count = 0;
    s >> count;
    if (s.status() != QDataStream::Ok || count > 10000) return false;
    for (quint32 i = 0; i < count; ++i) {
        Ft8StationItem st;
        qint64 offset = 0;
        s >> st.band >> offset >> st.antenna;
        st.offsetHz = offset;
        if (s.status() != QDataStream::Ok) return false;
        out->append(st);
    }
    return true;
}

// DecodeHighlightingModel::HighlightInfo (models/DecodeHighlightingModel.cpp:80-94): the type's key, enabled,
// foreground and background (QBrush).
struct WsjtxHighlight {
    QString type;         // "CQ", "MyCall", ...
    bool enabled = false;
    bool hasFg = false, hasBg = false;
    QColor fg, bg;
};

bool parseHighlights(const QByteArray& bytes, QList<WsjtxHighlight>* out)
{
    QDataStream s(bytes);
    s.setVersion(QDataStream::Qt_4_0);   // QSettings' own (qsettings.cpp variantToString)
    quint32 count = 0;
    s >> count;
    if (s.status() != QDataStream::Ok || count > 1000) return false;
    for (quint32 i = 0; i < count; ++i) {
        WsjtxHighlight h;
        QBrush fg, bg;
        if (!readEnumKey(s, &h.type)) return false;
        s >> h.enabled >> fg >> bg;
        if (s.status() != QDataStream::Ok) return false;
        h.hasFg = fg.style() != Qt::NoBrush;
        h.hasBg = bg.style() != Qt::NoBrush;
        h.fg = fg.color();
        h.bg = bg.color();
        out->append(h);
    }
    return true;
}

// "Default 1" (models/DecodeHighlightingModel.cpp:34-50): type, enabled, foreground, background ("" = none).
struct DefaultHighlight {
    const char* type;
    bool enabled;
    const char* fg;
    const char* bg;
};
const DefaultHighlight kDefaultHighlights[] = {
    {"MyCall", true, "", "#ff6666"},        {"Continent", true, "", "#ff0063"},   {"ContinentBand", true, "", "#ff99c2"},
    {"CQZone", true, "", "#ffbf00"},        {"CQZoneBand", true, "", "#ffe499"},  {"ITUZone", false, "", "#a6ff00"},
    {"ITUZoneBand", false, "", "#ddff99"},  {"DXCC", true, "", "#ff00ff"},        {"DXCCBand", true, "", "#ffaaff"},
    {"Grid", false, "", "#ff8000"},         {"GridBand", false, "", "#ffcc99"},   {"Call", false, "", "#00ffff"},
    {"CallBand", false, "", "#99ffff"},     {"LotW", false, "#990000", ""},       {"CQ", true, "", "#66ff66"},
    {"Tx", true, "", "#ffff00"},
};

// WSJT-X's highlight type -> our rule key (Ft8ToolConfig::Highlight::ruleKeys()).
QString ruleKeyOf(const QString& type)
{
    static const QList<QPair<QString, QString>> map = {
        {QStringLiteral("CQ"), QStringLiteral("cq")},
        {QStringLiteral("MyCall"), QStringLiteral("myCall")},
        {QStringLiteral("Tx"), QStringLiteral("tx")},
        {QStringLiteral("DXCC"), QStringLiteral("dxcc")},
        {QStringLiteral("DXCCBand"), QStringLiteral("dxccBand")},
        {QStringLiteral("Grid"), QStringLiteral("grid")},
        {QStringLiteral("GridBand"), QStringLiteral("gridBand")},
        {QStringLiteral("Call"), QStringLiteral("call")},
        {QStringLiteral("CallBand"), QStringLiteral("callBand")},
        {QStringLiteral("Continent"), QStringLiteral("continent")},
        {QStringLiteral("ContinentBand"), QStringLiteral("continentBand")},
        {QStringLiteral("CQZone"), QStringLiteral("cqZone")},
        {QStringLiteral("CQZoneBand"), QStringLiteral("cqZoneBand")},
        {QStringLiteral("ITUZone"), QStringLiteral("ituZone")},
        {QStringLiteral("ITUZoneBand"), QStringLiteral("ituZoneBand")},
        {QStringLiteral("LotW"), QStringLiteral("lotw")},
    };
    for (const auto& p : map)
        if (p.first == type) return p.second;
    return QString();
}

bool sameHighlight(const WsjtxHighlight& h, const DefaultHighlight& d)
{
    const bool dFg = d.fg[0] != '\0', dBg = d.bg[0] != '\0';
    return h.type == QLatin1String(d.type) && h.enabled == d.enabled && h.hasFg == dFg && h.hasBg == dBg
        && (!dFg || h.fg == QColor(QLatin1String(d.fg))) && (!dBg || h.bg == QColor(QLatin1String(d.bg)));
}

// Our rules have ONE color: the WSJT-X background, or its foreground where there is no background
// (Ft8ToolConfig.h, Highlight; scheme2()).
QString highlightColor(const WsjtxHighlight& h, QString* from)
{
    if (h.hasBg) { *from = tr("background"); return h.bg.name(); }
    if (h.hasFg) { *from = tr("foreground"); return h.fg.name(); }
    *from = tr("none set");
    return QString();
}

// ---- the plain rows -----------------------------------------------------------------------------

enum class Kind { Bool, Int, Double, String };

struct Row {
    const char* path;       // "Group/Key" in the ini file
    Kind kind;
    QVariant def;           // WSJT-X's default, as its value() call gives it
    const char* page;       // our settings window's page
    const char* name;       // our setting's name
    const char* source;     // WSJT-X's file:line of the read and its default
    std::function<void(Ft8ToolConfig&, const QVariant&)> set;
    std::function<QVariant(const Ft8ToolConfig&)> get;
    QString labels;         // an int's names, "a|b|c", the first one for `base`
    int base;
};

#define SIMPLE(path, kind, def, page, name, source, T, field, labels, base)                        \
    Row{path, kind, def, page, name, source,                                                       \
        [](Ft8ToolConfig& c, const QVariant& v) { c.field = v.value<T>(); },                        \
        [](const Ft8ToolConfig& c) { return QVariant::fromValue<T>(c.field); }, labels, base}

const QList<Row>& rows()
{
    static const QList<Row> table = {
    SIMPLE("Configuration/MyCall", Kind::String, QVariant(QStringLiteral("")), "Station", "My Call", "Configuration.cpp:2349", QString, station.myCall, QString(), 0),
    SIMPLE("Configuration/MyGrid", Kind::String, QVariant(QStringLiteral("")), "Station", "My Grid", "Configuration.cpp:2350", QString, station.myGrid, QString(), 0),
    SIMPLE("Configuration/AutoGrid", Kind::Bool, QVariant(false), "Station", "AutoGrid", "Configuration.cpp:2507", bool, station.autoGrid, QString(), 0),
    SIMPLE("Common/NDepth", Kind::Int, QVariant(3), "Decoder", "Decode depth", "mainwindow.cpp:1904", int, decoder.depth, QStringLiteral("Fast|Normal|Deep"), 1),
    SIMPLE("Common/FT8AP", Kind::Bool, QVariant(false), "Decoder", "Enable AP", "mainwindow.cpp:1996", bool, decoder.enableAp, QString(), 0),
    SIMPLE("Common/RxFreq", Kind::Int, QVariant(1500), "Decoder", "Rx offset (Hz)", "mainwindow.cpp:1872", int, decoder.rxOffsetHz, QString(), 0),
    SIMPLE("Common/DisableClicksOnWaterfall", Kind::Bool, QVariant(false), "Decoder", "Disable clicks on waterfall", "mainwindow.cpp:1999", bool, decoder.disableWaterfallClicks, QString(), 0),
    SIMPLE("Common/reduceFalseDecodes", Kind::Bool, QVariant(false), "Decoder", "Reduce false decodes", "mainwindow.cpp:1828", bool, decoder.reduceFalseDecodes, QString(), 0),
    SIMPLE("Common/HideAPInfo", Kind::Bool, QVariant(false), "Decoder", "Hide AP information", "mainwindow.cpp:1829", bool, decoder.hideAp, QString(), 0),
    SIMPLE("Common/MultithreadedFT8decoder", Kind::Bool, QVariant(false), "Decoder", "Use multithreaded FT8 decoder", "mainwindow.cpp:1907", bool, decoder.multithread.enabled, QString(), 0),
    SIMPLE("Common/FT8threads", Kind::Int, QVariant(0), "Decoder", "Multithreaded decoder: threads (0 = Auto)", "mainwindow.cpp:1921", int, decoder.multithread.threads, QString(), 0),
    SIMPLE("Common/NFT8Cycles", Kind::Int, QVariant(3), "Decoder", "Multithreaded decoder: decoding cycles", "mainwindow.cpp:1911", int, decoder.multithread.cycles, QString(), 0),
    SIMPLE("Common/FT8Sensitivity", Kind::Int, QVariant(3), "Decoder", "Multithreaded decoder: sensitivity", "mainwindow.cpp:1941", int, decoder.multithread.sensitivity, QStringLiteral("Minimum|Use low thresholds|Use subpass"), 1),
    SIMPLE("Common/FT8DecoderStart", Kind::Int, QVariant(3), "Decoder", "Multithreaded decoder: start", "mainwindow.cpp:1947", int, decoder.multithread.decoderStart, QStringLiteral("2-Stage|3-Stage|Early|Normal|Late"), 0),
    SIMPLE("Common/NFT8QSORXfreqSensitivity", Kind::Int, QVariant(3), "Decoder", "Multithreaded decoder: Rx frequency sensitivity", "mainwindow.cpp:1916", int, decoder.multithread.rxFreqSensitivity, QStringLiteral("Low|Medium|High"), 1),
    SIMPLE("Common/FT8WideDXCallSearch", Kind::Bool, QVariant(true), "Decoder", "Wideband DX Call search", "mainwindow.cpp:1955", bool, decoder.multithread.wideDxSearch, QString(), 0),
    SIMPLE("Common/HideFT8Dupes", Kind::Bool, QVariant(true), "Decoder", "Hide FT8 dupe messages", "mainwindow.cpp:1939", bool, decoder.multithread.hideDupes, QString(), 0),
    SIMPLE("WideGraph/StartFreq", Kind::Int, QVariant(0), "Waterfall", "Start (Hz)", "widegraph.cpp:96", int, waterfall.startHz, QString(), 0),
    SIMPLE("Configuration/DecodesFromTop", Kind::Bool, QVariant(false), "Decode Lists", "Start new period decodes at top", "Configuration.cpp:2613", bool, display.decodesFromTop, QString(), 0),
    SIMPLE("Configuration/InsertBlank", Kind::Bool, QVariant(true), "Decode Lists", "Blank line between decoding periods", "Configuration.cpp:2614", bool, display.insertBlank, QString(), 0),
    SIMPLE("Configuration/DetailedBlank", Kind::Bool, QVariant(true), "Decode Lists", "Show blank line with time stamp", "Configuration.cpp:2615", bool, display.detailedBlank, QString(), 0),
    SIMPLE("Configuration/DXCCEntity", Kind::Bool, QVariant(true), "Decode Lists", "Show DXCC, grid, and worked-before status", "Configuration.cpp:2616", bool, display.showDxcc, QString(), 0),
    SIMPLE("Configuration/PrincipalPrefix", Kind::Bool, QVariant(false), "Decode Lists", "Show principal prefix instead of country name", "Configuration.cpp:2619", bool, display.principalPrefix, QString(), 0),
    SIMPLE("Configuration/AlwaysShowCountryNames", Kind::Bool, QVariant(false), "Decode Lists", "Show DXCC for all messages", "Configuration.cpp:2581", bool, display.dxccAllMessages, QString(), 0),
    SIMPLE("Configuration/Miles", Kind::Bool, QVariant(false), "Decode Lists", "Display distance in miles", "Configuration.cpp:2620", bool, display.miles, QString(), 0),
    SIMPLE("Configuration/showDistance", Kind::Bool, QVariant(false), "Decode Lists", "Show distance in messages with grid", "Configuration.cpp:2634", bool, display.showDistance, QString(), 0),
    SIMPLE("Configuration/showAzimuth", Kind::Bool, QVariant(false), "Decode Lists", "Show azimuth in messages with grid", "Configuration.cpp:2635", bool, display.showAzimuth, QString(), 0),
    SIMPLE("Configuration/erase_BandActivity", Kind::Bool, QVariant(false), "Decode Lists", "Erase decodes after band change", "Configuration.cpp:2684", bool, display.eraseOnBandChange, QString(), 0),
    SIMPLE("Configuration/Tx2QSO", Kind::Bool, QVariant(true), "Decode Lists", "Tx messages to Rx frequency window", "Configuration.cpp:2628", bool, display.txToRxPane, QString(), 0),
    SIMPLE("Configuration/AlternateEraseButtonBehavior", Kind::Bool, QVariant(true), "Decode Lists", "Alternate Erase button behavior", "Configuration.cpp:2580", bool, display.alternateErase, QString(), 0),
    SIMPLE("Configuration/HighlightByMode", Kind::Bool, QVariant(false), "Colors", "Highlight by Mode", "Configuration.cpp:2574", bool, highlight.byMode, QString(), 0),
    SIMPLE("Configuration/IncludeWAEEntities", Kind::Bool, QVariant(false), "Colors", "Include extra WAE entities", "Configuration.cpp:2576", bool, highlight.includeWae, QString(), 0),
    SIMPLE("Configuration/OnlyFieldsSought", Kind::Bool, QVariant(false), "Colors", "Only grid Fields sought", "Configuration.cpp:2575", bool, highlight.onlyFields, QString(), 0),
    SIMPLE("Configuration/Highlight73", Kind::Bool, QVariant(true), "Colors", "Highlight also messages with 73 or RR73", "Configuration.cpp:2577", bool, highlight.also73, QString(), 0),
    SIMPLE("Configuration/LotWDaysSinceLastUpload", Kind::Int, QVariant(365), "Colors", "Age of last upload less than (days)", "Configuration.cpp:2582", int, highlight.lotwDays, QString(), 0),
    SIMPLE("Configuration/Blacklisted", Kind::Bool, QVariant(false), "Filters", "Hide messages containing the following callsigns or keywords", "Configuration.cpp:2646", bool, filters.hideListOn, QString(), 0),
    SIMPLE("Configuration/Whitelisted", Kind::Bool, QVariant(false), "Filters", "Show only messages containing the following callsigns or keywords", "Configuration.cpp:2647", bool, filters.showOnlyOn, QString(), 0),
    SIMPLE("Configuration/AlwaysPass", Kind::Bool, QVariant(false), "Filters", "Always pass messages with the following keywords", "Configuration.cpp:2648", bool, filters.alwaysPassOn, QString(), 0),
    SIMPLE("Configuration/FiltersForWord2", Kind::Bool, QVariant(false), "Filters", "Apply filters only to the callsigns of the calling stations", "Configuration.cpp:2650", bool, filters.callingOnly, QString(), 0),
    SIMPLE("Configuration/TwoDays", Kind::Bool, QVariant(false), "Filters", "Worked today also means yesterday", "Configuration.cpp:2651", bool, filters.twoDays, QString(), 0),
    SIMPLE("Configuration/Territory1", Kind::String, QVariant(QStringLiteral("")), "Filters", "Territory 1", "Configuration.cpp:2394", QString, filters.territory[0], QString(), 0),
    SIMPLE("Configuration/Territory2", Kind::String, QVariant(QStringLiteral("")), "Filters", "Territory 2", "Configuration.cpp:2395", QString, filters.territory[1], QString(), 0),
    SIMPLE("Configuration/Territory3", Kind::String, QVariant(QStringLiteral("")), "Filters", "Territory 3", "Configuration.cpp:2396", QString, filters.territory[2], QString(), 0),
    SIMPLE("Configuration/Territory4", Kind::String, QVariant(QStringLiteral("")), "Filters", "Territory 4", "Configuration.cpp:2397", QString, filters.territory[3], QString(), 0),
    SIMPLE("Configuration/FiltersForWaitAndPounceOnly", Kind::Bool, QVariant(false), "Filters", "Use filters for Wait and Pounce, CQ: First, etc. only", "Configuration.cpp:2649", bool, filters.forWaitAndPounceOnly, QString(), 0),
    SIMPLE("Common/CQonly", Kind::Bool, QVariant(false), "Filters", "CQ only", "mainwindow.cpp:1992", bool, filters.cqOnly, QString(), 0),
    SIMPLE("Common/BypassFilters", Kind::Bool, QVariant(false), "Filters", "BP (bypass filters)", "mainwindow.cpp:1993", bool, filters.bypass, QString(), 0),
    SIMPLE("Common/HideB4", Kind::Bool, QVariant(false), "Filters", "Hide stations: worked before on band", "mainwindow.cpp:1844", bool, filters.hideWorkedBand, QString(), 0),
    SIMPLE("Common/HideToday", Kind::Bool, QVariant(false), "Filters", "Hide stations: worked today or yesterday", "mainwindow.cpp:1845", bool, filters.hideWorkedToday, QString(), 0),
    SIMPLE("Common/HideIgnored", Kind::Bool, QVariant(false), "Filters", "Hide stations: from the Ignore List", "mainwindow.cpp:1846", bool, filters.hideIgnored, QString(), 0),
    SIMPLE("Common/HideTerritory1", Kind::Bool, QVariant(false), "Filters", "Hide stations: Territory 1", "mainwindow.cpp:1850", bool, filters.hideTerritory[0], QString(), 0),
    SIMPLE("Common/HideTerritory2", Kind::Bool, QVariant(false), "Filters", "Hide stations: Territory 2", "mainwindow.cpp:1851", bool, filters.hideTerritory[1], QString(), 0),
    SIMPLE("Common/HideTerritory3", Kind::Bool, QVariant(false), "Filters", "Hide stations: Territory 3", "mainwindow.cpp:1852", bool, filters.hideTerritory[2], QString(), 0),
    SIMPLE("Common/HideTerritory4", Kind::Bool, QVariant(false), "Filters", "Hide stations: Territory 4", "mainwindow.cpp:1853", bool, filters.hideTerritory[3], QString(), 0),
    SIMPLE("Common/IgnoreB4", Kind::Bool, QVariant(false), "Filters", "Ignore stations: worked before on band", "mainwindow.cpp:1847", bool, filters.ignoreWorkedBand, QString(), 0),
    SIMPLE("Common/IgnoreToday", Kind::Bool, QVariant(false), "Filters", "Ignore stations: worked today or yesterday", "mainwindow.cpp:1848", bool, filters.ignoreWorkedToday, QString(), 0),
    SIMPLE("Common/IgnoreIgnored", Kind::Bool, QVariant(false), "Filters", "Ignore stations: from the Ignore List", "mainwindow.cpp:1849", bool, filters.ignoreIgnored, QString(), 0),
    SIMPLE("Configuration/alert_Enabled", Kind::Bool, QVariant(false), "Alerts", "Enable Audio Alerts", "Configuration.cpp:2701", bool, alerts.enabled, QString(), 0),
    SIMPLE("Configuration/MonitorLastUsed", Kind::Bool, QVariant(false), "Transmit", "Monitor returns to last used frequency", "Configuration.cpp:2497", bool, transmit.monitorLastUsed, QString(), 0),
    SIMPLE("Configuration/SingleDecode", Kind::Bool, QVariant(false), "Transmit", "Single decode", "Configuration.cpp:2639", bool, transmit.singleDecode, QString(), 0),
    SIMPLE("Configuration/TxWatchdog", Kind::Int, QVariant(6), "Transmit", "Tx watchdog (minutes, 0 = Disabled)", "Configuration.cpp:2625", int, transmit.watchdogMinutes, QString(), 0),
    SIMPLE("Configuration/TuneWatchdog", Kind::Bool, QVariant(true), "Transmit", "Tune watchdog", "Configuration.cpp:2626", bool, transmit.tuneWatchdog, QString(), 0),
    SIMPLE("Configuration/TuneWatchdogTime", Kind::Int, QVariant(90), "Transmit", "Tune watchdog (seconds)", "Configuration.cpp:2627", int, transmit.tuneWatchdogS, QString(), 0),
    SIMPLE("Configuration/73TxDisable", Kind::Bool, QVariant(true), "Transmit", "Disable Tx after sending 73", "Configuration.cpp:2622", bool, transmit.disableTxAfter73, QString(), 0),
    SIMPLE("Configuration/After73", Kind::Bool, QVariant(false), "Transmit", "CW ID after 73", "Configuration.cpp:2504", bool, transmit.cwIdAfter73, QString(), 0),
    SIMPLE("Configuration/IDint", Kind::Int, QVariant(0), "Transmit", "ID Interval (min)", "Configuration.cpp:2481", int, transmit.cwIdIntervalMin, QString(), 0),
    SIMPLE("Configuration/QuickCall", Kind::Bool, QVariant(true), "Transmit", "Double-click on call sets Tx enable", "Configuration.cpp:2621", bool, transmit.quickCall, QString(), 0),
    SIMPLE("Configuration/ForceCallFirst", Kind::Bool, QVariant(false), "Transmit", "Calling CQ forces Call 1st", "Configuration.cpp:2623", bool, transmit.forceCall1st, QString(), 0),
    SIMPLE("Configuration/TxQSYAllowed", Kind::Bool, QVariant(false), "Transmit", "Allow Tx frequency changes while transmitting", "Configuration.cpp:2505", bool, transmit.allowTxQsy, QString(), 0),
    SIMPLE("Configuration/set_RXtoTX", Kind::Bool, QVariant(false), "Transmit", "Set Rx frequency to Tx frequency after QSO", "Configuration.cpp:2685", bool, transmit.rxToTxAfterQso, QString(), 0),
    SIMPLE("Configuration/clear_DXcall", Kind::Bool, QVariant(false), "Transmit", "Clear DX Call after QSO", "Configuration.cpp:2681", bool, transmit.clearDxCall, QString(), 0),
    SIMPLE("Configuration/clear_DXgrid", Kind::Bool, QVariant(false), "Transmit", "Clear DX Grid after QSO", "Configuration.cpp:2683", bool, transmit.clearDxGrid, QString(), 0),
    SIMPLE("Configuration/ProgressBarRed", Kind::Bool, QVariant(true), "Transmit", "Turn progress bar red while transmitting", "Configuration.cpp:2506", bool, transmit.progressRed, QString(), 0),
    SIMPLE("Configuration/AlternateBindings", Kind::Bool, QVariant(false), "Transmit", "Alternate F1-F6 bindings", "Configuration.cpp:2624", bool, transmit.alternateBindings, QString(), 0),
    SIMPLE("Configuration/TxDelay", Kind::Double, QVariant(0.2), "Transmit", "Tx delay (s)", "Configuration.cpp:2486", double, transmit.txDelayS, QString(), 0),
    SIMPLE("Common/AutoSeq", Kind::Bool, QVariant(false), "Transmit", "Auto Seq", "mainwindow.cpp:1885", bool, transmit.autoSeq, QString(), 0),
    SIMPLE("MainWindow/RespondCQ", Kind::Int, QVariant(0), "Transmit", "Respond", "mainwindow.cpp:1723", int, transmit.respondCq, QStringLiteral("CQ: None|CQ: First|CQ: Max Dist|CQ: Max dB|CQ: Min dB"), 0),
    SIMPLE("Configuration/WaitFeaturesEnabled", Kind::Bool, QVariant(true), "Transmit", "Enable Wait features", "Configuration.cpp:2633", bool, transmit.waitFeatures, QString(), 0),
    SIMPLE("Common/HoldTxFreq", Kind::Bool, QVariant(false), "Transmit", "Hold Tx Freq", "mainwindow.cpp:1990", bool, transmit.holdTxFreq, QString(), 0),
    SIMPLE("MainWindow/TxFirst", Kind::Bool, QVariant(false), "Transmit", "Tx even/1st", "mainwindow.cpp:1714", bool, transmit.txFirst, QString(), 0),
    SIMPLE("Common/RR73", Kind::Bool, QVariant(false), "Transmit", "Send RR73", "mainwindow.cpp:1963", bool, transmit.sendRR73, QString(), 0),
    SIMPLE("Common/TxFreq", Kind::Int, QVariant(1500), "Transmit", "Tx offset (Hz)", "mainwindow.cpp:1901", int, transmit.txOffsetHz, QString(), 0),
    SIMPLE("Common/OutAttenuation", Kind::Int, QVariant(0), "Transmit", "Pwr (tenths of a dB of attenuation)", "mainwindow.cpp:1975", int, transmit.outAttenuation, QString(), 0),
    SIMPLE("Configuration/pwrBandTxMemory", Kind::Bool, QVariant(false), "Transmit", "Remember power settings by band: Transmit", "Configuration.cpp:2678", bool, transmit.pwrBandTxMemory, QString(), 0),
    SIMPLE("Configuration/pwrBandTuneMemory", Kind::Bool, QVariant(false), "Transmit", "Remember power settings by band: Tune", "Configuration.cpp:2679", bool, transmit.pwrBandTuneMemory, QString(), 0),
    SIMPLE("MainWindow/SerialNumber", Kind::Int, QVariant(1), "Special Operating Activity", "Serial number", "mainwindow.cpp:1729", int, transmit.serialNumber, QString(), 0),
    SIMPLE("Common/RemoveAudioFiles", Kind::Bool, QVariant(false), "Saving", "Remove saved files after 30 days", "mainwindow.cpp:1870", bool, saving.removeOld, QString(), 0),
    SIMPLE("Configuration/UDPServer", Kind::String, QVariant(QStringLiteral("127.0.0.1")), "Network Services", "UDP Server", "Configuration.cpp:2663", QString, network.udpServer, QString(), 0),
    SIMPLE("Configuration/UDPServerPort", Kind::Int, QVariant(2237), "Network Services", "UDP Server port number", "Configuration.cpp:2666", int, network.udpPort, QString(), 0),
    SIMPLE("Configuration/UDPTTL", Kind::Int, QVariant(1), "Network Services", "Multicast TTL", "Configuration.cpp:2665", int, network.udpTtl, QString(), 0),
    SIMPLE("Configuration/udpWindowToFront", Kind::Bool, QVariant(false), "Network Services", "Notify on accepted UDP request", "Configuration.cpp:2671", bool, network.notify, QString(), 0),
    SIMPLE("Configuration/udpWindowRestore", Kind::Bool, QVariant(false), "Network Services", "Accepted UDP request restores window", "Configuration.cpp:2672", bool, network.restoreWindow, QString(), 0),
    SIMPLE("Configuration/PSKReporter", Kind::Bool, QVariant(false), "Network Services", "Enable PSK Reporter Spotting", "Configuration.cpp:2498", bool, pskReporter.enabled, QString(), 0),
    SIMPLE("Configuration/PSKReporterTCPIP", Kind::Bool, QVariant(false), "Network Services", "Use TCP/IP connection (PSK Reporter)", "Configuration.cpp:2499", bool, pskReporter.tcp, QString(), 0),
    SIMPLE("Configuration/PromptToLog", Kind::Bool, QVariant(false), "Logging", "Prompt me to log QSO", "Configuration.cpp:2608", bool, logging.promptToLog, QString(), 0),
    SIMPLE("Configuration/AutoLog", Kind::Bool, QVariant(true), "Logging", "Log automatically", "Configuration.cpp:2609", bool, logging.autoLog, QString(), 0),
    SIMPLE("Configuration/ContestingOnly", Kind::Bool, QVariant(true), "Logging", "Contesting only", "Configuration.cpp:2610", bool, logging.contestingOnly, QString(), 0),
    SIMPLE("Configuration/OpCall", Kind::String, QVariant(QStringLiteral("")), "Logging", "Op Call", "Configuration.cpp:2662", QString, logging.opCall, QString(), 0),
    SIMPLE("Configuration/toRTTY", Kind::Bool, QVariant(false), "Logging", "Convert mode to RTTY", "Configuration.cpp:2585", bool, logging.logAsRtty, QString(), 0),
    SIMPLE("Configuration/dBtoComments", Kind::Bool, QVariant(false), "Logging", "dB reports to comments", "Configuration.cpp:2586", bool, logging.reportInComments, QString(), 0),
    SIMPLE("Configuration/Log4digitGrids", Kind::Bool, QVariant(false), "Logging", "Log 4-digit grids", "Configuration.cpp:2612", bool, logging.log4DigitGrids, QString(), 0),
    SIMPLE("Configuration/ZZ00", Kind::Bool, QVariant(false), "Logging", "Fill missing grids with 'ZZ00'", "Configuration.cpp:2611", bool, logging.zz00, QString(), 0),
    SIMPLE("Configuration/specOptoComments", Kind::Bool, QVariant(false), "Logging", "Special operating activity to comments", "Configuration.cpp:2587", bool, logging.specOpInComments, QString(), 0),
    SIMPLE("Configuration/CloudLog", Kind::Bool, QVariant(false), "Logging", "Upload each logged QSO to Cloudlog or Wavelog", "Configuration.cpp:2653", bool, logging.cloudlog, QString(), 0),
    SIMPLE("Configuration/CloudLogApiUrl", Kind::String, QVariant(QStringLiteral("")), "Logging", "Cloudlog API URL", "Configuration.cpp:2654", QString, logging.cloudlogUrl, QString(), 0),
    SIMPLE("Configuration/CloudLogStationID", Kind::Int, QVariant(1), "Logging", "Cloudlog Station ID", "Configuration.cpp:2656", int, logging.cloudlogStationId, QString(), 0),
    SIMPLE("Configuration/EQSLSend", Kind::Bool, QVariant(false), "Logging", "Upload each logged QSO to eQSL.cc", "Configuration.cpp:2503", bool, logging.eqsl, QString(), 0),
    SIMPLE("Configuration/EQSLUser", Kind::String, QVariant(QStringLiteral("")), "Logging", "eQSL Username", "Configuration.cpp:2500", QString, logging.eqslUser, QString(), 0),
    SIMPLE("Configuration/EQSLNick", Kind::String, QVariant(QStringLiteral("")), "Logging", "eQSL QTH", "Configuration.cpp:2502", QString, logging.eqslNick, QString(), 0),
    SIMPLE("Configuration/BroadcastToN1MM", Kind::Bool, QVariant(false), "Logging", "Enable logged contact ADIF broadcast", "Configuration.cpp:2669", bool, logging.n1mm, QString(), 0),
    SIMPLE("Configuration/N1MMServer", Kind::String, QVariant(QStringLiteral("127.0.0.1")), "Logging", "Secondary UDP server name or IP address", "Configuration.cpp:2667", QString, logging.n1mmServer, QString(), 0),
    SIMPLE("Configuration/N1MMServerPort", Kind::Int, QVariant(2333), "Logging", "Secondary UDP server port number", "Configuration.cpp:2668", int, logging.n1mmPort, QString(), 0),
    SIMPLE("LogQSO/SaveTxPower", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember Tx power", "logqso.cpp:135", bool, logging.remember.saveTxPower, QString(), 0),
    SIMPLE("LogQSO/SaveComments", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember comments", "logqso.cpp:136", bool, logging.remember.saveComments, QString(), 0),
    SIMPLE("LogQSO/SavePropMode", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember propagation mode", "logqso.cpp:137", bool, logging.remember.savePropMode, QString(), 0),
    SIMPLE("LogQSO/SaveSatellite", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember satellite", "logqso.cpp:138", bool, logging.remember.saveSatellite, QString(), 0),
    SIMPLE("LogQSO/SaveSatMode", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember satellite mode", "logqso.cpp:139", bool, logging.remember.saveSatMode, QString(), 0),
    SIMPLE("LogQSO/SaveFreqRx", Kind::Bool, QVariant(false), "Logging", "Log QSO dialog: remember Rx frequency", "logqso.cpp:169", bool, logging.remember.saveFreqRx, QString(), 0),
    SIMPLE("LogQSO/TxPower", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: Tx power", "logqso.cpp:141", QString, logging.remember.txPower, QString(), 0),
    SIMPLE("LogQSO/LogComments", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: comments", "logqso.cpp:140", QString, logging.remember.comments, QString(), 0),
    SIMPLE("LogQSO/PropMode", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: propagation mode", "logqso.cpp:146", QString, logging.remember.propMode, QString(), 0),
    SIMPLE("LogQSO/Satellite", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: satellite", "logqso.cpp:158", QString, logging.remember.satellite, QString(), 0),
    SIMPLE("LogQSO/SatMode", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: satellite mode", "logqso.cpp:152", QString, logging.remember.satMode, QString(), 0),
    SIMPLE("LogQSO/FreqRx", Kind::String, QVariant(QStringLiteral("")), "Logging", "Log QSO dialog: Rx frequency", "logqso.cpp:168", QString, logging.remember.freqRx, QString(), 0),
    SIMPLE("Configuration/SpecialOpActivity", Kind::Bool, QVariant(false), "Special Operating Activity", "Special operating activity", "Configuration.cpp:2652", bool, contest.enabled, QString(), 0),
    SIMPLE("Configuration/SelectedActivity", Kind::Int, QVariant(1), "Special Operating Activity", "Selected activity", "Configuration.cpp:2657", int, contest.selected, QString(), 0),
    SIMPLE("Configuration/Field_Day_Exchange", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "FD Exch", "Configuration.cpp:2351", QString, contest.fieldDayExchange, QString(), 0),
    SIMPLE("Configuration/RTTY_Exchange", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "FT RU Exch", "Configuration.cpp:2352", QString, contest.rttyExchange, QString(), 0),
    SIMPLE("Configuration/Contest_Name", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Contest name", "Configuration.cpp:2353", QString, contest.contestName, QString(), 0),
    SIMPLE("Configuration/Individual_Contest_Name", Kind::Bool, QVariant(false), "Special Operating Activity", "CQ with individual contest name", "Configuration.cpp:2644", bool, contest.individualContestName, QString(), 0),
    SIMPLE("Configuration/NCCC_Sprint", Kind::Bool, QVariant(false), "Special Operating Activity", "NCCC Sprint", "Configuration.cpp:2645", bool, contest.nccc, QString(), 0),
    SIMPLE("ExportCabrillo/Location", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Location", "ExportCabrillo.cpp:39", QString, contest.cabrillo.location, QString(), 0),
    SIMPLE("ExportCabrillo/Contest", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Contest", "ExportCabrillo.cpp:40", QString, contest.cabrillo.contest, QString(), 0),
    SIMPLE("ExportCabrillo/Callsign", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Callsign", "ExportCabrillo.cpp:41", QString, contest.cabrillo.callsign, QString(), 0),
    SIMPLE("ExportCabrillo/Category-Operator", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Category Operator", "ExportCabrillo.cpp:42", QString, contest.cabrillo.categoryOperator, QString(), 0),
    SIMPLE("ExportCabrillo/Category-Transmitter", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Category Transmitter", "ExportCabrillo.cpp:43", QString, contest.cabrillo.categoryTransmitter, QString(), 0),
    SIMPLE("ExportCabrillo/Category-Power", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Category Power", "ExportCabrillo.cpp:44", QString, contest.cabrillo.categoryPower, QString(), 0),
    SIMPLE("ExportCabrillo/Category-Assisted", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Category Assisted", "ExportCabrillo.cpp:45", QString, contest.cabrillo.categoryAssisted, QString(), 0),
    SIMPLE("ExportCabrillo/Category-Band", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Category Band", "ExportCabrillo.cpp:46", QString, contest.cabrillo.categoryBand, QString(), 0),
    SIMPLE("ExportCabrillo/Claimed-Score", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Claimed Score", "ExportCabrillo.cpp:47", QString, contest.cabrillo.claimedScore, QString(), 0),
    SIMPLE("ExportCabrillo/Operators", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Operators", "ExportCabrillo.cpp:48", QString, contest.cabrillo.operators, QString(), 0),
    SIMPLE("ExportCabrillo/Club", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Club", "ExportCabrillo.cpp:49", QString, contest.cabrillo.club, QString(), 0),
    SIMPLE("ExportCabrillo/Name", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Name", "ExportCabrillo.cpp:50", QString, contest.cabrillo.name, QString(), 0),
    SIMPLE("ExportCabrillo/Address1", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Address1", "ExportCabrillo.cpp:51", QString, contest.cabrillo.address1, QString(), 0),
    SIMPLE("ExportCabrillo/Address2", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Export Cabrillo: Address2", "ExportCabrillo.cpp:52", QString, contest.cabrillo.address2, QString(), 0),
    SIMPLE("MainWindow/FoxNslots", Kind::Int, QVariant(3), "Special Operating Activity", "Fox: Tx slots at once", "mainwindow.cpp:1726", int, fox.nSlots, QString(), 0),
    SIMPLE("MainWindow/FoxNlist", Kind::Int, QVariant(12), "Special Operating Activity", "Fox: callers list length", "mainwindow.cpp:1725", int, fox.nList, QString(), 0),
    SIMPLE("MainWindow/HoundSort", Kind::Int, QVariant(3), "Special Operating Activity", "Fox: sort callers by", "mainwindow.cpp:1724", int, fox.houndSort, QStringLiteral("Random|Call|Grid|S/N (dB)|Distance|Age|Continent|Score"), 0),
    SIMPLE("MainWindow/WorkDupes", Kind::Bool, QVariant(false), "Special Operating Activity", "Fox: Allow Dupes", "mainwindow.cpp:1732", bool, fox.workDupes, QString(), 0),
    SIMPLE("Common/RxAll", Kind::Bool, QVariant(false), "Special Operating Activity", "Fox: Rx All Freqs / Show Already Worked", "mainwindow.cpp:1886", bool, fox.rxAll, QString(), 0),
    SIMPLE("MainWindow/FoxTextMsg", Kind::String, QVariant(QStringLiteral("")), "Special Operating Activity", "Fox: free text message", "mainwindow.cpp:1730", QString, fox.freeText, QString(), 0)
    };
    return table;
}

#undef SIMPLE

// ---- one scan ---------------------------------------------------------------------------------

struct Source {
    QSettings* s = nullptr;
    QString prefix;   // "" for the current configuration, "MultiSettings/<name>/" for another

    bool has(const QString& path) const { return s->contains(prefix + path); }
    QVariant value(const QString& path) const { return s->value(prefix + path); }
    QStringList keys() const
    {
        QStringList out;
        for (const QString& k : s->allKeys()) {
            if (prefix.isEmpty()) {
                if (!k.startsWith(QLatin1String("MultiSettings/"))) out.append(k);
            } else if (k.startsWith(prefix)) {
                out.append(k.mid(prefix.size()));
            }
        }
        return out;
    }
};

// What QSettings gives for a plain string value: a list when the text has an unquoted comma.
QString textOf(const QVariant& v)
{
    if (v.metaType() == QMetaType::fromType<QStringList>()) return v.toStringList().join(QLatin1Char(','));
    return v.toString();
}

QStringList listOf(const QVariant& v)
{
    if (v.metaType() == QMetaType::fromType<QStringList>()) return v.toStringList();
    const QString s = v.toString();
    return s.isEmpty() ? QStringList() : QStringList{s};
}

QString onOff(bool on) { return on ? tr("on") : tr("off"); }

QString shownText(const Row& r, const QVariant& v)
{
    switch (r.kind) {
    case Kind::Bool: return onOff(v.toBool());
    case Kind::Int: {
        const QStringList names = r.labels.isEmpty() ? QStringList() : r.labels.split(QLatin1Char('|'));
        const int i = v.toInt() - r.base;
        return i >= 0 && i < names.size() ? QStringLiteral("%1 (%2)").arg(v.toInt()).arg(names[i]) : QString::number(v.toInt());
    }
    case Kind::Double: return QString::number(v.toDouble());
    case Kind::String: return v.toString().isEmpty() ? tr("(empty)") : v.toString();
    }
    return QString();
}

class Builder {
public:
    Builder(const Source& src, const Ft8ToolConfig& current, bool secretsAvailable)
        : m_src(src), m_cur(current), m_secretsAvailable(secretsAvailable) {}

    QList<Item> items;
    QSet<QString> consumed;
    QList<Ft8WsjtxImport::NotImported> declined;

    void run()
    {
        simpleRows();
        region();
        mode();
        font();
        highlighting();
        filterLists();
        continents();
        filterHighlights();
        alerts();
        wanted();
        frequencies();
        stations();
        macros();
        udpInterfaces();
        saving();
        powerTables();
        secrets();
        decline();
    }

private:
    Item item(const QString& id, const QString& page, const QString& name, const QString& source,
              const QString& wsjtx, const QString& current) const
    {
        Item i;
        i.id = id;
        i.page = page;
        i.name = name;
        i.source = source;
        i.wsjtxValue = wsjtx;
        i.currentValue = current;
        return i;
    }

    // A value that is there but cannot be read.
    void unreadable(const QString& path, const QString& page, const QString& name, const char* source, const QString& current)
    {
        Item i = item(path, page, QString(name), QString::fromLatin1(source), tr("(could not be read)"), current);
        i.readable = false;
        i.checkedByDefault = false;
        items.append(i);
    }

    void use(const QString& path) { consumed.insert(path); }

    void simpleRows()
    {
        for (const Row& r : rows()) {
            use(QString::fromLatin1(r.path));
            const QString path = QString::fromLatin1(r.path);
            if (!m_src.has(path)) continue;
            const QVariant raw = m_src.value(path);
            bool ok = true;
            QVariant typed;
            bool atDefault = false;
            switch (r.kind) {
            case Kind::Bool:
                typed = raw.toBool();
                atDefault = typed.toBool() == r.def.toBool();
                break;
            case Kind::Int:
                typed = raw.toInt(&ok);
                atDefault = ok && typed.toInt() == r.def.toInt();
                break;
            case Kind::Double:
                typed = raw.toDouble(&ok);
                atDefault = ok && std::abs(typed.toDouble() - r.def.toDouble()) < 1e-9;
                break;
            case Kind::String:
                typed = textOf(raw);
                atDefault = typed.toString() == r.def.toString();
                break;
            }
            if (!ok) {
                unreadable(path, QString::fromLatin1(r.page), QString::fromLatin1(r.name), r.source, shownText(r, r.get(m_cur)));
                continue;
            }
            if (atDefault) continue;
            Item i = item(path, QString::fromLatin1(r.page), QString::fromLatin1(r.name), QString::fromLatin1(r.source),
                          shownText(r, typed), shownText(r, r.get(m_cur)));
            auto set = r.set;
            i.apply = [set, typed](Ft8ToolConfig& c) { set(c, typed); };
            items.append(i);
        }
    }

    // Configuration.cpp:2511 "Region": IARURegions::Region.
    void region()
    {
        const QString path = QStringLiteral("Configuration/Region");
        use(path);
        if (!m_src.has(path)) return;
        const QVariant raw = m_src.value(path);
        int region = 0;
        QByteArray bytes;
        const bool ok = blobOf(raw, &bytes) ? parseRegion(bytes, &region) : regionOfKey(raw.toString(), &region);
        const QString current = Ft8FrequencyList::regionName(m_cur.station.iaruRegion);
        if (!ok) { unreadable(path, QStringLiteral("Station"), QStringLiteral("IARU Region"), "Configuration.cpp:2511", current); return; }
        if (region == 0) return;
        Item i = item(path, QStringLiteral("Station"), QStringLiteral("IARU Region"), QStringLiteral("Configuration.cpp:2511"),
                      Ft8FrequencyList::regionName(region), current);
        i.apply = [region](Ft8ToolConfig& c) { c.station.iaruRegion = region; };
        items.append(i);
    }

    // mainwindow.cpp:1736 "Mode": FT8 is the default; FT4 is the only other one this tool has.
    void mode()
    {
        const QString path = QStringLiteral("Common/Mode");
        use(path);
        if (!m_src.has(path)) return;
        const QString mode = textOf(m_src.value(path));
        if (mode == QLatin1String("FT4")) {
            Item i = item(path, QStringLiteral("Decoder"), QStringLiteral("Mode"), QStringLiteral("mainwindow.cpp:1736"),
                          mode, m_cur.decoder.mode);
            i.apply = [](Ft8ToolConfig& c) { c.decoder.mode = QStringLiteral("FT4"); };
            items.append(i);
        } else if (mode != QLatin1String("FT8") && !mode.isEmpty()) {
            declined.append({path, tr("other mode (%1)").arg(mode)});
        }
    }

    // Configuration.cpp:2468 "DecodedTextFont", default "Courier, 10" (QFont::toString: family, then the size).
    void font()
    {
        const QString path = QStringLiteral("Configuration/DecodedTextFont");
        use(path);
        if (!m_src.has(path)) return;
        const QStringList parts = textOf(m_src.value(path)).split(QLatin1Char(','));
        const QString family = parts.value(0).trimmed();
        bool ok = false;
        const double size = parts.value(1).trimmed().toDouble(&ok);
        const QString current = m_cur.display.fontFamily.isEmpty() && m_cur.display.fontPt == 0
            ? tr("Default") : tr("%1, %2").arg(m_cur.display.fontFamily).arg(m_cur.display.fontPt);
        if (family.isEmpty() || !ok) {
            unreadable(path, QStringLiteral("Decode Lists"), QStringLiteral("Decoded Text Font"), "Configuration.cpp:2468", current);
            return;
        }
        const int pt = int(std::lround(size));
        if (family == QLatin1String("Courier") && pt == 10) return;
        Item i = item(path, QStringLiteral("Decode Lists"), QStringLiteral("Decoded Text Font"),
                      QStringLiteral("Configuration.cpp:2468"), QStringLiteral("%1, %2").arg(family).arg(pt), current);
        i.apply = [family, pt](Ft8ToolConfig& c) { c.display.fontFamily = family; c.display.fontPt = std::clamp(pt, 6, 48); };
        items.append(i);
    }

    // Configuration.cpp:2571 "DecodeHighlighting": the list, as one row with its rules as details.
    void highlighting()
    {
        const QString path = QStringLiteral("Configuration/DecodeHighlighting");
        use(path);
        if (!m_src.has(path)) return;
        const QString page = QStringLiteral("Colors"), name = QStringLiteral("Decode highlighting (the color rules)");
        const QString source = QStringLiteral("Configuration.cpp:2571");
        const QString current = tr("%1 rules, %2 on").arg(m_cur.highlight.rules.size())
            .arg(std::count_if(m_cur.highlight.rules.cbegin(), m_cur.highlight.rules.cend(),
                               [](const Ft8ToolConfig::Highlight::Rule& r) { return r.enabled; }));
        QByteArray bytes;
        QList<WsjtxHighlight> list;
        if (!blobOf(m_src.value(path), &bytes) || !parseHighlights(bytes, &list)) {
            unreadable(path, page, name, "Configuration.cpp:2571", current);
            return;
        }
        if (list.isEmpty()) return;   // an empty list reads as the defaults (Configuration.cpp:2572)
        bool sameAsDefault = list.size() == int(std::size(kDefaultHighlights));
        for (int i = 0; sameAsDefault && i < list.size(); ++i) sameAsDefault = sameHighlight(list[i], kDefaultHighlights[i]);
        if (sameAsDefault) return;

        QStringList details;
        QList<Ft8ToolConfig::Highlight::Rule> imported;
        for (const WsjtxHighlight& h : list) {
            const QString key = ruleKeyOf(h.type);
            if (key.isEmpty()) continue;
            QString from;
            const QString color = highlightColor(h, &from);
            details.append(tr("%1: %2, color %3 (WSJT-X %4)")
                               .arg(Ft8ToolConfig::Highlight::ruleName(key), onOff(h.enabled),
                                    color.isEmpty() ? tr("unchanged") : color, from));
            Ft8ToolConfig::Highlight::Rule r;
            r.key = key;
            r.enabled = h.enabled;
            r.color = color;
            imported.append(r);
        }
        Item i = item(path, page, name, source, tr("%1 rules, %2 on").arg(imported.size())
                          .arg(std::count_if(imported.cbegin(), imported.cend(), [](const auto& r) { return r.enabled; })), current);
        i.details = details;
        i.apply = [imported](Ft8ToolConfig& c) {
            // The Filters menu's rules stay first (they outrank decode highlighting); WSJT-X's rules follow in its order.
            QList<Ft8ToolConfig::Highlight::Rule> front, rest, result;
            for (const auto& r : c.highlight.rules) (Ft8ToolConfig::Highlight::isFilterRule(r.key) ? front : rest).append(r);
            QStringList done;
            for (Ft8ToolConfig::Highlight::Rule r : imported) {
                if (r.color.isEmpty()) {
                    for (const auto& old : rest) if (old.key == r.key) r.color = old.color;
                    if (r.color.isEmpty()) r.color = Ft8ToolConfig::Highlight::defaultColor(r.key);
                }
                result.append(r);
                done.append(r.key);
            }
            for (const auto& old : rest) if (!done.contains(old.key)) result.append(old);
            c.highlight.rules = front + result;
        };
        items.append(i);
    }

    // Configuration.cpp:2358-2393 "Blacklist1-12", "Whitelist1-12", "Pass1-12": twelve fixed entries each.
    void filterLists()
    {
        struct L {
            const char* prefix;
            const char* name;
            const char* source;
            QStringList Ft8ToolConfig::Filters::*field;
        };
        const L lists[] = {
            {"Blacklist", "Hide messages containing: the list", "Configuration.cpp:2358", &Ft8ToolConfig::Filters::hideList},
            {"Whitelist", "Show only messages containing: the list", "Configuration.cpp:2370", &Ft8ToolConfig::Filters::showOnly},
            {"Pass", "Always pass messages with: the list", "Configuration.cpp:2382", &Ft8ToolConfig::Filters::alwaysPass},
        };
        for (const L& l : lists) {
            QStringList entries;
            for (int n = 1; n <= 12; ++n) {
                const QString path = QStringLiteral("Configuration/%1%2").arg(QLatin1String(l.prefix)).arg(n);
                use(path);
                const QString e = textOf(m_src.value(path)).trimmed();
                if (!e.isEmpty()) entries.append(e);
            }
            if (entries.isEmpty()) continue;
            auto field = l.field;
            Item i = item(QStringLiteral("Configuration/%11").arg(QLatin1String(l.prefix)), QStringLiteral("Filters"),
                          tr(l.name), QString::fromLatin1(l.source), entries.join(QStringLiteral(", ")),
                          (m_cur.filters.*field).join(QStringLiteral(", ")));
            i.details = entries;
            i.apply = [field, entries](Ft8ToolConfig& c) { c.filters.*field = entries; };
            items.append(i);
        }
    }

    // mainwindow.cpp:1858-1864 "HideEU" ... "HideAN".
    void continents()
    {
        static const QList<QPair<QString, QString>> names = {
            {QStringLiteral("EU"), QStringLiteral("Europe")}, {QStringLiteral("NA"), QStringLiteral("North America")},
            {QStringLiteral("SA"), QStringLiteral("South America")}, {QStringLiteral("AS"), QStringLiteral("Asia")},
            {QStringLiteral("AF"), QStringLiteral("Africa")}, {QStringLiteral("OC"), QStringLiteral("Oceania")},
            {QStringLiteral("AN"), QStringLiteral("Antarctica")}};
        for (const auto& c : names) {
            const QString path = QStringLiteral("Common/Hide%1").arg(c.first);
            use(path);
            if (!m_src.has(path) || !m_src.value(path).toBool()) continue;
            const QString code = c.first;
            Item i = item(path, QStringLiteral("Filters"), tr("Hide stations: %1").arg(c.second),
                          QStringLiteral("mainwindow.cpp:1858-1864"), onOff(true), onOff(m_cur.filters.hideContinents.contains(code)));
            i.apply = [code](Ft8ToolConfig& cfg) { if (!cfg.filters.hideContinents.contains(code)) cfg.filters.hideContinents.append(code); };
            items.append(i);
        }
    }

    // mainwindow.cpp:1841-1865: the Filters menu's "Highlight" items, which are rules on our Colors page.
    void filterHighlights()
    {
        struct H { const char* key; const char* rule; const char* name; const char* source; };
        const H list[] = {
            {"HighlightB4", "workedBand", "Highlight stations: worked before on band", "mainwindow.cpp:1841"},
            {"HighlightToday", "workedToday", "Highlight stations: worked today or yesterday", "mainwindow.cpp:1842"},
            {"HighlightIgnored", "ignored", "Highlight stations: from the Ignore List", "mainwindow.cpp:1843"},
            {"HighlightTerritory1", "territory1", "Highlight stations: Territory 1", "mainwindow.cpp:1854"},
            {"HighlightTerritory2", "territory2", "Highlight stations: Territory 2", "mainwindow.cpp:1855"},
            {"HighlightTerritory3", "territory3", "Highlight stations: Territory 3", "mainwindow.cpp:1856"},
            {"HighlightTerritory4", "territory4", "Highlight stations: Territory 4", "mainwindow.cpp:1857"},
            {"HighlightWhitelistEntries", "whitelist", "Highlight stations: Show only list entries", "mainwindow.cpp:1865"},
        };
        for (const H& h : list) {
            const QString path = QStringLiteral("Common/") + QLatin1String(h.key);
            use(path);
            if (!m_src.has(path) || !m_src.value(path).toBool()) continue;
            const QString rule = QString::fromLatin1(h.rule);
            bool now = false;
            for (const auto& r : m_cur.highlight.rules) if (r.key == rule) now = r.enabled;
            Item i = item(path, QStringLiteral("Colors"), QString::fromLatin1(h.name), QString::fromLatin1(h.source), onOff(true), onOff(now));
            i.apply = [rule](Ft8ToolConfig& c) { for (auto& r : c.highlight.rules) if (r.key == rule) r.enabled = true; };
            items.append(i);
        }
    }

    // Configuration.cpp:2686-2699 "alert_*": one category each.
    void alerts()
    {
        struct A { const char* key; const char* category; int line; };
        const A list[] = {
            {"alert_CQ", "cq", 2686}, {"alert_MyCall", "myCall", 2687}, {"alert_DXCC", "dxcc", 2688},
            {"alert_DXCCOB", "dxccBand", 2689}, {"alert_Grid", "grid", 2690}, {"alert_GridOB", "gridBand", 2691},
            {"alert_Continent", "continent", 2692}, {"alert_ContinentOB", "continentBand", 2693},
            {"alert_CQZ", "cqZone", 2694}, {"alert_CQZOB", "cqZoneBand", 2695}, {"alert_ITUZ", "ituZone", 2696},
            {"alert_ITUZOB", "ituZoneBand", 2697}, {"alert_Wanted", "wanted", 2699},
        };
        const QString page = QStringLiteral("Alerts");
        for (const A& a : list) {
            const QString path = QStringLiteral("Configuration/") + QLatin1String(a.key);
            use(path);
            if (!m_src.has(path) || !m_src.value(path).toBool()) continue;
            const QString category = QString::fromLatin1(a.category);
            Item i = item(path, page, Ft8ToolConfig::Alerts::categoryName(category),
                          QStringLiteral("Configuration.cpp:%1").arg(a.line), onOff(true),
                          onOff(m_cur.alerts.categories.contains(category)));
            i.apply = [category](Ft8ToolConfig& c) { if (!c.alerts.categories.contains(category)) c.alerts.categories.append(category); };
            items.append(i);
        }
    }

    // Configuration.cpp:2398-2399 "HighlightOrangeCallsigns" and "HighlightBlueCallsigns": our Wanted list is both.
    void wanted()
    {
        for (const char* key : {"HighlightOrangeCallsigns", "HighlightBlueCallsigns"}) {
            const QString path = QStringLiteral("Configuration/") + QLatin1String(key);
            use(path);
            const QString text = textOf(m_src.value(path)).trimmed();
            if (text.isEmpty()) continue;
            const QStringList entries = Ft8Alerts::parseWanted(text);
            Item i = item(path, QStringLiteral("Alerts"), tr("Wanted callsigns, grids, prefixes and directional calls (%1)")
                              .arg(QLatin1String(key) == QLatin1String("HighlightOrangeCallsigns") ? tr("WSJT-X's orange list") : tr("WSJT-X's blue list")),
                          QStringLiteral("Configuration.cpp:%1").arg(QLatin1String(key) == QLatin1String("HighlightOrangeCallsigns") ? 2398 : 2399),
                          entries.join(QLatin1Char(' ')), m_cur.alerts.wanted.join(QLatin1Char(' ')));
            i.details = entries;
            i.apply = [entries](Ft8ToolConfig& c) { for (const QString& e : entries) if (!c.alerts.wanted.contains(e)) c.alerts.wanted.append(e); };
            items.append(i);
        }
    }

    static bool inThisTool(const Ft8FrequencyItem& i)
    {
        return i.mode == QLatin1String("FT8") || i.mode == QLatin1String("FT4") || i.mode == QLatin1String("All");
    }

    static QString rowText(const Ft8FrequencyItem& i)
    {
        return QStringLiteral("%1 %2, %3%4").arg(Ft8FrequencyList::label(i), i.mode, Ft8FrequencyList::regionName(i.region),
                                                 i.description.isEmpty() ? QString() : QStringLiteral(": ") + i.description);
    }

    // Configuration.cpp:2523-2565 "FrequenciesForRegionModes_v2" (else the older "FrequenciesForRegionModes"): the FT8 and
    // FT4 rows, against the same rows of WSJT-X's built-in list.
    void frequencies()
    {
        const QString v2 = QStringLiteral("Configuration/FrequenciesForRegionModes_v2");
        const QString v1 = QStringLiteral("Configuration/FrequenciesForRegionModes");
        use(v2);
        use(v1);
        const bool haveV2 = m_src.has(v2);
        if (!haveV2 && !m_src.has(v1)) return;
        const QString path = haveV2 ? v2 : v1;
        const char* source = haveV2 ? "Configuration.cpp:2523" : "Configuration.cpp:2539";
        const QString page = QStringLiteral("Frequencies"), name = QStringLiteral("Working Frequencies (FT8 and FT4 rows)");
        int currentRows = 0;
        for (const auto& i : m_cur.frequencies.list) currentRows += inThisTool(i);
        const QString current = tr("%1 rows").arg(currentRows);
        QByteArray bytes;
        QList<Ft8FrequencyItem> all;
        if (!blobOf(m_src.value(path), &bytes) || !parseFrequencies(bytes, haveV2, &all)) {
            unreadable(path, page, name, source, current);
            return;
        }
        QList<Ft8FrequencyItem> mine, defaults;
        for (const auto& i : all) if (inThisTool(i)) mine.append(i);
        for (const auto& i : Ft8FrequencyList::defaults()) if (inThisTool(i)) defaults.append(i);
        auto order = [](const Ft8FrequencyItem& a, const Ft8FrequencyItem& b) {
            return std::tuple(a.hz, a.mode, a.region, a.description, a.source, a.start, a.end, a.preferred)
                 < std::tuple(b.hz, b.mode, b.region, b.description, b.source, b.start, b.end, b.preferred);
        };
        QList<Ft8FrequencyItem> a = mine, b = defaults;
        std::sort(a.begin(), a.end(), order);
        std::sort(b.begin(), b.end(), order);
        if (haveV2 ? a == b : sameOldRows(a, b)) return;
        QStringList details;
        int added = 0, removed = 0;
        for (const auto& i : mine) if (!defaults.contains(i)) { ++added; details.append(QStringLiteral("+ ") + rowText(i)); }
        for (const auto& i : defaults) if (!mine.contains(i)) { ++removed; details.append(QStringLiteral("- ") + rowText(i)); }
        Item it = item(path, page, name, QString::fromLatin1(source),
                       tr("%1 rows (%2 added, %3 removed against WSJT-X's defaults)").arg(mine.size()).arg(added).arg(removed), current);
        it.details = details;
        it.apply = [mine](Ft8ToolConfig& c) {
            QList<Ft8FrequencyItem> kept;
            for (const auto& i : c.frequencies.list) if (!inThisTool(i)) kept.append(i);
            kept += mine;
            std::sort(kept.begin(), kept.end(), [](const Ft8FrequencyItem& x, const Ft8FrequencyItem& y) { return x.hz < y.hz; });
            c.frequencies.list = kept;
        };
        items.append(it);
    }

    // The older list has no description, source, dates or preferred flag: compare what it holds.
    static bool sameOldRows(const QList<Ft8FrequencyItem>& a, const QList<Ft8FrequencyItem>& b)
    {
        if (a.size() != b.size()) return false;
        for (int i = 0; i < a.size(); ++i)
            if (a[i].hz != b[i].hz || a[i].mode != b[i].mode || a[i].region != b[i].region) return false;
        return true;
    }

    // Configuration.cpp:2569 "stations": the Station Information table (none by default).
    void stations()
    {
        const QString path = QStringLiteral("Configuration/stations");
        use(path);
        if (!m_src.has(path)) return;
        const QString page = QStringLiteral("Frequencies"), name = QStringLiteral("Station Information");
        const QString current = tr("%1 rows").arg(m_cur.frequencies.stations.size());
        QByteArray bytes;
        QList<Ft8StationItem> list;
        if (!blobOf(m_src.value(path), &bytes) || !parseStations(bytes, &list)) {
            unreadable(path, page, name, "Configuration.cpp:2569", current);
            return;
        }
        if (list.isEmpty()) return;
        QStringList details;
        for (const auto& s : list)
            details.append(QStringLiteral("%1, offset %2 Hz%3").arg(s.band).arg(s.offsetHz)
                               .arg(s.antenna.isEmpty() ? QString() : QStringLiteral(", ") + s.antenna));
        Item i = item(path, page, name, QStringLiteral("Configuration.cpp:2569"), tr("%1 rows").arg(list.size()), current);
        i.details = details;
        i.apply = [list](Ft8ToolConfig& c) { c.frequencies.stations = list; };
        items.append(i);
    }

    // Configuration.cpp:2509 "Macros", default one macro "TNX 73 GL".
    void macros()
    {
        const QString path = QStringLiteral("Configuration/Macros");
        use(path);
        if (!m_src.has(path)) return;
        const QStringList list = listOf(m_src.value(path));
        if (list == QStringList{QStringLiteral("TNX 73 GL")}) return;
        Item i = item(path, QStringLiteral("Tx Macros"), QStringLiteral("Free text macros"), QStringLiteral("Configuration.cpp:2509"),
                      tr("%1 macros").arg(list.size()), tr("%1 macros").arg(m_cur.transmit.macros.size()));
        i.details = list;
        i.apply = [list](Ft8ToolConfig& c) { c.transmit.macros = list; };
        items.append(i);
    }

    // Configuration.cpp:2664 "UDPInterface".
    void udpInterfaces()
    {
        const QString path = QStringLiteral("Configuration/UDPInterface");
        use(path);
        if (!m_src.has(path)) return;
        const QStringList list = listOf(m_src.value(path));
        if (list.isEmpty()) return;
        Item i = item(path, QStringLiteral("Network Services"), QStringLiteral("Outgoing interfaces"),
                      QStringLiteral("Configuration.cpp:2664"), list.join(QStringLiteral(", ")),
                      m_cur.network.udpInterfaces.join(QStringLiteral(", ")));
        i.apply = [list](Ft8ToolConfig& c) { c.network.udpInterfaces = list; };
        items.append(i);
    }

    // mainwindow.cpp:1832-1835 (ALL.TXT) and 1867-1869 (.wav): each choice is a set of exclusive check marks.
    void saving()
    {
        const char* keys[] = {"SaveNone", "SaveDecoded", "SaveAll", "actionDontSplitALLTXT", "splitAllTxtYearly",
                              "splitAllTxtMonthly", "disableWritingOfAllTxt"};
        for (const char* k : keys) use(QStringLiteral("Common/") + QLatin1String(k));
        auto flag = [&](const char* k, bool def) {
            const QString p = QStringLiteral("Common/") + QLatin1String(k);
            return m_src.has(p) ? m_src.value(p).toBool() : def;
        };
        using W = Ft8ToolConfig::Saving::Wav;
        using A = Ft8ToolConfig::Saving::AllTxt;
        const W wav = flag("SaveAll", false) ? W::All : flag("SaveDecoded", false) ? W::Decoded : W::None;
        const QStringList wavNames = {tr("None"), tr("Save decoded"), tr("Save all")};
        if (wav != W::None) {
            Item i = item(QStringLiteral("Common/SaveNone"), QStringLiteral("Saving"), QStringLiteral("Save .wav files"),
                          QStringLiteral("mainwindow.cpp:1867-1869"), wavNames.value(int(wav)), wavNames.value(int(m_cur.saving.wav)));
            i.apply = [wav](Ft8ToolConfig& c) { c.saving.wav = wav; };
            items.append(i);
        }
        const A allTxt = flag("disableWritingOfAllTxt", false) ? A::Disabled
                       : flag("splitAllTxtYearly", false) ? A::Yearly
                       : flag("splitAllTxtMonthly", false) ? A::Monthly : A::NoSplit;
        const QStringList allNames = {tr("Don't split"), tr("Split yearly"), tr("Split monthly"), tr("Disable writing")};
        if (allTxt != A::NoSplit) {
            Item i = item(QStringLiteral("Common/actionDontSplitALLTXT"), QStringLiteral("Saving"), QStringLiteral("ALL.TXT"),
                          QStringLiteral("mainwindow.cpp:1832-1835"), allNames.value(int(allTxt)), allNames.value(int(m_cur.saving.allTxt)));
            i.apply = [allTxt](Ft8ToolConfig& c) { c.saving.allTxt = allTxt; };
            items.append(i);
        }
    }

    // mainwindow.cpp:1994-1995 "pwrBandTxMemory" and "pwrBandTuneMemory" in the Common group: a QVariantHash of band -> value
    // (the same names in the Configuration group are the two check boxes).
    void powerTables()
    {
        struct T { const char* key; const char* name; int line; QMap<QString, int> Ft8ToolConfig::Transmit::*field; };
        const T tables[] = {
            {"pwrBandTxMemory", "Remembered Pwr by band: Transmit", 1994, &Ft8ToolConfig::Transmit::pwrBandTxTable},
            {"pwrBandTuneMemory", "Remembered Pwr by band: Tune", 1995, &Ft8ToolConfig::Transmit::pwrBandTuneTable},
        };
        for (const T& t : tables) {
            const QString path = QStringLiteral("Common/") + QLatin1String(t.key);
            use(path);
            if (!m_src.has(path)) continue;
            const QVariantHash hash = m_src.value(path).toHash();
            QMap<QString, int> table;
            QStringList details;
            for (auto it = hash.cbegin(); it != hash.cend(); ++it) {
                bool ok = false;
                const int v = it.value().toInt(&ok);
                if (ok) table.insert(it.key(), v);
            }
            if (table.isEmpty()) continue;
            for (auto it = table.cbegin(); it != table.cend(); ++it) details.append(QStringLiteral("%1: %2").arg(it.key()).arg(it.value()));
            auto field = t.field;
            Item i = item(path, QStringLiteral("Transmit"), tr(t.name), QStringLiteral("mainwindow.cpp:%1").arg(t.line),
                          tr("%1 bands").arg(table.size()), tr("%1 bands").arg((m_cur.transmit.*field).size()));
            i.details = details;
            i.apply = [field, table](Ft8ToolConfig& c) { c.transmit.*field = table; };
            items.append(i);
        }
    }

    // Configuration.cpp:2655 "CloudLogApiKey" and :2501 "EQSLPasswd": plain text in the ini file. Masked, unchecked, and
    // stored in the keychain only. Without a keychain they are not offered.
    void secrets()
    {
        struct S { const char* key; Secret kind; const char* name; int line; };
        const S list[] = {
            {"CloudLogApiKey", Secret::CloudlogApiKey, "Cloudlog API Key", 2655},
            {"EQSLPasswd", Secret::EqslPassword, "eQSL Password", 2501},
        };
        for (const S& s : list) {
            const QString path = QStringLiteral("Configuration/") + QLatin1String(s.key);
            use(path);
            const QString value = textOf(m_src.value(path));
            if (value.isEmpty()) continue;
            if (!m_secretsAvailable) {
                declined.append({path, tr("no keychain is available to keep it")});
                continue;
            }
            Item i = item(path, QStringLiteral("Logging"), tr(s.name), QStringLiteral("Configuration.cpp:%1").arg(s.line),
                          tr("(hidden)"), tr("(in the keychain)"));   // not even its length
            i.secret = s.kind;
            i.secretValue = value;
            i.checkedByDefault = false;
            items.append(i);
        }
    }

    // What this tool does not take over although the key is mapped or looked at, and why.
    void decline()
    {
        struct D { const char* path; const char* reason; };
        const D list[] = {
            {"Configuration/AcceptUDPRequests", "lets another program start a transmission"},
            {"Configuration/MonitorOFF", "the window always starts decoding when it opens"},
            {"Configuration/SuperFox", "SuperFox is not in this tool"},
            {"Configuration/HighlightOrange", "the Wanted list is always used"},
            {"Configuration/HighlightBlue", "the Wanted list is always used"},
            {"Configuration/alert_DXcall", "not built (the DX call alert)"},
            {"Configuration/alert_QSYmessage", "not built (QSY messages)"},
            {"Configuration/SaveDir", "WSJT-X's own folder for its .wav files"},
            {"Configuration/AzElDir", "WSJT-X's own folder"},
            {"Configuration/WaterfallPalette", "the palettes differ"},
            {"WideGraph/WaterfallPalette", "the palettes differ"},
            {"Configuration/AlignDistanceAzimuth", "always on here"},
        };
        for (const D& d : list) {
            if (consumed.contains(QString::fromLatin1(d.path)) || !m_src.has(QString::fromLatin1(d.path))) continue;
            use(QString::fromLatin1(d.path));
            declined.append({QString::fromLatin1(d.path), tr(d.reason)});
        }
    }

    Source m_src;
    Ft8ToolConfig m_cur;
    bool m_secretsAvailable;
};

// The reason an unmapped key is not imported.
QString reasonFor(const QString& key)
{
    const QString group = key.section(QLatin1Char('/'), 0, 0);
    const QString leaf = key.section(QLatin1Char('/'), -1);
    const QString lower = leaf.toLower();
    if (group == QLatin1String("Tune")) return tr("WSJT-X's own audio tuning");
    if (lower.contains(QLatin1String("geometry")) || lower == QLatin1String("state") || lower == QLatin1String("splitterstate")
        || lower.endsWith(QLatin1String("displayed")) || group == QLatin1String("ExportCabrillo") || lower == QLatin1String("mrudir")
        || lower == QLatin1String("guitab") || lower == QLatin1String("showmenus") || lower == QLatin1String("swlview")
        || lower == QLatin1String("largertabwidget") || lower == QLatin1String("hidpi") || lower == QLatin1String("darkstyle")
        || lower == QLatin1String("font") || lower == QLatin1String("hidecontrols") || lower == QLatin1String("bandbuttons")
        || lower == QLatin1String("vhfuhfbuttons") || lower == QLatin1String("plotwidth") || lower == QLatin1String("percent2d"))
        return tr("window layout");
    static const QStringList rig = {QStringLiteral("rig"), QStringLiteral("dtr"), QStringLiteral("rts"), QStringLiteral("polling"),
                                    QStringLiteral("splitmode"), QStringLiteral("datamode"), QStringLiteral("tciaudio"),
                                    QStringLiteral("txaudiosource"), QStringLiteral("pttmethod"), QStringLiteral("pttport"),
                                    QStringLiteral("outbufsize"), QStringLiteral("calibrationintercept"),
                                    QStringLiteral("calibrationslopeppm"), QStringLiteral("rxbandwidth"), QStringLiteral("volume"),
                                    QStringLiteral("lowsidelobes"), QStringLiteral("hamlibbackedup")};
    if (rig.contains(lower) || lower.startsWith(QLatin1String("cat")) || lower.startsWith(QLatin1String("sound"))
        || lower.startsWith(QLatin1String("audio")) || lower.startsWith(QLatin1String("hamlib")) || lower.startsWith(QLatin1String("ptt"))
        || lower.startsWith(QLatin1String("voice")))
        return tr("the radio, CAT, PTT and audio devices belong to AetherSDR");
    static const QStringList modes = {QStringLiteral("jt65"), QStringLiteral("jt9"), QStringLiteral("jt4"), QStringLiteral("msk144"),
                                      QStringLiteral("q65"), QStringLiteral("fst4"), QStringLiteral("wspr"), QStringLiteral("echo"),
                                      QStringLiteral("submode"), QStringLiteral("trperiod"), QStringLiteral("ftol"),
                                      QStringLiteral("shmsgs"), QStringLiteral("fast9"), QStringLiteral("fastmode"),
                                      QStringLiteral("2tonespacing"), QStringLiteral("4tonespacing"), QStringLiteral("alignsteps"),
                                      QStringLiteral("ntrials"), QStringLiteral("aggressive"), QStringLiteral("maxdrift"),
                                      QStringLiteral("minsync"), QStringLiteral("swl"), QStringLiteral("txfreqfox"),
                                      QStringLiteral("cqtxfreq"), QStringLiteral("pcttx"), QStringLiteral("roundrobin"),
                                      QStringLiteral("blanker"), QStringLiteral("phaseequalizationcoefficients"),
                                      QStringLiteral("skedfreq"), QStringLiteral("dbm"), QStringLiteral("score"),
                                      QStringLiteral("nosuffix"), QStringLiteral("noowncall"), QStringLiteral("bandhopping"),
                                      QStringLiteral("uploadspots"), QStringLiteral("autoclearavg"), QStringLiteral("jt65ap"),
                                      QStringLiteral("fullduplexmode"), QStringLiteral("decode52"), QStringLiteral("vhfuhf")};
    for (const QString& m : modes)
        if (lower.contains(m)) return tr("another mode's setting");
    if (lower.startsWith(QLatin1String("otp")) || lower == QLatin1String("showotp")) return tr("OTP is not built");
    return tr("no equivalent in AetherSDR's FT8 tool");
}

int pageRank(const QString& page)
{
    static const QStringList order = {QStringLiteral("Station"), QStringLiteral("Decoder"), QStringLiteral("Decode Lists"),
                                      QStringLiteral("Waterfall"), QStringLiteral("Colors"), QStringLiteral("Filters"),
                                      QStringLiteral("Alerts"), QStringLiteral("Frequencies"), QStringLiteral("Transmit"),
                                      QStringLiteral("Tx Macros"), QStringLiteral("Saving"),
                                      QStringLiteral("Special Operating Activity"), QStringLiteral("Logging"),
                                      QStringLiteral("Network Services")};
    const int i = int(order.indexOf(page));
    return i < 0 ? int(order.size()) : i;
}

// A copy of the file in a temp directory: WSJT-X's own file is only ever read.
bool copyOf(const QString& path, QTemporaryDir* dir, QString* copy, QString* error)
{
    if (!dir->isValid()) {
        *error = tr("No temporary folder to read a copy in");
        return false;
    }
    if (!QFileInfo(path).isFile()) {
        *error = tr("There is no file at %1").arg(QDir::toNativeSeparators(path));
        return false;
    }
    *copy = dir->filePath(QStringLiteral("WSJT-X.ini"));
    if (!QFile::copy(path, *copy)) {
        *error = tr("Could not read %1").arg(QDir::toNativeSeparators(path));
        return false;
    }
    QFile::setPermissions(*copy, QFile::ReadOwner | QFile::WriteOwner);
    return true;
}

QStringList configurationNames(QSettings& s)
{
    s.beginGroup(QStringLiteral("MultiSettings"));
    const QString name = s.value(QStringLiteral("CurrentName")).toString();
    QStringList others = s.childGroups();
    s.endGroup();
    const QString current = name.isEmpty() ? QStringLiteral("Default") : name;
    QStringList out = {current};
    for (const QString& o : others) if (o != current) out.append(o);
    return out;
}

} // namespace

QString Ft8WsjtxImport::defaultPath()
{
#if defined(Q_OS_MACOS)
    return QDir::homePath() + QStringLiteral("/Library/Preferences/WSJT-X.ini");
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/WSJT-X/WSJT-X.ini");
#else
    return QDir::homePath() + QStringLiteral("/.config/WSJT-X.ini");
#endif
}

QStringList Ft8WsjtxImport::configurations(const QString& path, QString* error)
{
    registerWireTypes();
    QTemporaryDir dir;
    QString copy, why;
    if (!copyOf(path, &dir, &copy, &why)) {
        if (error) *error = why;
        return {};
    }
    QSettings s(copy, QSettings::IniFormat);
    if (s.status() != QSettings::NoError) {
        if (error) *error = tr("%1 is not a readable settings file").arg(QDir::toNativeSeparators(path));
        return {};
    }
    return configurationNames(s);
}

Ft8WsjtxImport::Scan Ft8WsjtxImport::scan(const QString& path, const QString& configuration, const Ft8ToolConfig& current,
                                          bool secretsAvailable)
{
    registerWireTypes();
    Scan out;
    QTemporaryDir dir;
    QString copy;
    if (!copyOf(path, &dir, &copy, &out.error)) return out;
    QSettings s(copy, QSettings::IniFormat);
    if (s.status() != QSettings::NoError) {
        out.error = tr("%1 is not a readable settings file").arg(QDir::toNativeSeparators(path));
        return out;
    }
    out.configurations = configurationNames(s);
    out.configuration = configuration.isEmpty() ? out.configurations.first() : configuration;
    if (!out.configurations.contains(out.configuration)) {
        out.error = tr("The file has no configuration named %1").arg(out.configuration);
        return out;
    }
    Source src;
    src.s = &s;
    if (out.configuration != out.configurations.first())
        src.prefix = QStringLiteral("MultiSettings/%1/").arg(out.configuration);

    Builder b(src, current, secretsAvailable);
    b.run();
    out.items = b.items;
    std::stable_sort(out.items.begin(), out.items.end(), [](const Item& x, const Item& y) { return pageRank(x.page) < pageRank(y.page); });
    out.notImported = b.declined;
    QSet<QString> declinedKeys;
    for (const NotImported& n : b.declined) declinedKeys.insert(n.key);
    QStringList keys = src.keys();
    keys.sort();
    for (const QString& k : keys)
        if (!b.consumed.contains(k) && !declinedKeys.contains(k)) out.notImported.append({k, reasonFor(k)});
    out.ok = true;
    return out;
}

Ft8WsjtxImport::Secrets Ft8WsjtxImport::apply(Ft8ToolConfig& config, const QList<Item>& accepted)
{
    Secrets secrets;
    for (const Item& i : accepted) {
        if (i.apply) i.apply(config);
        if (i.secret == Secret::CloudlogApiKey) { secrets.hasCloudlogApiKey = true; secrets.cloudlogApiKey = i.secretValue; }
        if (i.secret == Secret::EqslPassword) { secrets.hasEqslPassword = true; secrets.eqslPassword = i.secretValue; }
    }
    return secrets;
}

QStringList Ft8WsjtxImport::mappedKeys()
{
    QStringList keys;
    for (const Row& r : rows()) keys.append(QString::fromLatin1(r.path));
    keys += {QStringLiteral("Configuration/Region"), QStringLiteral("Common/Mode"), QStringLiteral("Configuration/DecodedTextFont"),
             QStringLiteral("Configuration/DecodeHighlighting"), QStringLiteral("Configuration/FrequenciesForRegionModes_v2"),
             QStringLiteral("Configuration/FrequenciesForRegionModes"), QStringLiteral("Configuration/stations"),
             QStringLiteral("Configuration/Macros"), QStringLiteral("Configuration/UDPInterface"),
             QStringLiteral("Configuration/HighlightOrangeCallsigns"), QStringLiteral("Configuration/HighlightBlueCallsigns"),
             QStringLiteral("Configuration/CloudLogApiKey"), QStringLiteral("Configuration/EQSLPasswd"),
             QStringLiteral("Common/pwrBandTxMemory"), QStringLiteral("Common/pwrBandTuneMemory"),
             QStringLiteral("Common/SaveNone"), QStringLiteral("Common/SaveDecoded"), QStringLiteral("Common/SaveAll"),
             QStringLiteral("Common/actionDontSplitALLTXT"), QStringLiteral("Common/splitAllTxtYearly"),
             QStringLiteral("Common/splitAllTxtMonthly"), QStringLiteral("Common/disableWritingOfAllTxt")};
    for (const char* p : {"Blacklist", "Whitelist", "Pass"})
        for (int n = 1; n <= 12; ++n) keys.append(QStringLiteral("Configuration/%1%2").arg(QLatin1String(p)).arg(n));
    for (const char* c : {"EU", "NA", "SA", "AS", "AF", "OC", "AN"}) keys.append(QStringLiteral("Common/Hide%1").arg(QLatin1String(c)));
    for (const char* k : {"HighlightB4", "HighlightToday", "HighlightIgnored", "HighlightTerritory1", "HighlightTerritory2",
                          "HighlightTerritory3", "HighlightTerritory4", "HighlightWhitelistEntries"})
        keys.append(QStringLiteral("Common/") + QLatin1String(k));
    for (const char* k : {"alert_CQ", "alert_MyCall", "alert_DXCC", "alert_DXCCOB", "alert_Grid", "alert_GridOB", "alert_Continent",
                          "alert_ContinentOB", "alert_CQZ", "alert_CQZOB", "alert_ITUZ", "alert_ITUZOB", "alert_Wanted"})
        keys.append(QStringLiteral("Configuration/") + QLatin1String(k));
    keys.removeDuplicates();
    return keys;
}

} // namespace AetherSDR

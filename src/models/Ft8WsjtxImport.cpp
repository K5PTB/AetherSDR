// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8WsjtxImport.h"

#include "models/Ft8Alerts.h"
#include "models/Ft8Contest.h"
#include "models/Ft8FrequencyList.h"

#include <QColor>
#include <QCoreApplication>
#include <QDataStream>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QIODevice>
#include <QSet>
#include <QStandardPaths>
#include <QVariant>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <tuple>
#include <type_traits>
#include <utility>

namespace AetherSDR {

namespace {

using Config = Ft8ToolConfig;
using Item = Ft8WsjtxImport::Item;
using Secrets = Ft8WsjtxImport::Secrets;
using Rule = Ft8ToolConfig::Highlight::Rule;

QString tr(const char* text)
{
    return QCoreApplication::translate("Ft8WsjtxImport", text);
}

QString onOff(bool on) { return on ? tr("on") : tr("off"); }

// ---- the file -------------------------------------------------------------------------------

// A value of the file: a text or a list of them, or the bytes of an "@Variant(...)".
struct Value {
    QStringList texts;
    QByteArray variant;
    // A text with a comma that was not quoted reads as a list.
    QString text() const { return texts.join(QStringLiteral(", ")); }
    bool isOn() const { return QVariant(text()).toBool(); }
};

// Another program's QSettings file in Qt's ini format, by "Group/Key". Our own settings are in AppSettings only
// (docs/agents/settings.md), so Qt's class is not used for this either, and nothing here can write to the file.
class IniFile {
public:
    void parse(const QByteArray& bytes)
    {
        QString group;
        for (const QByteArray& raw : bytes.split('\n')) {
            const QByteArray line = raw.trimmed();
            const qsizetype equals = line.indexOf('=');
            if (line.startsWith('[') && line.endsWith(']')) {
                const QByteArray title = line.mid(1, line.size() - 2).trimmed();
                group = title == "General" ? QString() : name(title) + QLatin1Char('/');   // Qt's name for no group
            } else if (!line.startsWith(';') && equals > 0) {
                m_values.insert(group + name(line.left(equals).trimmed()), value(QString::fromUtf8(line.mid(equals + 1))));
            }
        }
    }
    bool contains(const QString& key) const { return m_values.contains(key); }
    Value at(const QString& key) const { return m_values.value(key); }
    QStringList keys() const { return m_values.keys(); }
    // The names of the groups in `group`.
    QStringList groups(const QString& group) const
    {
        QStringList list;
        for (const QString& key : keys()) {
            if (!key.startsWith(group + QLatin1Char('/'))) continue;
            const QString rest = key.mid(group.size() + 1);
            const QString name = rest.section(QLatin1Char('/'), 0, 0);
            if (name != rest && !list.contains(name)) list.append(name);
        }
        return list;
    }

private:
    // Of a group or a key: "%20" or "%U20AC" is a character, and a backslash separates groups.
    static QString name(const QByteArray& raw)
    {
        QString out;
        for (qsizetype i = 0; i < raw.size(); ++i) {
            if (raw[i] == '%') {
                const bool wide = raw.mid(i + 1, 1) == "U";
                const QByteArray digits = raw.mid(i + (wide ? 2 : 1), wide ? 4 : 2);
                bool ok = false;
                const ushort code = digits.toUShort(&ok, 16);
                if (ok) {
                    out.append(QChar(code));
                    i += digits.size() + (wide ? 1 : 0);
                    continue;
                }
            }
            out.append(raw[i] == '\\' ? QLatin1Char('/') : QLatin1Char(raw[i]));
        }
        return out;
    }

    static int digit(QChar c, int base)
    {
        const int d = c.isDigit() ? c.digitValue() : c >= QLatin1Char('a') && c <= QLatin1Char('f') ? c.unicode() - 'a' + 10
                    : c >= QLatin1Char('A') && c <= QLatin1Char('F') ? c.unicode() - 'A' + 10 : 99;
        return d < base ? d : -1;
    }

    static Value value(const QString& raw)
    {
        Value out;
        QString text;
        qsizetype kept = 0;   // blanks after this are not part of the text
        bool quoted = false;
        const auto finish = [&] {
            text.truncate(kept);
            out.texts.append(text);
            text.clear();
            kept = 0;
        };
        for (qsizetype i = 0; i < raw.size(); ++i) {
            const QChar c = raw[i];
            if (c == QLatin1Char('"')) {
                quoted = !quoted;
                kept = text.size();
            } else if (c == QLatin1Char('\\') && i + 1 < raw.size()) {
                const QChar next = raw[++i];
                const qsizetype control = QLatin1String("abfnrtv").indexOf(next);
                const int base = next == QLatin1Char('x') ? 16 : digit(next, 8) >= 0 ? 8 : 0;
                if (control >= 0) {
                    text.append(QLatin1Char("\a\b\f\n\r\t\v"[control]));
                } else if (base > 0) {
                    if (base == 8) --i;
                    uint code = 0;
                    while (i + 1 < raw.size() && digit(raw[i + 1], base) >= 0) code = code * uint(base) + uint(digit(raw[++i], base));
                    text.append(QChar(ushort(code)));
                } else {
                    text.append(next);
                }
                kept = text.size();
            } else if (c == QLatin1Char(',') && !quoted) {
                finish();
            } else if (quoted || !c.isSpace()) {
                text.append(c);
                kept = text.size();
            } else if (!text.isEmpty()) {
                text.append(c);
            }
        }
        finish();
        const QString first = out.texts.first();
        if (out.texts.size() == 1 && first == QLatin1String("@Invalid()")) out.texts.clear();   // an empty list
        if (out.texts.size() == 1 && first.startsWith(QLatin1String("@Variant(")) && first.endsWith(QLatin1Char(')')))
            out.variant = first.mid(9, first.size() - 10).toLatin1();
        for (QString& t : out.texts)
            if (t.startsWith(QLatin1String("@@"))) t.remove(0, 1);   // a text that starts with one
        return out;
    }

    QHash<QString, Value> m_values;
};

// ---- WSJT-X's own types ---------------------------------------------------------------------

// A type's name, and an enumerator, which is written as its name (qt_helpers.hpp:64-90).
QString readName(QDataStream& s)
{
    quint32 size = 0;   // with the closing NUL
    s >> size;
    if (size == 0 || size > 64) {
        s.setStatus(QDataStream::ReadCorruptData);
        return QString();
    }
    QByteArray name(int(size), '\0');
    if (s.readRawData(name.data(), int(size)) != int(size)) s.setStatus(QDataStream::ReadPastEnd);
    return QString::fromLatin1(name.constData());
}

// Reads `v` with `read`, which gets the stream after the type's name and says whether it understood everything.
template <typename Read>
bool parse(const Value& v, Read read)
{
    QDataStream s(v.variant);
    s.setVersion(QDataStream::Qt_4_0);   // QSettings' own
    quint32 type = 0;
    s >> type;
    if (s.status() != QDataStream::Ok || type != 127) return false;   // 127: a type of the program's own
    readName(s);
    return s.status() == QDataStream::Ok && read(s) && s.status() == QDataStream::Ok;
}

template <typename ReadOne>
bool parseList(const Value& v, ReadOne readOne)
{
    return parse(v, [&](QDataStream& s) {
        quint32 count = 0;
        s >> count;
        for (quint32 i = 0; i < count && s.status() == QDataStream::Ok; ++i)
            if (!readOne(s)) return false;
        return true;
    });
}

// IARURegions::Region; -1 for none of its names.
int regionFrom(const QString& name)
{
    return int(QStringList{QStringLiteral("ALL"), QStringLiteral("R1"), QStringLiteral("R2"), QStringLiteral("R3")}.indexOf(name));
}

// A row of FrequencyList_v2_101 (FrequencyList.cpp:430-452), or of the older list, which has the first three fields.
bool readFrequency(QDataStream& s, bool older, Ft8FrequencyItem* out)
{
    quint64 hz = 0;
    s >> hz;
    const QString mode = readName(s);
    const int region = regionFrom(readName(s));
    if (s.status() != QDataStream::Ok || region < 0) return false;
    out->hz = qint64(hz);
    out->region = region;
    out->mode = QStringLiteral("All");   // "ALL" in the file; an unknown one reads as the first, as in WSJT-X
    for (const QString& known : Ft8FrequencyList::modes())
        if (known.compare(mode, Qt::CaseInsensitive) == 0) out->mode = known;
    if (older) return true;
    s >> out->start >> out->end >> out->description >> out->source >> out->preferred;
    for (QDateTime* t : {&out->start, &out->end}) *t = t->isValid() ? t->toUTC() : QDateTime();
    return true;
}

// DecodeHighlightingModel::HighlightInfo (DecodeHighlightingModel.cpp:80-94). A color is invalid when none is set.
struct Highlight {
    QString type;
    bool enabled = false;
    QColor foreground;
    QColor background;
};

bool readHighlight(QDataStream& s, Highlight* out)
{
    const auto brush = [&s](QColor* color) {
        quint8 style = 0;
        s >> style >> *color;
        if (style == Qt::NoBrush) *color = QColor();
        return style < Qt::LinearGradientPattern;   // a gradient or a picture has more, which no rule here can show
    };
    out->type = readName(s);
    s >> out->enabled;
    return brush(&out->foreground) && brush(&out->background);
}

// ---- the plain settings ---------------------------------------------------------------------

struct Row {
    const char* key;
    const char* page;
    const char* name;
    QVariant standard;        // WSJT-X's default, of the field's type
    std::function<void(Config&, const QVariant&)> set;
    std::function<QVariant(const Config&)> get;
    QStringList names;        // of an int's values, the first one for `first`
    int first;
};

template <typename Standard, typename Field>
Row row(const char* key, const char* page, const char* name, Standard standard, Field field, const char* names = "", int first = 0)
{
    using T = std::remove_reference_t<decltype(field(std::declval<Config&>()))>;
    return {key, page, name, QVariant::fromValue<T>(T(standard)),
            [field](Config& c, const QVariant& v) { field(c) = v.value<T>(); },
            [field](const Config& c) { return QVariant::fromValue<T>(field(c)); },
            QString::fromLatin1(names).split(QLatin1Char('|'), Qt::SkipEmptyParts), first};
}

#define FIELD(path) [](auto& c) -> auto& { return c.path; }

// The defaults are those of Configuration::impl::read_settings, MainWindow::readSettings, LogQSO::loadSettings,
// ExportCabrillo::read_settings and the WideGraph constructor.
const QList<Row>& rows()
{
    static const QString none;
    static const QList<Row> list = {
        row("Configuration/MyCall", "Station", "My Call", none, FIELD(station.myCall)),
        row("Configuration/MyGrid", "Station", "My Grid", none, FIELD(station.myGrid)),
        row("Configuration/AutoGrid", "Station", "AutoGrid", false, FIELD(station.autoGrid)),

        row("Common/NDepth", "Decoder", "Decode depth", 3, FIELD(decoder.depth), "Fast|Normal|Deep", 1),
        row("Common/FT8AP", "Decoder", "Enable AP", false, FIELD(decoder.enableAp)),
        row("Common/RxFreq", "Decoder", "Rx offset (Hz)", 1500, FIELD(decoder.rxOffsetHz)),
        row("Common/DisableClicksOnWaterfall", "Decoder", "Disable clicks on waterfall", false, FIELD(decoder.disableWaterfallClicks)),
        row("Common/reduceFalseDecodes", "Decoder", "Reduce false decodes", false, FIELD(decoder.reduceFalseDecodes)),
        row("Common/HideAPInfo", "Decoder", "Hide AP information", false, FIELD(decoder.hideAp)),
        row("Common/MultithreadedFT8decoder", "Decoder", "Use multithreaded FT8 decoder", false, FIELD(decoder.multithread.enabled)),
        row("Common/FT8threads", "Decoder", "Number of threads (0: Auto)", 0, FIELD(decoder.multithread.threads)),
        row("Common/NFT8Cycles", "Decoder", "Decoding cycles", 3, FIELD(decoder.multithread.cycles)),
        row("Common/FT8Sensitivity", "Decoder", "Decoder sensitivity", 3, FIELD(decoder.multithread.sensitivity),
            "Minimum|Use low thresholds|Use subpass", 1),
        row("Common/FT8DecoderStart", "Decoder", "Decoder start", 3, FIELD(decoder.multithread.decoderStart),
            "2-Stage|3-Stage|Early|Normal|Late"),
        row("Common/NFT8QSORXfreqSensitivity", "Decoder", "QSO RX freq sensitivity", 3, FIELD(decoder.multithread.rxFreqSensitivity),
            "Low|Medium|High", 1),
        row("Common/FT8WideDXCallSearch", "Decoder", "Wideband DX Call search", true, FIELD(decoder.multithread.wideDxSearch)),
        row("Common/HideFT8Dupes", "Decoder", "Hide FT8 dupe messages", true, FIELD(decoder.multithread.hideDupes)),

        row("Configuration/DecodesFromTop", "Decode Lists", "Start new period decodes at top", false, FIELD(display.decodesFromTop)),
        row("Configuration/InsertBlank", "Decode Lists", "Blank line between decoding periods", true, FIELD(display.insertBlank)),
        row("Configuration/DetailedBlank", "Decode Lists", "Show blank line with time stamp", true, FIELD(display.detailedBlank)),
        row("Configuration/DXCCEntity", "Decode Lists", "Show DXCC, grid, and worked-before status", true, FIELD(display.showDxcc)),
        row("Configuration/PrincipalPrefix", "Decode Lists", "Show principal prefix instead of country name", false, FIELD(display.principalPrefix)),
        row("Configuration/AlwaysShowCountryNames", "Decode Lists", "Show DXCC for all messages", false, FIELD(display.dxccAllMessages)),
        row("Configuration/Miles", "Decode Lists", "Display distance in miles", false, FIELD(display.miles)),
        row("Configuration/showDistance", "Decode Lists", "Show distance in messages with grid", false, FIELD(display.showDistance)),
        row("Configuration/showAzimuth", "Decode Lists", "Show azimuth in messages with grid", false, FIELD(display.showAzimuth)),
        row("Configuration/erase_BandActivity", "Decode Lists", "Erase decodes after band change", false, FIELD(display.eraseOnBandChange)),
        row("Configuration/Tx2QSO", "Decode Lists", "Tx messages to Rx frequency window", true, FIELD(display.txToRxPane)),
        row("Configuration/AlternateEraseButtonBehavior", "Decode Lists", "Alternate Erase button behavior", true, FIELD(display.alternateErase)),

        row("WideGraph/StartFreq", "Waterfall", "Start (Hz)", 0, FIELD(waterfall.startHz)),

        row("Configuration/HighlightByMode", "Colors", "Highlight by Mode", false, FIELD(highlight.byMode)),
        row("Configuration/IncludeWAEEntities", "Colors", "Include extra WAE entities", false, FIELD(highlight.includeWae)),
        row("Configuration/OnlyFieldsSought", "Colors", "Only grid Fields sought", false, FIELD(highlight.onlyFields)),
        row("Configuration/Highlight73", "Colors", "Highlight also messages with 73 or RR73", true, FIELD(highlight.also73)),
        row("Configuration/LotWDaysSinceLastUpload", "Colors", "Age of last upload less than (days)", 365, FIELD(highlight.lotwDays)),

        row("Configuration/Blacklisted", "Filters", "Hide messages containing the following callsigns or keywords", false, FIELD(filters.hideListOn)),
        row("Configuration/Whitelisted", "Filters", "Show only messages containing the following callsigns or keywords", false, FIELD(filters.showOnlyOn)),
        row("Configuration/AlwaysPass", "Filters", "Always pass messages with the following keywords", false, FIELD(filters.alwaysPassOn)),
        row("Configuration/FiltersForWord2", "Filters", "Apply filters only to the callsigns of the calling stations", false, FIELD(filters.callingOnly)),
        row("Configuration/TwoDays", "Filters", "\"Worked today\" also means yesterday", false, FIELD(filters.twoDays)),
        row("Configuration/FiltersForWaitAndPounceOnly", "Filters", "Use filters for Wait and Pounce, CQ: First, etc. only", false, FIELD(filters.forWaitAndPounceOnly)),
        row("Configuration/Territory1", "Filters", "Territory 1", none, FIELD(filters.territory[0])),
        row("Configuration/Territory2", "Filters", "Territory 2", none, FIELD(filters.territory[1])),
        row("Configuration/Territory3", "Filters", "Territory 3", none, FIELD(filters.territory[2])),
        row("Configuration/Territory4", "Filters", "Territory 4", none, FIELD(filters.territory[3])),
        row("Common/CQonly", "Filters", "CQ only", false, FIELD(filters.cqOnly)),
        row("Common/BypassFilters", "Filters", "BP (bypass the filters)", false, FIELD(filters.bypass)),
        row("Common/HideB4", "Filters", "Hide stations: worked before on band", false, FIELD(filters.hideWorkedBand)),
        row("Common/HideToday", "Filters", "Hide stations: worked today or yesterday", false, FIELD(filters.hideWorkedToday)),
        row("Common/HideIgnored", "Filters", "Hide stations: from the Ignore List", false, FIELD(filters.hideIgnored)),
        row("Common/HideTerritory1", "Filters", "Hide stations: Territory 1", false, FIELD(filters.hideTerritory[0])),
        row("Common/HideTerritory2", "Filters", "Hide stations: Territory 2", false, FIELD(filters.hideTerritory[1])),
        row("Common/HideTerritory3", "Filters", "Hide stations: Territory 3", false, FIELD(filters.hideTerritory[2])),
        row("Common/HideTerritory4", "Filters", "Hide stations: Territory 4", false, FIELD(filters.hideTerritory[3])),
        row("Common/IgnoreB4", "Filters", "Ignore stations: worked before on band", false, FIELD(filters.ignoreWorkedBand)),
        row("Common/IgnoreToday", "Filters", "Ignore stations: worked today or yesterday", false, FIELD(filters.ignoreWorkedToday)),
        row("Common/IgnoreIgnored", "Filters", "Ignore stations: from the Ignore List", false, FIELD(filters.ignoreIgnored)),

        row("Configuration/alert_Enabled", "Alerts", "Enable Audio Alerts", false, FIELD(alerts.enabled)),

        row("Configuration/MonitorLastUsed", "Transmit", "Monitor returns to last used frequency", false, FIELD(transmit.monitorLastUsed)),
        row("Configuration/TxWatchdog", "Transmit", "Tx watchdog (minutes, 0: Disabled)", 6, FIELD(transmit.watchdogMinutes)),
        row("Configuration/TuneWatchdog", "Transmit", "Tune watchdog", true, FIELD(transmit.tuneWatchdog)),
        row("Configuration/TuneWatchdogTime", "Transmit", "Tune watchdog (seconds)", 90, FIELD(transmit.tuneWatchdogS)),
        row("Configuration/73TxDisable", "Transmit", "Disable Tx after sending 73", true, FIELD(transmit.disableTxAfter73)),
        row("Configuration/QuickCall", "Transmit", "Double-click on call sets Tx enable", true, FIELD(transmit.quickCall)),
        row("Configuration/ForceCallFirst", "Transmit", "Calling CQ forces Call 1st", false, FIELD(transmit.forceCall1st)),
        row("Configuration/TxQSYAllowed", "Transmit", "Allow Tx frequency changes while transmitting", false, FIELD(transmit.allowTxQsy)),
        row("Configuration/set_RXtoTX", "Transmit", "Set Rx frequency to Tx frequency after QSO", false, FIELD(transmit.rxToTxAfterQso)),
        row("Configuration/clear_DXcall", "Transmit", "Clear DX Call after QSO", false, FIELD(transmit.clearDxCall)),
        row("Configuration/clear_DXgrid", "Transmit", "Clear DX Grid after QSO", false, FIELD(transmit.clearDxGrid)),
        row("Configuration/ProgressBarRed", "Transmit", "Turn progress bar red while transmitting", true, FIELD(transmit.progressRed)),
        row("Configuration/AlternateBindings", "Transmit", "Alternate F1-F6 bindings", false, FIELD(transmit.alternateBindings)),
        row("Configuration/TxDelay", "Transmit", "Tx delay (s)", 0.2, FIELD(transmit.txDelayS)),
        row("Configuration/WaitFeaturesEnabled", "Transmit", "Enable Wait features", true, FIELD(transmit.waitFeatures)),
        row("Common/AutoSeq", "Transmit", "Auto Seq", false, FIELD(transmit.autoSeq)),
        row("MainWindow/RespondCQ", "Transmit", "Respond", 0, FIELD(transmit.respondCq), "CQ: None|CQ: First|CQ: Max Dist|CQ: Max dB|CQ: Min dB"),
        row("Common/HoldTxFreq", "Transmit", "Hold Tx Freq", false, FIELD(transmit.holdTxFreq)),
        row("MainWindow/TxFirst", "Transmit", "Tx even/1st", false, FIELD(transmit.txFirst)),
        row("Common/RR73", "Transmit", "Tx4 is RR73 and not RRR", false, FIELD(transmit.sendRR73)),
        row("Common/TxFreq", "Transmit", "Tx offset (Hz)", 1500, FIELD(transmit.txOffsetHz)),
        row("Common/OutAttenuation", "Transmit", "Pwr slider (tenths of a dB below full)", 0, FIELD(transmit.outAttenuation)),
        row("Configuration/pwrBandTxMemory", "Transmit", "Remember power settings by band: Transmit", false, FIELD(transmit.pwrBandTxMemory)),
        row("Configuration/pwrBandTuneMemory", "Transmit", "Remember power settings by band: Tune", false, FIELD(transmit.pwrBandTuneMemory)),

        row("Configuration/Field_Day_Exchange", "Special Operating Activity", "Field Day exchange", none, FIELD(contest.fieldDayExchange)),
        row("Configuration/RTTY_Exchange", "Special Operating Activity", "FT Roundup exchange", none, FIELD(contest.rttyExchange)),
        row("Configuration/Individual_Contest_Name", "Special Operating Activity", "CQ with individual contest name", false, FIELD(contest.individualContestName)),
        row("Configuration/Contest_Name", "Special Operating Activity", "Contest name", none, FIELD(contest.contestName)),
        row("MainWindow/SerialNumber", "Special Operating Activity", "The next serial number", 1, FIELD(transmit.serialNumber)),
        row("ExportCabrillo/Location", "Special Operating Activity", "Cabrillo: Location", none, FIELD(contest.cabrillo.location)),
        row("ExportCabrillo/Contest", "Special Operating Activity", "Cabrillo: Contest", none, FIELD(contest.cabrillo.contest)),
        row("ExportCabrillo/Callsign", "Special Operating Activity", "Cabrillo: Callsign", none, FIELD(contest.cabrillo.callsign)),
        row("ExportCabrillo/Category-Operator", "Special Operating Activity", "Cabrillo: Category-Operator", none, FIELD(contest.cabrillo.categoryOperator)),
        row("ExportCabrillo/Category-Transmitter", "Special Operating Activity", "Cabrillo: Category-Transmitter", none, FIELD(contest.cabrillo.categoryTransmitter)),
        row("ExportCabrillo/Category-Power", "Special Operating Activity", "Cabrillo: Category-Power", none, FIELD(contest.cabrillo.categoryPower)),
        row("ExportCabrillo/Category-Assisted", "Special Operating Activity", "Cabrillo: Category-Assisted", none, FIELD(contest.cabrillo.categoryAssisted)),
        row("ExportCabrillo/Category-Band", "Special Operating Activity", "Cabrillo: Category-Band", none, FIELD(contest.cabrillo.categoryBand)),
        row("ExportCabrillo/Claimed-Score", "Special Operating Activity", "Cabrillo: Claimed-Score", none, FIELD(contest.cabrillo.claimedScore)),
        row("ExportCabrillo/Operators", "Special Operating Activity", "Cabrillo: Operators", none, FIELD(contest.cabrillo.operators)),
        row("ExportCabrillo/Club", "Special Operating Activity", "Cabrillo: Club", none, FIELD(contest.cabrillo.club)),
        row("ExportCabrillo/Name", "Special Operating Activity", "Cabrillo: Name", none, FIELD(contest.cabrillo.name)),
        row("ExportCabrillo/Address1", "Special Operating Activity", "Cabrillo: Address", none, FIELD(contest.cabrillo.address1)),
        row("ExportCabrillo/Address2", "Special Operating Activity", "Cabrillo: Address, second line", none, FIELD(contest.cabrillo.address2)),
        row("Common/RxAll", "Special Operating Activity", "Hound: Rx All Freqs", false, FIELD(contest.houndRxAll)),

        row("Common/RemoveAudioFiles", "Saving", "Remove saved files after 30 days", false, FIELD(saving.removeOld)),

        row("Configuration/PromptToLog", "Logging", "Prompt me to log QSO", false, FIELD(logging.promptToLog)),
        row("Configuration/AutoLog", "Logging", "Log automatically", true, FIELD(logging.autoLog)),
        row("Configuration/ContestingOnly", "Logging", "Contesting only", true, FIELD(logging.contestingOnly)),
        row("Configuration/OpCall", "Logging", "Op Call", none, FIELD(logging.opCall)),
        row("Configuration/dBtoComments", "Logging", "dB reports to comments", false, FIELD(logging.reportInComments)),
        row("Configuration/specOptoComments", "Logging", "Special operating activity to comments", false, FIELD(logging.contestInComments)),
        row("Configuration/Log4digitGrids", "Logging", "Log 4-digit grids", false, FIELD(logging.log4DigitGrids)),
        row("Configuration/ZZ00", "Logging", "Fill missing grids with 'ZZ00'", false, FIELD(logging.zz00)),
        row("Configuration/CloudLog", "Logging", "Cloudlog or Wavelog: Upload each logged QSO", false, FIELD(logging.cloudlog)),
        row("Configuration/CloudLogApiUrl", "Logging", "Cloudlog or Wavelog: API URL", none, FIELD(logging.cloudlogUrl)),
        row("Configuration/CloudLogStationID", "Logging", "Cloudlog or Wavelog: Station ID", 1, FIELD(logging.cloudlogStationId)),
        row("Configuration/EQSLSend", "Logging", "eQSL.cc: Upload each logged QSO", false, FIELD(logging.eqsl)),
        row("Configuration/EQSLUser", "Logging", "eQSL.cc: Username", none, FIELD(logging.eqslUser)),
        row("Configuration/EQSLNick", "Logging", "eQSL.cc: QTH", none, FIELD(logging.eqslNick)),
        row("Configuration/BroadcastToN1MM", "Logging", "Enable logged contact ADIF broadcast", false, FIELD(logging.n1mm)),
        row("Configuration/N1MMServer", "Logging", "Secondary UDP Server: IP address", "127.0.0.1", FIELD(logging.n1mmServer)),
        row("Configuration/N1MMServerPort", "Logging", "Secondary UDP Server: port number", 2333, FIELD(logging.n1mmPort)),
        row("LogQSO/SaveTxPower", "Logging", "Log QSO: keep the Tx power", false, FIELD(logging.remember.saveTxPower)),
        row("LogQSO/SaveComments", "Logging", "Log QSO: keep the comments", false, FIELD(logging.remember.saveComments)),
        row("LogQSO/SavePropMode", "Logging", "Log QSO: keep the propagation mode", false, FIELD(logging.remember.savePropMode)),
        row("LogQSO/SaveSatellite", "Logging", "Log QSO: keep the satellite", false, FIELD(logging.remember.saveSatellite)),
        row("LogQSO/SaveSatMode", "Logging", "Log QSO: keep the satellite mode", false, FIELD(logging.remember.saveSatMode)),
        row("LogQSO/SaveFreqRx", "Logging", "Log QSO: keep the Rx frequency", false, FIELD(logging.remember.saveFreqRx)),
        row("LogQSO/TxPower", "Logging", "Log QSO: Tx power", none, FIELD(logging.remember.txPower)),
        row("LogQSO/LogComments", "Logging", "Log QSO: comments", none, FIELD(logging.remember.comments)),
        row("LogQSO/PropMode", "Logging", "Log QSO: propagation mode", none, FIELD(logging.remember.propMode)),
        row("LogQSO/Satellite", "Logging", "Log QSO: satellite", none, FIELD(logging.remember.satellite)),
        row("LogQSO/SatMode", "Logging", "Log QSO: satellite mode", none, FIELD(logging.remember.satMode)),
        row("LogQSO/FreqRx", "Logging", "Log QSO: Rx frequency", none, FIELD(logging.remember.freqRx)),

        row("Configuration/UDPServer", "Network Services", "UDP Server", "127.0.0.1", FIELD(network.udpServer)),
        row("Configuration/UDPServerPort", "Network Services", "UDP Server port number", 2237, FIELD(network.udpPort)),
        row("Configuration/UDPTTL", "Network Services", "Multicast TTL", 1, FIELD(network.udpTtl)),
        row("Configuration/udpWindowToFront", "Network Services", "Notify on accepted UDP request", false, FIELD(network.notify)),
        row("Configuration/udpWindowRestore", "Network Services", "Accepted UDP request restores window", false, FIELD(network.restoreWindow)),
        row("Configuration/PSKReporter", "Network Services", "Enable PSK Reporter Spotting", false, FIELD(pskReporter.enabled)),
        row("Configuration/PSKReporterTCPIP", "Network Services", "PSK Reporter: Use TCP/IP connection", false, FIELD(pskReporter.tcp)),
    };
    return list;
}

#undef FIELD

// ---- one configuration of the file ----------------------------------------------------------

class Scanner {
public:
    Scanner(const IniFile& file, const QString& prefix, const Config& ours, bool keepsSecrets)
        : m_file(file), m_prefix(prefix), m_ours(ours), m_keepsSecrets(keepsSecrets) {}

    void run(Ft8WsjtxImport::Scan* out)
    {
        region();
        mode();
        plainRows();
        font();
        highlighting();
        filterLists();
        flags();
        wanted();
        frequencies();
        stations();
        macros();
        powerTables();
        activity();
        saving();
        interfaces();
        secrets();

        static const QStringList pages = {
            QStringLiteral("Station"), QStringLiteral("Decoder"), QStringLiteral("Decode Lists"), QStringLiteral("Waterfall"),
            QStringLiteral("Colors"), QStringLiteral("Filters"), QStringLiteral("Alerts"), QStringLiteral("Frequencies"),
            QStringLiteral("Transmit"), QStringLiteral("Tx Macros"), QStringLiteral("Special Operating Activity"),
            QStringLiteral("Saving"), QStringLiteral("Logging"), QStringLiteral("Network Services")};
        std::stable_sort(m_items.begin(), m_items.end(),
                         [](const Item& a, const Item& b) { return pages.indexOf(a.page) < pages.indexOf(b.page); });
        out->items = m_items;
        QStringList keys;
        for (const QString& k : m_file.keys()) {
            if (!m_prefix.isEmpty() ? k.startsWith(m_prefix) : !k.startsWith(QLatin1String("MultiSettings/")))
                keys.append(k.mid(m_prefix.size()));
        }
        keys.sort();
        for (const QString& k : std::as_const(keys)) {
            if (m_left.contains(k)) out->left.append({k, m_left.value(k)});
            else if (!m_seen.contains(k)) out->left.append({k, whyNot(k)});
        }
    }

private:
    // Whether the file has the key. It is then not one of those left out.
    bool has(const QString& key)
    {
        m_seen.insert(key);
        return m_file.contains(m_prefix + key);
    }
    Value value(const QString& key) const { return m_file.at(m_prefix + key); }
    QString text(const QString& key) const { return value(key).text(); }
    bool flag(const char* key, bool standard = false)
    {
        const QString k = QString::fromLatin1(key);
        return has(k) ? value(k).isOn() : standard;
    }

    Item& add(const QString& key, const char* page, const QString& name, const QString& theirs, const QString& ours)
    {
        Item i;
        i.key = key;
        i.page = QString::fromLatin1(page);
        i.name = name;
        i.theirs = theirs;
        i.ours = ours;
        m_items.append(i);
        return m_items.last();
    }

    void unreadable(const QString& key, const char* page, const QString& name, const QString& ours)
    {
        add(key, page, name, tr("(could not be read)"), ours).checked = false;
    }

    static QString shown(const Row& r, const QVariant& v)
    {
        if (v.typeId() == QMetaType::Bool) return onOff(v.toBool());
        const QString text = v.toString();
        if (text.isEmpty()) return tr("(empty)");
        const QString name = r.names.value(v.toInt() - r.first);
        return v.typeId() == QMetaType::Int && !name.isEmpty() ? name : text;
    }

    void plainRows()
    {
        for (const Row& r : rows()) {
            const QString key = QString::fromLatin1(r.key);
            if (!has(key)) continue;
            QVariant v = text(key);
            const QString ours = shown(r, r.get(m_ours));
            if (!v.convert(r.standard.metaType()) || (!r.names.isEmpty() && r.names.value(v.toInt() - r.first).isEmpty())) {
                unreadable(key, r.page, tr(r.name), ours);
                continue;
            }
            if (v == r.standard) continue;
            add(key, r.page, tr(r.name), shown(r, v), ours).apply = [set = r.set, v](Config& c, Secrets&) { set(c, v); };
        }
    }

    void region()
    {
        const QString key = QStringLiteral("Configuration/Region");
        if (!has(key)) return;
        int region = -1;
        const bool ok = parse(value(key), [&](QDataStream& s) { region = regionFrom(readName(s)); return region >= 0; });
        const QString ours = Ft8FrequencyList::regionName(m_ours.station.iaruRegion);
        if (!ok) return unreadable(key, "Station", tr("IARU Region"), ours);
        if (region == 0) return;
        add(key, "Station", tr("IARU Region"), Ft8FrequencyList::regionName(region), ours).apply =
            [region](Config& c, Secrets&) { c.station.iaruRegion = region; };
    }

    void mode()
    {
        const QString key = QStringLiteral("Common/Mode");
        if (!has(key)) return;
        const QString mode = text(key);
        if (mode == QLatin1String("FT4")) {
            add(key, "Decoder", tr("Mode"), mode, m_ours.decoder.mode).apply = [mode](Config& c, Secrets&) { c.decoder.mode = mode; };
        } else if (mode != QLatin1String("FT8")) {
            m_left.insert(key, tr("another mode (%1)").arg(mode));
        }
    }

    // A QFont as text: the family, the size, and more. WSJT-X's own is "Courier, 10".
    void font()
    {
        const QString key = QStringLiteral("Configuration/DecodedTextFont");
        if (!has(key)) return;
        const auto shownFont = [](const QString& family, int size) {
            return family.isEmpty() && size == 0 ? tr("Default") : QStringLiteral("%1, %2").arg(family).arg(size);
        };
        const QString ours = shownFont(m_ours.display.fontFamily, m_ours.display.fontPt);
        const QStringList parts = text(key).split(QLatin1Char(','));
        const QString family = parts.value(0).trimmed();
        const int size = int(std::lround(parts.value(1).toDouble()));
        if (family.isEmpty() || size <= 0) return unreadable(key, "Decode Lists", tr("Decoded Text Font"), ours);
        if (family == QLatin1String("Courier") && size == 10) return;
        add(key, "Decode Lists", tr("Decoded Text Font"), shownFont(family, size), ours).apply = [family, size](Config& c, Secrets&) {
            c.display.fontFamily = family;
            c.display.fontPt = size;
        };
    }

    // Our rules have one color: WSJT-X's background, or its foreground where there is none, or else the one we have.
    void highlighting()
    {
        const QString key = QStringLiteral("Configuration/DecodeHighlighting");
        if (!has(key)) return;
        const auto summary = [](const QList<Rule>& rules) {
            return tr("%1 rules, %2 on").arg(rules.size())
                .arg(std::count_if(rules.cbegin(), rules.cend(), [](const Rule& r) { return r.enabled; }));
        };
        QList<Highlight> list;
        const bool ok = parseList(value(key), [&](QDataStream& s) { return readHighlight(s, &list.emplaceBack()); });
        if (!ok) return unreadable(key, "Colors", tr("Highlighting"), summary(m_ours.highlight.rules));
        if (list.isEmpty()) return;   // WSJT-X reads it as its own

        // Our names are WSJT-X's with a small first letter, but for these.
        static const QHash<QString, QString> names = {
            {QStringLiteral("CQ"), QStringLiteral("cq")}, {QStringLiteral("DXCC"), QStringLiteral("dxcc")},
            {QStringLiteral("DXCCBand"), QStringLiteral("dxccBand")}, {QStringLiteral("CQZone"), QStringLiteral("cqZone")},
            {QStringLiteral("CQZoneBand"), QStringLiteral("cqZoneBand")}, {QStringLiteral("ITUZone"), QStringLiteral("ituZone")},
            {QStringLiteral("ITUZoneBand"), QStringLiteral("ituZoneBand")}, {QStringLiteral("LotW"), QStringLiteral("lotw")}};
        QList<Rule> rules;
        QStringList details;
        for (const Highlight& h : std::as_const(list)) {
            const QString id = names.value(h.type, h.type.left(1).toLower() + h.type.mid(1));
            if (!Config::Highlight::ruleKeys().contains(id)) continue;
            const QColor color = h.background.isValid() ? h.background : h.foreground;
            rules.append({id, h.enabled, color.isValid() ? color.name() : QString()});
            details.append(QStringLiteral("%1: %2, %3").arg(Config::Highlight::ruleName(id), onOff(h.enabled),
                                                             color.isValid() ? color.name() : tr("the color it has here")));
        }
        QList<Rule> standard = Config::Highlight::scheme1();
        standard.removeIf([](const Rule& r) { return Config::Highlight::isFilterRule(r.key); });
        if (rules == standard) return;
        Item& i = add(key, "Colors", tr("Highlighting"), summary(rules), summary(m_ours.highlight.rules));
        i.details = details;
        i.apply = [rules](Config& c, Secrets&) {
            // The rules of the Filters page stay in front: they come before the decode highlighting in WSJT-X too.
            QList<Rule> result, rest;
            for (const Rule& r : std::as_const(c.highlight.rules)) (Config::Highlight::isFilterRule(r.key) ? result : rest).append(r);
            for (Rule r : rules) {
                const auto old = std::find_if(rest.begin(), rest.end(), [&r](const Rule& o) { return o.key == r.key; });
                if (r.color.isEmpty()) r.color = old != rest.end() ? old->color : Config::Highlight::defaultColor(r.key);
                if (old != rest.end()) rest.erase(old);
                result.append(r);
            }
            c.highlight.rules = result + rest;
        };
    }

    void filterLists()
    {
        struct List {
            const char* key;
            const char* name;
            QStringList Config::Filters::* field;
        };
        for (const List& l : {List{"Blacklist", "Hide messages containing: the list", &Config::Filters::hideList},
                              List{"Whitelist", "Show only messages containing: the list", &Config::Filters::showOnly},
                              List{"Pass", "Always pass messages with: the list", &Config::Filters::alwaysPass}}) {
            QStringList entries;
            for (int n = 1; n <= 12; ++n) {
                const QString key = QStringLiteral("Configuration/%1%2").arg(QLatin1String(l.key)).arg(n);
                const QString entry = has(key) ? text(key).trimmed() : QString();
                if (!entry.isEmpty()) entries.append(entry);
            }
            if (entries.isEmpty()) continue;
            add(QStringLiteral("Configuration/%1%2").arg(QLatin1String(l.key)).arg(1), "Filters", tr(l.name), entries.join(QStringLiteral(", ")),
                (m_ours.filters.*l.field).join(QStringLiteral(", "))).apply =
                [field = l.field, entries](Config& c, Secrets&) { c.filters.*field = entries; };
        }
    }

    // Check marks that are an entry of a list here.
    void flags()
    {
        const auto listed = [this](const QString& key, const char* page, const QString& name, const QString& id, auto list) {
            if (!has(key) || !value(key).isOn()) return;
            add(key, page, name, onOff(true), onOff(list(m_ours).contains(id))).apply = [id, list](Config& c, Secrets&) {
                if (!list(c).contains(id)) list(c).append(id);
            };
        };
        static const QHash<QString, QString> continents = {
            {QStringLiteral("EU"), QStringLiteral("Europe")}, {QStringLiteral("NA"), QStringLiteral("North America")},
            {QStringLiteral("SA"), QStringLiteral("South America")}, {QStringLiteral("AS"), QStringLiteral("Asia")},
            {QStringLiteral("AF"), QStringLiteral("Africa")}, {QStringLiteral("OC"), QStringLiteral("Oceania")},
            {QStringLiteral("AN"), QStringLiteral("Antarctica")}};
        for (const QString& c : Config::Filters::continents())
            listed(QStringLiteral("Common/Hide") + c, "Filters", tr("Hide stations: %1").arg(continents.value(c, c)), c,
                   [](auto& cfg) -> auto& { return cfg.filters.hideContinents; });

        static constexpr std::pair<const char*, const char*> alerts[] = {
            {"alert_CQ", "cq"}, {"alert_MyCall", "myCall"}, {"alert_DXCC", "dxcc"}, {"alert_DXCCOB", "dxccBand"},
            {"alert_Grid", "grid"}, {"alert_GridOB", "gridBand"}, {"alert_Continent", "continent"},
            {"alert_ContinentOB", "continentBand"}, {"alert_CQZ", "cqZone"}, {"alert_CQZOB", "cqZoneBand"},
            {"alert_ITUZ", "ituZone"}, {"alert_ITUZOB", "ituZoneBand"}, {"alert_Wanted", "wanted"}};
        for (const auto& [key, category] : alerts)
            listed(QStringLiteral("Configuration/") + QLatin1String(key), "Alerts", Config::Alerts::categoryName(QLatin1String(category)),
                   QLatin1String(category), [](auto& cfg) -> auto& { return cfg.alerts.categories; });

        // The Filters menu's Highlight items are rules here.
        static constexpr std::pair<const char*, const char*> highlights[] = {
            {"HighlightB4", "workedBand"}, {"HighlightToday", "workedToday"}, {"HighlightIgnored", "ignored"},
            {"HighlightTerritory1", "territory1"}, {"HighlightTerritory2", "territory2"}, {"HighlightTerritory3", "territory3"},
            {"HighlightTerritory4", "territory4"}, {"HighlightWhitelistEntries", "whitelist"}};
        for (const auto& [key, id] : highlights) {
            const QString k = QStringLiteral("Common/") + QLatin1String(key);
            if (!has(k) || !value(k).isOn()) continue;
            const QString rule = QString::fromLatin1(id);
            const QList<Rule>& rules = m_ours.highlight.rules;
            const bool on = std::any_of(rules.cbegin(), rules.cend(), [&](const Rule& r) { return r.key == rule && r.enabled; });
            add(k, "Filters", tr("Highlight stations: %1").arg(Config::Highlight::ruleName(rule)), onOff(true), onOff(on)).apply =
                [rule](Config& c, Secrets&) {
                    for (Rule& r : c.highlight.rules)
                        if (r.key == rule) r.enabled = true;
                };
        }
    }

    // WSJT-X's two highlight lists: both are the Wanted list here.
    void wanted()
    {
        static constexpr std::pair<const char*, const char*> lists[] = {
            {"Configuration/HighlightOrangeCallsigns", "Wanted: WSJT-X's orange list"},
            {"Configuration/HighlightBlueCallsigns", "Wanted: WSJT-X's blue list"}};
        for (const auto& [key, name] : lists) {
            const QString k = QString::fromLatin1(key);
            if (!has(k)) continue;
            const QStringList entries = Ft8Alerts::parseWanted(text(k));
            if (entries.isEmpty()) continue;
            add(k, "Alerts", tr(name), entries.join(QLatin1Char(' ')), m_ours.alerts.wanted.join(QLatin1Char(' '))).apply =
                [entries](Config& c, Secrets&) {
                    for (const QString& e : entries)
                        if (!c.alerts.wanted.contains(e)) c.alerts.wanted.append(e);
                };
        }
    }

    static bool isOurs(const Ft8FrequencyItem& i)
    {
        return i.mode == QLatin1String("FT8") || i.mode == QLatin1String("FT4") || i.mode == QLatin1String("All");
    }

    // The FT8 and FT4 rows. Those of the other modes stay as they are here.
    void frequencies()
    {
        const QString now = QStringLiteral("Configuration/FrequenciesForRegionModes_v2");
        const QString before = QStringLiteral("Configuration/FrequenciesForRegionModes");
        const bool haveNow = has(now), haveBefore = has(before);
        if (!haveNow && !haveBefore) return;
        const QString key = haveNow ? now : before;
        const QString name = tr("Working Frequencies (FT8 and FT4)");
        const auto pick = [](const QList<Ft8FrequencyItem>& all) {
            QList<Ft8FrequencyItem> list;
            std::copy_if(all.cbegin(), all.cend(), std::back_inserter(list), isOurs);
            return list;
        };
        const QString ours = tr("%1 rows").arg(pick(m_ours.frequencies.list).size());
        QList<Ft8FrequencyItem> all;
        if (!parseList(value(key), [&](QDataStream& s) { return readFrequency(s, !haveNow, &all.emplaceBack()); }))
            return unreadable(key, "Frequencies", name, ours);

        const QList<Ft8FrequencyItem> theirs = pick(all);
        QList<Ft8FrequencyItem> standard = pick(Ft8FrequencyList::defaults());
        if (!haveNow) {   // compared by what the older list has
            for (Ft8FrequencyItem& i : standard) {
                Ft8FrequencyItem plain;
                std::tie(plain.hz, plain.mode, plain.region) = std::tie(i.hz, i.mode, i.region);
                i = plain;
            }
        }
        QStringList details;
        const auto differences = [&details](const QList<Ft8FrequencyItem>& in, const QList<Ft8FrequencyItem>& notIn, const QString& text) {
            for (const Ft8FrequencyItem& i : in)
                if (!notIn.contains(i))
                    details.append(text.arg(Ft8FrequencyList::label(i), i.mode, Ft8FrequencyList::regionName(i.region), i.description));
        };
        differences(theirs, standard, tr("Added: %1 %2, %3 %4"));
        differences(standard, theirs, tr("Removed: %1 %2, %3 %4"));
        if (details.isEmpty()) return;
        Item& i = add(key, "Frequencies", name, tr("%1 rows").arg(theirs.size()), ours);
        i.details = details;
        i.apply = [theirs](Config& c, Secrets&) {
            QList<Ft8FrequencyItem>& list = c.frequencies.list;
            list.removeIf(isOurs);
            list += theirs;
            std::stable_sort(list.begin(), list.end(), [](const auto& a, const auto& b) { return a.hz < b.hz; });
        };
    }

    // StationList::Station (StationList.cpp:45-57): band, transverter offset, antenna. The offset is the radio's here.
    void stations()
    {
        const QString key = QStringLiteral("Configuration/stations");
        if (!has(key)) return;
        QList<Ft8StationItem> list;
        const bool ok = parseList(value(key), [&](QDataStream& s) {
            Ft8StationItem& i = list.emplaceBack();
            qint64 offset = 0;
            s >> i.band >> offset >> i.antenna;
            return true;
        });
        const QString ours = tr("%1 rows").arg(m_ours.frequencies.stations.size());
        if (!ok) return unreadable(key, "Frequencies", tr("Station Information"), ours);
        if (list.isEmpty()) return;
        Item& i = add(key, "Frequencies", tr("Station Information"), tr("%1 rows").arg(list.size()), ours);
        for (const Ft8StationItem& s : std::as_const(list)) i.details.append(QStringLiteral("%1: %2").arg(s.band, s.antenna));
        i.apply = [list](Config& c, Secrets&) { c.frequencies.stations = list; };
    }

    void macros()
    {
        const QString key = QStringLiteral("Configuration/Macros");
        if (!has(key)) return;
        const QStringList list = value(key).texts;
        if (list == Config::Transmit{}.macros) return;
        Item& i = add(key, "Tx Macros", tr("Tx Macros"), tr("%1 macros").arg(list.size()), tr("%1 macros").arg(m_ours.transmit.macros.size()));
        i.details = list;
        i.apply = [list](Config& c, Secrets&) { c.transmit.macros = list; };
    }

    // In the Common group these are the tables; the check boxes of the same names are in the Configuration group.
    void powerTables()
    {
        struct Table {
            const char* key;
            const char* name;
            QMap<QString, int> Config::Transmit::* field;
        };
        static constexpr Table tables[] = {
            {"Common/pwrBandTxMemory", "Pwr slider by band: Transmit", &Config::Transmit::pwrBandTxTable},
            {"Common/pwrBandTuneMemory", "Pwr slider by band: Tune", &Config::Transmit::pwrBandTuneTable}};
        for (const auto& [key, name, field] : tables) {
            const QString k = QString::fromLatin1(key);
            if (!has(k)) continue;
            QDataStream s(value(k).variant);
            s.setVersion(QDataStream::Qt_4_0);
            QVariant bandsRead;   // a QVariantHash, a type of Qt's
            s >> bandsRead;
            const QVariantHash bands = bandsRead.toHash();
            QMap<QString, int> table;
            for (auto it = bands.cbegin(); it != bands.cend(); ++it)
                if (it.value().canConvert<int>()) table.insert(it.key(), it.value().toInt());
            if (table.isEmpty()) continue;
            Item& i = add(k, "Transmit", tr(name), tr("%1 bands").arg(table.size()), tr("%1 bands").arg((m_ours.transmit.*field).size()));
            for (auto it = table.cbegin(); it != table.cend(); ++it) i.details.append(QStringLiteral("%1: %2").arg(it.key()).arg(it.value()));
            i.apply = [field = field, table](Config& c, Secrets&) { c.transmit.*field = table; };
        }
    }

    void activity()
    {
        const QString key = QStringLiteral("Configuration/SpecialOpActivity"), which = QStringLiteral("Configuration/SelectedActivity");
        const bool on = flag("Configuration/SpecialOpActivity");
        const int id = has(which) ? text(which).toInt() : 1;
        if (!on) return;
        const auto name = [](int activity) {
            if (activity == kFt8HoundId) return tr("Hound");
            const Ft8SpecOp op = Ft8Contest::fromId(activity);
            return op == Ft8SpecOp::None ? QString() : Ft8Contest::pageName(op);
        };
        if (name(id).isEmpty()) {
            const QString why = id == 6 ? tr("Fox is WSJT-X's only") : tr("another mode's activity");
            m_left.insert(key, why);
            m_left.insert(which, why);
            return;
        }
        Item& i = add(key, "Special Operating Activity", tr("Activity"), name(id),
                      m_ours.contest.enabled ? name(m_ours.contest.selected) : tr("None"));
        if (id == kFt8HoundId) i.details.append(tr("Without SuperFox, which only WSJT-X has"));
        i.apply = [id](Config& c, Secrets&) {
            c.contest.enabled = true;
            c.contest.selected = id;
        };
    }

    // Menu items of which one is checked, each with a key of its own.
    void saving()
    {
        using Saving = Config::Saving;
        flag("Common/SaveNone");
        flag("Common/actionDontSplitALLTXT");
        const bool decoded = flag("Common/SaveDecoded"), all = flag("Common/SaveAll");
        const bool yearly = flag("Common/splitAllTxtYearly"), monthly = flag("Common/splitAllTxtMonthly"),
                   disabled = flag("Common/disableWritingOfAllTxt");
        const Saving::Wav wav = all ? Saving::Wav::All : decoded ? Saving::Wav::Decoded : Saving::Wav::None;
        if (wav != Saving::Wav::None) {
            const QStringList names = {tr("None"), tr("Save decoded"), tr("Save all")};
            add(QStringLiteral("Common/SaveNone"), "Saving", tr("Save .wav files"), names[int(wav)], names[int(m_ours.saving.wav)]).apply =
                [wav](Config& c, Secrets&) { c.saving.wav = wav; };
        }
        const Saving::AllTxt allTxt = disabled ? Saving::AllTxt::Disabled : yearly ? Saving::AllTxt::Yearly
                                    : monthly ? Saving::AllTxt::Monthly : Saving::AllTxt::NoSplit;
        if (allTxt != Saving::AllTxt::NoSplit) {
            const QStringList names = {tr("Don't split"), tr("Split yearly"), tr("Split monthly"), tr("Disable writing")};
            add(QStringLiteral("Common/actionDontSplitALLTXT"), "Saving", tr("ALL.TXT"), names[int(allTxt)], names[int(m_ours.saving.allTxt)]).apply =
                [allTxt](Config& c, Secrets&) { c.saving.allTxt = allTxt; };
        }
    }

    // WSJT-X stores the loopback interface when none is chosen ("lo", "lo0", "loopback_0"), which is what none is here.
    void interfaces()
    {
        const QString key = QStringLiteral("Configuration/UDPInterface");
        if (!has(key)) return;
        const QStringList list = value(key).texts;
        if (std::all_of(list.cbegin(), list.cend(), [](const QString& n) { return n.startsWith(QLatin1String("lo")) || n.isEmpty(); })) return;
        add(key, "Network Services", tr("Outgoing interfaces"), list.join(QStringLiteral(", ")),
            m_ours.network.udpInterfaces.join(QStringLiteral(", "))).apply = [list](Config& c, Secrets&) { c.network.udpInterfaces = list; };
    }

    // Plain text in the file. What is shown does not even have their length.
    void secrets()
    {
        struct Secret {
            const char* key;
            const char* name;
            std::optional<QString> Secrets::* field;
        };
        static constexpr Secret list[] = {
            {"Configuration/CloudLogApiKey", "Cloudlog or Wavelog: API Key", &Secrets::cloudlogApiKey},
            {"Configuration/EQSLPasswd", "eQSL.cc: Password", &Secrets::eqslPassword}};
        for (const auto& [key, name, field] : list) {
            const QString k = QString::fromLatin1(key);
            if (!has(k) || text(k).isEmpty()) continue;
            if (!m_keepsSecrets) {
                m_left.insert(k, tr("there is no keychain to keep it in"));
                continue;
            }
            Item& i = add(k, "Logging", tr(name), tr("(not shown)"), tr("(not shown)"));
            i.checked = false;
            i.apply = [field = field, secret = text(k)](Config&, Secrets& s) { s.*field = secret; };
        }
    }

    static QString whyNot(const QString& key)
    {
        static const QHash<QString, const char*> own = {
            {QStringLiteral("AcceptUDPRequests"), "lets another program into this window: switch it on here if you want that"},
            {QStringLiteral("MonitorOFF"), "decoding starts when the window opens"},
            {QStringLiteral("SuperFox"), "SuperFox is WSJT-X's only"},
            {QStringLiteral("FoxNslots"), "Fox is WSJT-X's only"},
            {QStringLiteral("FoxNlist"), "Fox is WSJT-X's only"},
            {QStringLiteral("HoundSort"), "Fox is WSJT-X's only"},
            {QStringLiteral("WorkDupes"), "Fox is WSJT-X's only"},
            {QStringLiteral("FoxTextMsg"), "Fox is WSJT-X's only"},
            {QStringLiteral("NCCC_Sprint"), "not in this tool"},
            {QStringLiteral("HighlightOrange"), "the Wanted list is always in use here"},
            {QStringLiteral("HighlightBlue"), "the Wanted list is always in use here"},
            {QStringLiteral("AlignDistanceAzimuth"), "always so here"},
            {QStringLiteral("SaveDir"), "WSJT-X's own folder"},
            {QStringLiteral("AzElDir"), "WSJT-X's own folder"},
            {QStringLiteral("MRUdir"), "WSJT-X's own folder"},
            {QStringLiteral("WaterfallPalette"), "the waterfall's palettes are different"},
            {QStringLiteral("UserPalette"), "the waterfall's palettes are different"},
            {QStringLiteral("toRTTY"), "a QSO is logged in the mode it was in"},
            {QStringLiteral("After73"), "FT8 and FT4 send no CW ID"},
            {QStringLiteral("IDint"), "FT8 and FT4 send no CW ID"},
        };
        const QString leaf = key.section(QLatin1Char('/'), -1);
        if (const char* reason = own.value(leaf)) return tr(reason);
        const QString lower = leaf.toLower();
        const auto matches = [&lower](const char* words) {
            const QStringList list = QString::fromLatin1(words).split(QLatin1Char(' '));
            return std::any_of(list.cbegin(), list.cend(), [&lower](const QString& w) { return lower.contains(w); });
        };
        if (matches("geometry displayed splitterstate showmenus hidecontrols guitab bandbuttons vhfuhfbuttons darkstyle highdpi tabwidget "
                    "plotwidth percent2d")
            || lower == QLatin1String("state") || lower == QLatin1String("font"))
            return tr("window layout");
        if (key.startsWith(QLatin1String("Tune/"))
            || matches("cat sound audio ptt polling splitmode datamode dialfreq outbufsize calibration rxbandwidth volume lowsidelobes hamlib")
            || lower == QLatin1String("rig") || lower == QLatin1String("dtr") || lower == QLatin1String("rts"))
            return tr("the radio and the sound belong to AetherSDR");
        if (matches("jt65 jt9 jt4 msk144 q65 fst4 wspr echo submode trperiod ftol shmsgs fast9 fastmode tonespacing alignsteps ntrials "
                    "aggressive maxdrift minsync swl pcttx roundrobin blanker phaseequalization skedfreq nosuffix noowncall bandhopping "
                    "uploadspots autoclearavg fullduplex decode52 vhfuhf singledecode twopass"))
            return tr("another mode's");
        return tr("not in this tool");
    }

    const IniFile& m_file;
    QString m_prefix;                  // of another configuration than the current one
    const Config& m_ours;
    bool m_keepsSecrets;
    QList<Item> m_items;
    QSet<QString> m_seen;              // keys looked at: listed, or at WSJT-X's default
    QHash<QString, QString> m_left;    // keys looked at and left out, with the reason
};

} // namespace

QString Ft8WsjtxImport::defaultPath()
{
#if defined(Q_OS_MACOS)
    return QDir::homePath() + QStringLiteral("/Library/Preferences/WSJT-X.ini");
#elif defined(Q_OS_WIN)
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/WSJT-X/WSJT-X.ini");
#else
    return QStandardPaths::writableLocation(QStandardPaths::GenericConfigLocation) + QStringLiteral("/WSJT-X.ini");
#endif
}

Ft8WsjtxImport::Scan Ft8WsjtxImport::scan(const QString& path, const QString& configuration, const Ft8ToolConfig& ours, bool keepsSecrets)
{
    Scan out;
    const QString shownPath = QDir::toNativeSeparators(path);
    if (!QFileInfo(path).isFile()) {
        out.error = tr("There is no file %1").arg(shownPath);
        return out;
    }
    constexpr qint64 kMaxBytes = 16 << 20;   // WSJT-X's is a hundredth of that
    QFile source(path);
    if (!source.open(QIODevice::ReadOnly) || source.size() > kMaxBytes) {
        out.error = tr("Could not read %1").arg(shownPath);
        return out;
    }
    IniFile file;
    file.parse(source.readAll());
    source.close();
    if (!std::ranges::any_of(file.keys(), [](const QString& k) { return k.startsWith(QLatin1String("Configuration/")); })) {
        out.error = tr("%1 has no WSJT-X settings").arg(shownPath);
        return out;
    }
    // MultiSettings.cpp: the current configuration is at the root, the others are groups.
    out.configurations = file.groups(QStringLiteral("MultiSettings"));
    out.configurations.sort();
    const QString named = file.at(QStringLiteral("MultiSettings/CurrentName")).text();
    const QString current = named.isEmpty() ? QStringLiteral("Default") : named;
    out.configurations.removeAll(current);
    out.configurations.prepend(current);
    out.configuration = configuration.isEmpty() ? current : configuration;
    if (!out.configurations.contains(out.configuration)) {
        out.error = tr("There is no configuration %1").arg(out.configuration);
        return out;
    }
    const QString prefix = out.configuration == current ? QString() : QStringLiteral("MultiSettings/%1/").arg(out.configuration);
    Scanner(file, prefix, ours, keepsSecrets).run(&out);
    return out;
}

Ft8WsjtxImport::Secrets Ft8WsjtxImport::apply(Ft8ToolConfig& config, const QList<Item>& chosen)
{
    Secrets secrets;
    for (const Item& i : chosen)
        if (i.apply) i.apply(config, secrets);
    return secrets;
}

} // namespace AetherSDR

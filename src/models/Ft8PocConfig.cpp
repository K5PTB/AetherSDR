// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8PocConfig.h"

#include "core/AppSettings.h"

#include <QJsonDocument>
#include <QJsonArray>
#include <QRegularExpression>
#include <QStringList>

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {

const QStringList kPalettes = {
    QStringLiteral("default"), QStringLiteral("blue"),      QStringLiteral("fire"),
    QStringLiteral("glacier"), QStringLiteral("grayscale"), QStringLiteral("plasma"),
    QStringLiteral("purple"),
};
const QStringList kMapViews = {QStringLiteral("hear"), QStringLiteral("heardBy")};
const QStringList kMapShows = {QStringLiteral("all"), QStringLiteral("highlighted"), QStringLiteral("cq")};
const QStringList kLabelKinds = {
    QStringLiteral("all"), QStringLiteral("cqAndMe"), QStringLiteral("meOnly"),
};

constexpr int kMinSpanHz = 500;
constexpr int kMaxEndHz = 3200;   // the spectrogram's top bin

QString normalizedGrid(const QString& raw)
{
    QString g = raw.trimmed().toUpper().left(6);
    if (g.size() == 5) g.chop(1);
    return g.size() < 4 ? QString() : g;
}

int intOr(const QJsonObject& o, const char* key, int fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? int(std::lround(v.toDouble())) : fallback;
}

QString stringOr(const QJsonObject& o, const char* key, const QString& fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isString() ? v.toString() : fallback;
}

bool boolOr(const QJsonObject& o, const char* key, bool fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isBool() ? v.toBool() : fallback;
}

double doubleOr(const QJsonObject& o, const char* key, double fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? v.toDouble() : fallback;
}

qint64 int64Or(const QJsonObject& o, const char* key, qint64 fallback)
{
    const QJsonValue v = o.value(QLatin1String(key));
    return v.isDouble() ? qint64(std::llround(v.toDouble())) : fallback;
}

QDateTime dateTimeOr(const QJsonObject& o, const char* key)
{
    const QString t = o.value(QLatin1String(key)).toString();
    return t.isEmpty() ? QDateTime() : QDateTime::fromString(t, Qt::ISODate).toUTC();
}

QString dateTimeText(const QDateTime& t)
{
    return t.isValid() ? t.toUTC().toString(Qt::ISODate) : QString();
}

QStringList stringListOr(const QJsonObject& o, const char* key)
{
    QStringList out;
    for (const QJsonValue& v : o.value(QLatin1String(key)).toArray())
        if (v.isString()) out.append(v.toString());
    return out;
}

QJsonArray toJson(const QStringList& list)
{
    QJsonArray a;
    for (const QString& s : list) a.append(s);
    return a;
}

// A filter list as WSJT-X keeps its entries: trimmed, upper case, no empty or repeated entry.
QStringList cleanList(const QStringList& raw)
{
    QStringList out;
    for (const QString& e : raw) {
        const QString t = e.trimmed().toUpper();
        if (!t.isEmpty() && !out.contains(t)) out.append(t);
        if (out.size() >= Ft8PocConfig::Filters::kMaxEntries) break;
    }
    return out;
}

// "#rrggbb" in lower case, or empty for anything else.
QString colorOrEmpty(const QString& raw)
{
    static const QRegularExpression re(QStringLiteral("^#[0-9a-fA-F]{6}$"));
    const QString t = raw.trimmed();
    return re.match(t).hasMatch() ? t.toLower() : QString();
}

struct RuleName {
    const char* key;
    const char* name;
};
// WSJT-X's highlight_name() strings, in "Default 1" order.
constexpr RuleName kRuleNames[] = {
    {"myCall", "My Call in message"},
    {"continent", "New Continent"},
    {"continentBand", "New Continent on Band"},
    {"cqZone", "New CQ Zone"},
    {"cqZoneBand", "New CQ Zone on Band"},
    {"ituZone", "New ITU Zone"},
    {"ituZoneBand", "New ITU Zone on Band"},
    {"dxcc", "New DXCC"},
    {"dxccBand", "New DXCC on Band"},
    {"grid", "New Grid"},
    {"gridBand", "New Grid on Band"},
    {"call", "New Call"},
    {"callBand", "New Call on Band"},
    {"lotw", "LoTW User"},
    {"cq", "CQ in message"},
    {"tx", "Transmitted message"},
    // The Filters menu's highlight items (mainwindow.ui: "Highlight callsigns worked before
    // on band", ...). The default schemes put them before WSJT-X's 16, so they win.
    {"workedBand", "Worked before on band"},
    {"worked", "Worked before on any band"},   // not in WSJT-X (Paul, 2026-12-20)
    {"workedToday", "Worked today or yesterday"},
    {"ignored", "Callsign on the Ignore List"},
    {"territory1", "Territory 1"},
    {"territory2", "Territory 2"},
    {"territory3", "Territory 3"},
    {"territory4", "Territory 4"},
    {"whitelist", "Whitelist entry"},
};

using Rule = Ft8PocConfig::Highlight::Rule;

Rule rule(const char* key, bool enabled, const char* color)
{
    return {QString::fromLatin1(key), enabled, QString::fromLatin1(color)};
}

QJsonArray rulesToJson(const QList<Rule>& rules)
{
    QJsonArray a;
    for (const Rule& r : rules)
        a.append(QJsonObject{{QStringLiteral("key"), r.key},
                             {QStringLiteral("enabled"), r.enabled},
                             {QStringLiteral("color"), r.color}});
    return a;
}

// The stored list as it is, in its order; normalize() repairs it. A rule from
// the two-color format (no "color") takes its background, else its foreground.
QList<Rule> rulesFromJson(const QJsonArray& a, const QList<Rule>& fallback)
{
    if (a.isEmpty()) return fallback;
    QList<Rule> out;
    for (const QJsonValue& v : a) {
        const QJsonObject o = v.toObject();
        Rule r;
        r.key = stringOr(o, "key", QString());
        r.enabled = boolOr(o, "enabled", false);
        r.color = colorOrEmpty(stringOr(o, "color", QString()));
        if (r.color.isEmpty()) r.color = colorOrEmpty(stringOr(o, "background", QString()));
        if (r.color.isEmpty()) r.color = colorOrEmpty(stringOr(o, "foreground", QString()));
        out.append(r);
    }
    return out;
}

QString activeName(const QJsonObject& doc)
{
    const QString a = doc.value(QStringLiteral("active")).toString();
    return a.isEmpty() ? QString::fromLatin1(Ft8PocConfig::kDefaultSet) : a;
}

} // namespace

// Each color is the WSJT-X background, or its foreground where there is none.
QList<Ft8PocConfig::Highlight::Rule> Ft8PocConfig::Highlight::scheme1()
{
    return {
        // The Filters menu's highlight items first: WSJT-X applies them after its
        // decode highlighting, so they win (Paul, 2026-12-09). Off by default, each
        // in the background WSJT-X draws it with (mainwindow.cpp highlight_callsign).
        rule("workedBand", false, "#c3c3c3"),
        rule("worked", false, "#969696"),   // not in WSJT-X: a grey between its two worked-before greys
        rule("workedToday", false, "#646464"),
        rule("ignored", false, "#550000"),
        rule("territory1", false, "#732bf5"),
        rule("territory2", false, "#732bf5"),
        rule("territory3", false, "#732bf5"),
        rule("territory4", false, "#732bf5"),
        rule("whitelist", false, "#aa007f"),
        rule("myCall", true, "#ff6666"),
        rule("continent", true, "#ff0063"),
        rule("continentBand", true, "#ff99c2"),
        rule("cqZone", true, "#ffbf00"),
        rule("cqZoneBand", true, "#ffe499"),
        rule("ituZone", false, "#a6ff00"),
        rule("ituZoneBand", false, "#ddff99"),
        rule("dxcc", true, "#ff00ff"),
        rule("dxccBand", true, "#ffaaff"),
        rule("grid", false, "#ff8000"),
        rule("gridBand", false, "#ffcc99"),
        rule("call", false, "#00ffff"),
        rule("callBand", false, "#99ffff"),
        rule("lotw", false, "#990000"),
        rule("cq", true, "#66ff66"),
        rule("tx", true, "#ffff00"),
    };
}

QList<Ft8PocConfig::Highlight::Rule> Ft8PocConfig::Highlight::scheme2()
{
    return {
        // The Filters menu's highlight items first: WSJT-X applies them after its
        // decode highlighting, so they win (Paul, 2026-12-09). Off by default, each
        // in the background WSJT-X draws it with (mainwindow.cpp highlight_callsign).
        rule("workedBand", false, "#c3c3c3"),
        rule("worked", false, "#969696"),   // not in WSJT-X: a grey between its two worked-before greys
        rule("workedToday", false, "#646464"),
        rule("ignored", false, "#550000"),
        rule("territory1", false, "#732bf5"),
        rule("territory2", false, "#732bf5"),
        rule("territory3", false, "#732bf5"),
        rule("territory4", false, "#732bf5"),
        rule("whitelist", false, "#aa007f"),
        rule("lotw", true, "#000000"),
        rule("myCall", true, "#00ffff"),
        rule("continent", true, "#ff50ff"),
        rule("continentBand", true, "#ff82ff"),
        rule("dxcc", true, "#ffff00"),
        rule("dxccBand", true, "#ffff9b"),
        rule("cqZone", true, "#aaaa00"),
        rule("cqZoneBand", true, "#aaaa7f"),
        rule("ituZone", true, "#37bdff"),
        rule("ituZoneBand", true, "#91deff"),
        rule("grid", true, "#ffa880"),
        rule("gridBand", true, "#ffcd9b"),
        rule("call", true, "#64ff64"),
        rule("callBand", true, "#b4ffb4"),
        rule("cq", true, "#c3c3c3"),
        rule("tx", true, "#ffa5c6"),
    };
}

const QStringList& Ft8PocConfig::Highlight::ruleKeys()
{
    static const QStringList keys = [] {
        QStringList k;
        for (const RuleName& r : kRuleNames) k.append(QString::fromLatin1(r.key));
        return k;
    }();
    return keys;
}

QString Ft8PocConfig::Highlight::ruleName(const QString& key)
{
    for (const RuleName& r : kRuleNames)
        if (key == QLatin1String(r.key)) return QObject::tr(r.name);
    return key;
}

namespace {

struct AlertCategory {
    const char* key;
    const char* name;   // WSJT-X's label (Configuration.ui)
};

const AlertCategory kAlertCategories[] = {
    {"myCall", "My Call"},
    {"wanted", "Wanted callsigns, grids, prefixes and directional calls"},
    {"dxcc", "New DXCC"},
    {"dxccBand", "New DXCC on Band"},
    {"continent", "New Continent"},
    {"continentBand", "New Continent on Band"},
    {"cqZone", "New CQ Zone"},
    {"cqZoneBand", "New CQ Zone on Band"},
    {"ituZone", "New ITU Zone"},
    {"ituZoneBand", "New ITU Zone on Band"},
    {"grid", "New Grid"},
    {"gridBand", "New Grid on Band"},
    {"cq", "CQ in message"},
};

} // namespace

const QStringList& Ft8PocConfig::Alerts::categoryKeys()
{
    static const QStringList keys = [] {
        QStringList k;
        for (const AlertCategory& c : kAlertCategories) k.append(QString::fromLatin1(c.key));
        return k;
    }();
    return keys;
}

QString Ft8PocConfig::Alerts::categoryName(const QString& key)
{
    for (const AlertCategory& c : kAlertCategories)
        if (key == QLatin1String(c.key)) return QObject::tr(c.name);
    return key;
}

bool Ft8PocConfig::Highlight::isFilterRule(const QString& key)
{
    static const QStringList keys = {
        QStringLiteral("workedBand"), QStringLiteral("worked"), QStringLiteral("workedToday"), QStringLiteral("ignored"),
        QStringLiteral("territory1"), QStringLiteral("territory2"), QStringLiteral("territory3"),
        QStringLiteral("territory4"), QStringLiteral("whitelist")};
    return keys.contains(key);
}

QString Ft8PocConfig::Highlight::defaultColor(const QString& key)
{
    for (const Rule& r : scheme1())
        if (r.key == key) return r.color;
    return QString();
}

const QStringList& Ft8PocConfig::Filters::continents()
{
    static const QStringList c = {QStringLiteral("EU"), QStringLiteral("NA"), QStringLiteral("SA"),
                                  QStringLiteral("AS"), QStringLiteral("AF"), QStringLiteral("OC"),
                                  QStringLiteral("AN")};
    return c;
}

void Ft8PocConfig::normalize()
{
    station.myCall = station.myCall.trimmed().toUpper();
    station.myGrid = normalizedGrid(station.myGrid);

    station.iaruRegion = std::clamp(station.iaruRegion, 0, 3);

    if (decoder.mode != QLatin1String("FT4")) decoder.mode = QStringLiteral("FT8");
    decoder.depth = std::clamp(decoder.depth, 1, 3);
    decoder.jt9Path = decoder.jt9Path.trimmed();
    {
        Ft8MultithreadSettings& mt = decoder.multithread;
        mt.threads = std::clamp(mt.threads, 0, 12);
        mt.cycles = std::clamp(mt.cycles, 1, 3);
        mt.sensitivity = std::clamp(mt.sensitivity, 1, 3);
        mt.decoderStart = std::clamp(mt.decoderStart, 0, 4);
        mt.rxFreqSensitivity = std::clamp(mt.rxFreqSensitivity, 1, 3);
    }

    display.fontFamily = display.fontFamily.trimmed();
    display.fontPt = display.fontPt == 0 ? 0 : std::clamp(display.fontPt, 6, 48);

    // The rule list: known ids only, each once, in the stored order; a rule the
    // list lacks (a newer build's, or a damaged document) is appended at its
    // "Default 1" setting.
    {
        QList<Rule> fixed;
        QStringList seen;
        for (Rule r : highlight.rules) {
            if (!Highlight::ruleKeys().contains(r.key) || seen.contains(r.key)) continue;
            seen.append(r.key);
            r.color = colorOrEmpty(r.color);
            if (r.color.isEmpty()) r.color = Highlight::defaultColor(r.key);
            fixed.append(r);
        }
        // A missing Filters-menu rule goes to the front (they outrank decode
        // highlighting, as in WSJT-X), just after the rule it follows in "Default 1" when
        // the list has that one (a newer build's rule lands beside its kin); any other
        // missing rule to the end.
        int front = 0;
        const QList<Rule> scheme = Highlight::scheme1();
        for (int i = 0; i < scheme.size(); ++i) {
            const Rule& r = scheme[i];
            if (seen.contains(r.key)) continue;
            if (Highlight::isFilterRule(r.key)) {
                int at = -1;
                if (i > 0 && Highlight::isFilterRule(scheme[i - 1].key))
                    for (int j = 0; j < fixed.size(); ++j)
                        if (fixed[j].key == scheme[i - 1].key) at = j + 1;
                if (at < 0) at = front;
                fixed.insert(at, r);
                if (at <= front) ++front;
            } else {
                fixed.append(r);
            }
            seen.append(r.key);
        }
        highlight.rules = fixed;
        highlight.lotwUrl = highlight.lotwUrl.trimmed();
        if (highlight.lotwUrl.isEmpty()) highlight.lotwUrl = Highlight().lotwUrl;
        highlight.lotwDays = std::clamp(highlight.lotwDays, 0, 9999);
    }

    {
        Filters& f = filters;
        f.hideList = cleanList(f.hideList);
        f.showOnly = cleanList(f.showOnly);
        f.alwaysPass = cleanList(f.alwaysPass);
        f.ignoreList = cleanList(f.ignoreList);
        QStringList continents;
        for (const QString& c : Filters::continents())
            if (f.hideContinents.contains(c.toUpper())) continents.append(c);
        f.hideContinents = continents;
    }

    // The working list: WSJT-X's isSane() rows only (a frequency, a region, a start before
    // the end), known modes, trimmed text, no repeated row. Station Information keeps its
    // order; an empty band or a repeat of a row goes.
    {
        QList<Ft8FrequencyItem> fixed;
        for (Ft8FrequencyItem i : frequencies.list) {
            i.mode = i.mode.trimmed();
            i.description = i.description.trimmed();
            i.source = i.source.trimmed();
            if (i.start.isValid()) i.start = i.start.toUTC();
            if (i.end.isValid()) i.end = i.end.toUTC();
            const bool sane = i.hz > 0 && i.region >= 0 && i.region <= 3
                && Ft8FrequencyList::modes().contains(i.mode)
                && (!i.start.isValid() || !i.end.isValid() || i.start < i.end);
            if (sane && !fixed.contains(i)) fixed.append(i);
        }
        frequencies.list = fixed;
        QList<Ft8StationItem> stations;
        for (Ft8StationItem st : frequencies.stations) {
            st.band = st.band.trimmed();
            st.antenna = st.antenna.trimmed();
            if (!st.band.isEmpty() && !stations.contains(st)) stations.append(st);
        }
        frequencies.stations = stations;
    }
    transmit.lastDialHz = std::max<qint64>(transmit.lastDialHz, 0);
    {
        Transmit& t = transmit;
        t.watchdogMinutes = std::clamp(t.watchdogMinutes, 0, 99);   // the spin box: 0 is "Disabled"
        t.cwIdIntervalMin = std::clamp(t.cwIdIntervalMin, 0, 99);   // the ID Interval spin box
        t.tuneWatchdogS = std::clamp(t.tuneWatchdogS, 1, 300);      // WSJT-X allows 0, which stops Tune at once
        t.txDelayS = std::clamp(std::round(t.txDelayS * 10.0) / 10.0, 0.0, 0.5);   // sbTxDelay: one decimal
        t.txOffsetHz = std::clamp(t.txOffsetHz, waterfall.startHz, waterfall.endHz);
        if (t.respondCq < 0 || t.respondCq > 4) t.respondCq = 0;
        QStringList macros;
        for (const QString& m : t.macros) {
            const QString v = m.trimmed().toUpper();
            if (!v.isEmpty()) macros.append(v);
        }
        t.macros = macros;
        t.outAttenuation = std::clamp(t.outAttenuation, 0, 450);   // the slider's range
        t.serialNumber = std::clamp(t.serialNumber, 1, 4095);      // sbSerialNumber's range
        if (t.encoder != QLatin1String("internal") && t.encoder != QLatin1String("both")) t.encoder = QStringLiteral("ft8code");
        for (QMap<QString, int>* table : {&t.pwrBandTxTable, &t.pwrBandTuneTable}) {
            QMap<QString, int> kept;
            for (auto it = table->cbegin(); it != table->cend(); ++it) {
                if (!it.key().trimmed().isEmpty()) kept.insert(it.key().trimmed(), std::clamp(it.value(), 0, 450));
            }
            *table = kept;
        }
    }
    saving.saveDir = saving.saveDir.trimmed();
    saving.allTxtDir = saving.allTxtDir.trimmed();

    network.udpServer = network.udpServer.trimmed();
    network.udpPort = std::clamp(network.udpPort, 0, 65534);   // WSJT-X's spin box maximum
    network.udpTtl = std::clamp(network.udpTtl, 0, 255);
    QStringList interfaces;
    for (const QString& name : network.udpInterfaces) {
        const QString n = name.trimmed();
        if (!n.isEmpty() && !interfaces.contains(n)) interfaces.append(n);
    }
    network.udpInterfaces = interfaces;

    {
        // Known categories only, once each, in priority order; wanted entries upper-cased.
        QStringList categories;
        for (const QString& key : Alerts::categoryKeys())
            if (alerts.categories.contains(key)) categories.append(key);
        alerts.categories = categories;
        QStringList wanted;
        for (const QString& e : alerts.wanted) {
            const QString entry = e.trimmed().toUpper();
            if (!entry.isEmpty() && !wanted.contains(entry) && wanted.size() < Alerts::kMaxWanted)
                wanted.append(entry);
        }
        alerts.wanted = wanted;
    }

    {
        Logging& l = logging;
        l.opCall = l.opCall.trimmed().toUpper();
        l.cloudlogUrl = l.cloudlogUrl.trimmed();
        l.cloudlogStationId = std::clamp(l.cloudlogStationId, 0, 99999);
        l.eqslUser = l.eqslUser.trimmed();
        l.eqslNick = l.eqslNick.trimmed();
        l.n1mmServer = l.n1mmServer.trimmed();
        l.n1mmPort = std::clamp(l.n1mmPort, 0, 65534);   // WSJT-X's spin box maximum
        l.remember.txPower = l.remember.txPower.trimmed();
        l.remember.freqRx = l.remember.freqRx.trimmed();
    }

    {
        Contest& k = contest;
        k.fieldDayExchange = k.fieldDayExchange.trimmed().toUpper();
        k.rttyExchange = k.rttyExchange.trimmed().toUpper();
        k.contestName = k.contestName.trimmed().toUpper().left(4);   // the box takes 4 characters
        // WSJT-X ids: 1 NA VHF .. 5 WW Digi, 6 Fox, 7 Hound, 8 ARRL Digi, 9 Q65 Pileup.
        if (k.selected < 1 || k.selected > 9) k.selected = 1;
        for (QString* f : {&k.cabrillo.location, &k.cabrillo.contest, &k.cabrillo.callsign,
                           &k.cabrillo.categoryOperator, &k.cabrillo.categoryTransmitter,
                           &k.cabrillo.categoryPower, &k.cabrillo.categoryAssisted, &k.cabrillo.categoryBand,
                           &k.cabrillo.claimedScore, &k.cabrillo.operators, &k.cabrillo.club, &k.cabrillo.name,
                           &k.cabrillo.address1, &k.cabrillo.address2})
            *f = f->trimmed();
    }

    {
        Fox& f = fox;
        f.nSlots = std::clamp(f.nSlots, 1, Fox::kMaxSlots);
        f.nList = std::clamp(f.nList, Fox::kMinList, Fox::kMaxList);
        f.houndSort = std::clamp(f.houndSort, 0, Fox::kSortCount - 1);
        f.freeText = f.freeText.trimmed().toUpper().left(13);   // on_pbFreeText_clicked (14322: 13 characters, 26 is SuperFox's)
    }

    pskReporter.host = pskReporter.host.trimmed();
    if (pskReporter.host.isEmpty()) pskReporter.host = QLatin1String(PskReporter::kDefaultHost);
    if (pskReporter.port < 1 || pskReporter.port > 65535) pskReporter.port = PskReporter::kDefaultPort;

    Waterfall& w = waterfall;
    // endHz must clear startHz by 500 and stay at or below 3200, so the
    // highest start that can satisfy both is 2700.
    w.startHz = std::clamp(int(std::lround(w.startHz / 50.0)) * 50, 0, kMaxEndHz - kMinSpanHz);
    w.endHz = std::clamp(w.endHz, w.startHz + kMinSpanHz, kMaxEndHz);
    w.timeSpanS = std::clamp(int(std::lround(w.timeSpanS / 15.0)) * 15, 60, 600);
    decoder.rxOffsetHz = std::clamp(decoder.rxOffsetHz, w.startHz, w.endHz);
    decoder.rxGainDb = std::clamp(decoder.rxGainDb, Decoder::kMinRxGainDb, Decoder::kMaxRxGainDb);
    if (!kPalettes.contains(w.palette)) w.palette = QStringLiteral("glacier");
    if (w.levelMode != QLatin1String("manual")) w.levelMode = QStringLiteral("auto");
    w.autoOffsetDb = std::clamp(w.autoOffsetDb, 0, 20);
    w.autoRangeDb = std::clamp(w.autoRangeDb, 10, 60);
    w.floorTrackS = std::isfinite(w.floorTrackS) ? std::clamp(w.floorTrackS, 0.5, 30.0) : 3.0;
    w.manualBottomDb = std::clamp(w.manualBottomDb, -160, 0);
    w.manualRangeDb = std::clamp(w.manualRangeDb, 10, 60);
    if (!kLabelKinds.contains(w.labelKinds)) w.labelKinds = QStringLiteral("all");
    w.labelFontPx = std::clamp(w.labelFontPx, 8, 16);

    map.ageMinutes = std::clamp(map.ageMinutes, 0, 30);   // 0: Live
    if (!kMapShows.contains(map.show)) map.show = QStringLiteral("all");
    if (!kMapViews.contains(map.view)) map.view = QStringLiteral("hear");
    map.brightness = std::clamp(map.brightness, 20, 100);
}

Ft8PocConfig Ft8PocConfig::fromDocument(const QJsonObject& doc)
{
    Ft8PocConfig c;
    const QJsonObject set =
        doc.value(QStringLiteral("sets")).toObject().value(activeName(doc)).toObject();

    const QJsonObject st = set.value(QStringLiteral("station")).toObject();
    c.station.myCall = stringOr(st, "myCall", c.station.myCall);
    c.station.myGrid = stringOr(st, "myGrid", c.station.myGrid);
    c.station.autoGrid = boolOr(st, "autoGrid", c.station.autoGrid);
    c.station.iaruRegion = intOr(st, "iaruRegion", c.station.iaruRegion);

    const QJsonObject dc = set.value(QStringLiteral("decoder")).toObject();
    c.decoder.mode = stringOr(dc, "mode", c.decoder.mode);
    c.decoder.depth = intOr(dc, "depth", c.decoder.depth);
    c.decoder.enableAp = boolOr(dc, "enableAp", c.decoder.enableAp);
    c.decoder.jt9Path = stringOr(dc, "jt9Path", c.decoder.jt9Path);
    c.decoder.hideAp = boolOr(dc, "hideAp", c.decoder.hideAp);
    c.decoder.reduceFalseDecodes = boolOr(dc, "reduceFalseDecodes", c.decoder.reduceFalseDecodes);
    c.decoder.rxOffsetHz = intOr(dc, "rxOffsetHz", c.decoder.rxOffsetHz);
    c.decoder.rxGainDb = intOr(dc, "rxGainDb", c.decoder.rxGainDb);
    c.decoder.disableWaterfallClicks =
        boolOr(dc, "disableWaterfallClicks", c.decoder.disableWaterfallClicks);
    c.decoder.labelDoubleClick = boolOr(dc, "labelDoubleClick", c.decoder.labelDoubleClick);
    {
        const QJsonObject m = dc.value(QStringLiteral("multithread")).toObject();
        Ft8MultithreadSettings& mt = c.decoder.multithread;
        mt.enabled = boolOr(m, "enabled", mt.enabled);
        mt.threads = intOr(m, "threads", mt.threads);
        mt.cycles = intOr(m, "cycles", mt.cycles);
        mt.sensitivity = intOr(m, "sensitivity", mt.sensitivity);
        mt.decoderStart = intOr(m, "decoderStart", mt.decoderStart);
        mt.rxFreqSensitivity = intOr(m, "rxFreqSensitivity", mt.rxFreqSensitivity);
        mt.wideDxSearch = boolOr(m, "wideDxSearch", mt.wideDxSearch);
        mt.hideDupes = boolOr(m, "hideDupes", mt.hideDupes);
    }

    const QJsonObject dp = set.value(QStringLiteral("display")).toObject();
    Display& d = c.display;
    d.decodesFromTop = boolOr(dp, "decodesFromTop", d.decodesFromTop);
    d.insertBlank = boolOr(dp, "insertBlank", d.insertBlank);
    d.detailedBlank = boolOr(dp, "detailedBlank", d.detailedBlank);
    d.showDxcc = boolOr(dp, "showDxcc", d.showDxcc);
    d.principalPrefix = boolOr(dp, "principalPrefix", d.principalPrefix);
    d.dxccAllMessages = boolOr(dp, "dxccAllMessages", d.dxccAllMessages);
    d.miles = boolOr(dp, "miles", d.miles);
    d.showDistance = boolOr(dp, "showDistance", d.showDistance);
    d.showAzimuth = boolOr(dp, "showAzimuth", d.showAzimuth);
    d.eraseOnBandChange = boolOr(dp, "eraseOnBandChange", d.eraseOnBandChange);
    d.alternateErase = boolOr(dp, "alternateErase", d.alternateErase);
    d.txToRxPane = boolOr(dp, "txToRxPane", d.txToRxPane);
    d.fontFamily = stringOr(dp, "fontFamily", d.fontFamily);
    d.fontPt = intOr(dp, "fontPt", d.fontPt);

    const QJsonObject hl = set.value(QStringLiteral("highlight")).toObject();
    Highlight& h = c.highlight;
    h.rules = rulesFromJson(hl.value(QStringLiteral("rules")).toArray(), h.rules);
    h.byMode = boolOr(hl, "byMode", h.byMode);
    h.includeWae = boolOr(hl, "includeWae", h.includeWae);
    h.onlyFields = boolOr(hl, "onlyFields", h.onlyFields);
    h.also73 = boolOr(hl, "also73", h.also73);
    h.allFromStation = boolOr(hl, "allFromStation", h.allFromStation);
    h.lotwUrl = stringOr(hl, "lotwUrl", h.lotwUrl);
    h.lotwDays = intOr(hl, "lotwDays", h.lotwDays);

    const QJsonObject fl = set.value(QStringLiteral("filters")).toObject();
    Filters& f = c.filters;
    f.hideListOn = boolOr(fl, "hideListOn", f.hideListOn);
    f.hideList = stringListOr(fl, "hideList");
    f.showOnlyOn = boolOr(fl, "showOnlyOn", f.showOnlyOn);
    f.showOnly = stringListOr(fl, "showOnly");
    f.alwaysPassOn = boolOr(fl, "alwaysPassOn", f.alwaysPassOn);
    f.alwaysPass = stringListOr(fl, "alwaysPass");
    f.callingOnly = boolOr(fl, "callingOnly", f.callingOnly);
    f.twoDays = boolOr(fl, "twoDays", f.twoDays);
    const QJsonArray terr = fl.value(QStringLiteral("territory")).toArray();
    const QJsonArray hideTerr = fl.value(QStringLiteral("hideTerritory")).toArray();
    for (int i = 0; i < 4; ++i) {
        f.territory[size_t(i)] = terr.at(i).isString() ? terr.at(i).toString() : QString();
        f.hideTerritory[size_t(i)] = hideTerr.at(i).isBool() && hideTerr.at(i).toBool();
    }
    f.hideWorkedBand = boolOr(fl, "hideWorkedBand", f.hideWorkedBand);
    f.hideWorkedToday = boolOr(fl, "hideWorkedToday", f.hideWorkedToday);
    f.hideIgnored = boolOr(fl, "hideIgnored", f.hideIgnored);
    f.hideContinents = stringListOr(fl, "hideContinents");
    f.ignoreList = stringListOr(fl, "ignoreList");
    f.cqOnly = boolOr(fl, "cqOnly", f.cqOnly);
    f.bypass = boolOr(fl, "bypass", f.bypass);
    f.forWaitAndPounceOnly = boolOr(fl, "forWaitAndPounceOnly", f.forWaitAndPounceOnly);
    f.ignoreWorkedBand = boolOr(fl, "ignoreWorkedBand", f.ignoreWorkedBand);
    f.ignoreWorkedToday = boolOr(fl, "ignoreWorkedToday", f.ignoreWorkedToday);
    f.ignoreIgnored = boolOr(fl, "ignoreIgnored", f.ignoreIgnored);

    const QJsonObject fq = set.value(QStringLiteral("frequencies")).toObject();
    if (fq.value(QStringLiteral("list")).isArray()) {   // absent: WSJT-X's list
        c.frequencies.list.clear();
        for (const QJsonValue& v : fq.value(QStringLiteral("list")).toArray()) {
            const QJsonObject o = v.toObject();
            Ft8FrequencyItem i;
            i.hz = int64Or(o, "hz", 0);
            i.mode = stringOr(o, "mode", QString());
            i.region = intOr(o, "region", 0);
            i.description = stringOr(o, "description", QString());
            i.source = stringOr(o, "source", QString());
            i.start = dateTimeOr(o, "start");
            i.end = dateTimeOr(o, "end");
            i.preferred = boolOr(o, "preferred", false);
            c.frequencies.list.append(i);
        }
    }
    for (const QJsonValue& v : fq.value(QStringLiteral("stations")).toArray()) {
        const QJsonObject o = v.toObject();
        c.frequencies.stations.append({stringOr(o, "band", QString()), int64Or(o, "offsetHz", 0),
                                       stringOr(o, "antenna", QString())});
    }

    const QJsonObject tx = set.value(QStringLiteral("transmit")).toObject();
    c.transmit.monitorLastUsed = boolOr(tx, "monitorLastUsed", c.transmit.monitorLastUsed);
    c.transmit.lastDialHz = int64Or(tx, "lastDialHz", c.transmit.lastDialHz);
    {
        Transmit& t = c.transmit;
        t.singleDecode = boolOr(tx, "singleDecode", t.singleDecode);
        t.watchdogMinutes = intOr(tx, "watchdogMinutes", t.watchdogMinutes);
        t.tuneWatchdog = boolOr(tx, "tuneWatchdog", t.tuneWatchdog);
        t.tuneWatchdogS = intOr(tx, "tuneWatchdogS", t.tuneWatchdogS);
        t.disableTxAfter73 = boolOr(tx, "disableTxAfter73", t.disableTxAfter73);
        t.cwIdAfter73 = boolOr(tx, "cwIdAfter73", t.cwIdAfter73);
        t.cwIdIntervalMin = intOr(tx, "cwIdIntervalMin", t.cwIdIntervalMin);
        t.quickCall = boolOr(tx, "quickCall", t.quickCall);
        t.forceCall1st = boolOr(tx, "forceCall1st", t.forceCall1st);
        t.allowTxQsy = boolOr(tx, "allowTxQsy", t.allowTxQsy);
        t.rxToTxAfterQso = boolOr(tx, "rxToTxAfterQso", t.rxToTxAfterQso);
        t.clearDxCall = boolOr(tx, "clearDxCall", t.clearDxCall);
        t.clearDxGrid = boolOr(tx, "clearDxGrid", t.clearDxGrid);
        t.progressRed = boolOr(tx, "progressRed", t.progressRed);
        t.alternateBindings = boolOr(tx, "alternateBindings", t.alternateBindings);
        t.txDelayS = doubleOr(tx, "txDelayS", t.txDelayS);
        t.autoSeq = boolOr(tx, "autoSeq", t.autoSeq);
        // "respond" (RespondCQ); an earlier version stored the first pick alone, as "call1st".
        t.respondCq = intOr(tx, "respond", boolOr(tx, "call1st", false) ? 1 : 0);
        if (t.respondCq < 0 || t.respondCq > 4) t.respondCq = 0;     // not in the list: CQ: None
        t.waitFeatures = boolOr(tx, "waitFeatures", t.waitFeatures);
        t.holdTxFreq = boolOr(tx, "holdTxFreq", t.holdTxFreq);
        t.txFirst = boolOr(tx, "txFirst", t.txFirst);
        t.sendRR73 = boolOr(tx, "sendRR73", t.sendRR73);
        t.txOffsetHz = intOr(tx, "txOffsetHz", t.txOffsetHz);
        t.outAttenuation = intOr(tx, "outAttenuation", t.outAttenuation);
        t.serialNumber = intOr(tx, "serialNumber", t.serialNumber);
        t.encoder = stringOr(tx, "encoder", t.encoder);
        t.pwrBandTxMemory = boolOr(tx, "pwrBandTxMemory", t.pwrBandTxMemory);
        t.pwrBandTuneMemory = boolOr(tx, "pwrBandTuneMemory", t.pwrBandTuneMemory);
        for (const auto& [key, table] : {std::pair{"pwrBandTxTable", &t.pwrBandTxTable},
                                         std::pair{"pwrBandTuneTable", &t.pwrBandTuneTable}}) {
            if (!tx.contains(QLatin1String(key))) continue;
            table->clear();
            const QJsonObject o = tx.value(QLatin1String(key)).toObject();
            for (auto it = o.begin(); it != o.end(); ++it)
                if (it.value().isDouble()) table->insert(it.key(), it.value().toInt());
        }
        // Absent: WSJT-X's one default macro. Present and empty: the operator deleted them all.
        if (tx.contains(QLatin1String("macros"))) t.macros = stringListOr(tx, "macros");
    }

    const QJsonObject sv = set.value(QStringLiteral("saving")).toObject();
    const QString wavMode = stringOr(sv, "wav", QString());
    if (wavMode == QLatin1String("decoded")) c.saving.wav = Saving::Wav::Decoded;
    else if (wavMode == QLatin1String("all")) c.saving.wav = Saving::Wav::All;
    c.saving.removeOld = boolOr(sv, "removeOld", c.saving.removeOld);
    const QString splitMode = stringOr(sv, "allTxt", QString());
    if (splitMode == QLatin1String("yearly")) c.saving.allTxt = Saving::AllTxt::Yearly;
    else if (splitMode == QLatin1String("monthly")) c.saving.allTxt = Saving::AllTxt::Monthly;
    else if (splitMode == QLatin1String("disabled")) c.saving.allTxt = Saving::AllTxt::Disabled;
    c.saving.saveDir = stringOr(sv, "saveDir", c.saving.saveDir);
    c.saving.allTxtDir = stringOr(sv, "allTxtDir", c.saving.allTxtDir);

    const QJsonObject nw = set.value(QStringLiteral("network")).toObject();
    c.network.udpServer = stringOr(nw, "udpServer", c.network.udpServer);
    c.network.udpPort = intOr(nw, "udpPort", c.network.udpPort);
    c.network.udpInterfaces.clear();
    for (const QJsonValue& v : nw.value(QStringLiteral("udpInterfaces")).toArray())
        if (v.isString()) c.network.udpInterfaces.append(v.toString());
    c.network.udpTtl = intOr(nw, "udpTtl", c.network.udpTtl);
    c.network.acceptRequests = boolOr(nw, "acceptRequests", c.network.acceptRequests);
    c.network.notify = boolOr(nw, "notify", c.network.notify);
    c.network.restoreWindow = boolOr(nw, "restoreWindow", c.network.restoreWindow);

    const QJsonObject lg = set.value(QStringLiteral("logging")).toObject();
    {
        Logging& l = c.logging;
        l.promptToLog = boolOr(lg, "promptToLog", l.promptToLog);
        l.autoLog = boolOr(lg, "autoLog", l.autoLog);
        l.contestingOnly = boolOr(lg, "contestingOnly", l.contestingOnly);
        l.opCall = stringOr(lg, "opCall", l.opCall);
        l.logAsRtty = boolOr(lg, "logAsRtty", l.logAsRtty);
        l.reportInComments = boolOr(lg, "reportInComments", l.reportInComments);
        l.log4DigitGrids = boolOr(lg, "log4DigitGrids", l.log4DigitGrids);
        l.addToAppLog = boolOr(lg, "addToAppLog", l.addToAppLog);
        l.zz00 = boolOr(lg, "zz00", l.zz00);
        l.specOpInComments = boolOr(lg, "specOpInComments", l.specOpInComments);
        l.cloudlog = boolOr(lg, "cloudlog", l.cloudlog);
        l.cloudlogUrl = stringOr(lg, "cloudlogUrl", l.cloudlogUrl);
        l.cloudlogStationId = intOr(lg, "cloudlogStationId", l.cloudlogStationId);
        l.eqsl = boolOr(lg, "eqsl", l.eqsl);
        l.eqslUser = stringOr(lg, "eqslUser", l.eqslUser);
        l.eqslNick = stringOr(lg, "eqslNick", l.eqslNick);
        l.n1mm = boolOr(lg, "n1mm", l.n1mm);
        l.n1mmServer = stringOr(lg, "n1mmServer", l.n1mmServer);
        l.n1mmPort = intOr(lg, "n1mmPort", l.n1mmPort);
        const QJsonObject rm = lg.value(QStringLiteral("remember")).toObject();
        Logging::Remember& r = l.remember;
        r.saveTxPower = boolOr(rm, "saveTxPower", r.saveTxPower);
        r.saveComments = boolOr(rm, "saveComments", r.saveComments);
        r.savePropMode = boolOr(rm, "savePropMode", r.savePropMode);
        r.saveSatellite = boolOr(rm, "saveSatellite", r.saveSatellite);
        r.saveSatMode = boolOr(rm, "saveSatMode", r.saveSatMode);
        r.saveFreqRx = boolOr(rm, "saveFreqRx", r.saveFreqRx);
        r.txPower = stringOr(rm, "txPower", r.txPower);
        r.comments = stringOr(rm, "comments", r.comments);
        r.propMode = stringOr(rm, "propMode", r.propMode);
        r.satellite = stringOr(rm, "satellite", r.satellite);
        r.satMode = stringOr(rm, "satMode", r.satMode);
        r.freqRx = stringOr(rm, "freqRx", r.freqRx);
    }

    const QJsonObject ct = set.value(QStringLiteral("contest")).toObject();
    {
        Contest& k = c.contest;
        k.enabled = boolOr(ct, "enabled", k.enabled);
        k.selected = intOr(ct, "selected", k.selected);
        k.fieldDayExchange = stringOr(ct, "fieldDayExchange", k.fieldDayExchange);
        k.rttyExchange = stringOr(ct, "rttyExchange", k.rttyExchange);
        k.contestName = stringOr(ct, "contestName", k.contestName);
        k.individualContestName = boolOr(ct, "individualContestName", k.individualContestName);
        k.nccc = boolOr(ct, "nccc", k.nccc);
        const QJsonObject cb = ct.value(QStringLiteral("cabrillo")).toObject();
        Contest::Cabrillo& b = k.cabrillo;
        b.location = stringOr(cb, "location", b.location);
        b.contest = stringOr(cb, "contest", b.contest);
        b.callsign = stringOr(cb, "callsign", b.callsign);
        b.categoryOperator = stringOr(cb, "categoryOperator", b.categoryOperator);
        b.categoryTransmitter = stringOr(cb, "categoryTransmitter", b.categoryTransmitter);
        b.categoryPower = stringOr(cb, "categoryPower", b.categoryPower);
        b.categoryAssisted = stringOr(cb, "categoryAssisted", b.categoryAssisted);
        b.categoryBand = stringOr(cb, "categoryBand", b.categoryBand);
        b.claimedScore = stringOr(cb, "claimedScore", b.claimedScore);
        b.operators = stringOr(cb, "operators", b.operators);
        b.club = stringOr(cb, "club", b.club);
        b.name = stringOr(cb, "name", b.name);
        b.address1 = stringOr(cb, "address1", b.address1);
        b.address2 = stringOr(cb, "address2", b.address2);
    }

    const QJsonObject fx = set.value(QStringLiteral("fox")).toObject();
    {
        Fox& f = c.fox;
        f.nSlots = intOr(fx, "nSlots", f.nSlots);
        f.nList = intOr(fx, "nList", f.nList);
        f.houndSort = intOr(fx, "houndSort", f.houndSort);
        f.workDupes = boolOr(fx, "workDupes", f.workDupes);
        f.rxAll = boolOr(fx, "rxAll", f.rxAll);
        f.freeText = stringOr(fx, "freeText", f.freeText);
    }

    const QJsonObject pr = set.value(QStringLiteral("pskReporter")).toObject();
    c.pskReporter.enabled = boolOr(pr, "enabled", c.pskReporter.enabled);
    c.pskReporter.tcp = boolOr(pr, "tcp", c.pskReporter.tcp);
    c.pskReporter.host = stringOr(pr, "host", c.pskReporter.host);
    c.pskReporter.port = intOr(pr, "port", c.pskReporter.port);

    const QJsonObject al = set.value(QStringLiteral("alerts")).toObject();
    c.alerts.enabled = boolOr(al, "enabled", c.alerts.enabled);
    for (const QJsonValue& v : al.value(QStringLiteral("categories")).toArray())
        if (v.isString()) c.alerts.categories.append(v.toString());
    for (const QJsonValue& v : al.value(QStringLiteral("wanted")).toArray())
        if (v.isString()) c.alerts.wanted.append(v.toString());

    const QJsonObject wf = set.value(QStringLiteral("waterfall")).toObject();
    Waterfall& w = c.waterfall;
    w.startHz = intOr(wf, "startHz", w.startHz);
    w.endHz = intOr(wf, "endHz", w.endHz);
    w.timeSpanS = intOr(wf, "timeSpanS", w.timeSpanS);
    w.palette = stringOr(wf, "palette", w.palette);
    w.levelMode = stringOr(wf, "levelMode", w.levelMode);
    w.autoOffsetDb = intOr(wf, "autoOffsetDb", w.autoOffsetDb);
    w.autoRangeDb = intOr(wf, "autoRangeDb", w.autoRangeDb);
    w.floorTrackS = doubleOr(wf, "floorTrackS", w.floorTrackS);
    w.manualBottomDb = intOr(wf, "manualBottomDb", w.manualBottomDb);
    w.manualRangeDb = intOr(wf, "manualRangeDb", w.manualRangeDb);
    w.showLabels = boolOr(wf, "showLabels", w.showLabels);
    w.labelKinds = stringOr(wf, "labelKinds", w.labelKinds);
    w.labelFontPx = intOr(wf, "labelFontPx", w.labelFontPx);

    const QJsonObject mp = set.value(QStringLiteral("map")).toObject();
    c.map.ageMinutes = intOr(mp, "ageMinutes", c.map.ageMinutes);
    c.map.show = stringOr(mp, "show", c.map.show);
    c.map.labels = boolOr(mp, "labels", c.map.labels);
    c.map.view = stringOr(mp, "view", c.map.view);
    c.map.globe = boolOr(mp, "globe", c.map.globe);
    c.map.paths = boolOr(mp, "paths", c.map.paths);
    c.map.dayNight = boolOr(mp, "dayNight", c.map.dayNight);
    c.map.dark = boolOr(mp, "dark", c.map.dark);
    c.map.brightness = intOr(mp, "brightness", c.map.brightness);

    c.normalize();
    return c;
}

QJsonObject Ft8PocConfig::toDocument(const QJsonObject& existing, const Ft8PocConfig& cfg)
{
    Ft8PocConfig c = cfg;
    c.normalize();

    QJsonObject doc = existing;
    if (!doc.value(QStringLiteral("schema")).isDouble())
        doc.insert(QStringLiteral("schema"), kSchema);   // a newer number stays as it is
    const QString active = activeName(doc);
    doc.insert(QStringLiteral("active"), active);

    QJsonObject sets = doc.value(QStringLiteral("sets")).toObject();
    QJsonObject set = sets.value(active).toObject();

    QJsonObject st = set.value(QStringLiteral("station")).toObject();
    st.insert(QStringLiteral("myCall"), c.station.myCall);
    st.insert(QStringLiteral("myGrid"), c.station.myGrid);
    st.insert(QStringLiteral("autoGrid"), c.station.autoGrid);
    st.insert(QStringLiteral("iaruRegion"), c.station.iaruRegion);
    set.insert(QStringLiteral("station"), st);

    QJsonObject dc = set.value(QStringLiteral("decoder")).toObject();
    dc.insert(QStringLiteral("mode"), c.decoder.mode);
    dc.insert(QStringLiteral("depth"), c.decoder.depth);
    dc.insert(QStringLiteral("enableAp"), c.decoder.enableAp);
    dc.insert(QStringLiteral("jt9Path"), c.decoder.jt9Path);
    dc.insert(QStringLiteral("hideAp"), c.decoder.hideAp);
    dc.insert(QStringLiteral("reduceFalseDecodes"), c.decoder.reduceFalseDecodes);
    dc.insert(QStringLiteral("rxOffsetHz"), c.decoder.rxOffsetHz);
    dc.insert(QStringLiteral("rxGainDb"), c.decoder.rxGainDb);
    dc.insert(QStringLiteral("disableWaterfallClicks"), c.decoder.disableWaterfallClicks);
    dc.insert(QStringLiteral("labelDoubleClick"), c.decoder.labelDoubleClick);
    {
        const Ft8MultithreadSettings& mt = c.decoder.multithread;
        QJsonObject m = dc.value(QStringLiteral("multithread")).toObject();   // keeps unknown keys
        m.insert(QStringLiteral("enabled"), mt.enabled);
        m.insert(QStringLiteral("threads"), mt.threads);
        m.insert(QStringLiteral("cycles"), mt.cycles);
        m.insert(QStringLiteral("sensitivity"), mt.sensitivity);
        m.insert(QStringLiteral("decoderStart"), mt.decoderStart);
        m.insert(QStringLiteral("rxFreqSensitivity"), mt.rxFreqSensitivity);
        m.insert(QStringLiteral("wideDxSearch"), mt.wideDxSearch);
        m.insert(QStringLiteral("hideDupes"), mt.hideDupes);
        dc.insert(QStringLiteral("multithread"), m);
    }
    set.insert(QStringLiteral("decoder"), dc);

    const Display& d = c.display;
    QJsonObject dp = set.value(QStringLiteral("display")).toObject();
    dp.insert(QStringLiteral("decodesFromTop"), d.decodesFromTop);
    dp.insert(QStringLiteral("insertBlank"), d.insertBlank);
    dp.insert(QStringLiteral("detailedBlank"), d.detailedBlank);
    dp.insert(QStringLiteral("showDxcc"), d.showDxcc);
    dp.insert(QStringLiteral("principalPrefix"), d.principalPrefix);
    dp.insert(QStringLiteral("dxccAllMessages"), d.dxccAllMessages);
    dp.insert(QStringLiteral("miles"), d.miles);
    dp.insert(QStringLiteral("showDistance"), d.showDistance);
    dp.insert(QStringLiteral("showAzimuth"), d.showAzimuth);
    dp.insert(QStringLiteral("eraseOnBandChange"), d.eraseOnBandChange);
    dp.insert(QStringLiteral("alternateErase"), d.alternateErase);
    dp.insert(QStringLiteral("txToRxPane"), d.txToRxPane);
    dp.insert(QStringLiteral("fontFamily"), d.fontFamily);
    dp.insert(QStringLiteral("fontPt"), d.fontPt);
    set.insert(QStringLiteral("display"), dp);

    const Highlight& h = c.highlight;
    QJsonObject hl = set.value(QStringLiteral("highlight")).toObject();
    hl.insert(QStringLiteral("rules"), rulesToJson(h.rules));
    hl.insert(QStringLiteral("byMode"), h.byMode);
    hl.insert(QStringLiteral("includeWae"), h.includeWae);
    hl.insert(QStringLiteral("onlyFields"), h.onlyFields);
    hl.insert(QStringLiteral("also73"), h.also73);
    hl.insert(QStringLiteral("allFromStation"), h.allFromStation);
    hl.insert(QStringLiteral("lotwUrl"), h.lotwUrl);
    hl.insert(QStringLiteral("lotwDays"), h.lotwDays);
    set.insert(QStringLiteral("highlight"), hl);

    const Filters& f = c.filters;
    QJsonObject fl = set.value(QStringLiteral("filters")).toObject();
    fl.insert(QStringLiteral("hideListOn"), f.hideListOn);
    fl.insert(QStringLiteral("hideList"), toJson(f.hideList));
    fl.insert(QStringLiteral("showOnlyOn"), f.showOnlyOn);
    fl.insert(QStringLiteral("showOnly"), toJson(f.showOnly));
    fl.insert(QStringLiteral("alwaysPassOn"), f.alwaysPassOn);
    fl.insert(QStringLiteral("alwaysPass"), toJson(f.alwaysPass));
    fl.insert(QStringLiteral("callingOnly"), f.callingOnly);
    fl.insert(QStringLiteral("twoDays"), f.twoDays);
    QJsonArray terr, hideTerr;
    for (size_t i = 0; i < 4; ++i) {
        terr.append(f.territory[i]);
        hideTerr.append(f.hideTerritory[i]);
    }
    fl.insert(QStringLiteral("territory"), terr);
    fl.insert(QStringLiteral("hideTerritory"), hideTerr);
    fl.insert(QStringLiteral("hideWorkedBand"), f.hideWorkedBand);
    fl.insert(QStringLiteral("hideWorkedToday"), f.hideWorkedToday);
    fl.insert(QStringLiteral("hideIgnored"), f.hideIgnored);
    fl.insert(QStringLiteral("hideContinents"), toJson(f.hideContinents));
    fl.insert(QStringLiteral("ignoreList"), toJson(f.ignoreList));
    fl.insert(QStringLiteral("cqOnly"), f.cqOnly);
    fl.insert(QStringLiteral("bypass"), f.bypass);
    fl.insert(QStringLiteral("forWaitAndPounceOnly"), f.forWaitAndPounceOnly);
    fl.insert(QStringLiteral("ignoreWorkedBand"), f.ignoreWorkedBand);
    fl.insert(QStringLiteral("ignoreWorkedToday"), f.ignoreWorkedToday);
    fl.insert(QStringLiteral("ignoreIgnored"), f.ignoreIgnored);
    set.insert(QStringLiteral("filters"), fl);

    QJsonObject fq = set.value(QStringLiteral("frequencies")).toObject();
    if (c.frequencies.list == Ft8FrequencyList::defaults()) {
        fq.remove(QStringLiteral("list"));   // stored only once edited
    } else {
        QJsonArray list;
        for (const Ft8FrequencyItem& i : c.frequencies.list)
            list.append(QJsonObject{{QStringLiteral("hz"), double(i.hz)},
                                    {QStringLiteral("mode"), i.mode},
                                    {QStringLiteral("region"), i.region},
                                    {QStringLiteral("description"), i.description},
                                    {QStringLiteral("source"), i.source},
                                    {QStringLiteral("start"), dateTimeText(i.start)},
                                    {QStringLiteral("end"), dateTimeText(i.end)},
                                    {QStringLiteral("preferred"), i.preferred}});
        fq.insert(QStringLiteral("list"), list);
    }
    QJsonArray stations;
    for (const Ft8StationItem& st : c.frequencies.stations)
        stations.append(QJsonObject{{QStringLiteral("band"), st.band},
                                    {QStringLiteral("offsetHz"), double(st.offsetHz)},
                                    {QStringLiteral("antenna"), st.antenna}});
    fq.insert(QStringLiteral("stations"), stations);
    set.insert(QStringLiteral("frequencies"), fq);

    QJsonObject tx = set.value(QStringLiteral("transmit")).toObject();
    tx.insert(QStringLiteral("monitorLastUsed"), c.transmit.monitorLastUsed);
    tx.insert(QStringLiteral("lastDialHz"), double(c.transmit.lastDialHz));
    {
        const Transmit& t = c.transmit;
        tx.insert(QStringLiteral("singleDecode"), t.singleDecode);
        tx.insert(QStringLiteral("watchdogMinutes"), t.watchdogMinutes);
        tx.insert(QStringLiteral("tuneWatchdog"), t.tuneWatchdog);
        tx.insert(QStringLiteral("tuneWatchdogS"), t.tuneWatchdogS);
        tx.insert(QStringLiteral("disableTxAfter73"), t.disableTxAfter73);
        tx.insert(QStringLiteral("cwIdAfter73"), t.cwIdAfter73);
        tx.insert(QStringLiteral("cwIdIntervalMin"), t.cwIdIntervalMin);
        tx.insert(QStringLiteral("quickCall"), t.quickCall);
        tx.insert(QStringLiteral("forceCall1st"), t.forceCall1st);
        tx.insert(QStringLiteral("allowTxQsy"), t.allowTxQsy);
        tx.insert(QStringLiteral("rxToTxAfterQso"), t.rxToTxAfterQso);
        tx.insert(QStringLiteral("clearDxCall"), t.clearDxCall);
        tx.insert(QStringLiteral("clearDxGrid"), t.clearDxGrid);
        tx.insert(QStringLiteral("progressRed"), t.progressRed);
        tx.insert(QStringLiteral("alternateBindings"), t.alternateBindings);
        tx.insert(QStringLiteral("txDelayS"), t.txDelayS);
        tx.insert(QStringLiteral("autoSeq"), t.autoSeq);
        tx.insert(QStringLiteral("respond"), t.respondCq);
        tx.remove(QStringLiteral("call1st"));
        tx.remove(QStringLiteral("monitorOff"));   // "Monitor off at startup" is gone: the window always decodes
        tx.insert(QStringLiteral("waitFeatures"), t.waitFeatures);
        tx.insert(QStringLiteral("holdTxFreq"), t.holdTxFreq);
        tx.insert(QStringLiteral("txFirst"), t.txFirst);
        tx.insert(QStringLiteral("sendRR73"), t.sendRR73);
        tx.insert(QStringLiteral("txOffsetHz"), t.txOffsetHz);
        tx.insert(QStringLiteral("macros"), toJson(t.macros));
        tx.insert(QStringLiteral("outAttenuation"), t.outAttenuation);
        tx.insert(QStringLiteral("serialNumber"), t.serialNumber);
        tx.insert(QStringLiteral("encoder"), t.encoder);
        tx.insert(QStringLiteral("pwrBandTxMemory"), t.pwrBandTxMemory);
        tx.insert(QStringLiteral("pwrBandTuneMemory"), t.pwrBandTuneMemory);
        for (const auto& [key, table] : {std::pair{"pwrBandTxTable", &t.pwrBandTxTable},
                                         std::pair{"pwrBandTuneTable", &t.pwrBandTuneTable}}) {
            QJsonObject o;
            for (auto it = table->cbegin(); it != table->cend(); ++it) o.insert(it.key(), it.value());
            tx.insert(QLatin1String(key), o);
        }
    }
    set.insert(QStringLiteral("transmit"), tx);

    QJsonObject sv = set.value(QStringLiteral("saving")).toObject();
    sv.insert(QStringLiteral("wav"), c.saving.wav == Saving::Wav::Decoded ? QStringLiteral("decoded")
                                     : c.saving.wav == Saving::Wav::All   ? QStringLiteral("all")
                                                                          : QStringLiteral("none"));
    sv.insert(QStringLiteral("removeOld"), c.saving.removeOld);
    sv.insert(QStringLiteral("allTxt"), c.saving.allTxt == Saving::AllTxt::Yearly    ? QStringLiteral("yearly")
                                        : c.saving.allTxt == Saving::AllTxt::Monthly ? QStringLiteral("monthly")
                                        : c.saving.allTxt == Saving::AllTxt::Disabled ? QStringLiteral("disabled")
                                                                                      : QStringLiteral("none"));
    sv.insert(QStringLiteral("saveDir"), c.saving.saveDir);
    sv.insert(QStringLiteral("allTxtDir"), c.saving.allTxtDir);
    set.insert(QStringLiteral("saving"), sv);

    QJsonObject nw = set.value(QStringLiteral("network")).toObject();
    nw.insert(QStringLiteral("udpServer"), c.network.udpServer);
    nw.insert(QStringLiteral("udpPort"), c.network.udpPort);
    nw.insert(QStringLiteral("udpInterfaces"), QJsonArray::fromStringList(c.network.udpInterfaces));
    nw.insert(QStringLiteral("udpTtl"), c.network.udpTtl);
    nw.insert(QStringLiteral("acceptRequests"), c.network.acceptRequests);
    nw.insert(QStringLiteral("notify"), c.network.notify);
    nw.insert(QStringLiteral("restoreWindow"), c.network.restoreWindow);
    set.insert(QStringLiteral("network"), nw);

    {
        // No secret is written here: the API key and the eQSL password are in the keychain.
        const Logging& l = c.logging;
        QJsonObject lg = set.value(QStringLiteral("logging")).toObject();
        lg.insert(QStringLiteral("promptToLog"), l.promptToLog);
        lg.insert(QStringLiteral("autoLog"), l.autoLog);
        lg.insert(QStringLiteral("contestingOnly"), l.contestingOnly);
        lg.insert(QStringLiteral("opCall"), l.opCall);
        lg.insert(QStringLiteral("logAsRtty"), l.logAsRtty);
        lg.insert(QStringLiteral("reportInComments"), l.reportInComments);
        lg.insert(QStringLiteral("log4DigitGrids"), l.log4DigitGrids);
        lg.insert(QStringLiteral("addToAppLog"), l.addToAppLog);
        lg.insert(QStringLiteral("zz00"), l.zz00);
        lg.insert(QStringLiteral("specOpInComments"), l.specOpInComments);
        lg.insert(QStringLiteral("cloudlog"), l.cloudlog);
        lg.insert(QStringLiteral("cloudlogUrl"), l.cloudlogUrl);
        lg.insert(QStringLiteral("cloudlogStationId"), l.cloudlogStationId);
        lg.insert(QStringLiteral("eqsl"), l.eqsl);
        lg.insert(QStringLiteral("eqslUser"), l.eqslUser);
        lg.insert(QStringLiteral("eqslNick"), l.eqslNick);
        lg.insert(QStringLiteral("n1mm"), l.n1mm);
        lg.insert(QStringLiteral("n1mmServer"), l.n1mmServer);
        lg.insert(QStringLiteral("n1mmPort"), l.n1mmPort);
        QJsonObject rm = lg.value(QStringLiteral("remember")).toObject();
        const Logging::Remember& r = l.remember;
        rm.insert(QStringLiteral("saveTxPower"), r.saveTxPower);
        rm.insert(QStringLiteral("saveComments"), r.saveComments);
        rm.insert(QStringLiteral("savePropMode"), r.savePropMode);
        rm.insert(QStringLiteral("saveSatellite"), r.saveSatellite);
        rm.insert(QStringLiteral("saveSatMode"), r.saveSatMode);
        rm.insert(QStringLiteral("saveFreqRx"), r.saveFreqRx);
        rm.insert(QStringLiteral("txPower"), r.txPower);
        rm.insert(QStringLiteral("comments"), r.comments);
        rm.insert(QStringLiteral("propMode"), r.propMode);
        rm.insert(QStringLiteral("satellite"), r.satellite);
        rm.insert(QStringLiteral("satMode"), r.satMode);
        rm.insert(QStringLiteral("freqRx"), r.freqRx);
        lg.insert(QStringLiteral("remember"), rm);
        set.insert(QStringLiteral("logging"), lg);
    }

    {
        const Contest& k = c.contest;
        QJsonObject ct = set.value(QStringLiteral("contest")).toObject();
        ct.insert(QStringLiteral("enabled"), k.enabled);
        ct.insert(QStringLiteral("selected"), k.selected);
        ct.insert(QStringLiteral("fieldDayExchange"), k.fieldDayExchange);
        ct.insert(QStringLiteral("rttyExchange"), k.rttyExchange);
        ct.insert(QStringLiteral("contestName"), k.contestName);
        ct.insert(QStringLiteral("individualContestName"), k.individualContestName);
        ct.insert(QStringLiteral("nccc"), k.nccc);
        QJsonObject cb = ct.value(QStringLiteral("cabrillo")).toObject();
        const Contest::Cabrillo& b = k.cabrillo;
        cb.insert(QStringLiteral("location"), b.location);
        cb.insert(QStringLiteral("contest"), b.contest);
        cb.insert(QStringLiteral("callsign"), b.callsign);
        cb.insert(QStringLiteral("categoryOperator"), b.categoryOperator);
        cb.insert(QStringLiteral("categoryTransmitter"), b.categoryTransmitter);
        cb.insert(QStringLiteral("categoryPower"), b.categoryPower);
        cb.insert(QStringLiteral("categoryAssisted"), b.categoryAssisted);
        cb.insert(QStringLiteral("categoryBand"), b.categoryBand);
        cb.insert(QStringLiteral("claimedScore"), b.claimedScore);
        cb.insert(QStringLiteral("operators"), b.operators);
        cb.insert(QStringLiteral("club"), b.club);
        cb.insert(QStringLiteral("name"), b.name);
        cb.insert(QStringLiteral("address1"), b.address1);
        cb.insert(QStringLiteral("address2"), b.address2);
        ct.insert(QStringLiteral("cabrillo"), cb);
        set.insert(QStringLiteral("contest"), ct);
    }

    {
        const Fox& f = c.fox;
        QJsonObject fx = set.value(QStringLiteral("fox")).toObject();
        fx.insert(QStringLiteral("nSlots"), f.nSlots);
        fx.insert(QStringLiteral("nList"), f.nList);
        fx.insert(QStringLiteral("houndSort"), f.houndSort);
        fx.insert(QStringLiteral("workDupes"), f.workDupes);
        fx.insert(QStringLiteral("rxAll"), f.rxAll);
        fx.insert(QStringLiteral("freeText"), f.freeText);
        set.insert(QStringLiteral("fox"), fx);
    }

    QJsonObject pr = set.value(QStringLiteral("pskReporter")).toObject();
    pr.insert(QStringLiteral("enabled"), c.pskReporter.enabled);
    pr.insert(QStringLiteral("tcp"), c.pskReporter.tcp);
    pr.insert(QStringLiteral("host"), c.pskReporter.host);
    pr.insert(QStringLiteral("port"), c.pskReporter.port);
    set.insert(QStringLiteral("pskReporter"), pr);

    QJsonObject al = set.value(QStringLiteral("alerts")).toObject();
    al.insert(QStringLiteral("enabled"), c.alerts.enabled);
    al.insert(QStringLiteral("categories"), QJsonArray::fromStringList(c.alerts.categories));
    al.insert(QStringLiteral("wanted"), QJsonArray::fromStringList(c.alerts.wanted));
    set.insert(QStringLiteral("alerts"), al);

    const Waterfall& w = c.waterfall;
    QJsonObject wf = set.value(QStringLiteral("waterfall")).toObject();
    wf.insert(QStringLiteral("startHz"), w.startHz);
    wf.insert(QStringLiteral("endHz"), w.endHz);
    wf.insert(QStringLiteral("timeSpanS"), w.timeSpanS);
    wf.insert(QStringLiteral("palette"), w.palette);
    wf.insert(QStringLiteral("levelMode"), w.levelMode);
    wf.insert(QStringLiteral("autoOffsetDb"), w.autoOffsetDb);
    wf.insert(QStringLiteral("autoRangeDb"), w.autoRangeDb);
    wf.insert(QStringLiteral("floorTrackS"), w.floorTrackS);
    wf.insert(QStringLiteral("manualBottomDb"), w.manualBottomDb);
    wf.insert(QStringLiteral("manualRangeDb"), w.manualRangeDb);
    wf.insert(QStringLiteral("showLabels"), w.showLabels);
    wf.insert(QStringLiteral("labelKinds"), w.labelKinds);
    wf.insert(QStringLiteral("labelFontPx"), w.labelFontPx);
    set.insert(QStringLiteral("waterfall"), wf);

    QJsonObject mp = set.value(QStringLiteral("map")).toObject();
    mp.insert(QStringLiteral("ageMinutes"), c.map.ageMinutes);
    mp.insert(QStringLiteral("show"), c.map.show);
    mp.insert(QStringLiteral("labels"), c.map.labels);
    mp.insert(QStringLiteral("view"), c.map.view);
    mp.insert(QStringLiteral("globe"), c.map.globe);
    mp.insert(QStringLiteral("paths"), c.map.paths);
    mp.insert(QStringLiteral("dayNight"), c.map.dayNight);
    mp.insert(QStringLiteral("dark"), c.map.dark);
    mp.insert(QStringLiteral("brightness"), c.map.brightness);
    set.insert(QStringLiteral("map"), mp);

    sets.insert(active, set);
    doc.insert(QStringLiteral("sets"), sets);
    return doc;
}

Ft8PocConfig Ft8PocConfig::load()
{
    auto& s = AppSettings::instance();
    const QString raw = s.value(QString::fromLatin1(kSettingsKey), QString()).toString();
    if (raw.isEmpty()) {
        Ft8PocConfig c;
        // The PoC kept only the grid, under its own key.
        c.station.myGrid = s.value(QString::fromLatin1(kLegacyGridKey), QString()).toString();
        c.normalize();
        return c;
    }
    return fromDocument(QJsonDocument::fromJson(raw.toUtf8()).object());
}

void Ft8PocConfig::save() const
{
    auto& s = AppSettings::instance();
    const QString key = QString::fromLatin1(kSettingsKey);
    const QJsonObject existing =
        QJsonDocument::fromJson(s.value(key, QString()).toString().toUtf8()).object();
    s.setValue(key, QString::fromUtf8(
        QJsonDocument(toDocument(existing, *this)).toJson(QJsonDocument::Compact)));
    if (s.contains(QString::fromLatin1(kLegacyGridKey)))
        s.remove(QString::fromLatin1(kLegacyGridKey));
    s.save();
}

} // namespace AetherSDR

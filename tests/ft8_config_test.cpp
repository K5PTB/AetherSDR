#include "models/Ft8ToolConfig.h"

#include <QDateTime>
#include <QTimeZone>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <algorithm>
#include <cstdio>

// The FT8/FT4 tool settings document, through its pure functions only (no
// AppSettings): defaults, a round trip, clamping and casing, that unknown keys
// and other named sets survive a save, bad input, and a newer schema.

namespace {

using AetherSDR::Ft8ToolConfig;

int fail(const char* message)
{
    std::fprintf(stderr, "ft8_config_test: %s\n", message);
    return 1;
}

QJsonObject parse(const char* json)
{
    return QJsonDocument::fromJson(QByteArray(json)).object();
}

int testDefaults()
{
    const Ft8ToolConfig c = Ft8ToolConfig::fromDocument({});
    if (!(c == Ft8ToolConfig{})) return fail("an empty document must give the defaults");
    if (c.station.myCall != QString() || c.station.myGrid != QString() || c.station.autoGrid)
        return fail("station defaults");
    if (c.decoder.depth != 3 || c.decoder.enableAp || !c.decoder.jt9Path.isEmpty())
        return fail("decoder defaults");
    const auto& w = c.waterfall;
    if (w.startHz != 100 || w.endHz != 3100 || w.timeSpanS != 120 || w.palette != "glacier"
        || w.levelMode != "auto" || w.autoOffsetDb != 3 || w.autoRangeDb != 30
        || w.floorTrackS != 3.0 || w.manualBottomDb != -100 || w.manualRangeDb != 30
        || !w.showLabels || w.labelKinds != "all" || w.labelFontPx != 11)
        return fail("waterfall defaults");
    if (c.map.ageMinutes != 2 || c.map.show != "all" || !c.map.labels) return fail("map defaults");
    if (c.map.view != "hear" || c.map.globe || c.map.paths || !c.map.dayNight || c.map.dark || c.map.brightness != 100)
        return fail("map view and basemap defaults");
    if (c.decoder.hideAp || c.decoder.reduceFalseDecodes) return fail("decoder display defaults");
    // WSJT-X: RxFreq 1500 (mainwindow.cpp:1872), DisableClicksOnWaterfall false (:1999).
    if (c.decoder.rxOffsetHz != 1500 || c.decoder.disableWaterfallClicks) return fail("Rx offset defaults");
    if (c.decoder.rxGainDb != 0) return fail("Rx gain defaults to 0 dB (the audio as it comes)");
    if (c.decoder.mode != QLatin1String("FT8")) return fail("the mode defaults to FT8");
    // WSJT-X v3.0.2's stored defaults (Configuration.cpp ~2468-2636).
    const auto& d = c.display;
    if (d.decodesFromTop || !d.insertBlank || !d.detailedBlank || !d.showDxcc || d.principalPrefix
        || d.dxccAllMessages || d.miles || d.showDistance || d.showAzimuth || d.eraseOnBandChange
        || !d.alternateErase || !d.fontFamily.isEmpty() || d.fontPt != 0)
        return fail("display defaults");
    return 0;
}

// The Colors page's section: WSJT-X v3.0.2's "Default 1" and its option defaults
// (models/DecodeHighlightingModel.cpp, Configuration.cpp:1788-1797,2574-2583).
int testHighlight()
{
    using H = Ft8ToolConfig::Highlight;
    const Ft8ToolConfig d;
    const H& h = d.highlight;
    if (h.rules.size() != 25) return fail("16 WSJT-X rules and 9 Filters menu rules");
    if (H::ruleKeys().size() != 25) return fail("25 rule keys");
    // The Filters menu rules come first: they outrank decode highlighting, as in WSJT-X.
    constexpr int F = 25 - H::kWsjtxRules;   // 9
    for (int i = 0; i < F; ++i)
        if (!H::isFilterRule(h.rules[i].key) || h.rules[i].enabled || h.rules[i].color.isEmpty())
            return fail("the Filters menu highlight rules come first, off, with a color");
    for (int i = F; i < 25; ++i)
        if (H::isFilterRule(h.rules[i].key)) return fail("WSJT-X's 16 follow the Filters menu rules");
    if (h.byMode || h.includeWae || h.onlyFields || !h.also73 || h.allFromStation || h.lotwDays != 365
        || h.lotwUrl != "http://lotw.arrl.org/lotw-user-activity.csv")
        return fail("highlight option defaults");
    if (h.rules[F].key != "myCall" || h.rules[F].color != "#ff6666" || !h.rules[F].enabled)
        return fail("Default 1: My Call first of WSJT-X's rules, background ff6666");
    if (h.rules[F + 5].key != "ituZone" || h.rules[F + 5].enabled) return fail("Default 1: ITU zone off");
    if (h.rules[F + 13].key != "lotw" || h.rules[F + 13].color != "#990000" || h.rules[F + 13].enabled)
        return fail("Default 1: LoTW is a dark red (its foreground), off");
    if (h.rules[F + 15].key != "tx" || h.rules[F + 15].color != "#ffff00") return fail("Default 1: Tx yellow, last");
    if (H::scheme2().size() != 25 || H::scheme2()[F].key != "lotw" || H::scheme2()[F + 15].color != "#ffa5c6")
        return fail("Default 2");
    for (int i = 0; i < F; ++i)
        if (!H::isFilterRule(H::scheme2()[i].key)) return fail("Default 2: the Filters menu rules first");
    for (int i = F; i < 25; ++i)
        if (!H::scheme2()[i].enabled) return fail("Default 2 enables every WSJT-X rule");
    if (H::ruleName("cq") != "CQ in message" || H::ruleName("lotw") != "LoTW User") return fail("rule names");

    Ft8ToolConfig c;
    c.highlight.rules = H::scheme2();
    c.highlight.rules.move(3, 0);
    c.highlight.rules[0].color = "#123456";
    c.highlight.byMode = true;
    c.highlight.includeWae = true;
    c.highlight.onlyFields = true;
    c.highlight.also73 = false;
    c.highlight.allFromStation = true;
    c.highlight.lotwUrl = "http://example.invalid/x.csv";
    c.highlight.lotwDays = 30;
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("highlight round trip");

    // Repair: unknown ids and repeats dropped, missing rules added at Default 1 (Filters menu rules at the front), a bad color
    // replaced by the rule's Default 1 color.
    Ft8ToolConfig r = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"highlight":{
        "rules":[{"key":"cq","enabled":true,"color":"#ABCDEF"},
                 {"key":"cq","enabled":false},{"key":"nonsense","enabled":true},
                 {"key":"myCall","enabled":true,"color":"red"}],
        "lotwDays":99999,"lotwUrl":"  "}}}})"));
    // Missing Filters menu rules go to the front (they outrank), other missing rules to the end.
    if (r.highlight.rules.size() != 25 || r.highlight.rules[0].key != "workedBand" || r.highlight.rules[1].key != "worked"
        || r.highlight.rules[8].key != "whitelist" || r.highlight.rules[9].key != "cq"
        || r.highlight.rules[9].color != "#abcdef" || !r.highlight.rules[9].enabled
        || r.highlight.rules[10].key != "myCall" || r.highlight.rules[10].color != "#ff6666"
        || r.highlight.rules[11].key != "continent")
        return fail("rule list repair");
    // A list saved before "worked" (any band) existed: it lands just after "worked before on band", wherever the
    // user has put that, and the rest keep their order.
    {
        Ft8ToolConfig::Highlight older;
        older.rules.erase(std::remove_if(older.rules.begin(), older.rules.end(),
                                         [](const auto& x) { return x.key == QLatin1String("worked"); }),
                          older.rules.end());
        for (int i = 0; i < older.rules.size(); ++i)   // the user moved "worked before on band" below "My Call"
            if (older.rules[i].key == QLatin1String("workedBand")) { older.rules.move(i, 9); break; }
        older.rules[9].enabled = true;
        QStringList before;
        for (const auto& x : older.rules) before << x.key;
        Ft8ToolConfig oc;
        oc.highlight = older;
        const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, oc));
        QStringList after, expected = before;
        for (const auto& x : back.highlight.rules) after << x.key;
        expected.insert(expected.indexOf(QStringLiteral("workedBand")) + 1, QStringLiteral("worked"));
        if (after != expected || back.highlight.rules[10].enabled)
            return fail("a rule list from before \"worked\": it is added after \"workedBand\", off");
    }

    // Migration from the two-color format: the background, else the
    // foreground, else the default; "color" wins when present; fg/bg are not written back.
    const QJsonObject old = parse(R"({"sets":{"Default":{"highlight":{"rules":[
        {"key":"myCall","enabled":true,"foreground":"#010203","background":"#aabbcc"},
        {"key":"lotw","enabled":true,"foreground":"#112233","background":""},
        {"key":"dxcc","enabled":true,"foreground":"","background":""},
        {"key":"cq","enabled":true,"foreground":"#010203","background":"#aabbcc","color":"#445566"}]}}}})");
    Ft8ToolConfig m = Ft8ToolConfig::fromDocument(old);
    const auto colorOf = [&m](const char* key) {
        for (const auto& x : m.highlight.rules) if (x.key == key) return x.color;
        return QString("none");
    };
    if (colorOf("myCall") != "#aabbcc" || colorOf("lotw") != "#112233" || colorOf("dxcc") != "#ff00ff"
        || colorOf("cq") != "#445566")
        return fail("migration from foreground/background to one color");
    const QJsonArray written = Ft8ToolConfig::toDocument(old, m).value("sets").toObject().value("Default").toObject()
                                   .value("highlight").toObject().value("rules").toArray();
    for (const QJsonValue& v : written) {
        const QJsonObject o = v.toObject();
        if (o.contains("foreground") || o.contains("background") || !o.contains("color"))
            return fail("saved rules carry only color");
    }
    if (r.highlight.lotwDays != 9999 || r.highlight.lotwUrl != H().lotwUrl) return fail("LoTW fields clamped");

    // Unknown keys in the section survive a save.
    const QJsonObject existing = parse(R"({"sets":{"Default":{"highlight":{"future":7}}}})");
    const QJsonObject out = Ft8ToolConfig::toDocument(existing, c);
    if (out.value("sets").toObject().value("Default").toObject().value("highlight").toObject().value("future").toInt()
        != 7)
        return fail("unknown key in the highlight section lost");
    // allFromStation is stored under highlight and read back from there.
    Ft8ToolConfig on;
    on.highlight.allFromStation = true;
    if (!Ft8ToolConfig::toDocument({}, on).value("sets").toObject().value("Default").toObject()
             .value("highlight").toObject().value("allFromStation").toBool())
        return fail("allFromStation is written under highlight");
    // The map section keeps unknown keys too.
    const QJsonObject mapDoc = parse(R"({"sets":{"Default":{"map":{"future":9,"ageMinutes":5}}}})");
    const QJsonObject mapOut = Ft8ToolConfig::toDocument(mapDoc, Ft8ToolConfig());
    const QJsonObject mapSec = mapOut.value("sets").toObject().value("Default").toObject().value("map").toObject();
    if (mapSec.value("future").toInt() != 9) return fail("unknown key in the map section lost");
    if (mapSec.value("ageMinutes").toInt() != 2) return fail("the map section is overwritten by the config");
    if (Ft8ToolConfig::fromDocument(mapDoc).map.ageMinutes != 5) return fail("map age read from the document");
    return 0;
}

int testRoundTrip()
{
    Ft8ToolConfig c;
    c.station = {QStringLiteral("K5PTB"), QStringLiteral("EM13QC"), true};
    c.decoder = {2, true, QStringLiteral("/opt/wsjtx/jt9")};
    c.waterfall.startHz = 300;
    c.waterfall.endHz = 2800;
    c.waterfall.timeSpanS = 180;
    c.waterfall.palette = QStringLiteral("plasma");
    c.waterfall.levelMode = QStringLiteral("manual");
    c.waterfall.autoOffsetDb = 5;
    c.waterfall.autoRangeDb = 40;
    c.waterfall.floorTrackS = 1.5;
    c.waterfall.manualBottomDb = -90;
    c.waterfall.manualRangeDb = 25;
    c.waterfall.showLabels = false;
    c.waterfall.labelKinds = QStringLiteral("meOnly");
    c.waterfall.labelFontPx = 13;
    c.contest = {true, 5, QStringLiteral("6A SNJ"), QStringLiteral("DX"), true, QStringLiteral("SPRT"),
                 {"SNJ", "ARRL-DIGI", "K5PTB", "SINGLE-OP", "ONE", "LOW", "NON-ASSISTED", "ALL", "12", "K5PTB N0ABC", "ARC", "Op", "Street", "Town"}};
    c.transmit.serialNumber = 123;
    c.fox = {5, 40, 1, true, QStringLiteral("QRX 5 MIN"), true};
    c.logging.contestInComments = true;
    c.map.view = QStringLiteral("heardBy");
    c.map.ageMinutes = 12;
    c.map.show = QStringLiteral("cq");
    c.map.labels = false;
    c.map.globe = true;
    c.map.paths = true;
    c.map.dayNight = false;
    c.map.dark = true;
    c.map.brightness = 55;
    c.decoder.hideAp = true;
    c.decoder.reduceFalseDecodes = true;
    c.decoder.rxOffsetHz = 1234;
    c.decoder.rxGainDb = -23;
    c.decoder.mode = QStringLiteral("FT4");
    c.decoder.disableWaterfallClicks = true;
    c.display = {true, false, false, false, true, true, true, true, true, true, false, false,
                 QStringLiteral("Courier"), 12};

    const QJsonObject doc = Ft8ToolConfig::toDocument({}, c);
    if (doc.value("schema").toInt() != Ft8ToolConfig::kSchema) return fail("schema not written");
    if (doc.value("active").toString() != "Default") return fail("active set not written");
    if (!(Ft8ToolConfig::fromDocument(doc) == c)) return fail("fromDocument(toDocument(x)) must equal x");

    // Through the stored string form as well.
    const QByteArray bytes = QJsonDocument(doc).toJson(QJsonDocument::Compact);
    if (!(Ft8ToolConfig::fromDocument(QJsonDocument::fromJson(bytes).object()) == c))
        return fail("round trip through compact JSON");
    return 0;
}

int testNormalize()
{
    Ft8ToolConfig c;
    if (c.contest.enabled || c.transmit.serialNumber != 1 || c.logging.contestInComments) return fail("contest defaults: off, number 1");
    c.contest.fieldDayExchange = QStringLiteral(" 6asnj ");
    c.contest.rttyExchange = QStringLiteral(" nj ");
    c.contest.contestName = QStringLiteral("sprints");
    c.contest.selected = 7;   // Hound, not here: kept for the program that has it
    c.contest.cabrillo.name = QStringLiteral(" A\nB ");
    c.transmit.serialNumber = 5000;
    c.fox = {9, 1, 7, false, QStringLiteral(" qrx  five minutes"), false};
    c.station.myCall = QStringLiteral("  k5ptb ");
    c.station.myGrid = QStringLiteral("em13qcxx");
    c.decoder.depth = 9;
    c.waterfall.startHz = 4000;
    c.waterfall.endHz = 9999;
    c.waterfall.timeSpanS = 7;
    c.waterfall.palette = QStringLiteral("nope");
    c.waterfall.levelMode = QStringLiteral("nope");
    c.waterfall.autoOffsetDb = 99;
    c.waterfall.autoRangeDb = 1;
    c.waterfall.floorTrackS = 0.0;
    c.waterfall.manualBottomDb = -999;
    c.waterfall.manualRangeDb = 999;
    c.waterfall.labelKinds = QStringLiteral("nope");
    c.waterfall.labelFontPx = 99;
    c.map.ageMinutes = 99;
    c.map.show = QStringLiteral("nope");
    c.map.view = QStringLiteral("nope");
    c.display.fontFamily = QStringLiteral("  Menlo ");
    c.display.fontPt = 400;
    c.normalize();
    if (c.contest.fieldDayExchange != "6A SNJ" || c.contest.rttyExchange != "NJ" || c.contest.contestName != "SPRI")
        return fail("the contest exchanges and name are tidied");
    if (c.fox != Ft8ToolConfig::Fox{5, 5, 3, false, QStringLiteral("QRX FIVE MINU"), false}) return fail("the Fox's options have their limits");
    if (c.contest.selected != 7 || c.contest.cabrillo.name != "A B" || c.transmit.serialNumber != 4095)
        return fail("an activity that isn't here is kept; a Cabrillo field is one line; the serial number ends at 4095");
    if (c.map.view != "hear") return fail("an unknown map view falls back to Heard");
    if (c.map.ageMinutes != 30 || c.map.show != "all") return fail("map age clamps to 30, unknown show falls back");
    c.map.ageMinutes = 0;   // Live: a valid setting now
    c.map.show = QStringLiteral("cq");
    c.normalize();
    if (c.map.ageMinutes != 0 || c.map.show != "cq") return fail("map age 0 (Live) stays, a known show stays");
    c.map.ageMinutes = -3;
    c.normalize();
    if (c.map.ageMinutes != 0) return fail("map age below 0 clamps to 0 (Live)");
    c.map.brightness = 5;
    c.normalize();
    if (c.map.brightness != 20) return fail("map brightness clamps up to 20");
    c.map.brightness = 500;
    c.normalize();
    if (c.map.brightness != 100) return fail("map brightness clamps down to 100");
    if (c.display.fontFamily != "Menlo" || c.display.fontPt != 48) return fail("font is trimmed and clamped");
    c.display.fontPt = 2;
    c.normalize();
    if (c.display.fontPt != 6) return fail("font size clamps up to 6");
    c.display.fontPt = 0;
    c.normalize();
    if (c.display.fontPt != 0) return fail("font size 0 stays the default");
    c.decoder.rxGainDb = -99;
    c.normalize();
    if (c.decoder.rxGainDb != -50) return fail("Rx gain clamps up to -50 dB");
    c.decoder.rxGainDb = 99;
    c.normalize();
    if (c.decoder.rxGainDb != 20) return fail("Rx gain clamps down to +20 dB");
    if (c.station.myCall != "K5PTB") return fail("call is trimmed and upper-cased");
    if (c.station.myGrid != "EM13QC") return fail("grid is upper-cased and cut to 6");
    if (c.decoder.depth != 3) return fail("depth clamps to 3");
    if (c.waterfall.startHz != 2700 || c.waterfall.endHz != 3200)
        return fail("start clamps so that end can stay 500 above it and <= 3200");
    if (c.waterfall.timeSpanS != 60) return fail("span clamps to 60 and is a multiple of 15");
    if (c.waterfall.palette != "glacier" || c.waterfall.levelMode != "auto"
        || c.waterfall.labelKinds != "all")
        return fail("unknown enum values fall back");
    if (c.waterfall.autoOffsetDb != 20 || c.waterfall.autoRangeDb != 10
        || c.waterfall.floorTrackS != 0.5 || c.waterfall.manualBottomDb != -160
        || c.waterfall.manualRangeDb != 60 || c.waterfall.labelFontPx != 16)
        return fail("numeric fields clamp to their bounds");

    Ft8ToolConfig lo;
    lo.decoder.depth = 0;
    lo.waterfall.startHz = -50;
    lo.waterfall.endHz = 0;
    lo.waterfall.timeSpanS = 9000;
    lo.waterfall.autoOffsetDb = -1;
    lo.waterfall.autoRangeDb = 99;
    lo.waterfall.floorTrackS = 99.0;
    lo.waterfall.manualBottomDb = 50;
    lo.waterfall.manualRangeDb = 0;
    lo.waterfall.labelFontPx = 1;
    lo.normalize();
    if (lo.decoder.depth != 1 || lo.waterfall.startHz != 0 || lo.waterfall.endHz != 500
        || lo.waterfall.timeSpanS != 600 || lo.waterfall.autoOffsetDb != 0
        || lo.waterfall.autoRangeDb != 60 || lo.waterfall.floorTrackS != 30.0
        || lo.waterfall.manualBottomDb != 0 || lo.waterfall.manualRangeDb != 10
        || lo.waterfall.labelFontPx != 8)
        return fail("lower and upper bounds");

    Ft8ToolConfig g;
    g.station.myGrid = QStringLiteral("em1");
    g.normalize();
    if (!g.station.myGrid.isEmpty()) return fail("a grid under 4 characters is dropped");
    g.station.myGrid = QStringLiteral("em13q");
    g.normalize();
    if (g.station.myGrid != "EM13") return fail("a 5 character grid is cut to 4");

    Ft8ToolConfig md;
    md.decoder.mode = QStringLiteral("JT65");
    md.normalize();
    if (md.decoder.mode != QLatin1String("FT8")) return fail("a mode that is not FT8 or FT4 becomes FT8");
    md.decoder.mode = QStringLiteral("FT4");
    md.normalize();
    if (md.decoder.mode != QLatin1String("FT4")) return fail("FT4 is kept");

    // The Rx offset stays inside the waterfall's range, whichever field moves.
    Ft8ToolConfig rx;
    rx.decoder.rxOffsetHz = 50;
    rx.normalize();
    if (rx.decoder.rxOffsetHz != 100) return fail("Rx offset clamps up to the waterfall start");
    rx.decoder.rxOffsetHz = 5000;
    rx.normalize();
    if (rx.decoder.rxOffsetHz != 3100) return fail("Rx offset clamps down to the waterfall end");
    rx.decoder.rxOffsetHz = 1500;
    rx.waterfall.startHz = 2000;
    rx.waterfall.endHz = 3000;
    rx.normalize();
    if (rx.decoder.rxOffsetHz != 2000) return fail("a narrowed range pulls the Rx offset in");

    // fromDocument normalizes what it reads.
    const Ft8ToolConfig r = Ft8ToolConfig::fromDocument(
        parse(R"({"sets":{"Default":{"station":{"myCall":"w1aw"},"decoder":{"depth":0}}}})"));
    if (r.station.myCall != "W1AW" || r.decoder.depth != 1)
        return fail("fromDocument must normalize");
    return 0;
}

int testUnknownKeysSurvive()
{
    const QJsonObject existing = parse(R"({
        "schema": 1, "active": "Default", "future": [1, 2],
        "sets": {
            "Default": { "station": {"myCall": "OLD", "diplomat": "x"}, "extra": {"k": 1},
                         "waterfall": {"startHz": 200, "zoom": 3},
                         "display": {"miles": true, "sparkle": 9} },
            "Contest": { "station": {"myCall": "N0CALL"} }
        }})");
    Ft8ToolConfig c = Ft8ToolConfig::fromDocument(existing);
    c.station.myCall = QStringLiteral("K5PTB");
    const QJsonObject out = Ft8ToolConfig::toDocument(existing, c);

    if (out.value("future").toArray().size() != 2) return fail("unknown top-level key lost");
    const QJsonObject sets = out.value("sets").toObject();
    if (sets.value("Contest").toObject().value("station").toObject().value("myCall").toString()
        != "N0CALL")
        return fail("another set was changed or lost");
    const QJsonObject def = sets.value("Default").toObject();
    if (def.value("extra").toObject().value("k").toInt() != 1) return fail("unknown section lost");
    if (def.value("station").toObject().value("diplomat").toString() != "x")
        return fail("unknown key in a known section lost");
    if (def.value("waterfall").toObject().value("zoom").toInt() != 3)
        return fail("unknown key in the waterfall section lost");
    if (def.value("display").toObject().value("sparkle").toInt() != 9)
        return fail("unknown key in the display section lost");
    if (!def.value("display").toObject().value("miles").toBool() || !Ft8ToolConfig::fromDocument(out).display.miles)
        return fail("a stored display field was not kept");
    if (def.value("station").toObject().value("myCall").toString() != "K5PTB")
        return fail("the edited field was not written");
    if (def.value("waterfall").toObject().value("startHz").toInt() != 200)
        return fail("an unedited known field changed");

    // The active set is the one read and written.
    const QJsonObject other = parse(R"({"active":"Contest","sets":{
        "Default":{"station":{"myCall":"AAA"}},"Contest":{"station":{"myCall":"bbb"}}}})");
    Ft8ToolConfig oc = Ft8ToolConfig::fromDocument(other);
    if (oc.station.myCall != "BBB") return fail("the active set is not the one read");
    oc.station.myCall = QStringLiteral("CCC");
    const QJsonObject os = Ft8ToolConfig::toDocument(other, oc).value("sets").toObject();
    if (os.value("Default").toObject().value("station").toObject().value("myCall").toString() != "AAA"
        || os.value("Contest").toObject().value("station").toObject().value("myCall").toString() != "CCC")
        return fail("the active set is not the one written");
    return 0;
}

int testBadInput()
{
    // Not an object at all: QJsonDocument gives an empty object.
    if (!(Ft8ToolConfig::fromDocument(QJsonDocument::fromJson("garbage{").object()) == Ft8ToolConfig{}))
        return fail("a corrupt document must give the defaults");

    for (const char* json : {R"({"sets": 5})", R"({"sets": []})", R"({"sets": {"Default": 7}})",
                             R"({"sets": {"Default": {"station": "x", "decoder": [], "waterfall": 1}}})",
                             R"({"active": 3, "sets": null})"}) {
        if (!(Ft8ToolConfig::fromDocument(parse(json)) == Ft8ToolConfig{}))
            return fail("a malformed sets structure must give the defaults");
    }

    // Wrong field types fall back per field.
    const Ft8ToolConfig c = Ft8ToolConfig::fromDocument(parse(
        R"({"sets":{"Default":{"station":{"myCall":5,"autoGrid":"yes"},
            "decoder":{"depth":"deep","hideAp":"yes"},"display":{"miles":"x","showDxcc":0},
            "waterfall":{"startHz":"x","palette":"fire"}}}})"));
    if (c.station.myCall != "" || c.station.autoGrid || c.decoder.depth != 3
        || c.waterfall.startHz != 100 || c.waterfall.palette != "fire"
        || c.decoder.hideAp || c.display.miles || !c.display.showDxcc)
        return fail("a wrong-typed field must fall back alone");

    // Saving over a non-object sets still writes a usable document.
    Ft8ToolConfig s;
    s.station.myCall = QStringLiteral("K5PTB");
    const QJsonObject doc = Ft8ToolConfig::toDocument(parse(R"({"sets": 5})"), s);
    if (!(Ft8ToolConfig::fromDocument(doc) == s)) return fail("toDocument over a bad sets value");
    return 0;
}

int testNewerSchema()
{
    const QJsonObject newer = parse(R"({"schema": 7, "novel": {"a": 1},
        "sets": {"Default": {"decoder": {"depth": 1, "quantum": true}}}})");
    Ft8ToolConfig c = Ft8ToolConfig::fromDocument(newer);
    if (c.decoder.depth != 1) return fail("a newer schema is still read for known fields");
    c.decoder.depth = 2;
    const QJsonObject out = Ft8ToolConfig::toDocument(newer, c);
    if (out.value("schema").toInt() != 7) return fail("a newer schema number must be kept");
    if (out.value("novel").toObject().value("a").toInt() != 1) return fail("a newer top-level key lost");
    const QJsonObject dc = out.value("sets").toObject().value("Default").toObject()
                               .value("decoder").toObject();
    if (dc.value("quantum").toBool() != true || dc.value("depth").toInt() != 2)
        return fail("a newer key lost or the edit missing");
    return 0;
}

} // namespace

// The IARU region, the working list (stored only once edited), Station
// Information and "Monitor returns to last used frequency".
int testFrequencies()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.station.iaruRegion != 0) return fail("IARU Region defaults to All");
    if (!(d.frequencies.list == Ft8FrequencyList::defaults()) || d.frequencies.list.size() != 168)
        return fail("the working list defaults to WSJT-X's 168 rows");

    // Unedited: the list is not stored; the section keeps only what is set.
    const QJsonObject plain = Ft8ToolConfig::toDocument({}, d);
    const QJsonObject fq = plain["sets"].toObject()["Default"].toObject()["frequencies"].toObject();
    if (fq.contains("list")) return fail("an unedited list must not be stored");
    if (!(Ft8ToolConfig::fromDocument(plain) == d)) return fail("unedited round trip");

    Ft8ToolConfig c;
    c.station.iaruRegion = 3;
    c.frequencies.list.removeFirst();
    Ft8FrequencyItem extra;
    extra.hz = 14080500; extra.mode = "FT8"; extra.region = 2; extra.description = " local ";
    extra.source = "me"; extra.preferred = true;
    extra.start = QDateTime(QDate(2026, 1, 1), QTime(0, 0), QTimeZone::utc());
    extra.end = QDateTime(QDate(2027, 1, 1), QTime(12, 30, 15), QTimeZone::utc());
    c.frequencies.list.append(extra);
    c.normalize();
    const QJsonObject edited = Ft8ToolConfig::toDocument({}, c);
    if (!edited["sets"].toObject()["Default"].toObject()["frequencies"].toObject().contains("list"))
        return fail("an edited list is stored");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(edited);
    if (!(back == c)) return fail("an edited list and region round trip");
    if (back.frequencies.list.last().description != "local"
        || back.frequencies.list.last().end.time().second() != 15)
        return fail("trimmed text and the date's seconds survive");

    // Reset: equal to the defaults again, so the stored list goes.
    Ft8ToolConfig reset = back;
    reset.frequencies.list = Ft8FrequencyList::defaults();
    const QJsonObject again = Ft8ToolConfig::toDocument(edited, reset);
    if (again["sets"].toObject()["Default"].toObject()["frequencies"].toObject().contains("list"))
        return fail("Reset to the defaults removes the stored list");
    if (!(Ft8ToolConfig::fromDocument(again).frequencies.list == Ft8FrequencyList::defaults()))
        return fail("a reset document reads back as the defaults");

    // An explicitly emptied list stays empty (stored, not "absent").
    Ft8ToolConfig empty;
    empty.frequencies.list.clear();
    if (!Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, empty)).frequencies.list.isEmpty())
        return fail("an emptied list stays empty");

    // Repair: insane rows, unknown modes, repeats and a bad region go; a bad stored region is clamped.
    const Ft8ToolConfig r = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{
        "station":{"iaruRegion":9},
        "frequencies":{"list":[
            {"hz":7074000,"mode":"FT8","region":0,"preferred":true},
            {"hz":7074000,"mode":"FT8","region":0,"preferred":true},
            {"hz":0,"mode":"FT8","region":0},
            {"hz":7075000,"mode":"NOPE","region":0},
            {"hz":7076000,"mode":"FT8","region":7},
            {"hz":7077000,"mode":"FT4","region":1,"start":"2027-01-01T00:00:00Z","end":"2026-01-01T00:00:00Z"},
            {"hz":7078000,"mode":"FT4","region":1}]}}}})"));
    if (r.station.iaruRegion != 3) return fail("a bad region is clamped");
    if (r.frequencies.list.size() != 2 || r.frequencies.list[0].hz != 7074000 || r.frequencies.list[1].hz != 7078000)
        return fail("insane, repeated and unknown-mode rows are dropped");

    // Unknown keys in the section survive a save.
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"frequencies":{"future":1}}}})"), d);
    if (!kept["sets"].toObject()["Default"].toObject()["frequencies"].toObject().contains("future"))
        return fail("unknown keys in the frequencies section survive");
    return 0;
}

// The Saving section, at WSJT-X's defaults (Save None, no cleanup, ALL.TXT not split).
int testSaving()
{
    using namespace AetherSDR;
    using Saving = Ft8ToolConfig::Saving;
    const Ft8ToolConfig d;
    if (d.saving.wav != Saving::Wav::None || d.saving.removeOld || d.saving.allTxt != Saving::AllTxt::NoSplit
        || !d.saving.saveDir.isEmpty() || !d.saving.allTxtDir.isEmpty())
        return fail("Saving defaults: Save None, no cleanup, don't split, default directories");

    Ft8ToolConfig c;
    c.saving.wav = Saving::Wav::Decoded;
    c.saving.removeOld = true;
    c.saving.allTxt = Saving::AllTxt::Monthly;
    c.saving.saveDir = "  /data/wav ";
    c.saving.allTxtDir = "/data/log";
    c.normalize();
    if (c.saving.saveDir != "/data/wav") return fail("a directory is trimmed");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back == c)) return fail("the Saving section round trips");
    for (Saving::Wav w : {Saving::Wav::None, Saving::Wav::Decoded, Saving::Wav::All})
        for (Saving::AllTxt a : {Saving::AllTxt::NoSplit, Saving::AllTxt::Yearly, Saving::AllTxt::Monthly, Saving::AllTxt::Disabled}) {
            Ft8ToolConfig m;
            m.saving.wav = w;
            m.saving.allTxt = a;
            if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, m)) == m)) return fail("every mode round trips");
        }

    // An unknown mode reads as the default; unknown keys in the section survive a save.
    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"saving":{"wav":"most","allTxt":7,"removeOld":"yes"}}}})"));
    if (!(bad.saving == Saving())) return fail("an unknown mode or a wrong type reads as the default");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"saving":{"future":1}}}})"), c);
    if (kept["sets"].toObject()["Default"].toObject()["saving"].toObject()["future"].toInt() != 1)
        return fail("unknown keys in the saving section survive");
    return 0;
}

// The multithreaded decoder's settings: WSJT-X's defaults, a round trip,
// clamping, and an unknown key in the nested object surviving a save.
int testMultithread()
{
    const Ft8ToolConfig d;
    const auto& m = d.decoder.multithread;
    if (m.enabled || m.threads != 0 || m.cycles != 3 || m.sensitivity != 3 || m.decoderStart != 3
        || m.rxFreqSensitivity != 3 || !m.wideDxSearch || !m.hideDupes)
        return fail("multithread defaults (WSJT-X mainwindow.cpp:1907-1955)");
    Ft8ToolConfig c;
    c.decoder.multithread = {true, 6, 2, 1, 1, 2, false, false};
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("multithread round trip");
    Ft8ToolConfig bad;
    bad.decoder.multithread = {true, 99, 0, 7, 9, -1, true, true};
    bad.normalize();
    const auto& b = bad.decoder.multithread;
    if (b.threads != 12 || b.cycles != 1 || b.sensitivity != 3 || b.decoderStart != 4 || b.rxFreqSensitivity != 1)
        return fail("multithread clamps");
    const QJsonObject withExtra = parse(R"({"sets":{"Default":{"decoder":{"multithread":{"enabled":true,"future":7}}}}})");
    const QJsonObject out = Ft8ToolConfig::toDocument(withExtra, Ft8ToolConfig::fromDocument(withExtra));
    const QJsonObject mo = out.value("sets").toObject().value("Default").toObject().value("decoder").toObject()
                               .value("multithread").toObject();
    if (mo.value("future").toInt() != 7 || !mo.value("enabled").toBool()) return fail("multithread keeps unknown keys");
    return 0;
}

// The Filters page's section: WSJT-X's defaults (everything off, the lists empty), a round trip,
// cleaning of the lists, and unknown keys surviving.
int testFilters()
{
    using F = Ft8ToolConfig::Filters;
    const Ft8ToolConfig d;
    const F& f = d.filters;
    if (f.hideListOn || f.showOnlyOn || f.alwaysPassOn || f.callingOnly || f.twoDays || f.cqOnly
        || f.bypass   // WSJT-X: all off
        || f.hideWorkedBand || f.hideWorkedToday || f.hideIgnored || !f.hideContinents.isEmpty()
        || !f.hideList.isEmpty() || !f.showOnly.isEmpty() || !f.alwaysPass.isEmpty() || !f.ignoreList.isEmpty())
        return fail("filter defaults");
    for (size_t i = 0; i < 4; ++i)
        if (f.hideTerritory[i] || !f.territory[i].isEmpty()) return fail("territory defaults");

    Ft8ToolConfig c;
    F& g = c.filters;
    g.hideListOn = true;
    g.hideList = {QStringLiteral("K1ABC"), QStringLiteral("TEST")};
    g.showOnlyOn = true;
    g.showOnly = {QStringLiteral("DL")};
    g.alwaysPassOn = true;
    g.alwaysPass = {QStringLiteral("VK")};
    g.callingOnly = true;
    g.twoDays = true;
    g.territory = {QStringLiteral("Fr."), QStringLiteral("Is."), QString(), QStringLiteral("U.S.A.")};
    g.hideTerritory = {true, false, false, true};
    g.hideWorkedBand = g.hideWorkedToday = g.hideIgnored = true;
    g.hideContinents = {QStringLiteral("EU"), QStringLiteral("AN")};
    g.ignoreList = {QStringLiteral("W1AW")};
    g.cqOnly = true;
    g.bypass = true;
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("filters round trip");

    // Lists: trimmed, upper case, no empty or repeated entries, at most kMaxEntries; continents known
    // ones only, in the menu's order. Territories keep their case.
    Ft8ToolConfig n;
    n.filters.hideList = {QStringLiteral(" k1abc "), QString(), QStringLiteral("K1ABC"), QStringLiteral("  ")};
    for (int i = 0; i < 150; ++i) n.filters.ignoreList.append(QStringLiteral("W%1AA").arg(i));
    n.filters.hideContinents = {QStringLiteral("AN"), QStringLiteral("XX"), QStringLiteral("EU"), QStringLiteral("EU")};
    n.filters.territory[0] = QStringLiteral("Fr.");
    n.normalize();
    if (n.filters.hideList != QStringList{QStringLiteral("K1ABC")}) return fail("list cleaned");
    if (n.filters.ignoreList.size() != F::kMaxEntries) return fail("list bounded");
    if (n.filters.hideContinents != QStringList{QStringLiteral("EU"), QStringLiteral("AN")})
        return fail("continents known only, menu order");
    if (n.filters.territory[0] != "Fr.") return fail("territory keeps its case");

    // A damaged section gives the defaults for what is wrong; unknown keys survive a save.
    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"filters":{
        "hideList":"nope","territory":[1,"Is."],"hideTerritory":["x",true],"cqOnly":"yes"}}}})"));
    if (bad.filters.cqOnly || !bad.filters.hideList.isEmpty() || !bad.filters.territory[0].isEmpty()
        || bad.filters.territory[1] != "Is." || bad.filters.hideTerritory[0] || !bad.filters.hideTerritory[1])
        return fail("damaged filters section");
    const QJsonObject out = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"filters":{"future":3}}}})"), c);
    if (out.value("sets").toObject().value("Default").toObject().value("filters").toObject().value("future").toInt() != 3)
        return fail("unknown key in the filters section lost");
    return 0;
}

// Item 8: the Alerts section, at WSJT-X's defaults (Configuration.cpp:2686-2701: all off).
int testAlerts()
{
    using namespace AetherSDR;
    using Alerts = Ft8ToolConfig::Alerts;
    const Ft8ToolConfig d;
    if (d.alerts.enabled || !d.alerts.categories.isEmpty() || !d.alerts.wanted.isEmpty())
        return fail("Alerts defaults: off, no category, no wanted entries");
    const QStringList& keys = Alerts::categoryKeys();
    if (keys.size() != 13 || keys.first() != "myCall" || keys.at(1) != "wanted" || keys.last() != "cq"
        || Alerts::categoryName("dxccBand") != "New DXCC on Band" || Alerts::categoryName("zzz") != "zzz")
        return fail("the category list and WSJT-X's labels");

    Ft8ToolConfig c;
    c.alerts.enabled = true;
    c.alerts.categories = {"cq", "grid", "myCall", "bogus", "cq"};
    c.alerts.wanted = {" k1abc", "VP8;", "", "K1ABC", "em13"};
    c.normalize();
    if (c.alerts.categories != QStringList({"myCall", "grid", "cq"}))
        return fail("categories keep known keys, once each, in priority order");
    if (c.alerts.wanted != QStringList({"K1ABC", "VP8;", "EM13"})) return fail("wanted entries are trimmed, upper-cased and unique");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back == c)) return fail("the Alerts section round trips");
    Ft8ToolConfig many;
    for (int i = 0; i < 300; ++i) many.alerts.wanted.append(QString("K%1ABC").arg(i));
    many.normalize();
    if (many.alerts.wanted.size() != Alerts::kMaxWanted) return fail("the Wanted list is bounded");

    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(
        R"({"sets":{"Default":{"alerts":{"enabled":"yes","categories":[5,"cq",null],"wanted":"K1ABC"}}}})"));
    if (bad.alerts.enabled || bad.alerts.categories != QStringList({"cq"}) || !bad.alerts.wanted.isEmpty())
        return fail("wrong types read as the defaults, bad array items are skipped");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"alerts":{"future":1,"voice":"x"}}}})"), c);
    const QJsonObject al = kept["sets"].toObject()["Default"].toObject()["alerts"].toObject();
    if (al["future"].toInt() != 1 || al["voice"].toString() != "x") return fail("unknown keys in the alerts section survive");
    return 0;
}

// The UDP server, at WSJT-X's defaults (Configuration.cpp:2663-2672).
int testNetwork()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.network.udpServer != "127.0.0.1" || d.network.udpPort != 2237 || !d.network.udpInterfaces.isEmpty()
        || d.network.udpTtl != 1 || d.network.acceptRequests || d.network.notify || d.network.restoreWindow)
        return fail("Network defaults: 127.0.0.1:2237, loopback, TTL 1, requests not accepted");

    Ft8ToolConfig c;
    c.network.udpServer = "  224.0.0.1 ";
    c.network.udpPort = 70000;
    c.network.udpTtl = 400;
    c.network.udpInterfaces = {" en0 ", "", "lo0", "en0"};
    c.network.acceptRequests = true;
    c.network.notify = true;
    c.network.restoreWindow = true;
    c.normalize();
    if (c.network.udpServer != "224.0.0.1") return fail("the server is trimmed");
    if (c.network.udpPort != 65534 || c.network.udpTtl != 255) return fail("port and TTL are clamped to WSJT-X's maximums");
    if (c.network.udpInterfaces != QStringList({"en0", "lo0"})) return fail("interfaces are trimmed and unique");
    c.network.udpPort = -5;
    c.network.udpTtl = -1;
    c.normalize();
    if (c.network.udpPort != 0 || c.network.udpTtl != 0) return fail("negative values clamp to 0");
    c.network.udpPort = 2238;
    c.network.udpTtl = 3;
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back == c)) return fail("the Network section round trips");

    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"network":{"udpServer":5,"udpPort":"x","udpInterfaces":[1,"en1",null],"acceptRequests":"yes"}}}})"));
    if (bad.network.udpServer != "127.0.0.1" || bad.network.udpPort != 2237 || bad.network.acceptRequests)
        return fail("wrong types read as the defaults");
    if (bad.network.udpInterfaces != QStringList({"en1"})) return fail("only string interface names are read");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"network":{"future":1}}}})"), c);
    if (kept["sets"].toObject()["Default"].toObject()["network"].toObject()["future"].toInt() != 1)
        return fail("unknown keys in the network section survive");
    return 0;
}

// PSK Reporter, at WSJT-X's defaults (Configuration.cpp:2498-2499, PSKReporter.cpp:34-35), and its antennas.
int testPskReporter()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.pskReporter.enabled || d.pskReporter.tcp || d.pskReporter.host != "report.pskreporter.info"
        || d.pskReporter.port != 4739)
        return fail("PskReporter defaults: off, UDP, report.pskreporter.info:4739");
    Ft8ToolConfig c;
    c.pskReporter.enabled = true;
    c.pskReporter.tcp = true;
    c.pskReporter.host = "127.0.0.1";
    c.pskReporter.port = 14739;
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back == c)) return fail("the PskReporter section round trips, hidden host and port included");
    c.pskReporter.host = "   ";
    c.pskReporter.port = 70000;
    c.normalize();
    if (c.pskReporter.host != "report.pskreporter.info" || c.pskReporter.port != 4739)
        return fail("an empty host or an impossible port normalizes to the defaults");
    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"pskReporter":{"enabled":"yes","host":5,"port":"x"}}}})"));
    if (bad.pskReporter != Ft8ToolConfig::PskReporter()) return fail("wrong types read as the defaults");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"pskReporter":{"future":1}}}})"), c);
    if (kept["sets"].toObject()["Default"].toObject()["pskReporter"].toObject()["future"].toInt() != 1)
        return fail("unknown keys in the pskReporter section survive");

    c.frequencies.stations = {{"20m", " Vertical "}, {"", "Dipole"}, {"2m", ""}, {"2m", ""}};
    c.normalize();
    if (c.frequencies.stations != QList<Ft8StationItem>({{"20m", "Vertical"}, {"2m", ""}}))
        return fail("antennas are trimmed, and a row without a band or repeated goes");
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("Station Information round trips");
    return 0;
}

// Transmit, at WSJT-X's defaults (Configuration.cpp:2486-2685, mainwindow.cpp:1481-1975).
int testTransmit()
{
    using namespace AetherSDR;
    using Tx = Ft8ToolConfig::Transmit;
    const Tx d;
    if (d.watchdogMinutes != 6 || !d.tuneWatchdog || d.tuneWatchdogS != 90 || !d.disableTxAfter73 || !d.quickCall
        || d.forceCall1st || d.allowTxQsy || d.alternateBindings || !d.progressRed || !d.waitFeatures || d.txDelayS != 0.2
        || d.autoSeq || d.respondCq != 0 || d.holdTxFreq || d.txFirst || d.sendRR73 || d.txOffsetHz != 1500
        || d.outAttenuation != 0 || d.pwrBandTxMemory || d.pwrBandTuneMemory || d.monitorLastUsed || d.lastDialHz != 0
        || d.macros != QStringList{"TNX 73 GL"} || d.skipTx1 || !d.tx5Text.isEmpty()
        || d.cqWords != QStringList({"DX", "NA", "POTA", "SOTA"}))
        return fail("the Transmit defaults are WSJT-X's");
    Ft8ToolConfig c;
    Tx& x = c.transmit;
    x.watchdogMinutes = 0;
    x.tuneWatchdog = x.disableTxAfter73 = x.quickCall = x.progressRed = x.waitFeatures = false;
    x.forceCall1st = x.allowTxQsy = x.alternateBindings = x.autoSeq = x.holdTxFreq = x.txFirst = x.sendRR73 = true;
    x.pwrBandTxMemory = x.pwrBandTuneMemory = x.monitorLastUsed = true;
    x.tuneWatchdogS = 30;
    x.txDelayS = 0.4;
    x.respondCq = 5;
    x.skipTx1 = true;
    x.tx5Text = "GL 73";
    x.cqWords = QStringList{"TX", "290"};
    x.txOffsetHz = 2000;
    x.outAttenuation = 123;
    x.lastDialHz = 5760174000;   // past 32 bits
    x.macros = QStringList{"73 GL", "QRZ?"};
    x.pwrBandTxTable = {{"20m", 60}, {"40m", 150}};
    x.pwrBandTuneTable = {{"20m", 300}};
    c.decoder.labelDoubleClick = true;
    c.display.txToRxPane = !Ft8ToolConfig().display.txToRxPane;
    c.filters.forWaitAndPounceOnly = c.filters.ignoreWorkedBand = c.filters.ignoreWorkedToday = c.filters.ignoreIgnored = true;
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("the Transmit settings round trip");
    c.transmit.macros.clear();
    if (!Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)).transmit.macros.isEmpty())
        return fail("a macro list emptied by the operator stays empty");

    x.outAttenuation = 900;
    x.pwrBandTxTable = {{"20m", -5}, {"40m", 9999}, {"  ", 10}};
    x.watchdogMinutes = 500;
    x.tuneWatchdogS = 0;
    x.txDelayS = 3.0;
    x.txOffsetHz = 9000;
    x.respondCq = 6;
    x.tx5Text = "GOOD LUCK";
    x.cqWords = QStringList{" pota", "", "K5", "POTA", "TOOLONG", "12"};
    x.macros = QStringList{"  tnx 73 ", "", "gl"};
    c.normalize();
    if (x.watchdogMinutes != 99 || x.tuneWatchdogS != 1 || x.txDelayS != 0.5 || x.txOffsetHz != c.waterfall.endHz || x.respondCq != 0)
        return fail("out-of-range Transmit values are clamped");
    if (x.outAttenuation != 450 || x.pwrBandTxTable != QMap<QString, int>({{"20m", 0}, {"40m", 450}}))
        return fail("the power and its memory are clamped, and a row without a band goes");
    if (!x.tx5Text.isEmpty()) return fail("a sign-off without the word 73 would never end a QSO");
    if (x.cqWords != QStringList{"POTA"}) return fail("only words that can follow CQ, once each, upper case");
    for (const char* bad : {"TNX 73 GL OM ES", "TNX 730", "73!", ""})
        if (!Ft8ToolConfig::Transmit::signOffText(bad).isEmpty()) return fail("not a sign-off");
    if (Ft8ToolConfig::Transmit::signOffText("  gl  73 ") != "GL 73") return fail("a sign-off is upper case and trimmed");
    if (x.macros != QStringList{"TNX 73", "GL"}) return fail("macros are trimmed, upper case, none empty");
    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(
        parse(R"({"sets":{"Default":{"transmit":{"quickCall":"yes","respond":"x","watchdogMinutes":[],"txDelayS":"no"}}}})"));
    if (bad.transmit != Tx()) return fail("wrong types read as the defaults");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"transmit":{"future":1}}}})"), c);
    if (kept["sets"].toObject()["Default"].toObject()["transmit"].toObject()["future"].toInt() != 1)
        return fail("unknown keys in the transmit section survive");
    return 0;
}

// Logging, at WSJT-X's defaults (Configuration.cpp:2585-2669), and the three "after QSO" settings.
int testLogging()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.logging.promptToLog || !d.logging.autoLog || !d.logging.contestingOnly || d.logging.reportInComments
        || d.logging.log4DigitGrids || d.logging.zz00 || !d.logging.addToAppLog || d.logging.n1mm || d.logging.cloudlog || d.logging.eqsl
        || d.logging.n1mmServer != "127.0.0.1" || d.logging.n1mmPort != 2333 || d.logging.remember != Ft8ToolConfig::Logging::Remember())
        return fail("the Logging defaults");
    Ft8ToolConfig c;
    Ft8ToolConfig::Logging& l = c.logging;
    l.promptToLog = l.reportInComments = l.log4DigitGrids = l.zz00 = l.n1mm = true;
    l.autoLog = l.contestingOnly = l.addToAppLog = false;
    l.opCall = "K5ABC";
    l.n1mmServer = "192.168.1.5";
    l.n1mmPort = 2444;
    l.remember = {true, true, true, true, true, true, "50", "QSL via LoTW", "SAT", "AO-91", "B", "14.0741"};
    l.cloudlog = l.eqsl = true;
    l.cloudlogUrl = "https://log.example.org";
    l.cloudlogStationId = 7;
    l.eqslUser = "W5XYZ";
    l.eqslNick = "Home";
    c.transmit.rxToTxAfterQso = c.transmit.clearDxCall = c.transmit.clearDxGrid = true;
    if (!(Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c)) == c)) return fail("the Logging settings round trip");
    l.opCall = " k5abc ";
    l.n1mmPort = 99999;
    c.normalize();
    if (l.opCall != "K5ABC" || l.n1mmPort != 65534) return fail("the Logging settings are normalized");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"logging":{"future":true}}}})"), c);
    if (!kept["sets"].toObject()["Default"].toObject()["logging"].toObject()["future"].toBool())
        return fail("unknown keys in the logging section survive");
    return 0;
}

int main()
{
    if (int rc = testMultithread()) return rc;
    if (int rc = testDefaults()) return rc;
    if (int rc = testRoundTrip()) return rc;
    if (int rc = testHighlight()) return rc;
    if (int rc = testFilters()) return rc;
    if (int rc = testAlerts()) return rc;
    if (int rc = testFrequencies()) return rc;
    if (int rc = testSaving()) return rc;
    if (int rc = testNetwork()) return rc;
    if (int rc = testPskReporter()) return rc;
    if (int rc = testTransmit()) return rc;
    if (int rc = testLogging()) return rc;
    if (int rc = testNormalize()) return rc;
    if (int rc = testUnknownKeysSurvive()) return rc;
    if (int rc = testBadInput()) return rc;
    if (int rc = testNewerSchema()) return rc;
    std::puts("ft8_config_test: ok");
    return 0;
}

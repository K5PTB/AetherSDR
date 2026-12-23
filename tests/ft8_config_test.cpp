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
    if (c.decoder.labelDoubleClick) return fail("the waterfall label double-click is off by default");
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
    c.map.ageMinutes = 12;
    c.map.show = QStringLiteral("cq");
    c.map.labels = false;
    c.map.view = QStringLiteral("heardBy");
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
    c.decoder.labelDoubleClick = true;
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
    c.display.fontFamily = QStringLiteral("  Menlo ");
    c.display.fontPt = 400;
    c.normalize();
    if (c.map.ageMinutes != 30 || c.map.show != "all") return fail("map age clamps to 30, unknown show falls back");
    c.map.ageMinutes = 0;   // Live: a valid setting now
    c.map.show = QStringLiteral("highlighted");
    c.normalize();
    if (c.map.ageMinutes != 0 || c.map.show != "highlighted") return fail("map age 0 (Live) stays, a known show stays");
    c.map.ageMinutes = -3;
    c.normalize();
    if (c.map.ageMinutes != 0) return fail("map age below 0 clamps to 0 (Live)");
    c.map.brightness = 5;
    c.map.view = QStringLiteral("nonsense");
    c.normalize();
    if (c.map.brightness != 20 || c.map.view != "hear") return fail("map brightness clamps up to 20, unknown view falls back");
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

// The Filters page's section: WSJT-X's defaults (everything off, the lists empty), a round trip,
// cleaning of the lists, and unknown keys surviving.
int testFilters()
{
    using F = Ft8ToolConfig::Filters;
    const Ft8ToolConfig d;
    const F& f = d.filters;
    if (f.hideListOn || f.showOnlyOn || f.alwaysPassOn || f.callingOnly || f.twoDays || f.cqOnly
        || f.bypass || f.forWaitAndPounceOnly || f.ignoreWorkedBand || f.ignoreWorkedToday || f.ignoreIgnored   // WSJT-X: all off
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
    g.forWaitAndPounceOnly = g.ignoreWorkedBand = g.ignoreWorkedToday = g.ignoreIgnored = true;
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

} // namespace

// Item 4: the IARU region, the working list (stored only once edited), Station
// Information and "Monitor returns to last used frequency".
int testFrequencies()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.station.iaruRegion != 0) return fail("IARU Region defaults to All");
    if (!(d.frequencies.list == Ft8FrequencyList::defaults()) || d.frequencies.list.size() != 168)
        return fail("the working list defaults to WSJT-X's 168 rows");
    if (!d.frequencies.stations.isEmpty()) return fail("no Station Information by default");
    if (d.transmit.monitorLastUsed || d.transmit.lastDialHz != 0) return fail("Monitor returns defaults off (Configuration.cpp:2497)");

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
    c.frequencies.stations = {{"20m", -116000000, "Vertical"}, {"2m", 0, ""}};
    c.transmit.monitorLastUsed = true;
    c.transmit.lastDialHz = 1296174000;   // past 32 bits
    c.normalize();
    const QJsonObject edited = Ft8ToolConfig::toDocument({}, c);
    if (!edited["sets"].toObject()["Default"].toObject()["frequencies"].toObject().contains("list"))
        return fail("an edited list is stored");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(edited);
    if (!(back == c)) return fail("an edited list, stations, region and monitor round trip");
    if (back.frequencies.list.last().description != "local" || back.transmit.lastDialHz != 1296174000
        || back.frequencies.list.last().end.time().second() != 15)
        return fail("trimmed text, a 64-bit dial and the date's seconds survive");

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
            {"hz":7078000,"mode":"FT4","region":1}],
          "stations":[{"band":"","offsetHz":5},{"band":"40m","offsetHz":1000,"antenna":"Dipole"}]}}}})"));
    if (r.station.iaruRegion != 3) return fail("a bad region is clamped");
    if (r.frequencies.list.size() != 2 || r.frequencies.list[0].hz != 7074000 || r.frequencies.list[1].hz != 7078000)
        return fail("insane, repeated and unknown-mode rows are dropped");
    if (r.frequencies.stations.size() != 1 || r.frequencies.stations[0].antenna != "Dipole")
        return fail("a station row without a band is dropped");

    // Unknown keys in the section survive a save.
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"frequencies":{"future":1}}}})"), d);
    if (!kept["sets"].toObject()["Default"].toObject()["frequencies"].toObject().contains("future"))
        return fail("unknown keys in the frequencies section survive");
    return 0;
}

// Item 5: the Saving section, at WSJT-X's defaults (Save None, no cleanup, ALL.TXT not split).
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

// Item 6: the Network section, at WSJT-X's defaults (Configuration.cpp:2663-2672).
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

// Item 12f: the Logging section, at WSJT-X's stored defaults (Configuration.cpp:2585-2612, 2653-2672).
int testLogging()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    const auto& l = d.logging;
    if (l.promptToLog || !l.autoLog || !l.contestingOnly || !l.opCall.isEmpty() || l.logAsRtty || l.reportInComments
        || l.log4DigitGrids || l.zz00 || l.specOpInComments)
        return fail("Logging defaults: PromptToLog off, AutoLog on, ContestingOnly on, the rest off");
    if (l.cloudlog || !l.cloudlogUrl.isEmpty() || l.cloudlogStationId != 1 || l.eqsl || !l.eqslUser.isEmpty()
        || !l.eqslNick.isEmpty() || l.n1mm || l.n1mmServer != "127.0.0.1" || l.n1mmPort != 2333)
        return fail("upload and secondary UDP defaults: off, station 1, 127.0.0.1:2333");
    if (l.remember != Ft8ToolConfig::Logging::Remember()) return fail("nothing is remembered at first");
    if (!l.addToAppLog) return fail("a logged QSO is added to the app's ADIF log by default");

    Ft8ToolConfig c;
    c.logging.promptToLog = true;
    c.logging.autoLog = false;
    c.logging.contestingOnly = false;
    c.logging.opCall = "  k5abc ";
    c.logging.logAsRtty = c.logging.reportInComments = c.logging.log4DigitGrids = c.logging.zz00 = true;
    c.logging.specOpInComments = true;
    c.logging.cloudlog = true;
    c.logging.cloudlogUrl = " https://log.example.org ";
    c.logging.cloudlogStationId = 123456;
    c.logging.eqsl = true;
    c.logging.eqslUser = " K5PTB ";
    c.logging.eqslNick = " Home ";
    c.logging.n1mm = true;
    c.logging.n1mmServer = " 192.168.1.9 ";
    c.logging.n1mmPort = 70000;
    c.logging.remember.saveComments = true;
    c.logging.remember.comments = "hello";
    c.logging.remember.propMode = "SAT";
    c.logging.addToAppLog = false;
    c.normalize();
    if (c.logging.opCall != "K5ABC") return fail("Op Call is trimmed and upper case");
    if (c.logging.cloudlogUrl != "https://log.example.org" || c.logging.eqslUser != "K5PTB" || c.logging.eqslNick != "Home"
        || c.logging.n1mmServer != "192.168.1.9")
        return fail("the URL, user, QTH and server are trimmed");
    if (c.logging.cloudlogStationId != 99999 || c.logging.n1mmPort != 65534) return fail("station id and port are clamped");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back.logging == c.logging)) return fail("the Logging section round trips");

    const Ft8ToolConfig bad = Ft8ToolConfig::fromDocument(parse(R"({"sets":{"Default":{"logging":{"promptToLog":"yes","autoLog":3,"cloudlogStationId":"x","n1mmServer":5}}}})"));
    if (bad.logging != Ft8ToolConfig::Logging()) return fail("wrong types read as the defaults");
    const QJsonObject kept = Ft8ToolConfig::toDocument(parse(R"({"sets":{"Default":{"logging":{"future":1}}}})"), c);
    if (kept["sets"].toObject()["Default"].toObject()["logging"].toObject()["future"].toInt() != 1)
        return fail("unknown keys in the logging section survive");
    // The two secrets have no field, so nothing of them can be written.
    const QByteArray json = QJsonDocument(Ft8ToolConfig::toDocument({}, c)).toJson();
    if (json.toLower().contains("apikey") || json.toLower().contains("password")) return fail("no secret key in the document");
    return 0;
}

// Item 7: the PskReporter section, at WSJT-X's defaults (Configuration.cpp:2498-2499, PSKReporter.cpp:34-35).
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

// The Transmit page, the Tx Macros and the main window's persisted boxes.
int testTransmit()
{
    using Tx = Ft8ToolConfig::Transmit;
    const Ft8ToolConfig d;
    const Tx& t = d.transmit;
    // WSJT-X's stored defaults (Configuration.cpp:2486-2685, mainwindow.cpp:1714-1963).
    if (t.singleDecode || t.watchdogMinutes != 6 || !t.tuneWatchdog || t.tuneWatchdogS != 90
        || !t.disableTxAfter73 || !t.quickCall || t.forceCall1st || t.allowTxQsy || t.rxToTxAfterQso
        || t.clearDxCall || t.clearDxGrid || !t.progressRed || t.alternateBindings || t.txDelayS != 0.2
        || t.cwIdAfter73 || t.cwIdIntervalMin != 0 || t.autoSeq || t.respondCq != 0 || !t.waitFeatures || t.holdTxFreq || t.txFirst || t.sendRR73 || t.txOffsetHz != 1500
        || t.macros != QStringList{"TNX 73 GL"}
        || t.outAttenuation != 0 || t.pwrBandTxMemory || t.pwrBandTuneMemory || t.serialNumber != 1
        || t.encoder != "ft8code"                      // item 19: ft8code stays the default
        || !t.pwrBandTxTable.isEmpty() || !t.pwrBandTuneTable.isEmpty())
        return fail("Transmit defaults are WSJT-X's");

    Ft8ToolConfig c;
    Tx& x = c.transmit;
    x.singleDecode = x.forceCall1st = x.allowTxQsy = x.rxToTxAfterQso = true;
    x.clearDxCall = x.clearDxGrid = x.alternateBindings = true;
    x.disableTxAfter73 = x.quickCall = x.tuneWatchdog = x.progressRed = false;
    x.watchdogMinutes = 0;
    x.cwIdAfter73 = true;    // stored for a later import; nothing acts on it
    x.cwIdIntervalMin = 30;
    x.tuneWatchdogS = 45;
    x.txDelayS = 0.4;
    x.autoSeq = x.holdTxFreq = x.txFirst = x.sendRR73 = true;
    x.respondCq = 3;                           // "CQ: Max dB"
    x.waitFeatures = false;
    x.txOffsetHz = 2100;
    x.macros = {"73 GL", "QRZ?"};
    x.serialNumber = 77;                       // the serial number box
    x.encoder = "both";                        // the encoder prototype
    x.outAttenuation = 123;                    // the Pwr slider and its memory by band
    x.pwrBandTxMemory = x.pwrBandTuneMemory = true;
    x.pwrBandTxTable = {{"20m", 60}, {"40m", 0}};
    x.pwrBandTuneTable = {{"20m", 300}};
    c.normalize();
    const QJsonObject doc = Ft8ToolConfig::toDocument({}, c);
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(doc);
    if (!(back == c)) return fail("every Transmit field round-trips");

    // "Monitor off at startup" is gone: an old file that has the key still loads, and writing it again drops the key.
    {
        const QJsonObject old = QJsonDocument::fromJson(
            R"({"schema":1,"active":"Default","sets":{"Default":{"transmit":{"monitorOff":true,"watchdogMinutes":9}}}})").object();
        const Ft8ToolConfig loaded = Ft8ToolConfig::fromDocument(old);
        if (loaded.transmit.watchdogMinutes != 9) return fail("a file with the retired monitorOff key still loads");
        const QJsonObject txo = Ft8ToolConfig::toDocument(old, loaded)["sets"].toObject()["Default"].toObject()["transmit"].toObject();
        if (txo.contains("monitorOff")) return fail("the retired monitorOff key is not written back");
    }

    // The respond combo: every item round-trips; a stored Call 1st of an earlier version reads as "CQ: First"
    // and is not written again; an index outside the list reads as None.
    for (int i = 0; i < 5; ++i) {
        Ft8ToolConfig r;
        r.transmit.respondCq = i;
        if (Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, r)).transmit.respondCq != i)
            return fail("RespondCQ index round-trips");
    }
    {
        const Ft8ToolConfig legacy = Ft8ToolConfig::fromDocument(QJsonDocument::fromJson(
            R"({"schema":1,"active":"Default","sets":{"Default":{"transmit":{"call1st":true}}}})").object());
        if (legacy.transmit.respondCq != 1) return fail("an earlier Call 1st reads as CQ: First");
        const QJsonObject rewritten = Ft8ToolConfig::toDocument(
            QJsonDocument::fromJson(R"({"schema":1,"active":"Default","sets":{"Default":{"transmit":{"call1st":true}}}})")
                .object(),
            legacy);
        const QJsonObject txo = rewritten["sets"].toObject()["Default"].toObject()["transmit"].toObject();
        if (txo.contains("call1st") || txo["respond"].toInt() != 1) return fail("the old key is replaced by respond");
        const Ft8ToolConfig outside = Ft8ToolConfig::fromDocument(QJsonDocument::fromJson(
            R"({"schema":1,"active":"Default","sets":{"Default":{"transmit":{"respond":9,"call1st":true}}}})").object());
        if (outside.transmit.respondCq != 0) return fail("an index outside the list reads as CQ: None");
        const Ft8ToolConfig neg = Ft8ToolConfig::fromDocument(QJsonDocument::fromJson(
            R"({"schema":1,"active":"Default","sets":{"Default":{"transmit":{"respond":0,"call1st":true}}}})").object());
        if (neg.transmit.respondCq != 0) return fail("respond wins over the old key");
    }

    // Macros: absent is the one default; present and empty stays empty; text is upper case and trimmed.
    QJsonObject nomacro = doc;
    QJsonObject set = nomacro["sets"].toObject()["Default"].toObject();
    QJsonObject tx = set["transmit"].toObject();
    tx.remove("macros");
    set["transmit"] = tx;
    QJsonObject sets = nomacro["sets"].toObject();
    sets["Default"] = set;
    nomacro["sets"] = sets;
    if (Ft8ToolConfig::fromDocument(nomacro).transmit.macros != QStringList{"TNX 73 GL"})
        return fail("an absent macro list is WSJT-X's default");
    Ft8ToolConfig none;
    none.transmit.macros.clear();
    if (!Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, none)).transmit.macros.isEmpty())
        return fail("a deleted macro list stays empty");
    Ft8ToolConfig messy;
    messy.transmit.macros = {"  tnx 73 ", "", "gl"};
    messy.normalize();
    if (messy.transmit.macros != QStringList{"TNX 73", "GL"}) return fail("macros are trimmed, upper case, no empty ones");

    // Clamps: the spin boxes' ranges.
    Ft8ToolConfig wild;
    wild.transmit.outAttenuation = 900;
    wild.transmit.pwrBandTxTable = {{"20m", -5}, {"40m", 9999}, {"  ", 10}};
    wild.transmit.watchdogMinutes = 500;
    wild.transmit.tuneWatchdogS = 0;
    wild.transmit.txDelayS = 3.0;
    wild.transmit.txOffsetHz = 9000;
    wild.transmit.serialNumber = 9999;
    wild.normalize();
    if (wild.transmit.serialNumber != 4095) return fail("the serial number is clamped to 1..4095");
    wild.transmit.serialNumber = 0;
    wild.normalize();
    if (wild.transmit.serialNumber != 1) return fail("the serial number is at least 1");
    for (const QString& e : {QString("internal"), QString("both"), QString("ft8code")}) {
        wild.transmit.encoder = e;
        wild.normalize();
        if (wild.transmit.encoder != e) return fail("a known encoder name is kept");
    }
    wild.transmit.encoder = "ft8cod3";
    wild.normalize();
    if (wild.transmit.encoder != "ft8code") return fail("an unknown encoder name reads as ft8code");
    if (wild.transmit.watchdogMinutes != 99 || wild.transmit.tuneWatchdogS != 1 || wild.transmit.txDelayS != 0.5
        || wild.transmit.txOffsetHz != wild.waterfall.endHz)
        return fail("Transmit values are clamped to their ranges");
    if (wild.transmit.outAttenuation != 450 || wild.transmit.pwrBandTxTable.size() != 2
        || wild.transmit.pwrBandTxTable.value("20m") != 0 || wild.transmit.pwrBandTxTable.value("40m") != 450)
        return fail("Pwr is clamped to 0..450, its band tables too, and a blank band name is dropped");
    return 0;
}

// Item 14: the Special Operating Activity section, at WSJT-X's stored defaults (Configuration.cpp:2351-2353, 2644-2645,
// 2657): no activity, NA VHF selected, the exchanges empty.
// Item 15: the DXpedition (Fox / Hound) options, WSJT-X's readSettings defaults, clamped, round-tripped, and the
// unknown keys of the section kept.
int testFox()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    if (d.fox.nSlots != 3 || d.fox.nList != 12 || d.fox.houndSort != 3 || d.fox.workDupes || d.fox.rxAll
        || !d.fox.freeText.isEmpty())
        return fail("Fox defaults: 3 slots, list 12, sort S/N, no dupes, no Rx All, no free text");
    Ft8ToolConfig c;
    c.fox.nSlots = 9;
    c.fox.nList = 1;
    c.fox.houndSort = 12;
    c.fox.workDupes = true;
    c.fox.rxAll = true;
    c.fox.freeText = " 73 from the island, thanks to all of you ";
    c.normalize();
    if (c.fox.nSlots != 5 || c.fox.nList != 5 || c.fox.houndSort != 7 || c.fox.freeText.size() != 13
        || c.fox.freeText != c.fox.freeText.toUpper())
        return fail("Fox: slots 1-5, list 5-100, sort 0-7, the free text upper case and 13 characters");
    QJsonObject existing;
    QJsonObject extra;
    extra.insert(QStringLiteral("future"), 1);
    QJsonObject sets;
    QJsonObject def;
    def.insert(QStringLiteral("fox"), extra);
    sets.insert(QStringLiteral("Default"), def);
    existing.insert(QStringLiteral("sets"), sets);
    existing.insert(QStringLiteral("active"), QStringLiteral("Default"));
    const QJsonObject doc = Ft8ToolConfig::toDocument(existing, c);
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(doc);
    if (!(back.fox == c.fox)) return fail("Fox: the options survive a round trip");
    const QJsonObject fx = doc.value(QStringLiteral("sets")).toObject().value(QStringLiteral("Default")).toObject()
                               .value(QStringLiteral("fox")).toObject();
    if (fx.value(QStringLiteral("future")).toInt() != 1) return fail("Fox: an unknown key of the section is kept");
    return 0;
}

int testContest()
{
    using namespace AetherSDR;
    const Ft8ToolConfig d;
    const auto& k = d.contest;
    if (k.enabled || k.selected != 1 || !k.fieldDayExchange.isEmpty() || !k.rttyExchange.isEmpty() || !k.contestName.isEmpty()
        || k.individualContestName || k.nccc || !(k.cabrillo == Ft8ToolConfig::Contest::Cabrillo()))
        return fail("Contest defaults: off, NA VHF selected, the exchanges and names empty");

    Ft8ToolConfig c;
    c.contest.enabled = true;
    c.contest.selected = 4;
    c.contest.fieldDayExchange = " 6a snj ";
    c.contest.rttyExchange = " nj ";
    c.contest.contestName = " sprint ";
    c.contest.individualContestName = true;
    c.contest.nccc = true;
    c.contest.cabrillo.location = " SNJ ";
    c.contest.cabrillo.contest = "ARRL-RTTY";
    c.contest.cabrillo.callsign = "K5PTB";
    c.contest.cabrillo.categoryOperator = "SINGLE-OP";
    c.contest.cabrillo.categoryTransmitter = "ONE";
    c.contest.cabrillo.categoryPower = "LOW";
    c.contest.cabrillo.categoryAssisted = "NON-ASSISTED";
    c.contest.cabrillo.categoryBand = "ALL";
    c.contest.cabrillo.claimedScore = "12";
    c.contest.cabrillo.operators = "K5PTB";
    c.contest.cabrillo.club = "EXAMPLE ARC";
    c.contest.cabrillo.name = "Jo Ham";
    c.contest.cabrillo.address1 = "a";
    c.contest.cabrillo.address2 = "b";
    c.normalize();
    if (c.contest.fieldDayExchange != "6A SNJ" || c.contest.rttyExchange != "NJ" || c.contest.contestName != "SPRI"
        || c.contest.cabrillo.location != "SNJ")
        return fail("the exchanges are trimmed and upper case, the contest name is at most 4 characters");
    const Ft8ToolConfig back = Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, c));
    if (!(back.contest == c.contest)) return fail("the Contest section round trips, the Cabrillo fields too");
    // An id outside WSJT-X's range reads as NA VHF; Fox, Hound and Q65 Pileup are kept as stored.
    for (int id : {6, 7, 9}) {
        Ft8ToolConfig f;
        f.contest.selected = id;
        if (Ft8ToolConfig::fromDocument(Ft8ToolConfig::toDocument({}, f)).contest.selected != id)
            return fail("a Fox, Hound or Q65 Pileup selection is kept");
    }
    Ft8ToolConfig wild;
    wild.contest.selected = 42;
    wild.normalize();
    if (wild.contest.selected != 1) return fail("an unknown activity id reads as the default");
    const QJsonObject kept = Ft8ToolConfig::toDocument(
        QJsonDocument::fromJson(R"({"sets":{"Default":{"contest":{"future":1,"cabrillo":{"also":2}}}}})").object(), c);
    const QJsonObject ko = kept["sets"].toObject()["Default"].toObject()["contest"].toObject();
    if (ko["future"].toInt() != 1 || ko["cabrillo"].toObject()["also"].toInt() != 2)
        return fail("unknown keys in the contest section survive");
    return 0;
}

int main()
{
    if (int rc = testMultithread()) return rc;
    if (int rc = testDefaults()) return rc;
    if (int rc = testRoundTrip()) return rc;
    if (int rc = testHighlight()) return rc;
    if (int rc = testFilters()) return rc;
    if (int rc = testFrequencies()) return rc;
    if (int rc = testTransmit()) return rc;
    if (int rc = testSaving()) return rc;
    if (int rc = testNetwork()) return rc;
    if (int rc = testLogging()) return rc;
    if (int rc = testContest()) return rc;
    if (int rc = testFox()) return rc;
    if (int rc = testPskReporter()) return rc;
    if (int rc = testAlerts()) return rc;
    if (int rc = testNormalize()) return rc;
    if (int rc = testUnknownKeysSurvive()) return rc;
    if (int rc = testBadInput()) return rc;
    if (int rc = testNewerSchema()) return rc;
    std::puts("ft8_config_test: ok");
    return 0;
}

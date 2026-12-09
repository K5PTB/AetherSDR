#include "models/Ft8PocConfig.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstdio>

// The FT8 PoC settings document, through its pure functions only (no
// AppSettings): defaults, a round trip, clamping and casing, that unknown keys
// and other named sets survive a save, bad input, and a newer schema.

namespace {

using AetherSDR::Ft8PocConfig;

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
    const Ft8PocConfig c = Ft8PocConfig::fromDocument({});
    if (!(c == Ft8PocConfig{})) return fail("an empty document must give the defaults");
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
    if (c.decoder.hideAp || c.decoder.reduceFalseDecodes) return fail("decoder display defaults");
    // WSJT-X: RxFreq 1500 (mainwindow.cpp:1872), DisableClicksOnWaterfall false (:1999).
    if (c.decoder.rxOffsetHz != 1500 || c.decoder.disableWaterfallClicks) return fail("Rx offset defaults");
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
    using H = Ft8PocConfig::Highlight;
    const Ft8PocConfig d;
    const H& h = d.highlight;
    if (h.rules.size() != 24) return fail("16 WSJT-X rules and 8 Filters menu rules");
    if (H::ruleKeys().size() != 24) return fail("24 rule keys");
    // The Filters menu rules come first: they outrank decode highlighting, as in WSJT-X.
    constexpr int F = 24 - H::kWsjtxRules;   // 8
    for (int i = 0; i < F; ++i)
        if (!H::isFilterRule(h.rules[i].key) || h.rules[i].enabled || h.rules[i].color.isEmpty())
            return fail("the Filters menu highlight rules come first, off, with a colour");
    for (int i = F; i < 24; ++i)
        if (H::isFilterRule(h.rules[i].key)) return fail("WSJT-X's 16 follow the Filters menu rules");
    if (h.byMode || h.includeWae || h.onlyFields || !h.also73 || h.lotwDays != 365
        || h.lotwUrl != "http://lotw.arrl.org/lotw-user-activity.csv")
        return fail("highlight option defaults");
    if (h.rules[F].key != "myCall" || h.rules[F].color != "#ff6666" || !h.rules[F].enabled)
        return fail("Default 1: My Call first of WSJT-X's rules, background ff6666");
    if (h.rules[F + 5].key != "ituZone" || h.rules[F + 5].enabled) return fail("Default 1: ITU zone off");
    if (h.rules[F + 13].key != "lotw" || h.rules[F + 13].color != "#990000" || h.rules[F + 13].enabled)
        return fail("Default 1: LoTW is a dark red (its foreground), off");
    if (h.rules[F + 15].key != "tx" || h.rules[F + 15].color != "#ffff00") return fail("Default 1: Tx yellow, last");
    if (H::scheme2().size() != 24 || H::scheme2()[F].key != "lotw" || H::scheme2()[F + 15].color != "#ffa5c6")
        return fail("Default 2");
    for (int i = 0; i < F; ++i)
        if (!H::isFilterRule(H::scheme2()[i].key)) return fail("Default 2: the Filters menu rules first");
    for (int i = F; i < 24; ++i)
        if (!H::scheme2()[i].enabled) return fail("Default 2 enables every WSJT-X rule");
    if (H::ruleName("cq") != "CQ in message" || H::ruleName("lotw") != "LoTW User") return fail("rule names");

    Ft8PocConfig c;
    c.highlight.rules = H::scheme2();
    c.highlight.rules.move(3, 0);
    c.highlight.rules[0].color = "#123456";
    c.highlight.byMode = true;
    c.highlight.includeWae = true;
    c.highlight.onlyFields = true;
    c.highlight.also73 = false;
    c.highlight.lotwUrl = "http://example.invalid/x.csv";
    c.highlight.lotwDays = 30;
    if (!(Ft8PocConfig::fromDocument(Ft8PocConfig::toDocument({}, c)) == c)) return fail("highlight round trip");

    // Repair: unknown ids and repeats dropped, missing rules added at Default 1 (Filters menu rules at the front), a bad colour
    // replaced by the rule's Default 1 colour.
    Ft8PocConfig r = Ft8PocConfig::fromDocument(parse(R"({"sets":{"Default":{"highlight":{
        "rules":[{"key":"cq","enabled":true,"color":"#ABCDEF"},
                 {"key":"cq","enabled":false},{"key":"nonsense","enabled":true},
                 {"key":"myCall","enabled":true,"color":"red"}],
        "lotwDays":99999,"lotwUrl":"  "}}}})"));
    // Missing Filters menu rules go to the front (they outrank), other missing rules to the end.
    if (r.highlight.rules.size() != 24 || r.highlight.rules[0].key != "workedBand"
        || r.highlight.rules[7].key != "whitelist" || r.highlight.rules[8].key != "cq"
        || r.highlight.rules[8].color != "#abcdef" || !r.highlight.rules[8].enabled
        || r.highlight.rules[9].key != "myCall" || r.highlight.rules[9].color != "#ff6666"
        || r.highlight.rules[10].key != "continent")
        return fail("rule list repair");

    // Migration from the two-colour format (sprint item 2): the background, else the
    // foreground, else the default; "color" wins when present; fg/bg are not written back.
    const QJsonObject old = parse(R"({"sets":{"Default":{"highlight":{"rules":[
        {"key":"myCall","enabled":true,"foreground":"#010203","background":"#aabbcc"},
        {"key":"lotw","enabled":true,"foreground":"#112233","background":""},
        {"key":"dxcc","enabled":true,"foreground":"","background":""},
        {"key":"cq","enabled":true,"foreground":"#010203","background":"#aabbcc","color":"#445566"}]}}}})");
    Ft8PocConfig m = Ft8PocConfig::fromDocument(old);
    const auto colorOf = [&m](const char* key) {
        for (const auto& x : m.highlight.rules) if (x.key == key) return x.color;
        return QString("none");
    };
    if (colorOf("myCall") != "#aabbcc" || colorOf("lotw") != "#112233" || colorOf("dxcc") != "#ff00ff"
        || colorOf("cq") != "#445566")
        return fail("migration from foreground/background to one colour");
    const QJsonArray written = Ft8PocConfig::toDocument(old, m).value("sets").toObject().value("Default").toObject()
                                   .value("highlight").toObject().value("rules").toArray();
    for (const QJsonValue& v : written) {
        const QJsonObject o = v.toObject();
        if (o.contains("foreground") || o.contains("background") || !o.contains("color"))
            return fail("saved rules carry only color");
    }
    if (r.highlight.lotwDays != 9999 || r.highlight.lotwUrl != H().lotwUrl) return fail("LoTW fields clamped");

    // Unknown keys in the section survive a save.
    const QJsonObject existing = parse(R"({"sets":{"Default":{"highlight":{"future":7}}}})");
    const QJsonObject out = Ft8PocConfig::toDocument(existing, c);
    if (out.value("sets").toObject().value("Default").toObject().value("highlight").toObject().value("future").toInt()
        != 7)
        return fail("unknown key in the highlight section lost");
    return 0;
}

int testRoundTrip()
{
    Ft8PocConfig c;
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
    c.decoder.hideAp = true;
    c.decoder.reduceFalseDecodes = true;
    c.decoder.rxOffsetHz = 1234;
    c.decoder.disableWaterfallClicks = true;
    c.display = {true, false, false, false, true, true, true, true, true, true, false,
                 QStringLiteral("Courier"), 12};

    const QJsonObject doc = Ft8PocConfig::toDocument({}, c);
    if (doc.value("schema").toInt() != Ft8PocConfig::kSchema) return fail("schema not written");
    if (doc.value("active").toString() != "Default") return fail("active set not written");
    if (!(Ft8PocConfig::fromDocument(doc) == c)) return fail("fromDocument(toDocument(x)) must equal x");

    // Through the stored string form as well.
    const QByteArray bytes = QJsonDocument(doc).toJson(QJsonDocument::Compact);
    if (!(Ft8PocConfig::fromDocument(QJsonDocument::fromJson(bytes).object()) == c))
        return fail("round trip through compact JSON");
    return 0;
}

int testNormalize()
{
    Ft8PocConfig c;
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
    c.display.fontFamily = QStringLiteral("  Menlo ");
    c.display.fontPt = 400;
    c.normalize();
    if (c.display.fontFamily != "Menlo" || c.display.fontPt != 48) return fail("font is trimmed and clamped");
    c.display.fontPt = 2;
    c.normalize();
    if (c.display.fontPt != 6) return fail("font size clamps up to 6");
    c.display.fontPt = 0;
    c.normalize();
    if (c.display.fontPt != 0) return fail("font size 0 stays the default");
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

    Ft8PocConfig lo;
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

    Ft8PocConfig g;
    g.station.myGrid = QStringLiteral("em1");
    g.normalize();
    if (!g.station.myGrid.isEmpty()) return fail("a grid under 4 characters is dropped");
    g.station.myGrid = QStringLiteral("em13q");
    g.normalize();
    if (g.station.myGrid != "EM13") return fail("a 5 character grid is cut to 4");

    // The Rx offset stays inside the waterfall's range, whichever field moves.
    Ft8PocConfig rx;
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
    const Ft8PocConfig r = Ft8PocConfig::fromDocument(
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
    Ft8PocConfig c = Ft8PocConfig::fromDocument(existing);
    c.station.myCall = QStringLiteral("K5PTB");
    const QJsonObject out = Ft8PocConfig::toDocument(existing, c);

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
    if (!def.value("display").toObject().value("miles").toBool() || !Ft8PocConfig::fromDocument(out).display.miles)
        return fail("a stored display field was not kept");
    if (def.value("station").toObject().value("myCall").toString() != "K5PTB")
        return fail("the edited field was not written");
    if (def.value("waterfall").toObject().value("startHz").toInt() != 200)
        return fail("an unedited known field changed");

    // The active set is the one read and written.
    const QJsonObject other = parse(R"({"active":"Contest","sets":{
        "Default":{"station":{"myCall":"AAA"}},"Contest":{"station":{"myCall":"bbb"}}}})");
    Ft8PocConfig oc = Ft8PocConfig::fromDocument(other);
    if (oc.station.myCall != "BBB") return fail("the active set is not the one read");
    oc.station.myCall = QStringLiteral("CCC");
    const QJsonObject os = Ft8PocConfig::toDocument(other, oc).value("sets").toObject();
    if (os.value("Default").toObject().value("station").toObject().value("myCall").toString() != "AAA"
        || os.value("Contest").toObject().value("station").toObject().value("myCall").toString() != "CCC")
        return fail("the active set is not the one written");
    return 0;
}

int testBadInput()
{
    // Not an object at all: QJsonDocument gives an empty object.
    if (!(Ft8PocConfig::fromDocument(QJsonDocument::fromJson("garbage{").object()) == Ft8PocConfig{}))
        return fail("a corrupt document must give the defaults");

    for (const char* json : {R"({"sets": 5})", R"({"sets": []})", R"({"sets": {"Default": 7}})",
                             R"({"sets": {"Default": {"station": "x", "decoder": [], "waterfall": 1}}})",
                             R"({"active": 3, "sets": null})"}) {
        if (!(Ft8PocConfig::fromDocument(parse(json)) == Ft8PocConfig{}))
            return fail("a malformed sets structure must give the defaults");
    }

    // Wrong field types fall back per field.
    const Ft8PocConfig c = Ft8PocConfig::fromDocument(parse(
        R"({"sets":{"Default":{"station":{"myCall":5,"autoGrid":"yes"},
            "decoder":{"depth":"deep","hideAp":"yes"},"display":{"miles":"x","showDxcc":0},
            "waterfall":{"startHz":"x","palette":"fire"}}}})"));
    if (c.station.myCall != "" || c.station.autoGrid || c.decoder.depth != 3
        || c.waterfall.startHz != 100 || c.waterfall.palette != "fire"
        || c.decoder.hideAp || c.display.miles || !c.display.showDxcc)
        return fail("a wrong-typed field must fall back alone");

    // Saving over a non-object sets still writes a usable document.
    Ft8PocConfig s;
    s.station.myCall = QStringLiteral("K5PTB");
    const QJsonObject doc = Ft8PocConfig::toDocument(parse(R"({"sets": 5})"), s);
    if (!(Ft8PocConfig::fromDocument(doc) == s)) return fail("toDocument over a bad sets value");
    return 0;
}

int testNewerSchema()
{
    const QJsonObject newer = parse(R"({"schema": 7, "novel": {"a": 1},
        "sets": {"Default": {"decoder": {"depth": 1, "quantum": true}}}})");
    Ft8PocConfig c = Ft8PocConfig::fromDocument(newer);
    if (c.decoder.depth != 1) return fail("a newer schema is still read for known fields");
    c.decoder.depth = 2;
    const QJsonObject out = Ft8PocConfig::toDocument(newer, c);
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
    using F = Ft8PocConfig::Filters;
    const Ft8PocConfig d;
    const F& f = d.filters;
    if (f.hideListOn || f.showOnlyOn || f.alwaysPassOn || f.callingOnly || f.twoDays || f.cqOnly
        || f.hideWorkedBand || f.hideWorkedToday || f.hideIgnored || !f.hideContinents.isEmpty()
        || !f.hideList.isEmpty() || !f.showOnly.isEmpty() || !f.alwaysPass.isEmpty() || !f.ignoreList.isEmpty())
        return fail("filter defaults");
    for (size_t i = 0; i < 4; ++i)
        if (f.hideTerritory[i] || !f.territory[i].isEmpty()) return fail("territory defaults");

    Ft8PocConfig c;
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
    if (!(Ft8PocConfig::fromDocument(Ft8PocConfig::toDocument({}, c)) == c)) return fail("filters round trip");

    // Lists: trimmed, upper case, no empty or repeated entries, at most kMaxEntries; continents known
    // ones only, in the menu's order. Territories keep their case.
    Ft8PocConfig n;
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
    const Ft8PocConfig bad = Ft8PocConfig::fromDocument(parse(R"({"sets":{"Default":{"filters":{
        "hideList":"nope","territory":[1,"Is."],"hideTerritory":["x",true],"cqOnly":"yes"}}}})"));
    if (bad.filters.cqOnly || !bad.filters.hideList.isEmpty() || !bad.filters.territory[0].isEmpty()
        || bad.filters.territory[1] != "Is." || bad.filters.hideTerritory[0] || !bad.filters.hideTerritory[1])
        return fail("damaged filters section");
    const QJsonObject out = Ft8PocConfig::toDocument(parse(R"({"sets":{"Default":{"filters":{"future":3}}}})"), c);
    if (out.value("sets").toObject().value("Default").toObject().value("filters").toObject().value("future").toInt() != 3)
        return fail("unknown key in the filters section lost");
    return 0;
}

} // namespace

int main()
{
    if (int rc = testDefaults()) return rc;
    if (int rc = testRoundTrip()) return rc;
    if (int rc = testHighlight()) return rc;
    if (int rc = testFilters()) return rc;
    if (int rc = testNormalize()) return rc;
    if (int rc = testUnknownKeysSurvive()) return rc;
    if (int rc = testBadInput()) return rc;
    if (int rc = testNewerSchema()) return rc;
    std::puts("ft8_config_test: ok");
    return 0;
}

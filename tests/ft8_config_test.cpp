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
    if (c.map.globe || c.map.paths || !c.map.dayNight || c.map.dark || c.map.brightness != 100)
        return fail("map view and basemap defaults");
    if (c.decoder.hideAp) return fail("decoder display defaults");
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
    c.map.globe = true;
    c.map.paths = true;
    c.map.dayNight = false;
    c.map.dark = true;
    c.map.brightness = 55;
    c.decoder.hideAp = true;
    c.decoder.rxOffsetHz = 1234;
    c.decoder.rxGainDb = -23;
    c.decoder.mode = QStringLiteral("FT4");
    c.decoder.disableWaterfallClicks = true;
    c.display = {true, false, false, false, true, true, true, true, true, true, false,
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

int main()
{
    if (int rc = testMultithread()) return rc;
    if (int rc = testDefaults()) return rc;
    if (int rc = testRoundTrip()) return rc;
    if (int rc = testFrequencies()) return rc;
    if (int rc = testSaving()) return rc;
    if (int rc = testNormalize()) return rc;
    if (int rc = testUnknownKeysSurvive()) return rc;
    if (int rc = testBadInput()) return rc;
    if (int rc = testNewerSchema()) return rc;
    std::puts("ft8_config_test: ok");
    return 0;
}

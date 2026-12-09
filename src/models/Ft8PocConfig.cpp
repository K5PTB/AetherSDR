#include "Ft8PocConfig.h"

#include "core/AppSettings.h"

#include <QJsonDocument>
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

QString activeName(const QJsonObject& doc)
{
    const QString a = doc.value(QStringLiteral("active")).toString();
    return a.isEmpty() ? QString::fromLatin1(Ft8PocConfig::kDefaultSet) : a;
}

} // namespace

void Ft8PocConfig::normalize()
{
    station.myCall = station.myCall.trimmed().toUpper();
    station.myGrid = normalizedGrid(station.myGrid);

    decoder.depth = std::clamp(decoder.depth, 1, 3);
    decoder.jt9Path = decoder.jt9Path.trimmed();

    display.fontFamily = display.fontFamily.trimmed();
    display.fontPt = display.fontPt == 0 ? 0 : std::clamp(display.fontPt, 6, 48);

    Waterfall& w = waterfall;
    // endHz must clear startHz by 500 and stay at or below 3200, so the
    // highest start that can satisfy both is 2700.
    w.startHz = std::clamp(int(std::lround(w.startHz / 50.0)) * 50, 0, kMaxEndHz - kMinSpanHz);
    w.endHz = std::clamp(w.endHz, w.startHz + kMinSpanHz, kMaxEndHz);
    w.timeSpanS = std::clamp(int(std::lround(w.timeSpanS / 15.0)) * 15, 60, 600);
    decoder.rxOffsetHz = std::clamp(decoder.rxOffsetHz, w.startHz, w.endHz);
    if (!kPalettes.contains(w.palette)) w.palette = QStringLiteral("glacier");
    if (w.levelMode != QLatin1String("manual")) w.levelMode = QStringLiteral("auto");
    w.autoOffsetDb = std::clamp(w.autoOffsetDb, 0, 20);
    w.autoRangeDb = std::clamp(w.autoRangeDb, 10, 60);
    w.floorTrackS = std::isfinite(w.floorTrackS) ? std::clamp(w.floorTrackS, 0.5, 30.0) : 3.0;
    w.manualBottomDb = std::clamp(w.manualBottomDb, -160, 0);
    w.manualRangeDb = std::clamp(w.manualRangeDb, 10, 60);
    if (!kLabelKinds.contains(w.labelKinds)) w.labelKinds = QStringLiteral("all");
    w.labelFontPx = std::clamp(w.labelFontPx, 8, 16);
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

    const QJsonObject dc = set.value(QStringLiteral("decoder")).toObject();
    c.decoder.depth = intOr(dc, "depth", c.decoder.depth);
    c.decoder.enableAp = boolOr(dc, "enableAp", c.decoder.enableAp);
    c.decoder.jt9Path = stringOr(dc, "jt9Path", c.decoder.jt9Path);
    c.decoder.hideAp = boolOr(dc, "hideAp", c.decoder.hideAp);
    c.decoder.reduceFalseDecodes = boolOr(dc, "reduceFalseDecodes", c.decoder.reduceFalseDecodes);
    c.decoder.rxOffsetHz = intOr(dc, "rxOffsetHz", c.decoder.rxOffsetHz);
    c.decoder.disableWaterfallClicks =
        boolOr(dc, "disableWaterfallClicks", c.decoder.disableWaterfallClicks);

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
    d.fontFamily = stringOr(dp, "fontFamily", d.fontFamily);
    d.fontPt = intOr(dp, "fontPt", d.fontPt);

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
    set.insert(QStringLiteral("station"), st);

    QJsonObject dc = set.value(QStringLiteral("decoder")).toObject();
    dc.insert(QStringLiteral("depth"), c.decoder.depth);
    dc.insert(QStringLiteral("enableAp"), c.decoder.enableAp);
    dc.insert(QStringLiteral("jt9Path"), c.decoder.jt9Path);
    dc.insert(QStringLiteral("hideAp"), c.decoder.hideAp);
    dc.insert(QStringLiteral("reduceFalseDecodes"), c.decoder.reduceFalseDecodes);
    dc.insert(QStringLiteral("rxOffsetHz"), c.decoder.rxOffsetHz);
    dc.insert(QStringLiteral("disableWaterfallClicks"), c.decoder.disableWaterfallClicks);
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
    dp.insert(QStringLiteral("fontFamily"), d.fontFamily);
    dp.insert(QStringLiteral("fontPt"), d.fontPt);
    set.insert(QStringLiteral("display"), dp);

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

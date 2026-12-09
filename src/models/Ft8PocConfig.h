#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool's stored settings. One
// compact JSON document under one AppSettings key (the AprsSettings pattern),
// written whole, so a later version's named sets and fields survive this one.

#include <QJsonObject>
#include <QString>

namespace AetherSDR {

// Named Ft8PocConfig because core/Ft8Agent.h already owns AetherSDR::Ft8Config.
struct Ft8PocConfig {
    static constexpr int kSchema = 1;
    static constexpr const char* kSettingsKey = "Ft8Config";
    static constexpr const char* kLegacyGridKey = "Ft8PocMyGrid";   // PoC key, migrated
    static constexpr const char* kDefaultSet = "Default";

    struct Station {
        QString myCall;          // upper case
        QString myGrid;          // 4 or 6 characters, upper case
        bool autoGrid = false;   // use the radio's GPS grid when it has one
        bool operator==(const Station&) const = default;
    } station;

    struct Decoder {
        int depth = 3;           // 1 Fast, 2 Normal, 3 Deep
        bool enableAp = false;
        QString jt9Path;         // empty: the platform default
        bool operator==(const Decoder&) const = default;
    } decoder;

    // The display range is also the jt9 decode range (nfa/nfb).
    struct Waterfall {
        int startHz = 100;
        int endHz = 3100;
        int timeSpanS = 120;
        QString palette = QStringLiteral("glacier");
        QString levelMode = QStringLiteral("auto");   // "auto" or "manual"
        int autoOffsetDb = 3;
        int autoRangeDb = 30;
        double floorTrackS = 3.0;
        int manualBottomDb = -100;
        int manualRangeDb = 30;
        bool showLabels = true;
        QString labelKinds = QStringLiteral("all");   // "all", "cqAndMe", "meOnly"
        int labelFontPx = 11;
        bool operator==(const Waterfall&) const = default;
    } waterfall;

    // Clamps every field to its documented range and cases call and grid.
    void normalize();
    bool operator==(const Ft8PocConfig&) const = default;

    // Pure (no AppSettings), for tests. fromDocument reads the active set,
    // defaults for anything absent or invalid. toDocument overwrites only the
    // fields this version owns inside `existing`, keeping other sets, unknown
    // keys and a newer schema number.
    static Ft8PocConfig fromDocument(const QJsonObject& doc);
    static QJsonObject toDocument(const QJsonObject& existing, const Ft8PocConfig& cfg);

    // AppSettings wrappers.
    static Ft8PocConfig load();   // migrates kLegacyGridKey when no document exists yet
    void save() const;         // one setValue, drops the legacy key, then AppSettings::save()
};

} // namespace AetherSDR

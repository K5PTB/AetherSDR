#pragma once

#include <QList>
#include <QString>
#include <QHash>
#include <QSet>

namespace AetherSDR {

struct DxccEntity {
    QString primaryPrefix;   // e.g. "G": the lookup key, upper case, as cty.dat writes it ("*GM/S" for a WAE entity)
    QString displayPrefix;   // as WSJT-X shows it: cty.dat's case, without the WAE '*' ("GM/s")
    bool    waeOnly{false};  // cty.dat's '*': a DARC WAE entity, not an ARRL DXCC one
    QString name;            // e.g. "England"
    QString continent;       // e.g. "EU"
    int     cqZone{0};
    int     ituZone{0};
    // Entity center from cty.dat, east-positive longitude (the file stores
    // west-positive; the parser flips it).  hasLatLon false on parse issues.
    double  latitude{0.0};
    double  longitude{0.0};
    bool    hasLatLon{false};
};

// ---------------------------------------------------------------------------
// CtyDatParser
//
// Parses the AD1C cty.dat file and resolves callsigns to DXCC entities via
// longest-prefix matching.  Load once at startup; queries are O(prefix_len).
//
// As WSJT-X's AD1CCty (logbook/AD1CCty.cpp): the first entity listing a prefix
// or exact call keeps it; only the listed prefixes match (an entity's primary
// prefix is a name, not a prefix); a listed call's or prefix's overrides
// (CQ zone), [ITU zone], {continent}, <lat/lon> apply to the calls it matches;
// and KG4 calls other than 2x2 are the USA, not Guantanamo Bay.
// ---------------------------------------------------------------------------
class CtyDatParser {
public:
    // Returns true on success.
    bool loadFromFile(const QString& path);
    bool loadFromResource(const QString& resourcePath);   // e.g. ":/cty.dat"

    // Resolve callsign -> primary prefix of matched entity ("G", "VK", …)
    // Returns empty string if no match.
    QString resolvePrimaryPrefix(const QString& callsign) const;

    // Look up entity details by primary prefix.
    const DxccEntity* entityByPrefix(const QString& primaryPrefix) const;

    // Resolve a callsign straight to its entity (longest-prefix match), with
    // the matched entry's overrides applied, or nullptr when nothing matches.
    const DxccEntity* entityForCallsign(const QString& callsign) const;

    // Every entity, in no particular order.
    QList<DxccEntity> entities() const { return m_entityByPrefix.values(); }

    int entityCount() const { return m_entityByPrefix.size(); }
    bool isLoaded()   const { return !m_entityByPrefix.isEmpty(); }

private:
    void parse(const QStringList& lines);
    // The entity a call or prefix entry stands for: the entity itself, or a copy with that entry's overrides.
    const DxccEntity* entryEntity(const QString& entryKey, const QString& primaryPrefix) const;

    // exact-match table:  "=VK9XX"  -> primaryPrefix
    QHash<QString, QString> m_exactMatch;
    // prefix table: "VK9X" -> primaryPrefix
    QHash<QString, QString> m_prefixTable;
    // entries with overrides, keyed by "=" + call or by prefix: the entity with them applied
    QHash<QString, DxccEntity> m_overridden;
    // entity details keyed by primaryPrefix
    QHash<QString, DxccEntity> m_entityByPrefix;
    int m_maxPrefixLen{0};
};

} // namespace AetherSDR

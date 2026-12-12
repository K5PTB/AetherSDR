#include "CtyDatParser.h"

#include <QFile>
#include <QTextStream>
#include <QRegularExpression>
#include <algorithm>

namespace AetherSDR {

// ---------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------

// The key of a prefix or call entry: the text before its overrides (AD1CCty.cpp prefix_key: "({[<~").
static int overridesStart(const QString& tok)
{
    static const QRegularExpression start(R"([\(\[<{~])");
    return int(tok.indexOf(start));
}

// AD1CCty.cpp override_value: the text between `lb` and the next `ub`.
static bool overrideValue(const QString& s, QChar lb, QChar ub, QString* v)
{
    const int pos = int(s.indexOf(lb));
    if (pos < 0) return false;
    const int end = int(s.indexOf(ub, pos + 1));
    *v = end < 0 ? s.mid(pos + 1) : s.mid(pos + 1, end - pos - 1);
    return true;
}

// AD1CCty.cpp fixup: an entry's overrides on a copy of its entity. A value that is not a number is ignored.
static DxccEntity withOverrides(DxccEntity e, const QString& overrides)
{
    QString v;
    bool ok = false;
    if (overrideValue(overrides, '(', ')', &v)) { const int z = v.toInt(&ok); if (ok) e.cqZone = z; }
    if (overrideValue(overrides, '[', ']', &v)) { const int z = v.toInt(&ok); if (ok) e.ituZone = z; }
    if (overrideValue(overrides, '{', '}', &v) && !v.trimmed().isEmpty()) e.continent = v.trimmed().toUpper();
    if (overrideValue(overrides, '<', '>', &v)) {
        const QStringList ll = v.split('/');
        bool okLat = false, okLon = false;
        const double lat = ll.value(0).toDouble(&okLat);
        const double lon = ll.value(1).toDouble(&okLon);
        if (okLat && okLon) {
            e.latitude = lat;
            e.longitude = -lon;   // west-positive in the file, as the header
            e.hasLatLon = true;
        }
    }
    return e;
}

// ---------------------------------------------------------------------------
// Public API
// ---------------------------------------------------------------------------

bool CtyDatParser::loadFromFile(const QString& path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QTextStream ts(&f);
    QStringList lines;
    while (!ts.atEnd())
        lines.append(ts.readLine());
    parse(lines);
    return isLoaded();
}

bool CtyDatParser::loadFromResource(const QString& resourcePath)
{
    QFile f(resourcePath);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text))
        return false;
    QTextStream ts(&f);
    QStringList lines;
    while (!ts.atEnd())
        lines.append(ts.readLine());
    parse(lines);
    return isLoaded();
}

// cty.dat format:
//   Entity Name:  CQ:  ITU:  Continent:  lat:  lon:  tz:  PrimaryPrefix:
//       alias1,alias2,=EXACT1,=EXACT2;
// Overrides in (), [], {}, <> or ~~ on an entry apply to what it matches; '=' marks an exact call.
void CtyDatParser::parse(const QStringList& lines)
{
    m_exactMatch.clear();
    m_prefixTable.clear();
    m_overridden.clear();
    m_entityByPrefix.clear();
    m_maxPrefixLen = 0;

    // We accumulate alias lines until we hit a new entity header.
    DxccEntity current;
    bool inEntity = false;
    QString aliasBuffer;

    auto commitEntity = [&]() {
        if (!inEntity || current.primaryPrefix.isEmpty())
            return;

        m_entityByPrefix.insert(current.primaryPrefix, current);
        // The primary prefix is the entity's name, not a prefix to match: only the listed entries match (as
        // AD1CCty, which never registers it; "*4U1V", "3D2/c" and "BS7" are reached by their listed calls).

        // Parse accumulated alias buffer
        QString buf = aliasBuffer;
        buf.remove('\n');
        buf.remove('\r');
        // Remove trailing semicolon
        buf = buf.trimmed();
        if (buf.endsWith(';')) buf.chop(1);

        const QStringList tokens = buf.split(',', Qt::SkipEmptyParts);
        for (const QString& raw : tokens) {
            const QString tok = raw.trimmed();
            if (tok.isEmpty()) continue;

            const bool exact = tok.startsWith('=');
            const QString body = exact ? tok.mid(1) : tok;
            const int cut = overridesStart(body);
            const QString key = (cut < 0 ? body : body.left(cut)).trimmed().toUpper();
            if (key.isEmpty()) continue;
            // The first entity listing a key keeps it (AD1CCty's prefixes are one unique index, exact calls
            // and prefixes together): "=4U1VIC" is Vienna Intl Ctr's, listed before Austria's.
            if (m_exactMatch.contains(key) || m_prefixTable.contains(key)) continue;
            if (exact) {
                m_exactMatch.insert(key, current.primaryPrefix);
            } else {
                m_prefixTable.insert(key, current.primaryPrefix);
                m_maxPrefixLen = std::max(m_maxPrefixLen, (int)key.length());
            }
            if (cut >= 0)
                m_overridden.insert(exact ? QStringLiteral("=") + key : key, withOverrides(current, body.mid(cut)));
        }
    };

    // Regex for header line: "Entity Name:  CQ:  ITU:  Cont:  lat:  lon:  tz:  Prefix:"
    // Fields are colon-separated on the first line.
    static const QRegularExpression headerRe(
        R"(^([^:]+):\s*(\d+):\s*(\d+):\s*(\w+):\s*([\d\.\-]+):\s*([\d\.\-]+):\s*[\d\.\-]+:\s*([^:]+):)");

    for (const QString& line : lines) {
        // Header line — doesn't start with whitespace
        if (!line.isEmpty() && line[0] != ' ' && line[0] != '\t') {
            // Commit previous entity
            commitEntity();

            auto m = headerRe.match(line);
            if (!m.hasMatch()) {
                inEntity = false;
                continue;
            }

            current = DxccEntity{};
            current.name         = m.captured(1).trimmed();
            current.cqZone       = m.captured(2).toInt();
            current.ituZone      = m.captured(3).toInt();
            current.continent    = m.captured(4).trimmed();
            {
                // cty.dat longitude is west-positive; flip to east-positive
                // so it composes with everything else in the app.
                bool okLat = false, okLon = false;
                const double lat = m.captured(5).toDouble(&okLat);
                const double lon = m.captured(6).toDouble(&okLon);
                if (okLat && okLon) {
                    current.latitude  = lat;
                    current.longitude = -lon;
                    current.hasLatLon = true;
                }
            }
            const QString primary = m.captured(7).trimmed();
            current.primaryPrefix = primary.toUpper();   // the key, unchanged
            current.waeOnly = primary.startsWith('*');
            current.displayPrefix = current.waeOnly ? primary.mid(1) : primary;   // AD1CCty.cpp load_cty
            inEntity = true;
            aliasBuffer.clear();
        } else if (inEntity) {
            // Continuation line with aliases
            aliasBuffer += line;
        }
    }
    // Commit the last entity
    commitEntity();
}

// ---------------------------------------------------------------------------
// Callsign resolution
// ---------------------------------------------------------------------------

// Radio.cpp effective_prefix: for a call with a '/', the shorter side is the prefix (the left one on a tie), unless
// the right side is a suffix that is no prefix (a digit, A, M, P, Q, R, QRP, FD, FF, AM, MM, LH, LT, LGT): then the
// left. PJ4/W1XX is PJ4, W1XX/PJ4 is PJ4, W1XX/R and W1XX/4 are W1XX.
static QString effectivePrefix(const QString& cs)
{
    static const QRegularExpression nonPrefixSuffix(R"(\A([0-9AMPQR]|QRP|F[DF]|[AM]M|L[HT]|LGT)\z)");
    const int slash = int(cs.indexOf('/'));
    if (slash < 0) return cs;
    const int rightSize = int(cs.size()) - slash - 1;
    if (rightSize >= slash) return cs.left(slash);
    const QString right = cs.mid(slash + 1);
    return right.contains(nonPrefixSuffix) ? cs.left(slash) : right;
}

// The matched entry: its primary prefix, and in *entryKey the entry ("=" + call for an exact one).
static QString resolveEntry(const QString& callsign, const QHash<QString, QString>& exactMatch,
                            const QHash<QString, QString>& prefixTable, int maxPrefixLen, QString* entryKey)
{
    if (callsign.isEmpty()) return {};
    const QString cs = callsign.toUpper();

    // A maritime or aeronautical mobile is in no entity (AD1CCty::lookup).
    if (cs.endsWith(QLatin1String("/MM")) || cs.endsWith(QLatin1String("/AM"))) return {};

    // 1. Exact match first
    if (auto it = exactMatch.find(cs); it != exactMatch.end()) {
        *entryKey = QStringLiteral("=") + cs;
        return it.value();
    }
    const QString base = effectivePrefix(cs);

    // 2. Longest-prefix match (try from longest to shortest)
    const int maxLen = std::min(maxPrefixLen, (int)base.length());
    for (int len = maxLen; len >= 1; --len) {
        const QString pfx = base.left(len);
        auto it = prefixTable.find(pfx);
        if (it != prefixTable.end()) {
            *entryKey = pfx;
            return it.value();
        }
    }

    return {};
}

// AD1CCty.cpp lookup_entity: "KG4 2x1 and 2x3 calls that map to Gitmo are mainland US not Gitmo" (only a 2x2
// KG4 call is Guantanamo Bay), judged on the whole call as WSJT-X does.
static bool kg4Mainland(const QString& callsign)
{
    const QString cs = callsign.toUpper();
    return cs.startsWith(QLatin1String("KG4")) && cs.size() != 5 && cs.size() != 3;
}

QString CtyDatParser::resolvePrimaryPrefix(const QString& callsign) const
{
    QString entry;
    const QString primary = resolveEntry(callsign, m_exactMatch, m_prefixTable, m_maxPrefixLen, &entry);
    if (!primary.isEmpty() && kg4Mainland(callsign) && m_entityByPrefix.contains(QStringLiteral("K")))
        return QStringLiteral("K");
    return primary;
}

const DxccEntity* CtyDatParser::entryEntity(const QString& entryKey, const QString& primaryPrefix) const
{
    if (auto it = m_overridden.find(entryKey); it != m_overridden.end()) return &it.value();
    return entityByPrefix(primaryPrefix);
}

const DxccEntity* CtyDatParser::entityByPrefix(const QString& primaryPrefix) const
{
    auto it = m_entityByPrefix.find(primaryPrefix.toUpper());
    if (it == m_entityByPrefix.end()) return nullptr;
    return &it.value();
}

const DxccEntity* CtyDatParser::entityForCallsign(const QString& callsign) const
{
    QString entry;
    const QString pfx = resolveEntry(callsign, m_exactMatch, m_prefixTable, m_maxPrefixLen, &entry);
    if (pfx.isEmpty()) return nullptr;
    if (kg4Mainland(callsign))
        if (const DxccEntity* us = entityByPrefix(QStringLiteral("K"))) return us;
    return entryEntity(entry, pfx);
}

} // namespace AetherSDR

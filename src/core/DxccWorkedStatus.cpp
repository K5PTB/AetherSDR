#include "DxccWorkedStatus.h"
#include "AdifParser.h"
#include "CtyDatParser.h"
#include "models/Ft8Message.h"   // baseCall(): header-only

namespace AetherSDR {

namespace {
// Index kinds in m_worked2.
constexpr QChar kCall = u'C', kGrid = u'G', kField = u'F', kEntity = u'E', kContinent = u'T',
                kCqZone = u'Q', kItuZone = u'I';
} // namespace

void DxccWorkedStatus::insertKeys(QChar kind, const QString& value, const QString& band,
                                  const QString& modeGroup, const QString& mode)
{
    if (value.isEmpty()) return;
    // Indexed under the record's exact mode (WSJT-X's "Highlight by Mode" compares FT8 with FT8, not with FT4),
    // its mode group, and any mode.
    for (const QString& b : {band, QString()})
        for (const QString& m : {mode.toUpper(), modeGroup.toUpper(), QString()})
            m_worked2.insert(QStringLiteral("%1|%2|%3|%4").arg(QString(kind), value, b, m));
}

bool DxccWorkedStatus::has(QChar kind, const QString& value, const QString& band,
                           const QString& modeGroup) const
{
    if (value.isEmpty()) return false;
    return m_worked2.contains(QStringLiteral("%1|%2|%3|%4")
                                  .arg(QString(kind), value, band.toLower(), modeGroup.toUpper()));
}

void DxccWorkedStatus::load(const QVector<QsoRecord>& records, const CtyDatParser* cty)
{
    m_worked.clear();
    m_worked2.clear();
    m_lastQso.clear();
    m_totalQsos = 0;
    for (const auto& r : records) add(r, cty);
}

void DxccWorkedStatus::add(const QsoRecord& r, const CtyDatParser* cty)
{
    {
        // The worked-before indexes take every record that names a call; an
        // empty band is indexed for "any band" only.
        const QString base = Ft8Message::baseCall(r.callsign.toUpper());
        const QString band = r.band.toLower();
        // The call as logged: W1ABC/P is another call than W1ABC, as in WSJT-X (WorkedBefore::call_worked).
        insertKeys(kCall, r.callsign.trimmed().toUpper(), band, r.modeGroup, r.mode);
        insertKeys(kGrid, r.gridsquare, band, r.modeGroup, r.mode);
        insertKeys(kField, r.gridsquare.left(2), band, r.modeGroup, r.mode);
        if (!base.isEmpty() && r.qsoDate.isValid() && r.qsoDate > m_lastQso.value(base))
            m_lastQso.insert(base, r.qsoDate);
        if (!r.dxccPrefix.isEmpty()) {
            // The call's own entry, with cty.dat's per-call zone and continent overrides (as WorkedBefore
            // looks each logged call up), else the entity's.
            const DxccEntity* e = (cty && !r.callsign.isEmpty()) ? cty->entityForCallsign(r.callsign) : nullptr;
            if (cty && (!e || e->dxccPrefix != r.dxccPrefix)) e = cty->entityByPrefix(r.dxccPrefix);
            // The entity cty.dat lists the call under, as WSJT-X counts it: Sicily is not Italy here.
            // m_worked, below, counts the DXCC entity.
            insertKeys(kEntity, e ? e->primaryPrefix : r.dxccPrefix, band, r.modeGroup, r.mode);
            if (e) {
                insertKeys(kContinent, e->continent, band, r.modeGroup, r.mode);
                insertKeys(kCqZone, QString::number(e->cqZone), band, r.modeGroup, r.mode);
                insertKeys(kItuZone, QString::number(e->ituZone), band, r.modeGroup, r.mode);
            }
        }
        if (r.dxccPrefix.isEmpty() || r.band.isEmpty() || r.modeGroup.isEmpty())
            return;
        m_worked[r.dxccPrefix][r.band].insert(r.modeGroup);
        ++m_totalQsos;
    }
}

void DxccWorkedStatus::clear()
{
    m_worked.clear();
    m_worked2.clear();
    m_lastQso.clear();
    m_totalQsos = 0;
}

DxccStatus DxccWorkedStatus::query(const QString& primaryPrefix,
                                   const QString& band,
                                   const QString& modeGroup) const
{
    if (primaryPrefix.isEmpty()) return DxccStatus::Unknown;

    auto entityIt = m_worked.find(primaryPrefix);
    if (entityIt == m_worked.end())
        return DxccStatus::NewDxcc;

    auto bandIt = entityIt->find(band);
    if (bandIt == entityIt->end())
        return DxccStatus::NewBand;

    if (!bandIt->contains(modeGroup))
        return DxccStatus::NewMode;

    return DxccStatus::Worked;
}

bool DxccWorkedStatus::callWorked(const QString& call, const QString& band, const QString& modeGroup) const
{
    return has(kCall, call.trimmed().toUpper(), band, modeGroup);
}

bool DxccWorkedStatus::gridWorked(const QString& grid, const QString& band, const QString& modeGroup,
                                  bool fieldOnly) const
{
    const QString g = grid.toUpper().left(4);
    return fieldOnly ? has(kField, g.left(2), band, modeGroup) : has(kGrid, g, band, modeGroup);
}

bool DxccWorkedStatus::entityWorked(const QString& primaryPrefix, const QString& band,
                                    const QString& modeGroup) const
{
    return has(kEntity, primaryPrefix, band, modeGroup);
}

bool DxccWorkedStatus::continentWorked(const QString& continent, const QString& band,
                                       const QString& modeGroup) const
{
    return has(kContinent, continent, band, modeGroup);
}

bool DxccWorkedStatus::cqZoneWorked(int zone, const QString& band, const QString& modeGroup) const
{
    return has(kCqZone, QString::number(zone), band, modeGroup);
}

bool DxccWorkedStatus::ituZoneWorked(int zone, const QString& band, const QString& modeGroup) const
{
    return has(kItuZone, QString::number(zone), band, modeGroup);
}

QDate DxccWorkedStatus::lastQsoDate(const QString& call) const
{
    return m_lastQso.value(Ft8Message::baseCall(call.toUpper()));
}

} // namespace AetherSDR

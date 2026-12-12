#pragma once

#include <QDate>
#include <QString>
#include <QHash>
#include <QSet>
#include <QVector>

namespace AetherSDR {

class CtyDatParser;
struct QsoRecord;

enum class DxccStatus {
    NewDxcc,   // entity never worked
    NewBand,   // entity worked but not on this band
    NewMode,   // entity worked on this band but not this mode group
    Worked,    // already worked on this band + mode group
    Unknown,   // DXCC not resolved (no cty.dat match)
};

// ---------------------------------------------------------------------------
// DxccWorkedStatus
//
// Fast O(1) lookup of worked status from a loaded ADIF log.
// Data: QHash<primaryPrefix, QHash<band, QSet<modeGroup>>>
//
// It also keeps the FT8 tool's worked-before indexes (calls, grids, grid
// fields, continents, CQ and ITU zones), each overall and per band, each with
// and without the mode group.  They are separate from the table above, which
// query() reads unchanged.
// ---------------------------------------------------------------------------
class DxccWorkedStatus {
public:
    // `cty` (optional) gives each QSO's continent and zones; without it those
    // indexes stay empty.
    void load(const QVector<QsoRecord>& records, const CtyDatParser* cty = nullptr);
    // One QSO more, as load() takes each record (the FT8 tool's Log QSO adds without re-reading the file).
    void add(const QsoRecord& record, const CtyDatParser* cty = nullptr);
    void clear();

    // Query worked status given the resolved DXCC primary prefix, band, and
    // normalised mode group (CW / PHONE / DATA).
    DxccStatus query(const QString& primaryPrefix,
                     const QString& band,
                     const QString& modeGroup) const;

    // Worked-before queries, as WSJT-X's WorkedBefore.  An empty `band` means
    // any band, an empty `modeGroup` any mode group ("Highlight by Mode" off).
    // A call is matched by its base call (no /P, no prefix).  A grid is the
    // 4-character square; with `fieldOnly` ("Only grid Fields sought") any
    // square of the same field (the first two letters) counts.
    bool callWorked(const QString& call, const QString& band, const QString& modeGroup) const;
    bool gridWorked(const QString& grid, const QString& band, const QString& modeGroup,
                    bool fieldOnly = false) const;
    bool entityWorked(const QString& primaryPrefix, const QString& band, const QString& modeGroup) const;
    bool continentWorked(const QString& continent, const QString& band, const QString& modeGroup) const;
    bool cqZoneWorked(int zone, const QString& band, const QString& modeGroup) const;
    bool ituZoneWorked(int zone, const QString& band, const QString& modeGroup) const;
    // The date of the most recent QSO with this call (base call); invalid if none.
    QDate lastQsoDate(const QString& call) const;

    int entityCount() const { return m_worked.size(); }
    int totalQsos()   const { return m_totalQsos; }

private:
    // primaryPrefix -> band -> set<modeGroup>
    QHash<QString, QHash<QString, QSet<QString>>> m_worked;
    int m_totalQsos{0};

    // "kind|value|band|modeGroup" keys, four per QSO (band or any, mode group or any).
    QSet<QString> m_worked2;
    QHash<QString, QDate> m_lastQso;   // base call -> latest QSO date

    void insertKeys(QChar kind, const QString& value, const QString& band, const QString& modeGroup, const QString& mode);
    bool has(QChar kind, const QString& value, const QString& band, const QString& modeGroup) const;
};

} // namespace AetherSDR

#pragma once

#include "CtyDatParser.h"
#include "DxccWorkedStatus.h"
#include "WorkedBefore.h"

#include <QObject>
#include <QSet>
#include <QVector>
#include <QColor>
#include <QString>
#include <QThread>
#include <QTimer>
#include <QFileSystemWatcher>

namespace AetherSDR {

struct QsoRecord;
class AdifParser;

// ---------------------------------------------------------------------------
// DxccColorProvider
//
// Owns the CtyDatParser + DxccWorkedStatus.  The single public entry point is
// colorForSpot() — call it from the GUI thread; it's lock-free read-only after
// importAdifFile() completes.
// ---------------------------------------------------------------------------
class DxccColorProvider : public QObject {
    Q_OBJECT

public:
    explicit DxccColorProvider(QObject* parent = nullptr);
    ~DxccColorProvider() override;

    // Load cty.dat from Qt resource (call once at startup).
    bool loadCtyDat(const QString& resourcePath = ":/cty.dat");

    // Asynchronously parse an ADIF file; emits importFinished() when done.
    void importAdifFile(const QString& path);

    // Enable/disable auto-reload when the ADIF file changes on disk.
    // Pass the same path as importAdifFile(); call with on=false to stop watching.
    void setAutoReload(bool on, const QString& path = {});

    // Synchronous query — safe to call from GUI thread after importFinished().
    QColor colorForSpot(const QString& callsign,
                        double freqMhz,
                        const QString& mode) const;

    DxccStatus statusForSpot(const QString& callsign,
                             double freqMhz,
                             const QString& mode) const;

    bool isEnabled()    const { return m_enabled; }
    void setEnabled(bool on) { m_enabled = on; }

    int  qsoCount()    const { return m_workedStatus.totalQsos(); }
    int  entityCount() const { return m_workedStatus.entityCount(); }

    // The loaded cty.dat parser — shared with CallsignLookupService for
    // prefix-fallback contact cards so cty.dat is parsed exactly once.
    const CtyDatParser* ctyParser() const { return &m_ctyParser; }

    // What the FT8 tool asks of the log: calls, grids, entities, continents and zones. It costs
    // memory and time, so nothing is built until the tool is first opened and calls this. The log
    // is then read again, and importFinished follows when the answers are ready.
    void enableWorkedBefore();
    const WorkedBefore& workedBefore() const { return m_workedBefore; }

    // One QSO logged by the FT8 tool: worked-before learns it at once (record.dxccPrefix is resolved
    // here when empty). importFinished follows, so views recolour.
    void addQso(QsoRecord record);
    // The FT8 tool's own log (wsjtx_log.adi), read when the tool starts (WSJT-X reads its own at startup,
    // logbook/WorkedBefore.cpp). Its QSOs are kept apart from the app's ADIF import and added to every
    // load, so a re-import never forgets them; one that is in both files counts once. Returns how many
    // QSOs the file added.
    int loadOwnLog(const QString& path);

    // Configurable colors (loaded/saved via AppSettings externally)
    QColor colorNewDxcc{0xFF, 0x30, 0x30};   // bright red
    QColor colorNewBand{0xFF, 0x8C, 0x00};   // orange
    QColor colorNewMode{0xFF, 0xD7, 0x00};   // gold
    QColor colorWorked {0x60, 0x60, 0x60};   // dim grey

signals:
    // Emitted just before async parsing begins (used to show "Updating…" in UI).
    void importStarted();
    void importFinished(int qsoCount, int entityCount);

private slots:
    void onParseFinished(QVector<QsoRecord> records);
    void onParseFailed(const QString& path);

private:
    // Band/mode helpers (same logic as AdifParser, but for live spot data)
    static QString freqToBand(double mhz);
    static QString normaliseMode(const QString& mode);

    // A QSO's identity for "in both files": call, band, mode group and date.
    static QString qsoKey(const QsoRecord& r);
    // Built on the parse thread: what one import adds to the FT8 tool's answers.
    struct ImportIndex {
        WorkedBefore  workedBefore;
        QSet<QString> keys;
    };
    void applyImport(const QVector<QsoRecord>& records, ImportIndex index);
    void learn(const QsoRecord& record);
    bool learnOwn(QsoRecord record);   // false: already known

    CtyDatParser    m_ctyParser;
    DxccWorkedStatus m_workedStatus;
    WorkedBefore       m_workedBefore;
    bool               m_workedBeforeEnabled{false};
    QString            m_importPath;
    QVector<QsoRecord> m_own;          // the FT8 tool's QSOs, added again after each import
    QSet<QString>      m_ownKeys;
    QSet<QString>      m_importKeys;   // the last import's, so a QSO in both files counts once
    bool             m_enabled{false};

    // Worker thread for async ADIF parsing
    QThread     m_parseThread;
    AdifParser* m_parser{nullptr};

    // Auto-reload on file change (2-second debounce)
    QFileSystemWatcher m_fileWatcher;
    QTimer             m_debounceTimer;
    QString            m_watchedPath;
};

} // namespace AetherSDR

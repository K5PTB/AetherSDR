#pragma once

#include "CtyDatParser.h"
#include "DxccWorkedStatus.h"
#include "WorkedBefore.h"
#include "AdifParser.h"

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

    // What the FT8/FT4 window asks of the log: calls, grids, entities, continents and zones. It costs
    // memory and time, so nothing is built until the window is first opened and calls this. The log is
    // then read again, and importFinished follows when the answers are ready.
    void enableWorkedBefore();
    const WorkedBefore& workedBefore() const { return m_workedBefore; }

    // The FT8/FT4 window's own log, beside the imported one: read on the parse thread and kept through every
    // import. A QSO that is in both counts once. Both calls turn worked-before on.
    void loadOwnLog(const QString& path);
    // A QSO just logged there: the answers know it at once. importFinished follows.
    void addQso(QsoRecord record);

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

    CtyDatParser    m_ctyParser;
    DxccWorkedStatus m_workedStatus;
    // Which QSO a record is: the call, band, mode and date.
    static QString qsoKey(const QsoRecord& r);
    bool learnOwn(const QsoRecord& record);
    void learn(const QsoRecord& record);

    WorkedBefore       m_workedBefore;
    bool               m_workedBeforeEnabled{false};
    QVector<QsoRecord> m_own;          // the FT8/FT4 window's QSOs
    QSet<QString>      m_ownKeys;
    QSet<QString>      m_importKeys;   // the last import's
    QString          m_importPath;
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

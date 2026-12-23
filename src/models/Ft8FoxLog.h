// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the Fox's own log, one QSO per call and band, with its rates (WSJT-X 3.0.2's models/FoxLog.cpp).
// The QSOs are in the ADIF log as well; this one says who was worked on the band and how fast it goes. A tab-separated
// file beside the ADIF log. Pure: no widgets.

#include <QDateTime>
#include <QList>
#include <QString>

namespace AetherSDR {

struct Ft8FoxLogEntry {
    qint64 when = 0;         // UTC, seconds since the epoch
    QString call;
    QString grid;
    QString sent;            // the reports
    QString rcvd;
    QString band;
    bool operator==(const Ft8FoxLogEntry&) const = default;
};

class Ft8FoxLog {
public:
    static QString filePath(const QString& dir);   // fox_log.tsv
    void setPath(const QString& path);
    const QString& path() const { return m_path; }
    const QList<Ft8FoxLogEntry>& entries() const { return m_entries; }

    bool worked(const QString& call, const QString& band) const;
    // False, with the reason, when it is not in the file. It counts as worked all the same.
    bool add(const Ft8FoxLogEntry& e, QString* error);
    // Starts an empty log. The old file stays beside it under the name in `kept` (empty: there was none).
    bool reset(const QDateTime& now, QString* kept, QString* error);

    // QSOs per hour over the last n of them (FoxLog.cpp:238-270), and how many the last hour had.
    int rateOfLast(int n, const QDateTime& now) const;
    int lastHour(const QDateTime& now) const;

private:
    QString m_path;
    QList<Ft8FoxLogEntry> m_entries;
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 15: the Fox log, WSJT-X 3.0.2's models/FoxLog.* without the SQL: the QSOs a
// Fox made, one per call and band (add() refuses a second), the three rates the Fox log window shows, and the ADIF
// export. Pure apart from the optional file: with a path every added QSO is appended to it as one tab separated line
// and load() reads them back.
//
//   add_QSO / dupe          FoxLog.cpp:196-226 (the table has no unique constraint; mainwindow.cpp:14861 checks
//                           m_loggedByFox first, so a second QSO of the same call and band never gets this far.
//                           add() refuses it as well: the "dupe" of the schema comment, models/FoxLog.hpp:24)
//   rate_last_n, rate_60m   FoxLog.cpp:238-285     rate(): FoxLog.cpp:162
//   export_qsos             FoxLog.cpp:313-351

#include <QDateTime>
#include <QList>
#include <QString>

namespace AetherSDR {

struct Ft8FoxLogEntry {
    QDateTime when;         // UTC
    QString call;
    QString grid;
    QString sent;           // report sent to the Hound
    QString rcvd;           // report received from it
    QString band;
};

class Ft8FoxLog {
public:
    // False for an empty call or band and for a call already logged on the band.
    bool add(const QDateTime& when, const QString& call, const QString& grid, const QString& sent,
             const QString& rcvd, const QString& band);
    bool dupe(const QString& call, const QString& band) const;
    void reset();
    const QList<Ft8FoxLogEntry>& entries() const { return m_entries; }
    int count() const { return int(m_entries.size()); }

    // QSOs per hour over the last n QSOs: n (or as many as there are) divided by the seconds since the oldest of
    // them (0 when that is 0 seconds or there are none).
    double rateLastN(int n, const QDateTime& now) const;
    int rate60m(const QDateTime& now) const;
    // "Last 10: 12, Last 100: 12, Last 60m: 3"
    QString rate(const QDateTime& now) const;

    // The ADIF file of the Fox log window's "Export ADIF ..." (the station's own fields are the caller's).
    QByteArray exportAdif(const QString& myCall, const QString& myGrid, const QString& opCall) const;

    // Persistence: a file the log appends to and reads back. Empty path: memory only.
    void setPath(const QString& path) { m_path = path; }
    bool load(const QString& path);
    QString path() const { return m_path; }

private:
    QList<Ft8FoxLogEntry> m_entries;
    QString m_path;
};

} // namespace AetherSDR

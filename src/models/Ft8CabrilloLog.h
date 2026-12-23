// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the contest log and its Cabrillo export (WSJT-X 3.0.2's models/CabrilloLog.cpp and
// widgets/ExportCabrillo.cpp). Every contest QSO that is logged is in it until the operator resets it. WSJT-X keeps it
// in its database; here it is a tab-separated file beside our ADIF log. Pure: no widgets.

#include "models/Ft8ToolConfig.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace AetherSDR {

struct Ft8CabrilloQso {
    quint64 freqHz = 0;       // the dial plus the Tx offset
    QString mode;
    qint64 when = 0;          // UTC, seconds since the epoch: the end of the QSO
    QString call;
    QString sent;             // the exchanges
    QString rcvd;
    bool operator==(const Ft8CabrilloQso&) const = default;
};

class Ft8CabrilloLog {
public:
    static QString filePath(const QString& dir);   // cabrillo_log.tsv

    // Reads the log there. One that is there but can't be read is never written over: add() and reset() refuse.
    void setPath(const QString& path);
    const QString& path() const { return m_path; }
    const QList<Ft8CabrilloQso>& qsos() const { return m_qsos; }

    // False, with the reason, when the QSO is incomplete or the file can't be written: it is not in the log then.
    bool add(const Ft8CabrilloQso& q, QString* error);
    // Takes back the QSO just added, when it could not be logged elsewhere.
    void removeLast();
    // Starts an empty log. The old file stays beside it under the name in `kept` (empty: there was none).
    bool reset(const QDateTime& now, QString* kept, QString* error);

    // The band's Cabrillo name from 50 MHz up, else the frequency in kHz (CabrilloLog.cpp:154-176).
    static QString frequencyString(quint64 hz);
    // The whole file (ExportCabrillo.cpp:77-128), the QSOs in the order of time.
    QString exportText(const Ft8ToolConfig::Contest::Cabrillo& header, const QString& myCall) const;
    bool exportTo(const QString& path, const Ft8ToolConfig::Contest::Cabrillo& header, const QString& myCall,
                  QString* error) const;

private:
    bool save(QString* error) const;
    QString m_path;
    QString m_readError;            // why the file at m_path could not be read
    QList<Ft8CabrilloQso> m_qsos;
    QStringList m_otherLines;       // lines that are no QSO of ours: written back as they were
};

} // namespace AetherSDR

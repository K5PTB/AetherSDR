// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 14: the contest (Cabrillo) log, WSJT-X 3.0.2's models/CabrilloLog.cpp and
// widgets/ExportCabrillo.cpp. Every contest QSO that is logged is added (logqso.cpp:417); the log can be shown,
// reset (mainwindow.cpp:11971) and exported (:11991). WSJT-X keeps it in its SQLite database; this one is a plain
// tab-separated file in the FT8 data folder (next to our own ADIF log), never WSJT-X's. Pure: no widgets.

#include "models/Ft8PocConfig.h"

#include <QDateTime>
#include <QList>
#include <QString>

namespace AetherSDR {

struct Ft8CabrilloQso {
    quint64 freqHz = 0;       // the dial plus the Tx offset, as WSJT-X logs it
    QString mode;
    qint64 when = 0;          // seconds since the epoch (UTC)
    QString call;
    QString sent;             // the exchange sent
    QString rcvd;             // the exchange received
    bool operator==(const Ft8CabrilloQso&) const = default;
};

class Ft8CabrilloLog {
public:
    static QString fileName();                         // "cabrillo_log.tsv"
    static QString filePath(const QString& dir);

    // Where the log lives; loads it. An unreadable or missing file is an empty log.
    void setPath(const QString& path);
    const QString& path() const { return m_path; }

    // CabrilloLog::add_QSO (CabrilloLog.cpp:179-211): false when the QSO has no call, or no exchange sent or
    // received (the NOT NULL columns), or the file cannot be written; nothing is added then.
    bool add(quint64 freqHz, const QString& mode, const QDateTime& when, const QString& call,
             const QString& sent, const QString& rcvd, QString* error = nullptr);
    int count() const { return int(m_qsos.size()); }
    const QList<Ft8CabrilloQso>& qsos() const { return m_qsos; }
    // CabrilloLog::reset: every QSO removed.
    bool reset(QString* error = nullptr);

    // impl::cabrillo_frequency_string (CabrilloLog.cpp:154-176): the band's Cabrillo name for a VHF and up
    // band, else the frequency in kHz.
    static QString frequencyString(quint64 hz);
    // export_qsos (CabrilloLog.cpp:253-278): "QSO: %1 DG %2 %3 %4 %5 %6" per QSO, oldest first.
    QString qsoLines(const QString& myCall) const;
    // ExportCabrillo::save_log (ExportCabrillo.cpp:77-128): the whole file.
    QString exportText(const Ft8PocConfig::Contest::Cabrillo& header, const QString& myCall) const;
    // Writes it where the operator chose.
    bool exportTo(const QString& path, const Ft8PocConfig::Contest::Cabrillo& header, const QString& myCall,
                  QString* error = nullptr) const;

private:
    bool save(QString* error) const;
    QString m_path;
    QList<Ft8CabrilloQso> m_qsos;
};

} // namespace AetherSDR

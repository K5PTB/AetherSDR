// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the pure parts of WSJT-X 3.0.2's QSO logging, without widgets, sockets or AppSettings.
//   the ADIF record   logbook/logbook.cpp:77-183 (QSOToADIF)
//   the log file      logbook/WorkedBefore.cpp:438-488 (WorkedBefore::add)
//   the first values  widgets/logqso.cpp:214-345 (initLogQSO)
//   dialog or not     mainwindow.cpp:8113, logqso.cpp:353-354

#include "models/Ft8Contest.h"
#include "models/Ft8ToolConfig.h"

#include <QByteArray>
#include <QDateTime>
#include <QString>

namespace AetherSDR {

struct Ft8QsoComplete;

// One QSO as the Log QSO window holds it.
struct Ft8LogQso {
    QString call;
    QString grid;
    QString mode;              // "FT8", "FT4"
    QString rptSent;
    QString rptRcvd;
    QDateTime on;              // UTC
    QDateTime off;             // UTC
    QString band;              // "20m"
    quint64 freqHz = 0;        // the dial plus the Tx offset (mainwindow.cpp:10594)
    QString name;
    QString comments;
    QString txPower;
    QString operatorCall;
    QString myCall;
    QString myGrid;
    QString propMode;          // an ADIF PROP_MODE, "" for none
    QString satellite;         // both only with propMode SAT
    QString satMode;
    QString freqRx;            // MHz, when it is not the Tx frequency
    Ft8SpecOp contest = Ft8SpecOp::None;
    QString xSent;             // the contest exchanges, "579 NJ"
    QString xRcvd;
};

namespace Ft8Log {

enum class Action { None, Prompt, Auto };

// What happens when a QSO is complete. With WSJT-X's defaults (AutoLog and ContestingOnly on) a contest QSO is logged at
// once and any other opens the window. The Log QSO button always opens it.
Action decide(const Ft8ToolConfig::Logging& l, Ft8SpecOp contest);

// The ADIF record, without <eor>. Lengths are in characters and the text is Latin-1, as WSJT-X writes it.
QByteArray qsoToAdif(const Ft8LogQso& q);
// The text of the UDP message Logged ADIF (MessageClient.cpp:675): a header, the record, " <EOR>".
QByteArray loggedAdifText(const QByteArray& record);

// Appends the record and " <eor>", with a header first when the file is new or empty. The folder is made if it is
// missing. False, with the reason, unless all of it was written.
bool appendToLog(const QString& path, const QByteArray& record, const QDateTime& now, const QString& version,
                 QString* error);
QString logFilePath(const QString& dir);   // wsjtx_log.adi

// What the Log QSO window starts with.
Ft8LogQso initialQso(const Ft8QsoComplete& complete, const QString& mode, quint64 freqHz, const QString& band,
                     const QString& myCall, const QString& myGrid, const Ft8ToolConfig::Logging& l,
                     const Ft8ToolConfig::Contest& contest);
// The window's memory after a QSO was logged (LogQSO::storeSettings, logqso.cpp:190-212).
void remember(Ft8ToolConfig::Logging::Remember& r, const Ft8LogQso& q);

} // namespace Ft8Log
} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), logging: the pure parts of WSJT-X 3.0.2's QSO logging. No
// widgets, no sockets, no AppSettings, so a test can pin each rule.
//   QSOToADIF        logbook/logbook.cpp:77-183        the record, field by field
//   WorkedBefore::add logbook/WorkedBefore.cpp:438-488 the log file and its header
//   initLogQSO       widgets/logqso.cpp:214-360        what the dialog starts with, and whether it shows
//   the decision     mainwindow.cpp:8113, logqso.cpp:353-354

#include "models/Ft8Contest.h"
#include "models/Ft8PocConfig.h"

#include <QByteArray>
#include <QDateTime>
#include <QMetaType>
#include <QString>

namespace AetherSDR {

struct Ft8QsoComplete;

// One QSO as the Log QSO dialog holds it (the arguments of LogBook::QSOToADIF and LogQSO::acceptQSO).
struct Ft8LogQso {
    QString call;
    QString grid;
    QString mode;              // "FT8", "FT4"
    QString rptSent;
    QString rptRcvd;
    QDateTime on;              // UTC
    QDateTime off;             // UTC
    QString band;              // "20m"
    QString comments;
    QString name;
    quint64 dialHz = 0;        // WSJT-X logs the dial plus the Tx offset (mainwindow.cpp:10594)
    QString myCall;
    QString myGrid;
    QString txPower;
    QString operatorCall;
    QString xSent;             // the contest exchange sent and received (empty outside an activity)
    QString xRcvd;
    Ft8SpecOp specOp = Ft8SpecOp::None;   // the activity: the ADIF record's contest fields follow it (logbook.cpp:165-176)
    QString propMode;          // ADIF PROP_MODE id, "" for none
    QString satellite;
    QString satMode;
    QString freqRx;
};

namespace Ft8Log {

enum class Action { None, Prompt, Auto };

// A QSO is complete (the sequencer says so): what happens. WSJT-X starts the log timer only when
// PromptToLog or AutoLog is on (mainwindow.cpp:8113); initLogQSO then logs without the dialog when
// AutoLog is on and either an activity is selected (NONE < op < FOX, or ARRL Digi: every activity here) or
// ContestingOnly is off (logqso.cpp:353-354), else it shows the dialog. The Log QSO button always shows it
// (on_logQSOButton_clicked).
Action decide(const Ft8PocConfig::Logging& l, Ft8SpecOp op = Ft8SpecOp::None);

// LogBook::QSOToADIF. The record has no <eor>.
QByteArray qsoToAdif(const Ft8LogQso& q);
// MessageClient::logged_ADIF's text (MessageClient.cpp:675): a header, the record and " <EOR>".
QByteArray loggedAdifText(const QByteArray& record);
// "ADIF Export" and the header WorkedBefore::add writes into a new file.
QByteArray fileHeader(const QDateTime& created, const QString& version);
// Appends `record` and " <eor>\n", writing the header first when the file is new or empty.
bool appendToLog(const QString& path, const QByteArray& record, const QDateTime& now,
                 const QString& version, QString* error);
QString logFileName();
QString logFilePath(const QString& dir);
// Where a QSO made of simulated decodes goes instead: never the real log (automation support).
QString testLogFileName();
QString testLogFilePath(const QString& dir);

// What the Log QSO dialog starts with (LogQSO::initLogQSO). `complete` is the sequencer's QSO (or the
// window's state when the button was pressed), `dialHz` the dial plus the Tx offset.
Ft8LogQso initialQso(const Ft8QsoComplete& complete, const QString& mode, quint64 dialHz,
                     const QString& band, const QString& myCall, const QString& myGrid,
                     const Ft8PocConfig::Logging& l,
                     const Ft8PocConfig::Contest& contest = Ft8PocConfig::Contest());

// The Log QSO dialog's memory (LogQSO::storeSettings) after the QSO was accepted.
void remember(Ft8PocConfig::Logging::Remember& r, const Ft8LogQso& q);

} // namespace Ft8Log
} // namespace AetherSDR

Q_DECLARE_METATYPE(AetherSDR::Ft8LogQso)
Q_DECLARE_METATYPE(AetherSDR::Ft8PocConfig::Logging::Remember)

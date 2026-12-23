// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: what happens when the operator logs a QSO (WSJT-X's acceptQSO, mainwindow.cpp:10619-10699).
//   0. A contest QSO goes in the contest log (Ft8CabrilloLog), which needs both exchanges.
//   1. The ADIF record is appended to the tool's own log, wsjtx_log.adi.
//   2. The app's ADIF log gets it too (not in WSJT-X; Logging::addToAppLog), and worked-before learns it.
//   3. logged() goes out: the uploads (Ft8LogUploads) hang on it.
//   4. The UDP server sends QSO Logged and Logged ADIF; the secondary UDP server (N1MM) gets the ADIF.
// Unlike WSJT-X, a QSO that could not be written in steps 0 and 1 is in neither log and goes nowhere: the operator still has it on screen and can
// try again. The "after QSO" settings are the panel's.

#include "models/Ft8Log.h"
#include "models/Ft8ToolConfig.h"

#include <QObject>

#include <functional>

namespace AetherSDR {

class Ft8CabrilloLog;
class Ft8UdpServer;

class Ft8QsoLogger : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    void setConfig(const Ft8ToolConfig::Logging& logging) { m_cfg = logging; }
    // The folder of ALL.TXT (Ft8Saver::allTxtDir), never WSJT-X's own.
    void setLogDir(const QString& dir) { m_dir = dir; }
    void setContestLog(Ft8CabrilloLog* log) { m_contestLog = log; }
    QString logPath() const { return Ft8Log::logFilePath(m_dir); }
    void setUdp(Ft8UdpServer* udp) { m_udp = udp; }
    // The app's ADIF log (SpotHub > Display), asked at each QSO because it can change meanwhile. Empty: none.
    void setAppLogSource(std::function<QString()> source) { m_appLog = std::move(source); }
    void setWorkedSink(std::function<void(const Ft8LogQso&)> sink) { m_worked = std::move(sink); }

    // False, with the reason, when the QSO was not logged: nothing was sent or remembered.
    bool log(const Ft8LogQso& q, QString* error);

signals:
    // In the log; `adif` is its record, without <eor>.
    void logged(const AetherSDR::Ft8LogQso& qso, const QByteArray& adif);
    // The QSO is logged, but something after that failed.
    void warning(const QString& text);

private:
    void appendToAppLog(const QByteArray& adif, const QString& version);

    Ft8ToolConfig::Logging m_cfg;
    QString m_dir;
    Ft8UdpServer* m_udp{nullptr};
    Ft8CabrilloLog* m_contestLog{nullptr};
    std::function<QString()> m_appLog;
    std::function<void(const Ft8LogQso&)> m_worked;
};

} // namespace AetherSDR

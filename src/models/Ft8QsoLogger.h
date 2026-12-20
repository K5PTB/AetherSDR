// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), logging: what happens when a QSO is accepted (WSJT-X's
// MainWindow::acceptQSO, mainwindow.cpp:10619-10699), in WSJT-X's order:
//   0 (an activity only) the contest log: LogQSO::accept adds the QSO to the Cabrillo log before anything else
//     (logqso.cpp:417); when it cannot, nothing is logged. Then
//   1 the ADIF record is appended to our own log file (and, not in WSJT-X, to the app's ADIF log when
//   Logging::addToAppLog is on), 2 worked-before learns it, 3 QSO Logged and Logged ADIF
//   go to the UDP server, 4 the secondary (N1MM) UDP server gets the ADIF, 5 the Cloudlog / Wavelog and
//   eQSL uploads, each only when its group is enabled.
// Step 6 (the "after QSO" settings) belongs to the panel, which calls it after this returns.
// No widgets; the UDP server, the worked-before sink and the secrets are injected.

#include "models/Ft8Log.h"
#include "models/Ft8PocConfig.h"

#include <QObject>

#include <functional>

namespace AetherSDR {

class Ft8CabrilloLog;
class Ft8Cloudlog;
class Ft8Eqsl;
class Ft8LogSecrets;
class Ft8UdpServer;

class Ft8QsoLogger : public QObject {
    Q_OBJECT
public:
    explicit Ft8QsoLogger(QObject* parent = nullptr);

    void setConfig(const Ft8PocConfig::Logging& logging) { m_cfg = logging; }
    // The folder of the log file: the one ALL.TXT is in (Ft8Saver::allTxtDir), never WSJT-X's own.
    void setLogDir(const QString& dir) { m_dir = dir; }
    QString logPath() const { return Ft8Log::logFilePath(m_dir); }
    void setUdp(Ft8UdpServer* udp) { m_udp = udp; }
    void setSecrets(Ft8LogSecrets* secrets) { m_secrets = secrets; }
    // The contest log, owned by the caller. Never touched by a simulated QSO.
    void setCabrillo(Ft8CabrilloLog* log) { m_cabrillo = log; }
    // The app's ADIF log (the file chosen in SpotHub > Display), asked at each QSO: it can change while the
    // window is open. Empty: none chosen.
    void setAppLogSource(std::function<QString()> source) { m_appLog = std::move(source); }
    // Step 2: called with each QSO that reached the file.
    void setWorkedSink(std::function<void(const Ft8LogQso&)> sink) { m_worked = std::move(sink); }
    Ft8Cloudlog* cloudlog() const { return m_cloudlog; }
    Ft8Eqsl* eqsl() const { return m_eqsl; }

    // Steps 1-5. False when the log file could not be written (the rest still happens, as in WSJT-X);
    // `error` then says why.
    bool accept(const Ft8LogQso& q, QString* error = nullptr);
    // The last accept() refused the QSO outright (the contest log would not take it): nothing was logged.
    bool lastRefused() const { return m_refused; }
    // A QSO made with simulated (injected) decodes: the ADIF record goes to the test log only
    // (Ft8Log::testLogFilePath). Worked-before, the UDP server, the secondary UDP server and every
    // upload are left alone.
    bool acceptSimulated(const Ft8LogQso& q, QString* error = nullptr);
    QString testLogPath() const { return Ft8Log::testLogFilePath(m_dir); }

signals:
    // Something an operator should read: the file, the secondary server, an upload.
    void warning(const QString& text);

private:
    Ft8PocConfig::Logging m_cfg;
    QString m_dir;
    Ft8UdpServer* m_udp = nullptr;
    Ft8LogSecrets* m_secrets = nullptr;
    Ft8CabrilloLog* m_cabrillo = nullptr;
    bool m_refused = false;
    std::function<void(const Ft8LogQso&)> m_worked;
    std::function<QString()> m_appLog;
    void appendToAppLog(const QByteArray& adif, const QString& version);
    Ft8Cloudlog* m_cloudlog;
    Ft8Eqsl* m_eqsl;
};

} // namespace AetherSDR

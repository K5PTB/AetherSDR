// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QsoLogger.h"

#include "models/Ft8CabrilloLog.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>
#include <QHostAddress>
#include <QUdpSocket>

namespace AetherSDR {

Ft8QsoLogger::Ft8QsoLogger(QObject* parent)
    : QObject(parent), m_cloudlog(new Ft8Cloudlog(this)), m_eqsl(new Ft8Eqsl(this))
{
    connect(m_cloudlog, &Ft8Cloudlog::uploadFailed, this, &Ft8QsoLogger::warning);
    connect(m_eqsl, &Ft8Eqsl::uploadFailed, this, &Ft8QsoLogger::warning);
}

bool Ft8QsoLogger::acceptSimulated(const Ft8LogQso& q, QString* error)
{
    if (q.call.isEmpty()) return true;
    QString why;
    const QString version = QCoreApplication::applicationVersion().isEmpty()
                                ? QStringLiteral("dev") : QCoreApplication::applicationVersion();
    if (Ft8Log::appendToLog(testLogPath(), Ft8Log::qsoToAdif(q), QDateTime::currentDateTimeUtc(), version, &why))
        return true;
    if (error) *error = tr("Cannot open \"%1\": %2").arg(testLogPath(), why);
    emit warning(tr("Test log error: cannot open \"%1\" for append").arg(testLogPath()));
    return false;
}

bool Ft8QsoLogger::accept(const Ft8LogQso& q, QString* error)
{
    m_refused = false;
    // 0. the contest log (logqso.cpp:417): a QSO of an activity that cannot be added is not logged at all.
    if (Ft8Contest::isContest(q.specOp) && m_cabrillo) {
        QString why;
        if (!m_cabrillo->add(q.dialHz, q.mode, q.off, q.call, q.xSent, q.xRcvd, &why)) {
            if (error) *error = why;
            m_refused = true;
            emit warning(why);
            return false;
        }
    }
    const QByteArray adif = Ft8Log::qsoToAdif(q);

    // 1. our own log file, and 2. worked-before (WorkedBefore::add does both, and only for a call).
    bool ok = true;
    if (!q.call.isEmpty()) {
        QString why;
        const QString version = QCoreApplication::applicationVersion().isEmpty()
                                    ? QStringLiteral("dev") : QCoreApplication::applicationVersion();
        ok = Ft8Log::appendToLog(logPath(), adif, QDateTime::currentDateTimeUtc(), version, &why);
        if (ok) {
            appendToAppLog(adif, version);
            if (m_worked) m_worked(q);
        } else {
            if (error) *error = tr("Cannot open \"%1\": %2").arg(logPath(), why);
            emit warning(tr("Log file error: cannot open \"%1\" for append").arg(logPath()));
        }
    }

    // 3. the UDP server (QSO Logged, then Logged ADIF).
    if (m_udp) {
        Ft8Udp::QsoLoggedFields f;
        f.timeOff = q.off;
        f.dxCall = q.call;
        f.dxGrid = q.grid;
        f.txFrequencyHz = q.dialHz;
        f.mode = q.mode;
        f.reportSent = q.rptSent;
        f.reportReceived = q.rptRcvd;
        f.txPower = q.txPower;
        f.comments = q.comments;
        f.name = q.name;
        f.timeOn = q.on;
        f.operatorCall = q.operatorCall;
        f.myCall = q.myCall;
        f.myGrid = q.myGrid;
        f.exchangeSent = q.xSent;
        f.exchangeReceived = q.xRcvd;
        f.propMode = q.propMode;
        f.satellite = q.satellite;
        f.satMode = q.satMode;
        f.freqRx = q.freqRx;
        m_udp->postQsoLogged(f, adif);
    }

    // 4. the secondary UDP server (mainwindow.cpp:10635-10646): ADIF + " <eor>", one datagram.
    if (m_cfg.n1mm && !m_cfg.n1mmServer.trimmed().isEmpty() && m_cfg.n1mmPort != 0) {
        QUdpSocket sock;
        if (sock.writeDatagram(adif + " <eor>", QHostAddress(m_cfg.n1mmServer), quint16(m_cfg.n1mmPort)) == -1)
            emit warning(tr("Error sending log to N1MM: %1").arg(sock.errorString()));
    }

    // 5. uploads, only for an enabled group.
    if (m_cfg.cloudlog) {
        if (m_cfg.cloudlogUrl.isEmpty())
            emit warning(tr("Cloudlog upload skipped: no API URL is set"));
        else
            m_cloudlog->logQso(m_cfg.cloudlogUrl, m_secrets ? m_secrets->cloudlogApiKey() : QString(),
                               m_cfg.cloudlogStationId, adif);
    }
    if (m_cfg.eqsl) {
        m_eqsl->upload(m_cfg.eqslUser, m_secrets ? m_secrets->eqslPassword() : QString(), m_cfg.eqslNick,
                       q.call, q.mode, q.on, q.rptSent, q.band, q.comments);
    }
    return ok;
}

// Not in WSJT-X (Paul, 2026-12-11): the same record goes to the app's ADIF log, so the spot colours and these
// highlights have it after a restart too, before the station log is exported again. Only to a file that is
// there (never one created where the operator did not choose) and is not our own log (it would count twice).
// The provider's file watcher reloads it; a QSO the provider already learnt is not counted again.
void Ft8QsoLogger::appendToAppLog(const QByteArray& adif, const QString& version)
{
    if (!m_cfg.addToAppLog || !m_appLog) return;
    const QString path = m_appLog();
    if (path.isEmpty()) return;
    const QFileInfo info(path);
    if (!info.isFile()) {
        emit warning(tr("ADIF log \"%1\" not found: the QSO is only in %2").arg(path, logPath()));
        return;
    }
    if (info.canonicalFilePath() == QFileInfo(logPath()).canonicalFilePath()) return;
    // A file whose last record has no line end still gets the new record on a line of its own.
    bool needsBreak = false;
    {
        QFile f(path);
        if (f.open(QIODevice::ReadOnly) && f.size() > 0 && f.seek(f.size() - 1)) needsBreak = f.read(1) != "\n";
    }
    QString why;
    const QByteArray record = needsBreak ? QByteArray("\n") + adif : adif;
    if (!Ft8Log::appendToLog(path, record, QDateTime::currentDateTimeUtc(), version, &why))
        emit warning(tr("Could not add the QSO to the ADIF log \"%1\": %2").arg(path, why));
}

} // namespace AetherSDR

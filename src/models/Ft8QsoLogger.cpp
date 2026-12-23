// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QsoLogger.h"

#include "models/Ft8CabrilloLog.h"
#include "models/Ft8UdpServer.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QHostAddress>
#include <QUdpSocket>

namespace AetherSDR {

bool Ft8QsoLogger::log(const Ft8LogQso& qso, QString* error)
{
    Ft8LogQso q = qso;
    if (q.call.trimmed().isEmpty()) {
        *error = tr("Enter the call of the station you worked");
        return false;
    }
    Ft8Contest::finalizeQso(q);
    const bool contest = q.contest != Ft8SpecOp::None && m_contestLog;
    if (contest && !m_contestLog->add({q.freqHz, q.mode, q.off.toSecsSinceEpoch(), q.call, q.xSent, q.xRcvd}, error)) return false;
    const QByteArray adif = Ft8Log::qsoToAdif(q);
    const QString app = QCoreApplication::applicationVersion();
    const QString version = app.isEmpty() ? QStringLiteral("dev") : app;
    QString why;
    if (!Ft8Log::appendToLog(logPath(), adif, QDateTime::currentDateTimeUtc(), version, &why)) {
        if (contest) m_contestLog->removeLast();   // the operator tries again: once is enough
        *error = tr("Not logged: %1 cannot be written (%2)").arg(logPath(), why);
        return false;
    }
    appendToAppLog(adif, version);
    if (m_worked) m_worked(q);
    emit logged(q, adif);

    if (m_udp) {
        Ft8Udp::QsoLoggedFields f;
        f.timeOff = q.off;
        f.dxCall = q.call;
        f.dxGrid = q.grid;
        f.txFrequencyHz = q.freqHz;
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
    if (m_cfg.n1mm && m_cfg.n1mmPort != 0) {   // mainwindow.cpp:10635-10646: one datagram
        QUdpSocket socket;
        if (socket.writeDatagram(adif + " <eor>", QHostAddress(m_cfg.n1mmServer.trimmed()), quint16(m_cfg.n1mmPort)) < 0)
            emit warning(tr("The secondary UDP server did not get the QSO: %1").arg(socket.errorString()));
    }
    return true;
}

// Only to a file that is there, and not when it is the tool's own log. The provider's file watcher reads it again; it
// counts a QSO once that is in both.
void Ft8QsoLogger::appendToAppLog(const QByteArray& adif, const QString& version)
{
    const QString path = m_cfg.addToAppLog && m_appLog ? m_appLog() : QString();
    if (path.isEmpty()) return;
    const QFileInfo info(path);
    if (!info.isFile()) {
        emit warning(tr("The ADIF log %1 is gone: the QSO is only in %2").arg(path, logPath()));
        return;
    }
    if (info.canonicalFilePath() == QFileInfo(logPath()).canonicalFilePath()) return;
    QString why;
    if (!Ft8Log::appendToLog(path, adif, QDateTime::currentDateTimeUtc(), version, &why))
        emit warning(tr("The QSO is only in %1: %2 cannot be written (%3)").arg(logPath(), path, why));
}

} // namespace AetherSDR

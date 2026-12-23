// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8CabrilloLog.h"

#include "models/Ft8FrequencyList.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTextStream>
#include <QTimeZone>

#include <algorithm>

namespace AetherSDR {

QString Ft8CabrilloLog::fileName() { return QStringLiteral("cabrillo_log.tsv"); }
QString Ft8CabrilloLog::filePath(const QString& dir) { return QDir(dir).absoluteFilePath(fileName()); }

void Ft8CabrilloLog::setPath(const QString& path)
{
    m_path = path;
    m_qsos.clear();
    QFile f(path);
    if (path.isEmpty() || !f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
    while (!f.atEnd()) {
        const QStringList c = QString::fromUtf8(f.readLine()).remove(QLatin1Char('\n')).remove(QLatin1Char('\r'))
                                  .split(QLatin1Char('\t'));
        if (c.size() != 6) continue;
        Ft8CabrilloQso q;
        q.when = c.at(0).toLongLong();
        q.freqHz = c.at(1).toULongLong();
        q.mode = c.at(2);
        q.call = c.at(3);
        q.sent = c.at(4);
        q.rcvd = c.at(5);
        m_qsos.append(q);
    }
}

bool Ft8CabrilloLog::save(QString* error) const
{
    if (m_path.isEmpty()) return true;
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QSaveFile f(m_path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = f.errorString();
        return false;
    }
    QTextStream out(&f);
    for (const Ft8CabrilloQso& q : m_qsos)
        out << q.when << '\t' << q.freqHz << '\t' << q.mode << '\t' << q.call << '\t' << q.sent << '\t' << q.rcvd << '\n';
    out.flush();
    if (!f.commit()) {
        if (error) *error = f.errorString();
        return false;
    }
    return true;
}

bool Ft8CabrilloLog::add(quint64 freqHz, const QString& mode, const QDateTime& when, const QString& call,
                         const QString& sent, const QString& rcvd, QString* error)
{
    auto clean = [](QString s) { return s.replace(QLatin1Char('\t'), QLatin1Char(' ')).replace(QLatin1Char('\n'), QLatin1Char(' ')); };
    if (call.isEmpty() || sent.isEmpty() || rcvd.isEmpty() || !when.isValid()) {
        if (error) *error = QObject::tr("Invalid QSO Data: check all fields");
        return false;
    }
    Ft8CabrilloQso q;
    q.freqHz = freqHz;
    q.mode = clean(mode);
    q.when = when.toMSecsSinceEpoch() / 1000;
    q.call = clean(call);
    q.sent = clean(sent);
    q.rcvd = clean(rcvd);
    m_qsos.append(q);
    if (!save(error)) {
        m_qsos.removeLast();
        return false;
    }
    return true;
}

bool Ft8CabrilloLog::reset(QString* error)
{
    const QList<Ft8CabrilloQso> keep = m_qsos;
    m_qsos.clear();
    if (!save(error)) {
        m_qsos = keep;
        return false;
    }
    return true;
}

QString Ft8CabrilloLog::frequencyString(quint64 hz)
{
    static const struct { const char* band; const char* name; } kNames[] = {
        {"1mm", "LIGHT"}, {"2mm", "241G"}, {"2.5mm", "134G"}, {"4mm", "75G"}, {"6mm", "47G"}, {"1.25cm", "24G"},
        {"3cm", "10G"}, {"6cm", "5.7G"}, {"9cm", "3.4G"}, {"13cm", "2.3G"}, {"23cm", "1.2G"}, {"33cm", "902"},
        {"70cm", "432"}, {"1.25m", "222"}, {"2m", "144"}, {"4m", "70"}, {"6m", "50"}};
    const QString band = Ft8FrequencyList::bandName(qint64(hz));
    for (const auto& n : kNames)
        if (band == QLatin1String(n.band)) return QString::fromLatin1(n.name);
    return QString::number(hz / 1000ull);
}

QString Ft8CabrilloLog::qsoLines(const QString& myCall) const
{
    QList<Ft8CabrilloQso> sorted = m_qsos;
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.when < b.when; });
    QString out;
    for (const Ft8CabrilloQso& q : sorted) {
        out += QStringLiteral("QSO: %1 DG %2 %3 %4 %5 %6\n")
                   .arg(frequencyString(q.freqHz), 5)
                   .arg(QDateTime::fromSecsSinceEpoch(q.when, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hhmm")))
                   .arg(myCall, -12)
                   .arg(q.sent, -13)
                   .arg(q.call, -12)
                   .arg(q.rcvd, -13);
    }
    return out;
}

QString Ft8CabrilloLog::exportText(const Ft8ToolConfig::Contest::Cabrillo& h, const QString& myCall) const
{
    QString out;
    out += QStringLiteral("START-OF-LOG:3.0\n");
    out += QStringLiteral("LOCATION: %1\n").arg(h.location);
    out += QStringLiteral("CONTEST: %1\n").arg(h.contest);
    out += QStringLiteral("CALLSIGN: %1\n").arg(h.callsign);
    out += QStringLiteral("CATEGORY-OPERATOR: %1\n").arg(h.categoryOperator);
    out += QStringLiteral("CATEGORY-TRANSMITTER: %1\n").arg(h.categoryTransmitter);
    out += QStringLiteral("CATEGORY-POWER: %1\n").arg(h.categoryPower);
    out += QStringLiteral("CATEGORY-ASSISTED: %1\n").arg(h.categoryAssisted);
    out += QStringLiteral("CATEGORY-BAND: %1\n").arg(h.categoryBand);
    out += QStringLiteral("CLAIMED-SCORE: %1\n").arg(h.claimedScore);
    out += QStringLiteral("OPERATORS: %1\n").arg(h.operators);
    out += QStringLiteral("CLUB: %1\n").arg(h.club);
    out += QStringLiteral("NAME: %1\n").arg(h.name);
    out += QStringLiteral("ADDRESS: %1\n").arg(h.address1);
    out += QStringLiteral("ADDRESS: %1\n").arg(h.address2);
    out += qsoLines(myCall);
    out += QStringLiteral("END-OF-LOG:\n");
    return out;
}

bool Ft8CabrilloLog::exportTo(const QString& path, const Ft8ToolConfig::Contest::Cabrillo& header,
                              const QString& myCall, QString* error) const
{
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        if (error) *error = QObject::tr("Cannot open \"%1\" for writing: %2").arg(path, f.errorString());
        return false;
    }
    f.write(exportText(header, myCall).toUtf8());
    return true;
}

} // namespace AetherSDR

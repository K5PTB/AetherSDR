// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8CabrilloLog.h"

#include "models/Ft8FrequencyList.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QTimeZone>

#include <algorithm>
#include <utility>

namespace AetherSDR {

namespace {

bool writeAll(const QString& path, const QByteArray& text, QString* error)
{
    QSaveFile f(path);
    if (f.open(QIODevice::WriteOnly | QIODevice::Text) && f.write(text) == text.size() && f.commit()) return true;
    *error = QObject::tr("%1 cannot be written (%2)").arg(path, f.errorString());
    return false;
}

} // namespace

QString Ft8CabrilloLog::filePath(const QString& dir) { return QDir(dir).absoluteFilePath(QStringLiteral("cabrillo_log.tsv")); }

void Ft8CabrilloLog::setPath(const QString& path)
{
    m_path = path;
    m_qsos.clear();
    m_otherLines.clear();
    m_readError.clear();
    QFile f(path);
    if (!f.exists()) return;
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
        m_readError = f.errorString();
        return;
    }
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    if (f.error() != QFileDevice::NoError) {
        m_readError = f.errorString();
        return;
    }
    for (const QString& line : lines) {
        const QStringList c = line.split(QLatin1Char('\t'));
        bool whenOk = false, freqOk = false;
        const Ft8CabrilloQso q{c.value(1).toULongLong(&freqOk), c.value(2), c.value(0).toLongLong(&whenOk),
                               c.value(3), c.value(4), c.value(5)};
        if (c.size() == 6 && whenOk && freqOk) m_qsos.append(q);
        else m_otherLines.append(line);
    }
}

bool Ft8CabrilloLog::save(QString* error) const
{
    if (!m_readError.isEmpty()) {
        *error = QObject::tr("The contest log %1 cannot be read (%2)").arg(m_path, m_readError);
        return false;
    }
    QString out;
    for (const QString& line : m_otherLines) out += line + QLatin1Char('\n');
    for (const Ft8CabrilloQso& q : m_qsos) {
        out += QStringList{QString::number(q.when), QString::number(q.freqHz), q.mode, q.call, q.sent, q.rcvd}
                   .join(QLatin1Char('\t')) + QLatin1Char('\n');
    }
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    return writeAll(m_path, out.toUtf8(), error);
}

bool Ft8CabrilloLog::add(const Ft8CabrilloQso& qso, QString* error)
{
    Ft8CabrilloQso q = qso;
    for (QString* s : {&q.mode, &q.call, &q.sent, &q.rcvd}) *s = s->simplified();   // no tab or line end gets in
    if (q.call.isEmpty() || q.sent.isEmpty() || q.rcvd.isEmpty()) {
        *error = QObject::tr("The contest log needs a call, the exchange sent and the exchange received");
        return false;
    }
    m_qsos.append(q);
    if (save(error)) return true;
    m_qsos.removeLast();
    return false;
}

void Ft8CabrilloLog::removeLast()
{
    if (m_qsos.isEmpty()) return;
    m_qsos.removeLast();
    QString ignored;
    save(&ignored);
}

bool Ft8CabrilloLog::reset(const QDateTime& now, QString* kept, QString* error)
{
    kept->clear();
    if (QFile::exists(m_path)) {
        const QFileInfo info(m_path);
        const QString old = info.dir().absoluteFilePath(
            QStringLiteral("cabrillo_log_%1.tsv").arg(now.toUTC().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
        QFile f(m_path);
        if (!f.rename(old)) {
            *error = QObject::tr("The contest log %1 cannot be set aside (%2)").arg(m_path, f.errorString());
            return false;
        }
        *kept = old;
    }
    setPath(m_path);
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
    QList<Ft8CabrilloQso> sorted = m_qsos;
    std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.when < b.when; });
    for (const Ft8CabrilloQso& q : std::as_const(sorted)) {   // CabrilloLog.cpp:253-278
        out += QStringLiteral("QSO: %1 DG %2 %3 %4 %5 %6\n")
                   .arg(frequencyString(q.freqHz), 5)
                   .arg(QDateTime::fromSecsSinceEpoch(q.when, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hhmm")))
                   .arg(myCall, -12)
                   .arg(q.sent, -13)
                   .arg(q.call, -12)
                   .arg(q.rcvd, -13);
    }
    out += QStringLiteral("END-OF-LOG:\n");
    return out;
}

bool Ft8CabrilloLog::exportTo(const QString& path, const Ft8ToolConfig::Contest::Cabrillo& header, const QString& myCall,
                              QString* error) const
{
    return writeAll(path, exportText(header, myCall).toUtf8(), error);
}

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxLog.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <algorithm>
#include <cmath>
#include <functional>

namespace AetherSDR {

QString Ft8FoxLog::filePath(const QString& dir) { return QDir(dir).absoluteFilePath(QStringLiteral("fox_log.tsv")); }

void Ft8FoxLog::setPath(const QString& path)
{
    m_path = path;
    m_entries.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return;
    const QStringList lines = QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    for (const QString& line : lines) {
        const QStringList c = line.split(QLatin1Char('\t'));
        bool ok = false;
        const Ft8FoxLogEntry e{c.value(0).toLongLong(&ok), c.value(1), c.value(2), c.value(3), c.value(4), c.value(5)};
        if (ok && c.size() == 6) m_entries.append(e);
    }
}

bool Ft8FoxLog::worked(const QString& call, const QString& band) const
{
    return std::any_of(m_entries.cbegin(), m_entries.cend(), [&](const Ft8FoxLogEntry& e) { return e.call == call && e.band == band; });
}

bool Ft8FoxLog::add(const Ft8FoxLogEntry& e, QString* error)
{
    m_entries.append(e);
    QDir().mkpath(QFileInfo(m_path).absolutePath());
    QFile f(m_path);
    const QByteArray line = QStringList{QString::number(e.when), e.call, e.grid, e.sent, e.rcvd, e.band}.join(QLatin1Char('\t')).toUtf8() + '\n';
    if (f.open(QIODevice::Append | QIODevice::Text) && f.write(line) == line.size() && f.flush()) return true;
    *error = QObject::tr("The Fox log %1 cannot be written (%2)").arg(m_path, f.errorString());
    return false;
}

bool Ft8FoxLog::reset(const QDateTime& now, QString* kept, QString* error)
{
    kept->clear();
    QFile f(m_path);
    if (f.exists()) {
        const QString old = QFileInfo(m_path).dir().absoluteFilePath(
            QStringLiteral("fox_log_%1.tsv").arg(now.toUTC().toString(QStringLiteral("yyyyMMdd_HHmmss"))));
        if (!f.rename(old)) {
            *error = QObject::tr("The Fox log %1 cannot be set aside (%2)").arg(m_path, f.errorString());
            return false;
        }
        *kept = old;
    }
    m_entries.clear();
    return true;
}

int Ft8FoxLog::rateOfLast(int n, const QDateTime& now) const
{
    QList<qint64> when;
    for (const Ft8FoxLogEntry& e : m_entries) when.append(e.when);
    std::sort(when.begin(), when.end(), std::greater<>());
    const qsizetype count = std::min<qsizetype>(n, when.size());
    const qint64 seconds = count > 0 ? now.toSecsSinceEpoch() - when.at(count - 1) : 0;
    return seconds > 0 ? int(std::lround(3600.0 * double(count) / double(seconds))) : 0;
}

int Ft8FoxLog::lastHour(const QDateTime& now) const
{
    const qint64 since = now.toSecsSinceEpoch() - 3600;
    return int(std::count_if(m_entries.cbegin(), m_entries.cend(), [since](const Ft8FoxLogEntry& e) { return e.when > since; }));
}

} // namespace AetherSDR

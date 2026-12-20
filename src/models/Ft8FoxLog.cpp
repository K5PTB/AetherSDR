// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxLog.h"

#include <QFile>
#include <QTimeZone>
#include <QTextStream>

#include <algorithm>

namespace AetherSDR {

namespace {

QString field(const char* name, const QString& value)
{
    return value.isEmpty() ? QString() : QStringLiteral("<%1:%2>%3 ").arg(QLatin1String(name)).arg(value.size()).arg(value);
}

qint64 secs(const QDateTime& t) { return t.toMSecsSinceEpoch() / 1000; }

} // namespace

bool Ft8FoxLog::dupe(const QString& call, const QString& band) const
{
    return std::any_of(m_entries.begin(), m_entries.end(),
                       [&](const Ft8FoxLogEntry& e) { return e.call == call && e.band == band; });
}

bool Ft8FoxLog::add(const QDateTime& when, const QString& call, const QString& grid, const QString& sent,
                    const QString& rcvd, const QString& band)
{
    if (call.isEmpty() || band.isEmpty() || !when.isValid() || dupe(call, band)) return false;
    m_entries.append({when.toUTC(), call, grid, sent, rcvd, band});
    if (!m_path.isEmpty()) {
        QFile f(m_path);
        if (f.open(QIODevice::WriteOnly | QIODevice::Append | QIODevice::Text)) {
            QTextStream(&f) << secs(when) << '\t' << call << '\t' << grid << '\t' << sent << '\t' << rcvd << '\t'
                            << band << '\n';
        }
    }
    return true;
}

void Ft8FoxLog::reset()
{
    m_entries.clear();
    if (!m_path.isEmpty()) QFile::remove(m_path);
}

bool Ft8FoxLog::load(const QString& path)
{
    m_path = path;
    m_entries.clear();
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return false;
    while (!f.atEnd()) {
        const QStringList w = QString::fromUtf8(f.readLine()).trimmed().split(QLatin1Char('\t'));
        if (w.size() < 6) continue;
        m_entries.append({QDateTime::fromSecsSinceEpoch(w[0].toLongLong(), QTimeZone::utc()), w[1], w[2], w[3], w[4], w[5]});
    }
    return true;
}

double Ft8FoxLog::rateLastN(int n, const QDateTime& now) const
{
    if (m_entries.isEmpty() || n < 1) return 0.0;
    QList<qint64> whens;
    for (const auto& e : m_entries) whens.append(secs(e.when));
    std::sort(whens.begin(), whens.end(), std::greater<qint64>());
    const int size = int(std::min<qsizetype>(n, whens.size()));
    const qint64 interval = secs(now) - whens.at(size - 1);
    if (interval == 0) return 0.0;
    return (double(size) / double(interval)) * 3600.0;
}

int Ft8FoxLog::rate60m(const QDateTime& now) const
{
    const qint64 ago = secs(now) - 3600;
    return int(std::count_if(m_entries.begin(), m_entries.end(), [&](const Ft8FoxLogEntry& e) { return secs(e.when) > ago; }));
}

QString Ft8FoxLog::rate(const QDateTime& now) const
{
    return QStringLiteral("Last 10: %1, Last 100: %2, Last 60m: %3")
        .arg(QString::number(rateLastN(10, now), 'f', 0), QString::number(rateLastN(100, now), 'f', 0))
        .arg(rate60m(now));
}

QByteArray Ft8FoxLog::exportAdif(const QString& myCall, const QString& myGrid, const QString& opCall) const
{
    QString out = QStringLiteral("WSJT-X FT8 DXpedition Mode Fox Log\n<eoh>");
    QList<Ft8FoxLogEntry> sorted = m_entries;
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const Ft8FoxLogEntry& a, const Ft8FoxLogEntry& b) { return a.when < b.when; });
    for (const auto& e : sorted) {
        out += QLatin1Char('\n') + field("band", e.band) + field("mode", QStringLiteral("FT8"))
            + field("qso_date", e.when.toString(QStringLiteral("yyyyMMdd")))
            + field("time_on", e.when.toString(QStringLiteral("hhmmss"))) + field("call", e.call)
            + field("gridsquare", e.grid) + field("rst_sent", e.sent) + field("rst_rcvd", e.rcvd)
            + field("station_callsign", myCall) + field("my_gridsquare", myGrid) + field("operator", opCall)
            + QStringLiteral("<eor>");
    }
    out += QLatin1Char('\n');
    return out.toLatin1();
}

} // namespace AetherSDR

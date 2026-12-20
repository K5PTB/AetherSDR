// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LotwUsers.h"

#include "core/CappedDownload.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>
#include <QStandardPaths>
#include <QUrl>

namespace AetherSDR {

namespace {
constexpr qint64 kMaxCsvBytes = 64 * 1024 * 1024;   // the real file is a few MB
constexpr qint64 kRefreshDays = 7;
} // namespace

Ft8LotwUsers::Ft8LotwUsers(QObject* parent)
    : QObject(parent)
    , m_download(new CappedDownload(this))
{
    connect(m_download, &CappedDownload::finished, this, [this](const QUrl&, const QByteArray& body) {
        const QHash<QString, QDate> users = parseCsv(body);
        if (users.isEmpty()) {
            emit status(tr("The LoTW users file had no records."));
            return;
        }
        QDir().mkpath(QFileInfo(cachePath()).absolutePath());
        QSaveFile f(cachePath());
        if (f.open(QIODevice::WriteOnly)) {
            f.write(body);
            f.commit();
        }
        m_users = users;
        emit status(tr("Loaded %1 records from LoTW.").arg(m_users.size()));
        emit loaded(m_users.size());
    });
    connect(m_download, &CappedDownload::failed, this, [this](const QString& message) {
        emit status(tr("LoTW users download failed: %1").arg(message));
    });
}

QHash<QString, QDate> Ft8LotwUsers::parseCsv(const QByteArray& csv)
{
    QHash<QString, QDate> users;
    for (const QByteArray& raw : csv.split('\n')) {
        const QString line = QString::fromLatin1(raw).trimmed();
        const qsizetype first = line.indexOf(QLatin1Char(','));
        if (first <= 0) continue;
        qsizetype second = line.indexOf(QLatin1Char(','), first + 1);
        if (second < 0) second = line.size();
        const QDate date = QDate::fromString(line.mid(first + 1, second - first - 1), QStringLiteral("yyyy-MM-dd"));
        if (date.isValid()) users.insert(line.left(first).toUpper(), date);
    }
    return users;
}

bool Ft8LotwUsers::isUser(const QString& call, int ageDays, const QDate& today) const
{
    const auto it = m_users.constFind(call.toUpper());
    return it != m_users.constEnd() && it->daysTo(today) <= ageDays;
}

QString Ft8LotwUsers::cachePath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppDataLocation))
        .filePath(QStringLiteral("lotw-user-activity.csv"));
}

bool Ft8LotwUsers::readCache()
{
    QFile f(cachePath());
    if (!f.open(QIODevice::ReadOnly)) return false;
    m_users = parseCsv(f.readAll());
    emit loaded(m_users.size());
    return !m_users.isEmpty();
}

void Ft8LotwUsers::load(const QString& url)
{
    const bool have = readCache();
    const QFileInfo info(cachePath());
    if (!have || info.lastModified().daysTo(QDateTime::currentDateTime()) >= kRefreshDays)
        fetchNow(url);
}

void Ft8LotwUsers::fetchNow(const QString& url)
{
    const QUrl u(url.trimmed());
    if (!u.isValid() || u.isEmpty()) {
        emit status(tr("The LoTW users URL is not valid."));
        return;
    }
    emit status(tr("Downloading the LoTW users list..."));
    m_download->get(u, kMaxCsvBytes, tr("The LoTW users file is too large."));
}

} // namespace AetherSDR

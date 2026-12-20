// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the Logbook of the World users list for
// the "LoTW User" highlight rule. WSJT-X's LotWUsers: a public CSV of
// "call,yyyy-MM-dd,hh:mm:ss" lines (the call's last upload), kept in a cache
// file and refreshed when it is older than a week or on demand. A call is a
// "LoTW User" when its last upload is within the age setting. Only ever reads
// the public file; nothing is sent.

#include <QByteArray>
#include <QDate>
#include <QHash>
#include <QObject>
#include <QString>

namespace AetherSDR {

class CappedDownload;

class Ft8LotwUsers : public QObject {
    Q_OBJECT
public:
    explicit Ft8LotwUsers(QObject* parent = nullptr);

    // Pure: call -> last upload date. A line without a comma or a valid date is skipped.
    static QHash<QString, QDate> parseCsv(const QByteArray& csv);

    // WSJT-X (LotWUsers::user): the last upload is `ageDays` or fewer days old.
    bool isUser(const QString& call, int ageDays, const QDate& today = QDate::currentDate()) const;

    void setUsers(const QHash<QString, QDate>& users) { m_users = users; }
    int count() const { return m_users.size(); }

    // The cache file, in the app's data location.
    static QString cachePath();
    // Reads the cache (if any), then downloads `url` when there is no cache or
    // it is older than a week.
    void load(const QString& url);
    // Downloads `url` now.
    void fetchNow(const QString& url);

signals:
    void status(const QString& text);   // for the Colors page's status line
    void loaded(int count);             // the list changed: rows should be coloured again

private:
    bool readCache();

    QHash<QString, QDate> m_users;
    CappedDownload* m_download{nullptr};
};

} // namespace AetherSDR

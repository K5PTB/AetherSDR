// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8AutomationArgs.h"

#include <QJsonArray>
#include <QRegularExpression>
#include <QStringList>
#include <QUrl>

namespace AetherSDR {
namespace Ft8AutomationArgs {

namespace {

QString unquote(QString s)
{
    s = s.trimmed();
    if (s.size() >= 2 && s.front() == QLatin1Char('"') && s.back() == QLatin1Char('"')) return s.mid(1, s.size() - 2);
    return s;
}

} // namespace

bool parseReplay(const QString& text, Replay* out, QString* error)
{
    QStringList words = text.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    Replay r;
    for (qsizetype i = words.size() - 1; i >= 0; --i)
        if (words[i] == QLatin1String("--all")) {
            r.all = true;
            words.removeAt(i);
        }
    r.path = unquote(words.join(QLatin1Char(' ')));
    if (r.path.isEmpty()) {
        if (error) *error = QStringLiteral("ft8 replay requires a .wav file or a folder");
        return false;
    }
    *out = r;
    return true;
}

bool parseInject(const QString& textIn, Inject* out, QString* error)
{
    auto fail = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    const QString text = textIn.trimmed();
    Inject r;
    QString rest;
    if (text.startsWith(QLatin1Char('"'))) {
        const qsizetype close = text.indexOf(QLatin1Char('"'), 1);
        if (close < 0) return fail(QStringLiteral("ft8 inject: the message has no closing quote"));
        r.message = text.mid(1, close - 1);
        rest = text.mid(close + 1);
    } else {
        // Unquoted: the message runs to the first option.
        const qsizetype opt = text.indexOf(QStringLiteral(" --"));
        r.message = opt < 0 ? text : text.left(opt);
        rest = opt < 0 ? QString() : text.mid(opt);
    }
    r.message = r.message.simplified();
    if (r.message.isEmpty()) return fail(QStringLiteral("ft8 inject requires a message"));
    const QStringList w = rest.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    for (qsizetype i = 0; i < w.size(); ++i) {
        const QString& opt = w[i];
        if (i + 1 >= w.size()) return fail(QStringLiteral("ft8 inject: %1 needs a value").arg(opt));
        const QString& val = w[++i];
        bool ok = false;
        if (opt == QLatin1String("--snr")) {
            r.snr = val.toInt(&ok);
            if (!ok || r.snr < -50 || r.snr > 49) return fail(QStringLiteral("ft8 inject: --snr is -50..49"));
        } else if (opt == QLatin1String("--dt")) {
            r.dt = val.toDouble(&ok);
            if (!ok || r.dt < -10.0 || r.dt > 10.0) return fail(QStringLiteral("ft8 inject: --dt is -10..10 s"));
        } else if (opt == QLatin1String("--hz")) {
            r.hz = val.toInt(&ok);
            if (!ok || r.hz < 0 || r.hz > 5000) return fail(QStringLiteral("ft8 inject: --hz is 0..5000"));
        } else if (opt == QLatin1String("--slot")) {
            if (val == QLatin1String("next")) r.nextSlot = true;
            else if (val == QLatin1String("this")) r.nextSlot = false;
            else return fail(QStringLiteral("ft8 inject: --slot is next or this"));
        } else {
            return fail(QStringLiteral("ft8 inject: unknown option %1").arg(opt));
        }
    }
    *out = r;
    return true;
}

namespace {

QJsonValue redacted(const QJsonValue& v, const QString& key)
{
    static const QRegularExpression secret(QStringLiteral("password|apikey|api_key|token|secret"),
                                           QRegularExpression::CaseInsensitiveOption);
    if (secret.match(key).hasMatch()) return QStringLiteral("(withheld)");
    if (v.isObject()) {
        QJsonObject o = v.toObject();
        for (auto it = o.begin(); it != o.end(); ++it) it.value() = redacted(it.value(), it.key());
        return o;
    }
    if (v.isArray()) {
        QJsonArray a = v.toArray();
        for (qsizetype i = 0; i < a.size(); ++i) a[i] = redacted(a[i], key);
        return a;
    }
    if (v.isString() && key.endsWith(QLatin1String("Url"), Qt::CaseInsensitive)) {
        QUrl u(v.toString());
        u.setUserInfo(QString());
        u.setQuery(QString());
        u.setFragment(QString());
        return u.toString();
    }
    return v;
}

} // namespace

QJsonObject redactSecrets(const QJsonObject& object) { return redacted(object, QString()).toObject(); }

QJsonObject configSnapshot(const Ft8ToolConfig& config, bool cloudlogKeySet, bool eqslPasswordSet)
{
    const QJsonObject doc = Ft8ToolConfig::toDocument({}, config);
    const QJsonObject set = doc.value(QStringLiteral("sets")).toObject()
                                .value(doc.value(QStringLiteral("active")).toString()).toObject();
    QJsonObject out = redactSecrets(set);
    out[QStringLiteral("secrets")] = QJsonObject{
        {QStringLiteral("cloudlogApiKey"), cloudlogKeySet ? QStringLiteral("set") : QStringLiteral("not set")},
        {QStringLiteral("eqslPassword"), eqslPasswordSet ? QStringLiteral("set") : QStringLiteral("not set")},
    };
    return out;
}

} // namespace Ft8AutomationArgs
} // namespace AetherSDR

#include "Ft8Highlighter.h"

#include "core/CtyDatParser.h"
#include "core/DxccWorkedStatus.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8Message.h"

#include <QSet>
#include <QStringList>

namespace AetherSDR {

namespace {

// WSJT-X's set_colours(): over the enabled rules among `types`, in priority
// order, the foreground is the first one set, the background likewise, and the
// first rule that applies is the result.
void compose(const QList<Ft8PocConfig::Highlight::Rule>& rules, const QSet<QString>& types, Ft8Highlight& out)
{
    for (int i = 0; i < rules.size(); ++i) {
        const auto& r = rules[i];
        if (!r.enabled || !types.contains(r.key)) continue;
        if (!out.matched) {
            out.matched = true;
            out.key = r.key;
            out.priority = i;
        }
        if (out.foreground.isEmpty()) out.foreground = r.foreground;
        if (out.background.isEmpty()) out.background = r.background;
    }
}

// A rule applied over what is already composed: its own colours replace, where set.
void overlay(const QList<Ft8PocConfig::Highlight::Rule>& rules, const QString& key, Ft8Highlight& out)
{
    for (int i = 0; i < rules.size(); ++i) {
        const auto& r = rules[i];
        if (!r.enabled || r.key != key) continue;
        out.matched = true;
        out.key = r.key;
        out.priority = i;
        if (!r.foreground.isEmpty()) out.foreground = r.foreground;
        if (!r.background.isEmpty()) out.background = r.background;
    }
}

} // namespace

Ft8Highlight Ft8Highlighter::classify(const QString& message, const Ft8PocConfig::Highlight& cfg,
                                      const Ft8HighlightContext& ctx)
{
    Ft8Highlight out;
    const QStringList words = message.toUpper().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const Ft8Message msg = Ft8Message::parse(message.toUpper());

    // Which messages get the worked-before, LoTW and CQ rules (displaytext.cpp:505-511).
    const bool cqLike = words.contains(QStringLiteral("CQ")) || words.contains(QStringLiteral("CQDX"))
                        || words.contains(QStringLiteral("QRZ"));
    const bool is73 = words.contains(QStringLiteral("73")) || words.contains(QStringLiteral("RR73"));
    if (cqLike || (cfg.also73 && is73)) {
        QSet<QString> types;
        const QString call = msg.from;
        const bool lotw = ctx.lotw && !call.isEmpty() && ctx.lotw->isUser(call, cfg.lotwDays, ctx.today);
        if (!ctx.workedBeforeRules) {
            // displayDXCCEntity off (displaytext.cpp:559-570): CQ, and LoTW for a CQer.
            types.insert(QStringLiteral("cq"));
            if (lotw && msg.cq) types.insert(QStringLiteral("lotw"));
            compose(cfg.rules, types, out);
        } else if (call.size() >= 3) {
            // appendWorkedB4 (displaytext.cpp:286-455).
            const QString mode = cfg.byMode ? ctx.modeGroup : QString();
            const DxccWorkedStatus* w = ctx.worked;
            const DxccEntity* e = ctx.cty ? ctx.cty->entityForCallsign(call) : nullptr;

            const bool callB4 = w && w->callWorked(call, QString(), mode);
            const bool callB4Band = w && w->callWorked(call, ctx.band, mode);
            // No grid in the message: nothing to be new about (displaytext.cpp:318-321).
            const bool gridB4 = msg.grid.isEmpty() || (w && w->gridWorked(msg.grid, QString(), mode, cfg.onlyFields));
            const bool gridB4Band =
                msg.grid.isEmpty() || (w && w->gridWorked(msg.grid, ctx.band, mode, cfg.onlyFields));
            // An unknown entity is never flagged (logbook.cpp:50-56).
            const bool known = e != nullptr;
            const auto b4 = [&](auto query) { return !known || (w && query(QString())); };
            const auto b4Band = [&](auto query) { return !known || (w && query(ctx.band)); };

            if (!b4([&](const QString& b) { return w->entityWorked(e->primaryPrefix, b, mode); }))
                types.insert(QStringLiteral("dxcc"));
            if (!b4Band([&](const QString& b) { return w->entityWorked(e->primaryPrefix, b, mode); }))
                types.insert(QStringLiteral("dxccBand"));
            if (!gridB4) types.insert(QStringLiteral("grid"));
            if (!gridB4Band) types.insert(QStringLiteral("gridBand"));
            if (!callB4) types.insert(QStringLiteral("call"));
            if (!callB4Band) types.insert(QStringLiteral("callBand"));
            if (!b4([&](const QString& b) { return w->continentWorked(e->continent, b, mode); }))
                types.insert(QStringLiteral("continent"));
            if (!b4Band([&](const QString& b) { return w->continentWorked(e->continent, b, mode); }))
                types.insert(QStringLiteral("continentBand"));
            if (!b4([&](const QString& b) { return w->cqZoneWorked(e->cqZone, b, mode); }))
                types.insert(QStringLiteral("cqZone"));
            if (!b4Band([&](const QString& b) { return w->cqZoneWorked(e->cqZone, b, mode); }))
                types.insert(QStringLiteral("cqZoneBand"));
            if (!b4([&](const QString& b) { return w->ituZoneWorked(e->ituZone, b, mode); }))
                types.insert(QStringLiteral("ituZone"));
            if (!b4Band([&](const QString& b) { return w->ituZoneWorked(e->ituZone, b, mode); }))
                types.insert(QStringLiteral("ituZoneBand"));
            if (lotw) types.insert(QStringLiteral("lotw"));
            types.insert(QStringLiteral("cq"));
            compose(cfg.rules, types, out);
        }
    }

    // My call (displaytext.cpp:620-648): a message to me is "My Call"; one that
    // only mentions me is "Transmitted message" (which, for a receive-only
    // tool, is not yet ever our own).
    if (!ctx.myCall.isEmpty() && !words.isEmpty()) {
        const QString mine = ctx.myCall.toUpper();
        const QString base = Ft8Message::baseCall(mine);
        bool mentioned = false;
        for (const QString& w : words) {
            const QString bare = Ft8Message::bareCall(w);
            if (bare == mine || (mine.contains(QLatin1Char('/')) && bare == base)) mentioned = true;
        }
        if (mentioned) overlay(cfg.rules, words.first().contains(mine) ? QStringLiteral("myCall") : QStringLiteral("tx"), out);
    }
    return out;
}

QString Ft8Highlighter::countryName(const QString& entity, bool includeWae)
{
    if (includeWae) return entity;
    static const QList<QPair<QString, QString>> map = {
        {QStringLiteral("Bear Island"), QStringLiteral("Svalbard")},
        {QStringLiteral("Shetland Islands"), QStringLiteral("Scotland")},
        {QStringLiteral("African Italy"), QStringLiteral("Italy")},
        {QStringLiteral("Sicily"), QStringLiteral("Italy")},
        {QStringLiteral("Vienna Intl Ctr"), QStringLiteral("Austria")},
        {QStringLiteral("European Turkey"), QStringLiteral("Turkey")},
    };
    for (const auto& m : map)
        if (entity == m.first) return m.second;
    return entity;
}

} // namespace AetherSDR

#pragma once
// FT8/FT4 tool: which panels of the window are shown, and where the RX/QSO pane is. The waterfall, RX/QSO and the
// controls are always there: with them alone a QSO can be made. Pure; the window (Ft8Window) does the placing.

#include <QJsonObject>
#include <QString>

namespace AetherSDR {

struct Ft8Panels {
    bool map = true;
    bool activity = true;       // Band activity
    bool qrz = true;            // the QRZ card
    bool txRows = false;        // Tx1 to Tx6: a normal QSO needs none of them
    bool rxBeside = false;      // RX/QSO beside the waterfall, the map in its place below; else the other way round

    bool operator==(const Ft8Panels&) const = default;

    // A value missing or of another type keeps its default.
    static Ft8Panels fromJson(const QJsonObject& o)
    {
        Ft8Panels p;
        p.map = o.value(QLatin1String("map")).toBool(p.map);
        p.activity = o.value(QLatin1String("bandActivity")).toBool(p.activity);
        p.qrz = o.value(QLatin1String("qrz")).toBool(p.qrz);
        p.txRows = o.value(QLatin1String("txRows")).toBool(p.txRows);
        p.rxBeside = o.value(QLatin1String("rxBeside")).toBool(p.rxBeside);
        return p;
    }
    QJsonObject toJson() const
    {
        return {{QStringLiteral("map"), map}, {QStringLiteral("bandActivity"), activity}, {QStringLiteral("qrz"), qrz},
                {QStringLiteral("txRows"), txRows}, {QStringLiteral("rxBeside"), rxBeside}};
    }
};

} // namespace AetherSDR

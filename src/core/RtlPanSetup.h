#pragma once

#include <QMap>
#include <QString>
#include <QVariantMap>

#include <algorithm>
#include <cmath>

namespace AetherSDR::rtl {

// An RTL-SDR that gives another radio's pan its spectrum: which dongle, and what it is
// connected to.
struct RtlPanSetup {
    enum class Tap {
        Antenna,                   // an antenna: it tunes where the radio tunes
        Coupler,                   // the radio's antenna line, through a directional coupler: likewise
        IfOutput,                  // the radio's IF: it stays there while the radio tunes
    };

    enum class Hf {
        Automatic,                 // by what the dongle says it is
        Direct,                    // sampled at its second input, past the tuner: a V3
        Tuner,                     // converted up to the tuner, by the driver: a V4
    };

    QString serial;                // a USB dongle, or
    QString host;                  // an rtl_tcp server
    quint16 port = 1234;
    quint32 rateHz = 1'000'000;
    int gainDb = 24;
    int ppm = 0;
    Hf hf = Hf::Automatic;         // below 24 MHz, where the tuner does not reach
    Tap tap = Tap::Antenna;
    // Coupler only: what it takes off on the way to the dongle, and the picture gets back.
    double couplerLossDb = 20.0;
    // IfOutput only. What arrives at ifHz is the dial frequency + the offset of the mode, in Hz
    // on the air. Inverted, a higher frequency on the air is a lower one in the IF; a radio can
    // be the other way round from some frequency up.
    double ifHz = 0.0;
    bool inverted = false;
    double flipAboveHz = 0.0;      // 0 = the same on every band
    double ifLevelDb = 0.0;        // added to the picture: the tap's own gain or loss, undone
    QMap<QString, int> ifOffsetHz;

    // Of the sample rate, each side of the middle; beyond it images fold in.
    static constexpr double kUsable = 0.45;

    bool operator==(const RtlPanSetup&) const = default;

    [[nodiscard]] bool valid() const
    {
        return serial.isEmpty() != host.isEmpty() && port != 0 && rateHz >= 225'001 && rateHz <= 3'000'000
            && std::abs(ppm) <= 1000 && std::abs(gainDb) <= 100
            && (tap != Tap::Coupler || (std::isfinite(couplerLossDb) && couplerLossDb >= 0.0 && couplerLossDb <= 80.0))
            && (tap != Tap::IfOutput || (std::isfinite(ifHz) && ifHz >= 100'000.0 && ifHz <= 1.7e9
                                         && std::isfinite(ifLevelDb) && std::abs(ifLevelDb) <= 80.0
                                         && std::isfinite(flipAboveHz) && flipAboveHz >= 0.0));
    }
    [[nodiscard]] bool invertedAt(double dialHz) const
    {
        return inverted != (flipAboveHz > 0.0 && dialHz >= flipAboveHz);
    }
    // A V4 and its Lite say so over USB. rtl_tcp passes on the tuner only: the R828D is the V4's,
    // the Lite has the one most dongles have.
    [[nodiscard]] bool samplesHfDirectly(const QString& manufacturer, const QString& product, bool tunerIsR828D) const
    {
        if (hf != Hf::Automatic) { return hf == Hf::Direct; }
        return !tunerIsR828D
            && !(manufacturer == QLatin1String("RTLSDRBlog") && product.startsWith(QLatin1String("Blog V4")));
    }
    // What the picture gets so that it shows the level at the radio's antenna.
    [[nodiscard]] double levelDb() const
    {
        return tap == Tap::Coupler ? couplerLossDb : tap == Tap::IfOutput ? ifLevelDb : 0.0;
    }
    [[nodiscard]] QVariantMap toMap() const
    {
        QVariantMap offsets;
        for (auto it = ifOffsetHz.cbegin(); it != ifOffsetHz.cend(); ++it) { offsets.insert(it.key(), it.value()); }
        return {{QStringLiteral("serial"), serial}, {QStringLiteral("host"), host}, {QStringLiteral("port"), port},
                {QStringLiteral("rateHz"), rateHz}, {QStringLiteral("gainDb"), gainDb}, {QStringLiteral("ppm"), ppm},
                {QStringLiteral("hf"), hf == Hf::Direct ? QStringLiteral("direct")
                                        : hf == Hf::Tuner ? QStringLiteral("tuner") : QStringLiteral("auto")},
                {QStringLiteral("tap"), tap == Tap::IfOutput ? QStringLiteral("if")
                                         : tap == Tap::Coupler ? QStringLiteral("coupler") : QStringLiteral("antenna")},
                {QStringLiteral("couplerLossDb"), couplerLossDb},
                {QStringLiteral("ifHz"), ifHz}, {QStringLiteral("inverted"), inverted},
                {QStringLiteral("flipAboveHz"), flipAboveHz},
                {QStringLiteral("ifLevelDb"), ifLevelDb},
                {QStringLiteral("ifOffsetHz"), offsets}};
    }
    static RtlPanSetup fromMap(const QVariantMap& m)
    {
        RtlPanSetup s;
        s.serial = m.value(QStringLiteral("serial")).toString().trimmed();
        s.host = m.value(QStringLiteral("host")).toString().trimmed();
        s.port = static_cast<quint16>(std::clamp(m.value(QStringLiteral("port"), 1234).toInt(), 0, 65535));
        s.rateHz = m.value(QStringLiteral("rateHz"), s.rateHz).toUInt();
        s.gainDb = m.value(QStringLiteral("gainDb"), s.gainDb).toInt();
        s.ppm = m.value(QStringLiteral("ppm")).toInt();
        const QString hf = m.value(QStringLiteral("hf")).toString();
        s.hf = hf == QLatin1String("direct") ? Hf::Direct : hf == QLatin1String("tuner") ? Hf::Tuner : Hf::Automatic;
        const QString tap = m.value(QStringLiteral("tap")).toString();
        s.tap = tap == QLatin1String("if") ? Tap::IfOutput : tap == QLatin1String("coupler") ? Tap::Coupler : Tap::Antenna;
        s.couplerLossDb = m.value(QStringLiteral("couplerLossDb"), s.couplerLossDb).toDouble();
        s.ifHz = m.value(QStringLiteral("ifHz")).toDouble();
        s.inverted = m.value(QStringLiteral("inverted")).toBool();
        s.flipAboveHz = m.value(QStringLiteral("flipAboveHz")).toDouble();
        s.ifLevelDb = m.value(QStringLiteral("ifLevelDb")).toDouble();
        const QVariantMap offsets = m.value(QStringLiteral("ifOffsetHz")).toMap();
        for (auto it = offsets.cbegin(); it != offsets.cend(); ++it) { s.ifOffsetHz.insert(it.key(), it.value().toInt()); }
        return s;
    }
};

}  // namespace AetherSDR::rtl

#pragma once

#include "core/RtlPanSetup.h"

#include <QString>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <optional>

namespace AetherSDR::rtl {

// Where the radio is, and what part of the band its pan shows.
struct RtlPanView {
    double dialHz = 0.0;
    double centerHz = 0.0;
    double widthHz = 0.0;
    QString mode;
};

// The arithmetic between the air and the dongle, for every tap. Pure.
struct RtlPanGeometry {
    static constexpr double kUsable = RtlPanSetup::kUsable;
    static constexpr double kDcGuardHz = 5000.0;       // the dongle's own carrier, at its centre
    static constexpr double kLowestHz = 24'000.0;
    static constexpr double kHighestHz = 1.766e9;

    // Data modes sit in the radio's IF as the voice mode they are made of.
    static QString offsetKey(const QString& mode)
    {
        if (mode == QLatin1String("DIGU")) { return QStringLiteral("USB"); }
        if (mode == QLatin1String("DIGL")) { return QStringLiteral("LSB"); }
        if (mode == QLatin1String("SAM") || mode == QLatin1String("DSB") || mode == QLatin1String("FM")
            || mode == QLatin1String("NFM") || mode == QLatin1String("WFM")) { return QStringLiteral("AM"); }
        return mode;
    }
    // The frequency on the air that arrives in the middle of the IF.
    static double atIf(const RtlPanSetup& s, const RtlPanView& v)
    {
        return v.dialHz + s.ifOffsetHz.value(offsetKey(v.mode));
    }
    static double toDongle(const RtlPanSetup& s, const RtlPanView& v, double airHz)
    {
        if (s.tap != RtlPanSetup::Tap::IfOutput) { return airHz; }
        return s.ifHz + (s.invertedAt(v.dialHz) ? -1.0 : 1.0) * (airHz - atIf(s, v));
    }
    static double toAir(const RtlPanSetup& s, const RtlPanView& v, double dongleHz)
    {
        if (s.tap != RtlPanSetup::Tap::IfOutput) { return dongleHz; }
        return atIf(s, v) + (s.invertedAt(v.dialHz) ? -1.0 : 1.0) * (dongleHz - s.ifHz);
    }

    // Where to tune the dongle for this view. `currentHz` is kept while it still serves:
    // every change interrupts the picture. Beside the view if that fits, so that the
    // dongle's own carrier is not on screen.
    static std::optional<std::uint32_t> tune(const RtlPanSetup& s, const RtlPanView& v,
                                             std::optional<std::uint32_t> currentHz)
    {
        if (!(v.widthHz > 0.0) || !(v.centerHz > 0.0)) { return {}; }
        const double middle = toDongle(s, v, v.centerHz);
        const double half = v.widthHz / 2.0;
        const double usable = kUsable * s.rateHz;
        const double spare = usable - half;
        const bool canAvoid = spare >= half + kDcGuardHz;
        if (currentHz) {
            const double off = std::abs(*currentHz - middle);
            if (canAvoid ? (off <= spare && off >= half + kDcGuardHz) : off <= std::max(spare, kDcGuardHz)) {
                return currentHz;
            }
        }
        // Half way between "just beside it" and "at the edge": room to tune either way.
        const double off = canAvoid ? (half + kDcGuardHz + spare) / 2.0 : 0.0;
        double center = middle + off;
        if (center < kLowestHz) { center = kLowestHz; }
        if (!(center <= kHighestHz)) { return {}; }
        return static_cast<std::uint32_t>(std::llround(center));
    }
};

}  // namespace AetherSDR::rtl

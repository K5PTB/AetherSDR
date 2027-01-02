#pragma once

#include <QString>

#include <array>
#include <optional>

namespace AetherSDR::rtl {

// What is published about the first IF of radios that can be tapped, to fill in the settings
// with. Only what the maker's manual says or two sources that do not copy each other; what
// rests on one is said so. `tested` is with AetherSDR, on that radio: none yet.
struct RtlIfOutput {
    const char* model;             // as knownIfOutput() compares it: capitals and digits
    double ifHz;
    bool jack;                     // on the back of the radio; else the radio has to be opened
    bool inverted;
    double flipAboveHz;            // from this dial frequency up it is the other way round; 0 = never
    int sidebandOffsetHz;          // the IF lies this far above the dial in USB, and below it in LSB
    bool tested;
};

inline constexpr std::array<RtlIfOutput, 6> kRtlIfOutputs{{
    // KV5R (124.487) and G6GEI (124.487, inverted), both with the radio. No offsets published.
    {"IC7100", 124'487'000.0, false, true, 0.0, 0, false},
    // IF OUT of the KXV3 option, "approximately" (owner's manual). Upright on HF and the other way
    // on 6 m: N1MM's manual. 1500 Hz: Radio_Head_control, used on a K3 with an RTL-SDR V3.
    {"K3", 8'215'000.0, true, false, 48.0e6, 1500, false},
    {"K3S", 8'215'000.0, true, false, 48.0e6, 1500, false},
    // Noble Radio's NR-PAN3K manual: 9 MHz, mirrored. 1500 Hz: owners' reports only.
    {"FTDX3000", 9'000'000.0, true, true, 0.0, 1500, false},
    {"FTDX5000", 9'000'000.0, true, true, 0.0, 1500, false},     // menu 109 turns the output on
    // IF OUT 1, for the SM-230 (owner's manual). Inverted: one owner's report.
    {"TS850", 8'830'000.0, true, true, 0.0, 0, false},
}};

inline std::optional<RtlIfOutput> knownIfOutput(const QString& radioModel)
{
    QString model;
    for (const QChar c : radioModel.toUpper()) {
        if (c.isLetterOrNumber()) { model += c; }
    }
    for (const RtlIfOutput& known : kRtlIfOutputs) {
        if (model == QLatin1String(known.model)) { return known; }
    }
    return std::nullopt;
}

}  // namespace AetherSDR::rtl

#pragma once

#include <QString>

#include <array>
#include <optional>

namespace AetherSDR::rtl {

// The IF frequency of radios whose first IF can be tapped, to fill in the settings with. Only
// what the maker's manual says, or two sources that do not copy each other. Whether the IF is
// reversed and where each mode lies in it is rarely published: that is measured on the radio.
struct RtlIfOutput {
    const char* model;             // as knownIfOutput() compares it: capitals and digits
    double ifHz;
    bool jack;                     // on the back of the radio; else the radio has to be opened
    bool tested;                   // with AetherSDR, on that radio
};

inline constexpr std::array<RtlIfOutput, 5> kRtlIfOutputs{{
    {"IC7100", 124'487'000.0, false, false},   // KV5R's RTL-SDR panadapter; wfview forum, topic 465
    {"K3", 8'215'000.0, true, false},          // owner's manual: IF OUT of the KXV3 option, "approximately"
    {"K3S", 8'215'000.0, true, false},         // as the K3
    {"FTDX3000", 9'000'000.0, true, false},    // Noble Radio NR-PAN3K manual; Win4YaesuSuite manual
    {"FTDX5000", 9'000'000.0, true, false},    // the same; menu 109 turns it on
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

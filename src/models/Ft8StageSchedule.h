#pragma once
// FT8 PoC (local branch poc/ft8-jt9): when jt9 is asked to decode within a 15 s
// slot, and what changes per stage, for WSJT-X 3.0.2's standard and
// multithreaded ("ft8md") FT8 decoders. Pure: no Qt objects, no state.
//
// WSJT-X counts 0.288 s steps (hsym) from the slot start and calls jt9 at
// chosen steps (widgets/mainwindow.cpp ~2200-2225, 2377-2382, 2470-2490):
//
//   standard decoder     41, 47, 50            (11.8, 13.5, 14.4 s)
//   multithreaded, by "Decoder start":
//     0 2-Stage          41 standard, 49 MT
//     1 3-Stage          41 standard, 46 standard (Normal depth), 50 MT
//     2 Early            48 MT only
//     3 Normal (default) 49 MT only
//     4 Late             50 MT only
//
// With the multithreaded decoder on, every stage carries its parameter block
// (mainwindow.cpp ~5505-5570); the early standard stages run with lmultift8
// false and two decoding cycles. The multithreaded decoder needs jt9 3.0.2 or
// later: 3.0.0 leaves npts1 unset in its live path (lib/jt9a.f90).

#include "Ft8Jt9DecData.h"

#include <QRegularExpression>
#include <QString>

#include <vector>

namespace AetherSDR {

using Ft8DecParams = decltype(dec_data_t::params);

// The Decoder page's "Multithreaded FT8 decoder" group, WSJT-X's defaults
// (mainwindow.cpp:1907-1955).
struct Ft8MultithreadSettings {
    bool enabled = false;          // "Use multithreaded FT8 decoder"
    int threads = 0;               // 0 = Auto, else 1..12
    int cycles = 3;                // decoding cycles 1..3
    int sensitivity = 3;           // 1 Minimum, 2 Use low thresholds, 3 Use subpass
    int decoderStart = 3;          // 0 2-Stage, 1 3-Stage, 2 Early, 3 Normal, 4 Late
    int rxFreqSensitivity = 3;     // 1 Low, 2 Medium, 3 High
    bool wideDxSearch = true;      // "Wideband DX Call search"
    bool hideDupes = true;         // "Hide FT8 dupe messages"
    bool operator==(const Ft8MultithreadSettings&) const = default;
};

struct Ft8Stage {
    int hsym = 50;                 // 0.288 s steps into the slot
    bool multithreaded = false;    // lmultift8 for this stage
    int depthOverride = 0;         // 0: the configured depth; else this ndepth
    int cycles = 0;                // nft8cycles (multithreaded block only)
    bool operator==(const Ft8Stage&) const = default;
};

inline std::vector<Ft8Stage> ft8StageSchedule(const Ft8MultithreadSettings& mt)
{
    if (!mt.enabled) return {{41, false, 0, 0}, {47, false, 0, 0}, {50, false, 0, 0}};
    const int cycles = mt.cycles < 1 || mt.cycles > 3 ? 3 : mt.cycles;
    switch (mt.decoderStart) {
    case 0: return {{41, false, 0, 2}, {49, true, 0, cycles}};
    case 1: return {{41, false, 0, 2}, {46, false, 2, 2}, {50, true, 0, cycles}};
    case 2: return {{48, true, 0, cycles}};
    case 4: return {{50, true, 0, cycles}};
    default: return {{49, true, 0, cycles}};   // 3 Normal, and anything unknown
    }
}

// The AP decoding width: 50 Hz for the standard decoder; with the
// multithreaded one it depends on the band (mainwindow.cpp:5511-5513).
inline int ft8ApWidthHz(bool multithreaded, double dialMhz)
{
    if (!multithreaded) return 50;
    if (dialMhz < 30.0) return 5;
    if (dialMhz < 100.0) return 15;
    return 50;
}

// WSJT-X's MainWindow::stdCall (mainwindow.cpp:9541).
inline bool ft8StandardCall(const QString& call)
{
    static const QRegularExpression re(
        QStringLiteral(R"(^\s*([A-Z]{0,2}|[A-Z][0-9]|[0-9][A-Z])([0-9][A-Z]{0,3})(/R|/P)?\s*$)"),
        QRegularExpression::CaseInsensitiveOption);
    return re.match(call).hasMatch();
}

// The multithreaded parameter block, for every stage while the multithreaded
// decoder is on (mainwindow.cpp:5505-5570). Receive only: nothing was sent, so
// ltxing, lapmyc and nlasttx are 0 and there is no DX call. ndepth and nfqso
// are the caller's; this sets the stage's depth override when it has one.
inline void ft8FillMultithreadParams(Ft8DecParams& pr, const Ft8MultithreadSettings& mt,
                                     const Ft8Stage& stage, double dialMhz,
                                     const QString& myCall, bool bandChanged)
{
    pr.nstophint = false;              // do not truncate the decode
    pr.napwid = ft8ApWidthHz(true, dialMhz);
    pr.nmt = mt.threads;
    pr.ncandthin = 100;
    pr.ndtcenter = 0;
    pr.nft8cycles = stage.cycles;
    pr.nft8rxfsens = mt.rxFreqSensitivity;
    pr.nft4depth = 3;
    pr.lft8lowth = mt.sensitivity != 1;
    pr.lft8subpass = mt.sensitivity == 3;
    pr.ltxing = false;
    pr.lhideft8dupes = mt.hideDupes;
    pr.lhound = false;
    pr.lcommonft8b = true;
    pr.lmycallstd = ft8StandardCall(myCall);
    pr.lhiscallstd = false;
    pr.lapmyc = false;
    pr.lmodechanged = false;
    pr.lbandchanged = bandChanged;
    pr.lmultinst = false;
    pr.lskiptx1 = false;
    pr.nlasttx = 0;
    pr.ndecoderstart = mt.decoderStart;
    pr.nsecbandchanged = 0;
    pr.nhint = true;
    pr.ndelay = 0;
    pr.ntrials10 = 0;
    pr.ntrialsrxf10 = 0;
    pr.nprepass = 4;
    pr.naggressive = 1;
    pr.nharmonicsdepth = 0;
    pr.ntopfreq65 = 3000;
    pr.nsdecatt = 1;
    pr.fmaskact = true;
    pr.ntol = 50;
    pr.ntrperiod = 15;
    pr.lwidedxcsearch = mt.wideDxSearch;
    pr.lenabledxcsearch = false;       // only with a DX call
    pr.lmultift8 = stage.multithreaded;
    if (stage.depthOverride > 0) pr.ndepth = stage.depthOverride;
}

} // namespace AetherSDR

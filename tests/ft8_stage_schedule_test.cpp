// FT8/FT4 tool: the decode stage schedule and the multithreaded parameter block
// (Ft8StageSchedule.h) against WSJT-X 3.0.2's mainwindow.cpp.
#include "models/Ft8StageSchedule.h"

#include <cstdio>
#include <cstring>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}
Ft8MultithreadSettings mt(int start)
{
    Ft8MultithreadSettings s;
    s.enabled = true;
    s.decoderStart = start;
    return s;
}
} // namespace

int main()
{
    using V = std::vector<Ft8Stage>;
    check(ft8StageSchedule({}) == V{{41, false, 0, 0}, {47, false, 0, 0}, {50, false, 0, 0}},
          "standard decoder: 41, 47, 50");
    check(ft8StageSchedule(mt(0)) == V{{41, false, 0, 2}, {49, true, 0, 3}},
          "2-Stage: 41 standard (2 cycles), 49 multithreaded");
    check(ft8StageSchedule(mt(1)) == V{{41, false, 0, 2}, {46, false, 2, 2}, {50, true, 0, 3}},
          "3-Stage: 41 and 46 standard (46 at Normal depth), 50 multithreaded");
    check(ft8StageSchedule(mt(2)) == V{{48, true, 0, 3}}, "Early: 48 only");
    check(ft8StageSchedule(mt(3)) == V{{49, true, 0, 3}}, "Normal (WSJT-X's default): 49 only");
    check(ft8StageSchedule(mt(4)) == V{{50, true, 0, 3}}, "Late: 50 only");
    Ft8MultithreadSettings two = mt(3);
    two.cycles = 2;
    check(ft8StageSchedule(two).front().cycles == 2, "the cycles setting reaches the multithreaded stage");

    // FT4: one stage, hsym 21 (6.05 s), the standard decoder, whatever the multithreaded settings say.
    check(ft8StageSchedule(Ft8Mode::Ft4, {}) == V{{21, false, 0, 0}}, "FT4: one stage, 21");
    check(ft8StageSchedule(Ft8Mode::Ft4, mt(0)) == V{{21, false, 0, 0}}
              && ft8StageSchedule(Ft8Mode::Ft4, mt(4)) == V{{21, false, 0, 0}},
          "FT4 ignores the multithreaded settings");
    check(ft8StageSchedule(Ft8Mode::Ft8, mt(2)) == ft8StageSchedule(mt(2))
              && ft8StageSchedule(Ft8Mode::Ft8, {}) == ft8StageSchedule({}),
          "FT8 with a mode argument is the unchanged schedule");
    check(std::abs(21 * Ft8ModeInfo::kHsymSamples / double(Ft8ModeInfo::kSampleRate) - 6.048) < 1e-9,
          "stage 21 is 6.05 s into the slot");

    check(ft8ApWidthHz(false, 14.074) == 50, "standard: AP width 50 Hz");
    check(ft8ApWidthHz(true, 14.074) == 5 && ft8ApWidthHz(true, 50.313) == 15 && ft8ApWidthHz(true, 144.174) == 50,
          "multithreaded: AP width 5 / 15 / 50 Hz by band");

    check(ft8StandardCall("K5PTB") && ft8StandardCall("W1AW/P") && ft8StandardCall("G4ABC"),
          "standard calls");
    check(!ft8StandardCall("W1/K5PTB") && !ft8StandardCall("K5PTB/QRP") && !ft8StandardCall(""),
          "compound and non-standard calls");

    Ft8DecParams pr;
    std::memset(&pr, 0, sizeof pr);
    pr.ndepth = 3;
    Ft8MultithreadSettings s = mt(1);
    s.sensitivity = 1;
    s.threads = 4;
    s.hideDupes = false;
    ft8FillMultithreadParams(pr, s, ft8StageSchedule(s)[1], 14.074, "K5PTB", false);
    check(pr.ndepth == 2 && !pr.lmultift8 && pr.nft8cycles == 2, "3-Stage's 46: Normal depth, standard, 2 cycles");
    check(pr.napwid == 5 && pr.nmt == 4 && pr.ncandthin == 100 && pr.ntol == 50 && pr.nprepass == 4
              && pr.naggressive == 1 && pr.nsdecatt == 1 && pr.fmaskact && pr.ntopfreq65 == 3000 && !pr.nstophint,
          "the fixed multithreaded values");
    check(!pr.lft8lowth && !pr.lft8subpass, "sensitivity Minimum: no low thresholds, no subpass");
    check(!pr.lhideft8dupes && pr.lmycallstd && pr.ndecoderstart == 1, "settings and my call pass through");
    check(!pr.ltxing && !pr.lapmyc && pr.nlasttx == 0, "no transmit state, as WSJT-X");
    pr.ndepth = 3;
    ft8FillMultithreadParams(pr, mt(1), ft8StageSchedule(mt(1))[2], 14.074, "K5PTB", false);
    check(pr.ndepth == 3 && pr.lmultift8 && pr.nft8cycles == 3 && pr.lft8lowth && pr.lft8subpass,
          "3-Stage's 50: the configured depth, multithreaded, subpass by default");

    // The QSO, for the AP passes (mainwindow.cpp:5380-5388, 5416-5418, 5533, 5581-5592).
    const auto field = [](const auto& f) { return QByteArray(f, sizeof f); };
    const qint64 now = 1'798'000'000'000;
    Ft8QsoState q;
    ft8FillQsoParams(pr, q, now, false);
    check(pr.lapcqonly && pr.nQSOProgress == 0 && pr.nftx == 1500 && !pr.lhiscallstd && !pr.lenabledxcsearch
              && field(pr.hiscall) == QByteArray(12, ' ') && field(pr.hisbcall) == QByteArray(12, ' ')
              && field(pr.hisgrid) == QByteArray(6, ' '), "receive only: AP for CQ, no DX call");
    q = {QStringLiteral("w1abc/p"), QStringLiteral("FN42"), 3, 1234, now - 15'000, false};
    ft8FillQsoParams(pr, q, now, false);
    check(!pr.lapcqonly && pr.nQSOProgress == 3 && pr.nftx == 1234 && pr.lhiscallstd && !pr.lenabledxcsearch
              && field(pr.hiscall) == "W1ABC/P     " && field(pr.hisbcall) == "W1ABC       "
              && field(pr.hisgrid) == "FN42  ", "in a QSO: the DX call, its state and AP for it");
    q.searchBand = true;
    q.lastTxMs = now - 300'999;
    ft8FillQsoParams(pr, q, now, false);
    check(!pr.lapcqonly && pr.lenabledxcsearch, "300 s after the last over: still AP for us");
    q.lastTxMs = now - 301'000;
    ft8FillQsoParams(pr, q, now, false);
    check(pr.lapcqonly && pr.lenabledxcsearch, "later: only for CQ");
    ft8FillQsoParams(pr, q, now, true);
    check(!pr.lapcqonly && pr.nQSOProgress == 0 && pr.nftx == 1500 && !pr.lenabledxcsearch
              && field(pr.hiscall) == QByteArray(12, ' '), "a replay knows of no QSO");
    q.dxCall = QStringLiteral("W1");
    ft8FillQsoParams(pr, q, now, false);
    check(!pr.lenabledxcsearch && field(pr.hisbcall) == QByteArray(12, ' '), "two letters are no call yet");
    q.dxCall.clear();
    ft8FillQsoParams(pr, q, now, false);
    check(field(pr.hiscall) == QByteArray(12, ' ') && !pr.lhiscallstd && !pr.lenabledxcsearch, "a cleared DX call is gone");

    std::printf(failures ? "ft8_stage_schedule_test: %d FAILED\n" : "ft8_stage_schedule_test: ok\n", failures);
    return failures ? 1 : 0;
}

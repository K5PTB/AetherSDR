// FT8 PoC: what differs between FT8 and FT4 (Ft8Mode.h) against WSJT-X 3.0.2: the slot maths on
// times with half seconds, the constants jt9 is given, and jt9's decode line with its '~' (FT8) or
// '+' (FT4) mode column.
#include "models/Ft8Mode.h"

#include <cstdio>

using namespace AetherSDR;
using namespace AetherSDR::Ft8ModeInfo;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

qint64 utcMs(int h, int mi, int s, int ms = 0)
{
    return QDateTime(QDate(2026, 12, 10), QTime(h, mi, s, ms), QTimeZone::utc()).toMSecsSinceEpoch();
}

void slotMaths()
{
    check(slotMs(Ft8Mode::Ft8) == 15000 && slotMs(Ft8Mode::Ft4) == 7500, "slot lengths 15 s and 7.5 s");
    check(slotSamples(Ft8Mode::Ft8) == 180000 && slotSamples(Ft8Mode::Ft4) == 90000, "slot samples");
    check(saveSamples(Ft8Mode::Ft8) == 180000 && saveSamples(Ft8Mode::Ft4) == 21 * 3456, "saved samples: FT4 21 * 3456");
    check(lateStartMs(Ft8Mode::Ft8) == 1000 && lateStartMs(Ft8Mode::Ft4) == 500, "late-start guard scales with the slot");

    // FT4 slots start at :00, :07.5, :15, :22.5 ... and nutc truncates the seconds.
    const qint64 t0 = utcMs(15, 0, 0);
    check(slotStart(t0, Ft8Mode::Ft4) == t0 && nutc(slotStart(t0, Ft8Mode::Ft4)) == 150000, "FT4 :00");
    check(slotStart(t0 + 7499, Ft8Mode::Ft4) == t0 && slotIndex(t0 + 7499, Ft8Mode::Ft4) == slotIndex(t0, Ft8Mode::Ft4),
          "FT4: 7.499 s is still the :00 slot");
    check(slotStart(t0 + 7500, Ft8Mode::Ft4) == t0 + 7500 && slotIndex(t0 + 7500, Ft8Mode::Ft4) == slotIndex(t0, Ft8Mode::Ft4) + 1,
          "FT4: :07.5 starts the next slot");
    check(nutc(slotStart(t0 + 7500, Ft8Mode::Ft4)) == 150007, "FT4: the :07.5 slot's nutc is 150007");
    check(nutc(slotStart(t0 + 14999, Ft8Mode::Ft4)) == 150007, "FT4: 14.999 s is still nutc 150007");
    check(nutc(slotStart(t0 + 15000, Ft8Mode::Ft4)) == 150015, "FT4: :15 is nutc 150015");
    check(nutc(slotStart(t0 + 22500, Ft8Mode::Ft4)) == 150022, "FT4: :22.5 is nutc 150022");
    check(nutc(slotStart(utcMs(15, 0, 59, 999), Ft8Mode::Ft4)) == 150052, "FT4: :59.999 is the :52.5 slot, nutc 150052");
    check(nutc(slotStart(utcMs(15, 1, 0), Ft8Mode::Ft4)) == 150100, "FT4: the minute rolls over");

    check(slotStart(t0 + 7500, Ft8Mode::Ft8) == t0 && slotStart(t0 + 15000, Ft8Mode::Ft8) == t0 + 15000,
          "FT8: :07.5 is still the :00 slot, :15 the next");
    check(nutc(slotStart(utcMs(15, 25, 29, 999), Ft8Mode::Ft8)) == 152515, "FT8: :29.999 is nutc 152515");
    check(slotIndex(t0, Ft8Mode::Ft4) == slotIndex(t0, Ft8Mode::Ft8) * 2, "FT4 slot indexes run twice as fast");
}

void constants()
{
    check(nsps(Ft8Mode::Ft8) == 1920 && nsps(Ft8Mode::Ft4) == 6912, "nsps 1920 / 6912");
    check(21 * nsps(Ft8Mode::Ft4) / 16 == 9072, "FT4's npts8 at stage 21");
    check(jt9Mode(Ft8Mode::Ft8) == 8 && jt9Mode(Ft8Mode::Ft4) == 5, "jt9 nmode 8 / 5");
    check(trPeriod(Ft8Mode::Ft8) == 15 && trPeriod(Ft8Mode::Ft4) == 7, "ntrperiod 15 / 7 (7.5 as an int)");
    check(lineMark(Ft8Mode::Ft8) == '~' && lineMark(Ft8Mode::Ft4) == '+', "line marks");
    check(signalStartMs(Ft8Mode::Ft4) == 500 && signalEndMs(Ft8Mode::Ft4) == 5500 && signalEndMs(Ft8Mode::Ft8) == 13100,
          "label bands: FT8 0.5-13.1 s, FT4 0.5-5.5 s");
    check(signalHz(Ft8Mode::Ft8) == 50 && signalHz(Ft8Mode::Ft4) == 83, "signal widths 50 / 83 Hz");
    check(bracketHz(Ft8Mode::Ft8) == 43.75 && bracketHz(Ft8Mode::Ft4) == 62.5,
          "the Rx bracket is WSJT-X's: 43.75 / 62.5 Hz (plotter.cpp:510-512)");
    check(fromName(QStringLiteral("FT4")) == Ft8Mode::Ft4 && fromName(QStringLiteral("FT8")) == Ft8Mode::Ft8
              && fromName(QStringLiteral("junk")) == Ft8Mode::Ft8 && fromName(QString()) == Ft8Mode::Ft8,
          "names: FT4 is FT4, everything else FT8");
    check(name(Ft8Mode::Ft4) == QLatin1String("FT4") && name(Ft8Mode::Ft8) == QLatin1String("FT8"), "mode names");
}

void lines()
{
    Line l;
    check(parseLine(QStringLiteral("152500  -4  0.0  779 ~  WT1W WA8KQF EM79            a1"), &l)
              && l.snr == -4 && l.dt == 0.0 && l.hz == 779 && l.mark == '~'
              && l.message == QLatin1String("WT1W WA8KQF EM79") && l.ap == QLatin1String("a1"),
          "an FT8 '~' line with an AP tag");
    check(parseLine(QStringLiteral("150007 -10  0.2 1234 +  CQ K1ABC FN42"), &l)
              && l.snr == -10 && l.dt == 0.2 && l.hz == 1234 && l.mark == '+'
              && l.message == QLatin1String("CQ K1ABC FN42") && l.ap.isEmpty(),
          "an FT4 '+' line");
    check(parseLine(QStringLiteral("150015   3 -0.1  512 +  W1AW K1ABC RR73"), &l)
              && l.snr == 3 && l.dt == -0.1 && l.message == QLatin1String("W1AW K1ABC RR73"),
          "an FT4 line with a positive SNR and a negative DT");
    check(!parseLine(QStringLiteral("150007 -10  0.2 1234 *  CQ K1ABC FN42"), &l), "another mode mark is not a decode");
    check(!parseLine(QStringLiteral("<DecodeFinished>   0   0        0"), &l), "<DecodeFinished> is not a decode");
}

} // namespace

int main()
{
    slotMaths();
    constants();
    lines();
    std::printf(failures ? "ft8_mode_test: %d FAILED\n" : "ft8_mode_test: ok\n", failures);
    return failures ? 1 : 0;
}

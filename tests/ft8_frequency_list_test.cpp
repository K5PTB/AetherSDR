#include "models/Ft8FrequencyList.h"
#include "models/Ft8ToolConfig.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QTimeZone>

#include <cstdio>

// The FT8 tool's working-frequencies list (Ft8FrequencyList), pure: the seeding
// from WSJT-X v3.0.2's default list (row count and known rows with every
// field), the region / mode / date filters, the band selector's order, the label
// text, and finding the entry a dial frequency is on.

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* name)
{
    if (ok) {
        std::printf("[PASS] %s\n", name);
    } else {
        std::printf("[FAIL] %s\n", name);
        ++failures;
    }
}

const Ft8FrequencyItem* find(const QList<Ft8FrequencyItem>& list, qint64 hz, const char* mode)
{
    for (const Ft8FrequencyItem& i : list)
        if (i.hz == hz && i.mode == QLatin1String(mode)) return &i;
    return nullptr;
}

QStringList labels(const QList<Ft8FrequencyItem>& list)
{
    QStringList out;
    for (const Ft8FrequencyItem& i : list) out.append(Ft8FrequencyList::label(i));
    return out;
}

const QDateTime kNow(QDate(2026, 12, 9), QTime(12, 0), QTimeZone::utc());

void testSeeding()
{
    const auto& d = Ft8FrequencyList::defaults();
    // 168 rows in models/FrequencyList.cpp default_frequency_list (the 28 above 1296 MHz were missing until 2026-12-11).
    check(d.size() == 168, "seeded with all 168 rows of WSJT-X's default list");
    int ft8 = 0, ft4 = 0, preferredFt8 = 0;
    for (const Ft8FrequencyItem& i : d) {
        if (i.mode == QLatin1String("FT8")) { ++ft8; preferredFt8 += i.preferred; }
        if (i.mode == QLatin1String("FT4")) ++ft4;
    }
    check(ft8 == 25 && preferredFt8 == 16, "25 FT8 rows, 16 of them preferred");
    check(ft4 > 0, "the FT4 rows are kept");
    const Ft8FrequencyItem* a = find(d, 14074000, "FT8");
    check(a && a->preferred && a->region == 0 && a->description.isEmpty() && !a->start.isValid() && !a->end.isValid(),
          "14.074 FT8: preferred, all regions, no description, no dates");
    const Ft8FrequencyItem* b = find(d, 14090000, "FT8");
    check(b && !b->preferred, "14.090 FT8 (DXpedition) is not preferred");
    const Ft8FrequencyItem* r1 = find(d, 70154000, "FT8");
    const Ft8FrequencyItem* r2 = find(d, 222174000, "FT8");
    check(r1 && r1->region == 1 && r1->preferred && r2 && r2->region == 2 && r2->preferred,
          "70.154 is Region 1 and 222.174 is Region 2");
    const Ft8FrequencyItem* eme = find(d, 144116000, "Q65");
    check(eme && eme->description == QLatin1String("EME") && !eme->preferred, "a Q65 EME row keeps its description");
    const Ft8FrequencyItem* cal = find(d, 198000, "FreqCal");
    check(cal && cal->region == 1, "198 kHz FreqCal is Region 1");
    // The defaults survive normalize() unchanged, so "equal to the defaults" means "not edited".
    Ft8ToolConfig c;
    c.normalize();
    check(c.frequencies.list == d, "normalize() keeps the default list as it is");
}

void testRegionFilter()
{
    const auto& d = Ft8FrequencyList::defaults();
    const auto has = [](const QList<Ft8FrequencyItem>& l, qint64 hz) { return find(l, hz, "FT8") != nullptr; };
    const auto all = Ft8FrequencyList::selectable(d, 0, "FT8", kNow);
    const auto r1 = Ft8FrequencyList::selectable(d, 1, "FT8", kNow);
    const auto r2 = Ft8FrequencyList::selectable(d, 2, "FT8", kNow);
    const auto r3 = Ft8FrequencyList::selectable(d, 3, "FT8", kNow);
    check(all.size() == 27 && has(all, 70154000) && has(all, 222174000),
          "region All: every FT8 row, both regional ones too");
    check(r1.size() == 26 && has(r1, 70154000) && !has(r1, 222174000) && has(r1, 14074000),
          "Region 1: its own row and the all-region rows, not Region 2's");
    check(r2.size() == 26 && !has(r2, 70154000) && has(r2, 222174000), "Region 2: its own row, not Region 1's");
    check(r3.size() == 25 && !has(r3, 70154000) && !has(r3, 222174000), "Region 3: only the all-region rows");
    // FrequencyList.cpp:365, :380: QO-100's two mode-All rows are offered for FT8 in every region, as in WSJT-X.
    const auto qo100 = [&](const QList<Ft8FrequencyItem>& l) {
        int n = 0;
        for (const auto& i : l) n += (i.hz == 2400040000LL || i.hz == 10489540000LL) && i.mode == QLatin1String("All");
        return n;
    };
    check(qo100(all) == 2 && qo100(r1) == 2 && qo100(r3) == 2, "the QO-100 uplink and downlink rows are offered for FT8");
    // WSJT-X FrequencyList.cpp:658-663: a row of mode All passes any mode but FreqCal.
    Ft8FrequencyItem anyMode;
    anyMode.hz = 1000000; anyMode.mode = QStringLiteral("All");
    check(Ft8FrequencyList::accepts(anyMode, 0, "FT8", kNow) && !Ft8FrequencyList::accepts(anyMode, 0, "FreqCal", kNow),
          "a mode-All row passes FT8 but not FreqCal");
    check(Ft8FrequencyList::selectable(d, 0, "FT4", kNow).size() > 0
              && !find(Ft8FrequencyList::selectable(d, 0, "FT4", kNow), 14074000, "FT8"),
          "the mode filter keeps FT4 rows only");
}

void testDateWindow()
{
    Ft8FrequencyItem i;
    i.hz = 14074000; i.mode = QStringLiteral("FT8");
    i.start = QDateTime(QDate(2026, 12, 10), QTime(0, 0), QTimeZone::utc());
    check(!Ft8FrequencyList::accepts(i, 0, "FT8", kNow), "before its start date: not offered");
    i.start = QDateTime(QDate(2026, 12, 1), QTime(0, 0), QTimeZone::utc());
    check(Ft8FrequencyList::accepts(i, 0, "FT8", kNow), "after its start, no end: offered");
    i.end = QDateTime(QDate(2026, 12, 8), QTime(0, 0), QTimeZone::utc());
    check(!Ft8FrequencyList::accepts(i, 0, "FT8", kNow), "after its end date: not offered");
}

void testSelectableOrder()
{
    int preferred = 0;
    const auto s = Ft8FrequencyList::selectable(Ft8FrequencyList::defaults(), 1, "FT8", kNow, &preferred);
    check(preferred == 15 && s.size() == 26, "Region 1: 15 preferred rows, 11 others");
    bool order = true;
    for (int i = 0; i < s.size(); ++i) {
        if (i < preferred != s[i].preferred) order = false;
        if (i > 0 && i != preferred && s[i].hz < s[i - 1].hz) order = false;
    }
    check(order, "the preferred rows first, each group by frequency");
    check(s.first().hz == 1840000 && s[preferred - 1].hz == 1296174000 && s[preferred].hz == 3567000,
          "first preferred 160m, last preferred 23cm, then the others from 3.567");
}

void testLabelsAndMatching()
{
    const auto s = Ft8FrequencyList::selectable(Ft8FrequencyList::defaults(), 0, "FT8", kNow);
    const QStringList l = labels(s);
    check(l.contains(QStringLiteral("20m 14.074")), "label: \"20m 14.074\"");
    check(l.contains(QStringLiteral("160m 1.840")) && l.contains(QStringLiteral("23cm 1296.174"))
              && l.contains(QStringLiteral("4m 70.154")),
          "labels: band name and MHz to the kHz");
    Ft8FrequencyItem odd;
    odd.hz = 30000000;
    check(Ft8FrequencyList::label(odd) == QLatin1String("30.000"), "a frequency in no band: just the MHz");
    check(Ft8FrequencyList::bandName(7074000) == QLatin1String("40m") && Ft8FrequencyList::bandName(1) .isEmpty(),
          "band names come from WSJT-X's ADIF table");

    const int i20 = Ft8FrequencyList::indexOfDial(s, 14.074);
    check(i20 >= 0 && s[i20].hz == 14074000, "a dial on 14.074 matches that entry");
    check(Ft8FrequencyList::indexOfDial(s, 14.0741) == -1, "a dial 100 Hz off matches none");
    check(Ft8FrequencyList::indexOfDial(s, 14.0740004) >= 0, "rounding noise below half a hertz still matches");
    check(Ft8FrequencyList::indexOfDial({}, 14.074) == -1, "an empty list matches none");
    // A mode switch (WSJT-X best_working_frequency): the same band's preferred entry, else the closest.
    const QList<Ft8FrequencyItem> ft4 = Ft8FrequencyList::selectable(
        Ft8FrequencyList::defaults(), 0, QStringLiteral("FT4"), QDateTime::currentDateTimeUtc());
    const int b20 = Ft8FrequencyList::bestInBand(ft4, 14074000);
    check(b20 >= 0 && ft4[b20].hz == 14080000, "FT8's 14.074 goes to FT4's 14.080 on 20m");
    const int b40 = Ft8FrequencyList::bestInBand(ft4, 7074000);
    check(b40 >= 0 && ft4[b40].hz == 7047500, "FT8's 7.074 goes to FT4's 7.0475 on 40m");
    QList<Ft8FrequencyItem> two;
    Ft8FrequencyItem a, b;
    a.hz = 14070000;
    b.hz = 14090000;
    two << a << b;
    check(Ft8FrequencyList::bestInBand(two, 14086000) == 1 && Ft8FrequencyList::bestInBand(two, 14072000) == 0,
          "without a preferred entry, the closest in the band");
    b.preferred = true;
    two[1] = b;
    check(Ft8FrequencyList::bestInBand(two, 14070000) == 1, "a preferred entry wins over a closer one");
    check(Ft8FrequencyList::bestInBand(ft4, 5000000) == -1 && Ft8FrequencyList::bestInBand({}, 14074000) == -1,
          "no band or no entries: none");
    check(Ft8FrequencyList::regionNames() == QStringList({"All", "Region 1", "Region 2", "Region 3"}),
          "WSJT-X's region names");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testSeeding();
    testRegionFilter();
    testDateWindow();
    testSelectableOrder();
    testLabelsAndMatching();
    return failures == 0 ? 0 : 1;
}

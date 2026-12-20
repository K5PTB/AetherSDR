#include "core/AdifParser.h"
#include "core/CtyDatParser.h"
#include "core/DxccWorkedStatus.h"
#include "models/Ft8DecodeFilter.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

// The FT8 Filters decision (Ft8DecodeFilter): every rule on its own, always
// pass against each of the rules, show-only, calling-station-only (the word
// WSJT-X filters on), the territory abbreviations and matching, CQ only, and
// the Filters menu's highlight facts. Pure: a small cty.dat and a small log.

using namespace AetherSDR;
using F = Ft8PocConfig::Filters;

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

const char* kCty =
    "United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n"
    "    K,W,N;\n"
    "England:                 14:  27:  EU:   52.77:    -1.47:     0.0:  G:\n"
    "    G,M;\n"
    "Fed. Rep. of Germany:    14:  28:  EU:   51.00:   -10.00:    -1.0:  DL:\n"
    "    DL,DA;\n"
    "Japan:                   25:  45:  AS:   36.00:  -138.00:    -9.0:  JA:\n"
    "    JA,JH;\n"
    "French Polynesia:        32:  63:  OC:  -17.65:   149.42:    10.0:  FO:\n"
    "    FO;\n"
    "Antarctica:              13:  74:  SA:  -90.00:     0.00:     0.0:  CE9:\n"
    "    CE9;\n";

const QDate kToday(2026, 12, 9);

QsoRecord qso(const char* call, const char* band, const char* mode, QDate date)
{
    QsoRecord r;
    r.callsign = QString::fromLatin1(call);
    r.band = QString::fromLatin1(band);
    r.modeGroup = QString::fromLatin1(mode);
    r.qsoDate = date;
    return r;
}

struct Fixture {
    CtyDatParser cty;
    DxccWorkedStatus worked;
    QTemporaryDir dir;

    Fixture()
    {
        QFile file(dir.filePath("cty.dat"));
        file.open(QIODevice::WriteOnly);
        file.write(kCty);
        file.close();
        cty.loadFromFile(dir.filePath("cty.dat"));
        QVector<QsoRecord> log = {
            qso("K1ABC", "20m", "DATA", kToday),                     // today, 20m
            qso("G3ABC", "40m", "DATA", kToday.addDays(-1)),         // yesterday, 40m
            qso("JA1XYZ", "20m", "PHONE", kToday.addDays(-30)),      // a month ago, 20m, phone
        };
        for (QsoRecord& r : log) r.dxccPrefix = cty.resolvePrimaryPrefix(r.callsign);
        worked.load(log, &cty);
    }

    Ft8FilterContext ctx() const
    {
        Ft8FilterContext c;
        c.band = QStringLiteral("20m");
        c.worked = &worked;
        c.cty = &cty;
        c.today = kToday;
        return c;
    }
};

bool hidden(const Fixture& fx, const F& f, const char* message)
{
    return Ft8DecodeFilter::hidden(QString::fromLatin1(message), f, fx.ctx());
}

void testNothingOnByDefault(const Fixture& fx)
{
    const F f;
    check(!hidden(fx, f, "CQ K1ABC FN42") && !hidden(fx, f, "K5PTB DL1ABC -10") && !hidden(fx, f, "TNX 73 GL"),
          "defaults: nothing is hidden");
    F lists;   // a list without its check box does nothing
    lists.hideList = {QStringLiteral("K1ABC")};
    lists.showOnly = {QStringLiteral("DL")};
    check(!hidden(fx, lists, "CQ K1ABC FN42"), "a list whose check box is off does nothing");
}

void testHideList(const Fixture& fx)
{
    F f;
    f.hideListOn = true;
    f.hideList = {QStringLiteral("K1ABC"), QStringLiteral("TEST"), QString()};
    check(hidden(fx, f, "CQ K1ABC FN42"), "hide list: an entry anywhere in the message hides");
    check(hidden(fx, f, "DL1ABC K1ABC -10"), "hide list: also in the sender's place");
    check(hidden(fx, f, "CQ TEST FN42"), "hide list: a keyword hides");
    check(hidden(fx, f, "K1ABC <...> RR73"), "hide list: a hashed call's brackets do not matter");
    check(!hidden(fx, f, "CQ K2ABC FN42"), "hide list: another call stays");
    check(!hidden(fx, f, "CQ DL1ABC JO62"), "hide list: an empty entry matches nothing");
}

void testShowOnly(const Fixture& fx)
{
    F f;
    f.showOnlyOn = true;
    f.showOnly = {QStringLiteral("DL"), QStringLiteral("JA")};
    check(!hidden(fx, f, "CQ DL1ABC JO62") && !hidden(fx, f, "CQ JA1XYZ PM95"), "show only: an entry keeps the message");
    check(hidden(fx, f, "CQ K1ABC FN42"), "show only: no entry hides it");
    f.hideListOn = true;
    f.hideList = {QStringLiteral("JA1")};
    check(hidden(fx, f, "CQ JA1XYZ PM95") && !hidden(fx, f, "CQ DL1ABC JO62"),
          "show only: a hide-list entry still hides a shown message");
    F empty;
    empty.showOnlyOn = true;
    check(hidden(fx, empty, "CQ DL1ABC JO62"), "show only with an empty list hides everything (WSJT-X)");
}

void testCallingStationOnly(const Fixture& fx)
{
    check(Ft8DecodeFilter::callingWord(QStringLiteral("K5PTB DL1ABC -10")) == QLatin1String("DL1ABC"),
          "calling word: the second word");
    check(Ft8DecodeFilter::callingWord(QStringLiteral("CQ K1ABC FN42")) == QLatin1String("K1ABC"),
          "calling word: the CQer");
    check(Ft8DecodeFilter::callingWord(QStringLiteral("CQ DX K1ABC FN42")) == QLatin1String("K1ABC"),
          "calling word: the third after a two-letter directional");
    check(Ft8DecodeFilter::callingWord(QStringLiteral("K1ABC RR73; W9XYZ <KH1/KH7Z> -08")) == QLatin1String("KH1/KH7Z"),
          "calling word: the fourth of a combined message");
    check(Ft8DecodeFilter::callingWord(QStringLiteral("TNX")) == QLatin1String("___")
              && Ft8DecodeFilter::callingWord(QStringLiteral("CQ DX")) == QLatin1String("___")
              && Ft8DecodeFilter::callingWord(QStringLiteral("A B;")) == QLatin1String("___"),
          "calling word: none for a short message (no out-of-range read)");

    F f;
    f.callingOnly = true;
    f.hideListOn = true;
    f.hideList = {QStringLiteral("K1ABC")};
    check(hidden(fx, f, "CQ K1ABC FN42") && hidden(fx, f, "G3ABC K1ABC -10"), "calling only: the sender is matched");
    check(!hidden(fx, f, "K1ABC G3ABC -10"), "calling only: the addressee is not");
    f.hideList = {QStringLiteral("K1")};
    check(hidden(fx, f, "CQ K1ABC FN42"), "calling only: from the start of the word");
    f.hideList = {QStringLiteral("ABC")};
    check(!hidden(fx, f, "CQ K1ABC FN42"), "calling only: not from the middle (anywhere is the other mode)");
    f.callingOnly = false;
    check(hidden(fx, f, "CQ K1ABC FN42"), "all words: an entry matches anywhere");
}

void testAlwaysPass(const Fixture& fx)
{
    F f;
    f.alwaysPassOn = true;
    f.alwaysPass = {QStringLiteral("K1ABC")};
    f.hideListOn = true;
    f.hideList = {QStringLiteral("CQ")};
    check(!hidden(fx, f, "CQ K1ABC FN42") && hidden(fx, f, "CQ K2ABC FN20"), "always pass beats the hide list");
    F so;
    so.alwaysPassOn = true;
    so.alwaysPass = {QStringLiteral("K1ABC")};
    so.showOnlyOn = true;
    so.showOnly = {QStringLiteral("DL")};
    check(!hidden(fx, so, "CQ K1ABC FN42") && hidden(fx, so, "CQ K2ABC FN20"), "always pass beats show only");

    F rules;
    rules.alwaysPassOn = true;
    rules.alwaysPass = {QStringLiteral("K1ABC"), QStringLiteral("DL1ABC")};
    rules.hideWorkedBand = true;
    rules.hideContinents = {QStringLiteral("EU")};
    rules.hideTerritory[0] = true;
    rules.territory[0] = QStringLiteral("Germany");
    check(!hidden(fx, rules, "CQ K1ABC FN42"), "always pass beats worked before on band");
    check(!hidden(fx, rules, "CQ DL1ABC JO62"), "always pass beats the continents and the territories");
    rules.alwaysPassOn = false;
    check(hidden(fx, rules, "CQ K1ABC FN42") && hidden(fx, rules, "CQ DL1ABC JO62"),
          "without always pass the same messages are hidden");

    // WSJT-X checks the Ignore List and "worked today" after the always-pass block.
    F late;
    late.alwaysPassOn = true;
    late.alwaysPass = {QStringLiteral("K1ABC")};
    late.hideIgnored = true;
    late.ignoreList = {QStringLiteral("K1ABC")};
    check(hidden(fx, late, "CQ K1ABC FN42"), "always pass does not beat the Ignore List");
    F today;
    today.alwaysPassOn = true;
    today.alwaysPass = {QStringLiteral("K1ABC")};
    today.hideWorkedToday = true;
    check(hidden(fx, today, "CQ K1ABC FN42"), "always pass does not beat worked today");
    // The calling-station mode applies to the always-pass list too.
    F word;
    word.callingOnly = true;
    word.alwaysPassOn = true;
    word.alwaysPass = {QStringLiteral("K1")};
    word.hideListOn = true;
    word.hideList = {QStringLiteral("K1"), QStringLiteral("G3")};
    check(hidden(fx, word, "K1ABC G3ABC -10") && !hidden(fx, word, "G3ABC K1ABC -10"),
          "always pass (calling only) looks at the sender word only");
}

void testWorkedHides(const Fixture& fx)
{
    F f;
    f.hideWorkedBand = true;
    check(hidden(fx, f, "CQ K1ABC FN42"), "worked before on band: worked on 20m, hidden on 20m");
    check(!hidden(fx, f, "CQ G3ABC IO91"), "worked before on band: worked on 40m only, shown on 20m");
    check(!hidden(fx, f, "CQ K2ABC FN20"), "worked before on band: never worked, shown");
    check(!hidden(fx, f, "TNX 73"), "worked before on band: no callsign, shown");
    Ft8FilterContext any = fx.ctx();
    any.band.clear();
    check(Ft8DecodeFilter::hidden(QStringLiteral("CQ G3ABC IO91"), f, any), "worked before: no band means any band");

    F t;
    t.hideWorkedToday = true;
    check(hidden(fx, t, "CQ K1ABC FN42"), "worked today: a QSO today hides");
    check(!hidden(fx, t, "CQ G3ABC IO91"), "worked today: yesterday's QSO does not");
    check(!hidden(fx, t, "CQ JA1XYZ PM95"), "worked today: an old QSO does not");
    t.twoDays = true;
    check(hidden(fx, t, "CQ G3ABC IO91") && !hidden(fx, t, "CQ JA1XYZ PM95"),
          "worked today or yesterday: yesterday's QSO hides, an old one still not");
    Ft8FilterContext noLog = fx.ctx();
    noLog.worked = nullptr;
    check(!Ft8DecodeFilter::hidden(QStringLiteral("CQ K1ABC FN42"), t, noLog), "no log: nothing is worked");
}

void testIgnoreList(const Fixture& fx)
{
    F f;
    f.hideIgnored = true;
    f.ignoreList = {QStringLiteral("K2ABC"), QStringLiteral("DL1")};
    check(hidden(fx, f, "CQ K2ABC FN20") && hidden(fx, f, "K5PTB K2ABC -10"), "Ignore List: the sender is hidden");
    check(!hidden(fx, f, "K2ABC K5PTB -10"), "Ignore List: the addressee is not the sender");
    check(!hidden(fx, f, "CQ DL1ABC JO62"), "Ignore List: whole calls, not a prefix of one");
    f.hideIgnored = false;
    check(!hidden(fx, f, "CQ K2ABC FN20"), "Ignore List: off without its check box");
}

void testContinents(const Fixture& fx)
{
    F f;
    f.hideContinents = {QStringLiteral("EU"), QStringLiteral("AS")};
    check(hidden(fx, f, "CQ DL1ABC JO62") && hidden(fx, f, "CQ G3ABC IO91") && hidden(fx, f, "CQ JA1XYZ PM95"),
          "continents: Europe and Asia are hidden");
    check(!hidden(fx, f, "CQ K1ABC FN42") && !hidden(fx, f, "CQ FO5QB BH52"), "continents: North America and Oceania stay");
    f.hideContinents = {QStringLiteral("SA")};
    check(hidden(fx, f, "CQ CE9AA FB00") , "continents: the entity's continent from cty.dat");
    f.hideContinents = {QStringLiteral("EU")};
    check(!hidden(fx, f, "CQ ZZ9ZZ AA00"), "continents: a call with no entity is not hidden");
    Ft8FilterContext noCty = fx.ctx();
    noCty.cty = nullptr;
    check(!Ft8DecodeFilter::hidden(QStringLiteral("CQ DL1ABC JO62"), f, noCty), "continents: without cty.dat nothing is hidden");
}

void testTerritories(const Fixture& fx)
{
    check(Ft8DecodeFilter::territoryName(QStringLiteral("Fed. Rep. of Germany")) == QLatin1String("Germany"),
          "territory name: Fed. Rep. of dropped");
    check(Ft8DecodeFilter::territoryName(QStringLiteral("United States")) == QLatin1String("U.S.A."),
          "territory name: United States -> U.S.A.");
    check(Ft8DecodeFilter::territoryName(QStringLiteral("Cook Islands")) == QLatin1String("Cook Is.")
              && Ft8DecodeFilter::territoryName(QStringLiteral("South Cook Islands")) == QLatin1String("S. Cook Is."),
          "territory name: Islands -> Is., South -> S.");
    check(Ft8DecodeFilter::territoryName(QStringLiteral("French Polynesia")) == QLatin1String("Fr.Polynesia")
              && Ft8DecodeFilter::territoryName(QStringLiteral("Trinidad and Tobago")) == QLatin1String("Trinidad & Tobago")
              && Ft8DecodeFilter::territoryName(QStringLiteral("Dominican Republic")) == QLatin1String("Dominican Rep."),
          "territory name: French -> Fr., and -> &, Republic -> Rep.");
    check(Ft8DecodeFilter::territoryName(QStringLiteral("European Russia")) == QLatin1String("EU Russia")
              && Ft8DecodeFilter::territoryName(QStringLiteral("Asiatic Russia")) == QLatin1String("AS Russia"),
          "territory name: European -> EU, Asiatic -> AS");
    check(Ft8DecodeFilter::inTerritory(QStringLiteral("United States"), QStringLiteral("U.S."))
              && !Ft8DecodeFilter::inTerritory(QStringLiteral("United States"), QStringLiteral("u.s."))
              && !Ft8DecodeFilter::inTerritory(QStringLiteral("United States"), QString()),
          "territory: a substring of the abbreviated name, case matters, empty never matches");

    F f;
    f.territory = {QStringLiteral("Fr."), QStringLiteral("Germany"), QStringLiteral("Japan"), QString()};
    f.hideTerritory = {true, true, false, true};
    check(hidden(fx, f, "CQ FO5QB BH52"), "territory 1: French Polynesia matches \"Fr.\"");
    check(hidden(fx, f, "CQ DL1ABC JO62"), "territory 2: Germany");
    check(!hidden(fx, f, "CQ JA1XYZ PM95"), "territory 3: not enabled, not hidden");
    check(!hidden(fx, f, "CQ K1ABC FN42"), "territory 4: an empty territory matches nothing");
}

// The territory guide: the abbreviation table is the one territoryName() applies, the
// country list is the entities as matched, and "matches N entities" counts them.
void testCountryGuide(const Fixture& fx)
{
    const auto& ab = Ft8DecodeFilter::abbreviations();
    check(ab.size() == 19 && ab.first().first == QLatin1String("Islands") && ab.first().second == QLatin1String("Is.")
              && ab.last().first == QLatin1String("African") && ab.last().second == QLatin1String("AF"),
          "abbreviations: WSJT-X's 19 pairs in order");
    bool same = true;
    for (const char* n : {"Fed. Rep. of Germany", "Cook Islands", "North Cook Island", "Trinidad and Tobago",
                          "United States of America", "Asiatic Russia", "French Polynesia"}) {
        QString expect = QString::fromLatin1(n);
        for (const auto& a : ab) expect.replace(a.first, a.second);
        same &= Ft8DecodeFilter::territoryName(QString::fromLatin1(n)) == expect;
    }
    check(same, "territoryName() applies exactly the listed abbreviations");
    check(Ft8DecodeFilter::territoryName(QStringLiteral("United States of America")) == QLatin1String("U.S.A.")
              && Ft8DecodeFilter::territoryName(QStringLiteral("North Cook Island")) == QLatin1String("N. Cook Is."),
          "abbreviation examples: U.S.A., N. Cook Is.");

    const auto names = Ft8DecodeFilter::countryNames(fx.cty);
    check(names.size() == 6 && names.first().name == QLatin1String("Antarctica")
              && names.last().name == QLatin1String("U.S.A."),
          "country names: every entity, sorted");
    bool found = false;
    for (const auto& n : names) found |= n.name == QLatin1String("Germany") && n.prefix == QLatin1String("DL") && n.continent == QLatin1String("EU");
    check(found, "country names: abbreviated, with prefix and continent");
    bool abbreviated = false;
    for (const auto& n : names) abbreviated |= n.name == QLatin1String("U.S.A.") || n.name == QLatin1String("Fr.Polynesia");
    check(abbreviated, "country names: carry the abbreviations");
    check(Ft8DecodeFilter::territoryMatches(fx.cty, QStringLiteral("Germany")) == 1
              && Ft8DecodeFilter::territoryMatches(fx.cty, QStringLiteral("Fr.")) == 1
              && Ft8DecodeFilter::territoryMatches(fx.cty, QStringLiteral("a")) == 5
              && Ft8DecodeFilter::territoryMatches(fx.cty, QStringLiteral("Narnia")) == 0
              && Ft8DecodeFilter::territoryMatches(fx.cty, QString()) == 0,
          "matches N: counts entities, case matters, empty and misspelt give 0");
}

void testCqOnly(const Fixture& fx)
{
    F f;
    f.cqOnly = true;
    check(!hidden(fx, f, "CQ K1ABC FN42") && !hidden(fx, f, "CQ DX K1ABC FN42") && !hidden(fx, f, "CQDX K1ABC FN42")
              && !hidden(fx, f, "QRZ K1ABC FN42"),
          "CQ only: CQ, CQ DX, CQDX and QRZ are kept");
    check(hidden(fx, f, "K5PTB K1ABC -10") && hidden(fx, f, "K5PTB K1ABC FN42"), "CQ only: replies are hidden");
    check(!hidden(fx, f, "K5PTB K1ABC RR73") && !hidden(fx, f, "K5PTB K1ABC 73"), "CQ only: 73 and RR73 are kept (as highlighted)");
    Ft8FilterContext c = fx.ctx();
    c.also73 = false;
    check(Ft8DecodeFilter::hidden(QStringLiteral("K5PTB K1ABC RR73"), f, c), "CQ only: 73 and RR73 hidden when not highlighted");
    f.alwaysPassOn = true;
    f.alwaysPass = {QStringLiteral("K1ABC")};
    check(hidden(fx, f, "K5PTB K1ABC -10"), "CQ only is not beaten by always pass (WSJT-X's display test)");
}

// BP (WSJT-X's cbBypass): every filter is skipped, CQ only is not.
void testBypass(const Fixture& fx)
{
    F f;
    f.hideListOn = true;
    f.hideList = {QStringLiteral("K1ABC")};
    f.hideWorkedBand = true;
    f.hideWorkedToday = true;
    f.hideIgnored = true;
    f.ignoreList = {QStringLiteral("K1ABC")};
    f.hideContinents = {QStringLiteral("NA")};
    Ft8FilterContext c = fx.ctx();
    check(Ft8DecodeFilter::hidden(QStringLiteral("CQ K1ABC FN42"), f, c), "(control) the filters hide it");
    c.bypass = true;
    check(!Ft8DecodeFilter::hidden(QStringLiteral("CQ K1ABC FN42"), f, c)
              && !Ft8DecodeFilter::hidden(QStringLiteral("K5PTB K1ABC -10"), f, c),
          "bypass: the hide list, worked before/today, ignored and continents hide nothing");
    f.cqOnly = true;
    check(Ft8DecodeFilter::hidden(QStringLiteral("K5PTB K1ABC -10"), f, c) && !Ft8DecodeFilter::hidden(QStringLiteral("CQ K1ABC FN42"), f, c),
          "bypass: CQ only still hides what is not a CQ");
}

void testHighlightKeys(const Fixture& fx)
{
    F f;
    f.ignoreList = {QStringLiteral("K1ABC")};
    f.territory = {QStringLiteral("Germany"), QString(), QStringLiteral("U.S."), QString()};
    f.showOnly = {QStringLiteral("JA")};
    f.twoDays = false;
    const auto keys = [&](const char* m) { return Ft8DecodeFilter::highlightKeys(QString::fromLatin1(m), f, fx.ctx()); };
    check(keys("CQ K1ABC FN42") == QSet<QString>({"workedBand", "worked", "workedToday", "ignored", "territory3"}),
          "keys: worked on band (so on any band too), today, ignored and in territory 3 together");
    check(keys("CQ G3ABC IO91") == QSet<QString>({"worked"}),
          "keys: worked on 40m only, yesterday, not in the lists: worked before on any band, not on this one");
    check(keys("CQ VK2ABC QF56").isEmpty(), "keys: never worked, in no list: none");
    f.twoDays = true;
    check(keys("CQ G3ABC IO91") == QSet<QString>({"worked", "workedToday"}), "keys: yesterday counts with the quick filter");
    check(keys("CQ DL1ABC JO62") == QSet<QString>({"territory1"}), "keys: territory 1");
    check(keys("CQ JA1XYZ PM95") == QSet<QString>({"workedBand", "worked", "whitelist"}), "keys: whitelist entry in the call");
    check(keys("TNX 73").isEmpty(), "keys: no sender, none");
}

// Item 12h: what resets a pounce's scores is the hide list or the show-only list, and only those.
void testHiddenByLists(const Fixture& fx)
{
    F f;
    const auto byLists = [&](const char* m) { return Ft8DecodeFilter::hiddenByLists(QString::fromLatin1(m), f, fx.ctx()); };
    check(!byLists("CQ DL1ABC JO62"), "lists: nothing on, nothing");
    f.hideListOn = true;
    f.hideList = {QStringLiteral("DL1")};
    check(byLists("CQ DL1ABC JO62") && !byLists("CQ K1ABC FN42"), "lists: the hide list");
    f.alwaysPassOn = true;
    f.alwaysPass = {QStringLiteral("JO62")};
    check(!byLists("CQ DL1ABC JO62"), "lists: Always Pass lets it through");
    f.alwaysPassOn = false;
    f.hideListOn = false;
    f.showOnlyOn = true;
    f.showOnly = {QStringLiteral("DL")};
    check(!byLists("CQ DL1ABC JO62") && byLists("CQ K1ABC FN42"), "lists: show only hides what has no entry");
    f.showOnlyOn = false;
    f.hideTerritory = {true, false, false, false};
    f.territory = {QStringLiteral("Germany"), QString(), QString(), QString()};
    check(Ft8DecodeFilter::hidden(QStringLiteral("CQ DL1ABC JO62"), f, fx.ctx()) && !byLists("CQ DL1ABC JO62"),
          "lists: a territory hides the decode but is not a list");
    f.hideTerritory = {};
    f.cqOnly = true;
    check(Ft8DecodeFilter::hidden(QStringLiteral("K1ABC W1AW FN31"), f, fx.ctx()) && !byLists("K1ABC W1AW FN31"),
          "lists: CQ only is not a list");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    Fixture fx;
    testNothingOnByDefault(fx);
    testHideList(fx);
    testShowOnly(fx);
    testCallingStationOnly(fx);
    testAlwaysPass(fx);
    testWorkedHides(fx);
    testIgnoreList(fx);
    testContinents(fx);
    testTerritories(fx);
    testCountryGuide(fx);
    testCqOnly(fx);
    testBypass(fx);
    testHighlightKeys(fx);
    testHiddenByLists(fx);
    return failures == 0 ? 0 : 1;
}

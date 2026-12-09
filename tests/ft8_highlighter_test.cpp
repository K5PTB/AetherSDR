#include "core/AdifParser.h"
#include "core/CtyDatParser.h"
#include "core/DxccWorkedStatus.h"
#include "models/Ft8Highlighter.h"
#include "models/Ft8LotwUsers.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cstdio>

// The FT8 highlight classifier (Ft8Highlighter): a case per rule, the priority
// order, WSJT-X's composition of colours, the eligible messages and the
// options. Pure: a small cty.dat and a small log, no AppSettings, no network.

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

const char* kCty =
    "United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n"
    "    K,W,N;\n"
    "England:                 14:  27:  EU:   52.77:    -1.47:     0.0:  G:\n"
    "    G,M;\n"
    "Fed. Rep. of Germany:    14:  28:  EU:   51.00:   -10.00:    -1.0:  DL:\n"
    "    DL,DA;\n"
    "Japan:                   25:  45:  AS:   36.00:  -138.00:    -9.0:  JA:\n"
    "    JA,JH;\n"
    "Australia:               30:  59:  OC:  -23.70:  -132.00:   -10.0:  VK:\n"
    "    VK;\n";

QsoRecord qso(const char* call, const char* band, const char* mode, const char* grid)
{
    QsoRecord r;
    r.callsign = QString::fromLatin1(call);
    r.band = QString::fromLatin1(band);
    r.modeGroup = QString::fromLatin1(mode);
    r.gridsquare = QString::fromLatin1(grid);
    return r;
}

struct Fixture {
    CtyDatParser cty;
    DxccWorkedStatus worked;
    Ft8LotwUsers lotw;
    QTemporaryDir dir;

    Fixture()
    {
        QFile f(dir.filePath("cty.dat"));
        f.open(QIODevice::WriteOnly);
        f.write(kCty);
        f.close();
        cty.loadFromFile(dir.filePath("cty.dat"));
        QVector<QsoRecord> log = {
            qso("K1ABC", "20m", "DATA", "FN42"),
            qso("G3ABC", "40m", "DATA", "IO91"),
            qso("JA1XYZ", "20m", "PHONE", "PM95"),
        };
        for (QsoRecord& r : log) r.dxccPrefix = cty.resolvePrimaryPrefix(r.callsign);
        worked.load(log, &cty);
        lotw.setUsers({{QStringLiteral("DL1ABC"), QDate::currentDate().addDays(-10)},
                       {QStringLiteral("DL2OLD"), QDate::currentDate().addDays(-800)}});
    }

    Ft8HighlightContext ctx() const
    {
        Ft8HighlightContext c;
        c.myCall = QStringLiteral("K5PTB");
        c.band = QStringLiteral("20m");
        c.worked = &worked;
        c.cty = &cty;
        c.lotw = &lotw;
        return c;
    }
};

// Only `key` enabled, with a recognisable colour.
Ft8PocConfig::Highlight only(const QString& key)
{
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) {
        r.enabled = r.key == key;
        r.foreground.clear();
        r.background = QStringLiteral("#123456");
    }
    return h;
}

bool hit(const Fixture& fx, const QString& key, const char* message)
{
    const Ft8Highlight r = Ft8Highlighter::classify(QString::fromLatin1(message), only(key), fx.ctx());
    return r.matched && r.key == key && r.background == QStringLiteral("#123456");
}

bool miss(const Fixture& fx, const QString& key, const char* message)
{
    return !Ft8Highlighter::classify(QString::fromLatin1(message), only(key), fx.ctx()).matched;
}

struct RuleCase {
    const char* key;
    const char* applies;
    const char* doesNot;
};

void testEveryRule(const Fixture& fx)
{
    // Log: K1ABC 20m FN42, G3ABC 40m IO91, JA1XYZ 20m (phone) PM95; band 20m.
    const RuleCase cases[] = {
        {"dxcc", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"dxccBand", "CQ G4XYZ IO91", "CQ K2ABC FN20"},
        {"grid", "CQ K2ABC FN20", "CQ K2ABC FN42"},
        {"gridBand", "CQ K2ABC IO91", "CQ K2ABC FN42"},
        {"call", "CQ K2ABC FN42", "CQ K1ABC FN42"},
        {"callBand", "CQ G3ABC IO91", "CQ K1ABC FN42"},
        {"continent", "CQ VK2ABC QF56", "CQ DL1ABC JO62"},
        {"continentBand", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"cqZone", "CQ VK2ABC QF56", "CQ DL1ABC JO62"},
        {"cqZoneBand", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"ituZone", "CQ DL1ABC JO62", "CQ G4XYZ IO91"},
        {"ituZoneBand", "CQ G4XYZ IO91", "CQ K2ABC FN20"},
        {"lotw", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"cq", "CQ K2ABC FN20", "K1ABC K2ABC FN20"},
        {"myCall", "K5PTB K2ABC FN20", "K1ABC K2ABC FN20"},
        {"tx", "K1ABC K5PTB FN20", "K1ABC K2ABC FN20"},
    };
    for (const RuleCase& c : cases) {
        const QString key = QString::fromLatin1(c.key);
        const QString name = QStringLiteral("rule %1 applies").arg(key);
        check(hit(fx, key, c.applies), qPrintable(name));
        const QString name2 = QStringLiteral("rule %1 does not apply").arg(key);
        check(miss(fx, key, c.doesNot), qPrintable(name2));
    }
    check(Ft8PocConfig::Highlight::ruleKeys().size() == 16, "there are 16 rules");
}

void testPriority(const Fixture& fx)
{
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) r.enabled = true;
    // DL1ABC: new DXCC, a new continent on the band (EU was worked on 40m), etc.
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.matched && r.key == QLatin1String("continentBand") && r.priority == 2,
          "priority: the first enabled match in list order wins");
    for (auto& x : h.rules)
        if (x.key == QLatin1String("continentBand")) x.enabled = false;
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.key == QLatin1String("cqZoneBand"), "priority: a disabled rule is skipped");
    // Move DXCC to the front.
    for (int i = 0; i < h.rules.size(); ++i)
        if (h.rules[i].key == QLatin1String("dxcc")) { h.rules.move(i, 0); break; }
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.key == QLatin1String("dxcc") && r.priority == 0, "priority: reordering the list changes the winner");
    // Scheme 2 puts LoTW first: DL1ABC is a LoTW user.
    Ft8PocConfig::Highlight h2;
    h2.rules = Ft8PocConfig::Highlight::scheme2();
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h2, fx.ctx());
    check(r.key == QLatin1String("lotw") && r.foreground == QLatin1String("#000000")
              && r.background == QLatin1String("#ff82ff"),
          "scheme 2: LoTW first, its foreground over the continent-on-band background");
    // My call beats them all, in either scheme.
    r = Ft8Highlighter::classify(QStringLiteral("K5PTB DL1ABC JO62"), h2, fx.ctx());
    check(r.key == QLatin1String("myCall") && r.background == QLatin1String("#00ffff")
              && r.foreground == QLatin1String("#aa0000"),
          "my call overlays the other rules");
}

void testComposition(const Fixture& fx)
{
    // Scheme 1: LoTW has only a foreground, the continent rule only a background.
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules)
        if (r.key == QLatin1String("lotw")) r.enabled = true;
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.key == QLatin1String("continentBand") && r.foreground == QLatin1String("#990000")
              && r.background == QLatin1String("#ff99c2"),
          "colours compose: LoTW text colour on the winning background");
    check(r.markerColor() == QLatin1String("#ff99c2"), "marker colour is the background");
    Ft8HighlightContext c = fx.ctx();
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL2OLD JO62"), only(QStringLiteral("lotw")), c);
    check(!r.matched, "a LoTW user whose last upload is too old is not one");
    Ft8PocConfig::Highlight fgOnly = only(QStringLiteral("lotw"));
    for (auto& x : fgOnly.rules) { x.background.clear(); x.foreground = QStringLiteral("#990000"); }
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), fgOnly, c);
    check(r.markerColor() == QLatin1String("#990000"), "marker colour falls back to the foreground");
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), Ft8PocConfig::Highlight(), Ft8HighlightContext());
    check(r.matched && r.key == QLatin1String("cq"), "no cty and no log: no entity is known, the CQ rule still applies");
}

void testEligibility(const Fixture& fx)
{
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) r.enabled = true;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC JO62"), h, fx.ctx()).matched,
          "a reply that is neither CQ nor 73 is not highlighted");
    check(Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC RR73"), h, fx.ctx()).matched,
          "RR73 is highlighted with the 73 option on");
    check(Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC 73"), h, fx.ctx()).matched,
          "73 is highlighted with the 73 option on");
    h.also73 = false;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC RR73"), h, fx.ctx()).matched,
          "RR73 is not highlighted with the 73 option off");
    check(Ft8Highlighter::classify(QStringLiteral("CQDX DL1ABC JO62"), h, fx.ctx()).matched, "CQDX is a CQ");
    check(Ft8Highlighter::classify(QStringLiteral("QRZ DL1ABC JO62"), h, fx.ctx()).matched, "QRZ is a CQ");
    check(Ft8Highlighter::classify(QStringLiteral("CQ DX DL1ABC JO62"), h, fx.ctx()).matched, "CQ DX is a CQ");
    // The sender of a CQ may be unresolved: nothing to classify, nothing coloured.
    check(!Ft8Highlighter::classify(QStringLiteral("CQ <...>"), h, fx.ctx()).matched,
          "a CQ with no resolvable sender is not highlighted");
    // Decode Lists "Show DXCC entity and worked before status" off: only CQ and LoTW.
    Ft8HighlightContext c = fx.ctx();
    c.workedBeforeRules = false;
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, c);
    check(r.key == QLatin1String("lotw") || r.key == QLatin1String("cq"), "worked-before rules off: CQ and LoTW only");
    h.also73 = true;
    check(Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC RR73"), h, c).key == QLatin1String("cq"),
          "worked-before rules off: a 73 gets the CQ rule only");
}

void testOptions(const Fixture& fx)
{
    // Highlight by Mode: JA1XYZ was worked on 20m in PHONE only.
    Ft8PocConfig::Highlight h = only(QStringLiteral("callBand"));
    check(!Ft8Highlighter::classify(QStringLiteral("CQ JA1XYZ PM95"), h, fx.ctx()).matched,
          "worked on the band in another mode: worked when the mode does not matter");
    h.byMode = true;
    check(Ft8Highlighter::classify(QStringLiteral("CQ JA1XYZ PM95"), h, fx.ctx()).matched,
          "Highlight by Mode: worked in another mode is new");
    // Only grid Fields sought: FN20 is in the field FN already worked (FN42).
    Ft8PocConfig::Highlight g = only(QStringLiteral("grid"));
    check(Ft8Highlighter::classify(QStringLiteral("CQ K2ABC FN20"), g, fx.ctx()).matched, "a new grid square is new");
    g.onlyFields = true;
    check(!Ft8Highlighter::classify(QStringLiteral("CQ K2ABC FN20"), g, fx.ctx()).matched,
          "Only grid Fields sought: a worked field is not new");
    check(Ft8Highlighter::classify(QStringLiteral("CQ K2ABC JO62"), g, fx.ctx()).matched,
          "Only grid Fields sought: a new field is new");
    // No grid in the message: nothing to be new.
    check(!Ft8Highlighter::classify(QStringLiteral("CQ K2ABC"), only(QStringLiteral("grid")), fx.ctx()).matched,
          "a message without a grid is never a new grid");
    // No log at all: every "New ..." rule reads as new (WSJT-X with an empty log).
    Ft8HighlightContext none = fx.ctx();
    none.worked = nullptr;
    check(Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), only(QStringLiteral("dxcc")), none).matched
              && Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), only(QStringLiteral("call")), none).matched
              && Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), only(QStringLiteral("grid")), none).matched
              && Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), only(QStringLiteral("cqZoneBand")), none).matched,
          "no log: every New rule matches");
    // An entity cty.dat does not know is never flagged as new (logbook.cpp).
    check(!Ft8Highlighter::classify(QStringLiteral("CQ 9Z9ZZ AA00"), only(QStringLiteral("dxcc")), fx.ctx()).matched
              && !Ft8Highlighter::classify(QStringLiteral("CQ 9Z9ZZ AA00"), only(QStringLiteral("continent")), fx.ctx()).matched,
          "an unknown entity is not a new DXCC or continent");
    check(Ft8Highlighter::classify(QStringLiteral("CQ 9Z9ZZ AA00"), only(QStringLiteral("call")), fx.ctx()).matched,
          "an unknown entity can still be a new call");
    // WAE.
    check(Ft8Highlighter::countryName(QStringLiteral("Sicily"), false) == QLatin1String("Italy")
              && Ft8Highlighter::countryName(QStringLiteral("Sicily"), true) == QLatin1String("Sicily")
              && Ft8Highlighter::countryName(QStringLiteral("England"), false) == QLatin1String("England"),
          "Include extra WAE entities");
}

void testLotwCsv()
{
    const QHash<QString, QDate> u = Ft8LotwUsers::parseCsv(
        "K1ABC,2026-12-01,10:11:12\nbad line\nG3ABC,2020-02-30,00:00:00\n\nW9XYZ,2026-11-30\r\n");
    check(u.size() == 2 && u.value("K1ABC") == QDate(2026, 12, 1) && u.value("W9XYZ") == QDate(2026, 11, 30),
          "LoTW CSV: call and last upload date; bad lines skipped");
    Ft8LotwUsers l;
    l.setUsers(u);
    const QDate today(2026, 12, 9);
    check(l.isUser("k1abc", 8, today) && !l.isUser("K1ABC", 7, today) && l.isUser("K1ABC", 365, today)
              && !l.isUser("N0CALL", 365, today),
          "LoTW User: last upload within the age setting");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    Fixture fx;
    testEveryRule(fx);
    testPriority(fx);
    testComposition(fx);
    testEligibility(fx);
    testOptions(fx);
    testLotwCsv();
    return failures == 0 ? 0 : 1;
}

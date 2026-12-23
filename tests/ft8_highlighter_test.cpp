#include "core/AdifParser.h"
#include "core/CtyDatParser.h"
#include "core/WorkedBefore.h"
#include "models/Ft8Highlighter.h"
#include "models/Ft8LotwUsers.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>

#include <cmath>
#include <cstdio>

// The FT8 highlight classifier (Ft8Highlighter): a case per rule, the priority
// order, the one color of the winning rule (no composition), the conversion of
// WSJT-X's two schemes, the readability helper, the eligible messages and the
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
    "    VK;\n"
    "Sicily:                  15:  28:  EU:   37.50:   -14.00:    -1.0:  *IT9:\n"
    "    IT9;\n"
    "Italy:                   15:  28:  EU:   42.82:   -12.58:    -1.0:  I:\n"
    "    I;\n";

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
    WorkedBefore worked;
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
        for (QsoRecord& r : log) r.dxccPrefix = cty.resolveDxccPrefix(r.callsign);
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

// Only `key` enabled, with a recognizable color.
Ft8PocConfig::Highlight only(const QString& key)
{
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) {
        r.enabled = r.key == key;
        r.color = QStringLiteral("#123456");
    }
    return h;
}

bool hit(const Fixture& fx, const QString& key, const char* message)
{
    const Ft8Highlight r = Ft8Highlighter::classify(QString::fromLatin1(message), only(key), fx.ctx());
    return r.matched && r.key == key && r.color == QStringLiteral("#123456");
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
    check(Ft8PocConfig::Highlight::ruleKeys().size() == 25, "there are 16 WSJT-X rules and 9 Filters menu rules");
}

void testPriority(const Fixture& fx)
{
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) r.enabled = true;
    // DL1ABC: new DXCC, a new continent on the band (EU was worked on 40m), etc.
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    // Without filters the 9 Filters menu rules (first in the list) never apply, so the
    // winner is WSJT-X's third rule, at index 9 + 2.
    check(r.matched && r.key == QLatin1String("continentBand") && r.priority == 11,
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
    // Scheme 2 puts LoTW first: DL1ABC is a LoTW user, and its color is the whole result.
    Ft8PocConfig::Highlight h2;
    h2.rules = Ft8PocConfig::Highlight::scheme2();
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h2, fx.ctx());
    check(r.key == QLatin1String("lotw") && r.color == QLatin1String("#000000"),
          "scheme 2: LoTW first, and its color alone is the result");
    // A message to me takes My Call when no rule above it applies (LoTW is for CQs only).
    r = Ft8Highlighter::classify(QStringLiteral("K5PTB DL1ABC JO62"), h2, fx.ctx());
    check(r.key == QLatin1String("myCall") && r.color == QLatin1String("#00ffff"),
          "a message to me is My Call when nothing above it applies");
}

// The Filters menu's highlight items are rules before WSJT-X's 16 by default: they apply to any
// message by its sender, beat an enabled WSJT-X rule that applies (My Call included: no
// exceptions), and are decided by ONE color.
void testFilterRules(const Fixture& fx)
{
    Ft8PocConfig::Filters f;
    f.ignoreList = {QStringLiteral("K1ABC")};
    f.territory[0] = QStringLiteral("Germany");
    f.territory[2] = QStringLiteral("Is.");
    f.showOnly = {QStringLiteral("JA")};
    Ft8HighlightContext c = fx.ctx();
    c.filters = &f;
    const auto result = [&](const QString& key, const char* message) {
        return Ft8Highlighter::classify(QString::fromLatin1(message), only(key), c);
    };
    check(result("workedBand", "K5PTB K1ABC FN42").key == QLatin1String("workedBand"),
          "workedBand: a worked call on this band, in a message that is no CQ");
    check(!result("workedBand", "CQ G3ABC IO91").matched, "workedBand: a call worked on another band only does not apply");
    // Not in WSJT-X (Paul, 2026-12-20): worked before on any band.
    check(result("worked", "CQ G3ABC IO91").key == QLatin1String("worked") && result("worked", "K5PTB K1ABC FN42").matched,
          "worked: a call worked on another band applies, and one worked on this band");
    check(!result("worked", "CQ K2ABC FN20").matched, "worked: a call never worked does not apply");
    {
        Ft8PocConfig::Highlight both;
        for (auto& x : both.rules)
            x.enabled = x.key == QLatin1String("workedBand") || x.key == QLatin1String("worked");
        check(Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), both, c).key == QLatin1String("workedBand")
                  && Ft8Highlighter::classify(QStringLiteral("CQ G3ABC IO91"), both, c).key == QLatin1String("worked"),
              "both on, default order: worked on this band shows its own color, worked on another band the any-band one");
    }
    check(result("ignored", "CQ K1ABC FN42").matched && !result("ignored", "CQ K2ABC FN20").matched,
          "ignored: the sender is on the Ignore List (exact call)");
    check(result("territory1", "CQ DL1ABC JO62").matched && !result("territory1", "CQ K2ABC FN20").matched
              && !result("territory2", "CQ DL1ABC JO62").matched,
          "territory1: found in the country name; an empty territory never matches");
    check(result("whitelist", "CQ JA1XYZ PM95").matched && !result("whitelist", "CQ K2ABC FN20").matched,
          "whitelist: the sender's call contains an entry");
    check(!result("whitelist", "CQ AB FN20").matched, "whitelist: calls of up to two characters are skipped");

    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules) r.enabled = false;
    for (auto& r : h.rules) {
        if (r.key == QLatin1String("ignored") || r.key == QLatin1String("cq")) r.enabled = true;
        if (r.key == QLatin1String("ignored")) r.color = QStringLiteral("#010203");
    }
    // Default order: the Filters menu rules come first, so they win, as in WSJT-X
    // (it applies its menu highlights after decode highlighting).
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), h, c);
    check(r.key == QLatin1String("ignored") && r.color == QLatin1String("#010203"),
          "a Filters menu rule that applies wins over a WSJT-X rule, with its one color");
    for (int i = 0; i < h.rules.size(); ++i)
        if (h.rules[i].key == QLatin1String("cq")) { h.rules.move(i, 0); break; }
    r = Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), h, c);
    check(r.key == QLatin1String("cq") && r.priority == 0, "reordered, the WSJT-X rule wins");
    {   // Paul, 2026-12-09: "worked before" overrides everything when the user turns it on, a
        // message to me included (he may not want to answer, a Fox for instance). No My Call
        // exception: the rule order alone decides.
        Ft8PocConfig::Highlight both;
        for (auto& x : both.rules)
            x.enabled = x.key == QLatin1String("workedBand") || x.key == QLatin1String("myCall");
        check(Ft8Highlighter::classify(QStringLiteral("K5PTB K1ABC FN42"), both, c).key == QLatin1String("workedBand"),
              "worked before on band beats My Call on a message to me");
        for (int i = 0; i < both.rules.size(); ++i)
            if (both.rules[i].key == QLatin1String("myCall")) { both.rules.move(i, 0); break; }
        check(Ft8Highlighter::classify(QStringLiteral("K5PTB K1ABC FN42"), both, c).key == QLatin1String("myCall"),
              "My Call wins only when the user puts it above");
    }
    c.filters = nullptr;
    check(!Ft8Highlighter::classify(QStringLiteral("K5PTB K1ABC FN42"), only(QStringLiteral("workedBand")), c).matched,
          "without filters the Filters menu rules do not apply");
}

void testWinnerOnly(const Fixture& fx)
{
    // Scheme 1 with LoTW also on: the continent-on-band rule is first and wins
    // alone, LoTW's dark red does not tint it.
    Ft8PocConfig::Highlight h;
    for (auto& r : h.rules)
        if (r.key == QLatin1String("lotw")) r.enabled = true;
    Ft8Highlight r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.key == QLatin1String("continentBand") && r.color == QLatin1String("#ff99c2"),
          "winner only: the first matching rule's color, nothing composed");
    for (auto& x : h.rules)
        if (x.key == QLatin1String("continentBand")) x.enabled = false;
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), h, fx.ctx());
    check(r.key == QLatin1String("cqZoneBand") && r.color == QLatin1String("#ffe499"),
          "winner only: a disabled rule's color is not used");
    Ft8HighlightContext c = fx.ctx();
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL2OLD JO62"), only(QStringLiteral("lotw")), c);
    check(!r.matched && r.color.isEmpty(), "a LoTW user whose last upload is too old is not one");
    r = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), Ft8PocConfig::Highlight(), Ft8HighlightContext());
    check(r.matched && r.key == QLatin1String("cq"), "no cty and no log: no entity is known, the CQ rule still applies");
}

// The two WSJT-X schemes as one color per rule: its background, else its
// foreground (models/DecodeHighlightingModel.cpp default_items).
void testSchemes()
{
    using H = Ft8PocConfig::Highlight;
    const auto colorOf = [](const QList<Ft8PocConfig::Highlight::Rule>& rules, const char* key) {
        for (const auto& r : rules)
            if (r.key == QLatin1String(key)) return r.color;
        return QString();
    };
    check(colorOf(H::scheme1(), "tx") == QLatin1String("#ffff00"), "Default 1: Tx is WSJT-X's yellow background");
    check(colorOf(H::scheme1(), "lotw") == QLatin1String("#990000"), "Default 1: LoTW has only a foreground, it is the color");
    check(colorOf(H::scheme2(), "lotw") == QLatin1String("#000000"), "Default 2: LoTW is its black foreground");
    check(colorOf(H::scheme2(), "dxcc") == QLatin1String("#ffff00"), "Default 2: DXCC is its yellow background, not the red foreground");
    check(colorOf(H::scheme2(), "tx") == QLatin1String("#ffa5c6"), "Default 2: Tx is its pink background, not the black foreground");
    check(H::defaultColor("myCall") == QLatin1String("#ff6666") && H::defaultColor("nope").isEmpty(),
          "defaultColor is the Default 1 color");
}

void testReadable()
{
    const QColor dark(0x18, 0x21, 0x2b);
    const QColor light(0xf4, 0xf4, 0xf0);
    const QColor red(0x99, 0x00, 0x00);   // WSJT-X's LoTW
    check(Ft8Highlighter::contrastRatio(red, dark) < 3.0, "dark red does not read on a dark surface as is");
    const QColor fixed = Ft8Highlighter::readable(red, dark);
    check(Ft8Highlighter::contrastRatio(fixed, dark) >= 3.0, "dark red on a dark surface reaches 3:1");
    check(std::abs(fixed.hslHueF() - red.hslHueF()) < 0.02 && fixed.lightnessF() > red.lightnessF(),
          "the hue is kept and the lightness moved away from the surface");
    const QColor green(0x66, 0xff, 0x66);
    check(Ft8Highlighter::readable(green, dark) == green, "a color that already reads is unchanged");
    const QColor pastel(0xff, 0xe4, 0x99);
    const QColor darker = Ft8Highlighter::readable(pastel, light);
    check(Ft8Highlighter::contrastRatio(darker, light) >= 3.0 && darker.lightnessF() < pastel.lightnessF()
              && std::abs(darker.hslHueF() - pastel.hslHueF()) < 0.02,
          "a pastel on a light surface darkens, keeping its hue");
    check(Ft8Highlighter::contrastRatio(Ft8Highlighter::readable(QColor(0, 0, 0), dark), dark) >= 3.0,
          "black on a dark surface becomes a light gray");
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
    // The sender of a CQ may be unresolved: nothing to classify, nothing colored.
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

void testAllFromStation(const Fixture& fx)
{
    // "Highlight all messages from a station": the worked-before and LoTW rules judge the sender of
    // a reply as they do a CQer. Off (WSJT-X's behavior) nothing matches a reply.
    const RuleCase cases[] = {
        {"dxcc", "K1ABC DL1ABC -10", "K1ABC K2ABC -10"},
        {"dxccBand", "K1ABC G4XYZ -10", "K1ABC K2ABC -10"},
        {"call", "K1ABC K2ABC -10", "K2ABC K1ABC -10"},
        {"callBand", "K1ABC G3ABC -10", "K2ABC K1ABC -10"},
        {"continent", "K1ABC VK2ABC -10", "K1ABC DL1ABC -10"},
        {"continentBand", "K1ABC DL1ABC -10", "K1ABC K2ABC -10"},
        {"cqZone", "K1ABC VK2ABC -10", "K1ABC DL1ABC -10"},
        {"cqZoneBand", "K1ABC DL1ABC -10", "K1ABC K2ABC -10"},
        {"ituZone", "K1ABC DL1ABC -10", "K1ABC G4XYZ -10"},
        {"ituZoneBand", "K1ABC G4XYZ -10", "K1ABC K2ABC -10"},
        {"lotw", "K1ABC DL1ABC -10", "K1ABC K2ABC -10"},
        {"grid", "K1ABC K2ABC FN20", "K1ABC K2ABC FN42"},
        {"gridBand", "K1ABC K2ABC IO91", "K1ABC K2ABC FN42"},
    };
    for (const RuleCase& rc : cases) {
        const QString key = QString::fromLatin1(rc.key);
        const std::string name = std::string("all-from-station off: a reply is not judged by ") + rc.key;
        check(miss(fx, key, rc.applies), name.c_str());
        Ft8PocConfig::Highlight h = only(key);
        h.allFromStation = true;
        const std::string on = std::string("all-from-station on: a reply is judged by ") + rc.key;
        check(Ft8Highlighter::classify(QString::fromLatin1(rc.applies), h, fx.ctx()).key == key, on.c_str());
        const std::string no = std::string("all-from-station on: ") + rc.key + " still needs its condition";
        check(!Ft8Highlighter::classify(QString::fromLatin1(rc.doesNot), h, fx.ctx()).matched, no.c_str());
    }
    Ft8PocConfig::Highlight g = only(QStringLiteral("grid"));
    g.allFromStation = true;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC K2ABC -10"), g, fx.ctx()).matched,
          "all-from-station on: the grid rule needs a grid in the message");
    Ft8PocConfig::Highlight cq = only(QStringLiteral("cq"));
    cq.allFromStation = true;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC K2ABC FN20"), cq, fx.ctx()).matched,
          "all-from-station on: CQ in message stays CQ-only");
    check(Ft8Highlighter::classify(QStringLiteral("CQ K2ABC FN20"), cq, fx.ctx()).matched, "a CQ is still a CQ");
    Ft8PocConfig::Highlight d = only(QStringLiteral("dxcc"));
    d.allFromStation = true;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC <...> -10"), d, fx.ctx()).matched,
          "all-from-station on: a hashed <...> sender is skipped");
    // Worked-before display off: LoTW still follows the sender, CQ stays CQ-only.
    Ft8HighlightContext c = fx.ctx();
    c.workedBeforeRules = false;
    Ft8PocConfig::Highlight l = only(QStringLiteral("lotw"));
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC -10"), l, c).matched,
          "worked-before display off, option off: a reply gets no LoTW");
    l.allFromStation = true;
    check(Ft8Highlighter::classify(QStringLiteral("K1ABC DL1ABC -10"), l, c).matched,
          "worked-before display off, option on: a reply from a LoTW user gets LoTW");
    cq.allFromStation = true;
    check(!Ft8Highlighter::classify(QStringLiteral("K1ABC K2ABC FN20"), cq, c).matched,
          "worked-before display off, option on: CQ in message stays CQ-only");
    // The alerts use the same keys.
    check(Ft8Highlighter::matchedKeys(QStringLiteral("K1ABC DL1ABC -10"), d, fx.ctx()).contains(QStringLiteral("dxcc")),
          "matchedKeys (so alerts) widen with the option");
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
    // The ARRL counts Sicily as Italy; WAE counts it apart, and so does WSJT-X always (Paul, 2026-12-22).
    {
        Ft8HighlightContext c = fx.ctx();
        Ft8PocConfig::Highlight h = only(QStringLiteral("dxcc"));
        const auto newDxcc = [&](const char* text) {
            return Ft8Highlighter::classify(QString::fromLatin1(text), h, c).matched;
        };
        check(newDxcc("CQ IT9ABC JM68") && newDxcc("CQ I2ABC JN45"), "neither worked: Sicily and Italy are new DXCC");
        WorkedBefore italy;
        italy.load({qso("I2XYZ", "20m", "DATA", "JN45")}, &fx.cty);
        c.worked = &italy;
        check(!newDxcc("CQ IT9ABC JM68"), "Italy worked: Sicily is not a new DXCC");
        WorkedBefore sicily;
        sicily.load({qso("IT9XYZ", "20m", "DATA", "JM68")}, &fx.cty);
        c.worked = &sicily;
        check(!newDxcc("CQ I2ABC JN45"), "Sicily worked: Italy is not a new DXCC");
        h.includeWae = true;
        check(newDxcc("CQ I2ABC JN45") && !newDxcc("CQ IT9ABC JM68"), "WAE entities included: Italy is new, Sicily is not");
        c.worked = &italy;
        check(newDxcc("CQ IT9ABC JM68"), "...and Sicily is new with only Italy worked");
        h = only(QStringLiteral("dxccBand"));
        check(!newDxcc("CQ IT9ABC JM68"), "New DXCC on Band: Sicily counts as Italy");
        h.includeWae = true;
        check(newDxcc("CQ IT9ABC JM68"), "...and apart from it with WAE entities included");
    }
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

// HighlightCallsign requests from a UDP server (Ft8UdpServer): one color, above every rule.
void testExternal(const Fixture& fx)
{
    QList<Ft8ExternalHighlight> list;
    const QColor bg(200, 50, 25), fg(255, 255, 255);
    Ft8Highlighter::applyExternal(list, QStringLiteral("K1ABC"), bg, fg, false, 1000);
    check(list.size() == 1 && list[0].color == QStringLiteral("#c83219") && !list[0].lastPeriodOnly,
          "an external highlight takes the background color: one color, no pair");
    Ft8Highlighter::applyExternal(list, QStringLiteral("JA1XYZ"), QColor(), fg, false, 1000);
    check(list.size() == 2 && list[1].color == QStringLiteral("#ffffff"),
          "with no background the foreground is the one color");

    Ft8HighlightContext c = fx.ctx();
    c.external = &list;
    // Every ordinary rule is enabled with its own color, and the external one still wins.
    Ft8PocConfig::Highlight all;
    for (auto& r : all.rules) { r.enabled = true; r.color = QStringLiteral("#123456"); }
    Ft8Highlight h = Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), all, c);
    check(h.matched && h.external && h.key == Ft8Highlighter::kExternalKey && h.color == QStringLiteral("#c83219")
              && h.priority == Ft8Highlighter::kExternalPriority && h.priority < 0,
          "an external highlight outranks every rule, with its own color");
    h = Ft8Highlighter::classify(QStringLiteral("K5PTB K1ABC R-10"), all, c);
    check(h.external && h.color == QStringLiteral("#c83219"), "it applies to a call anywhere in the message, even My Call's");
    h = Ft8Highlighter::classify(QStringLiteral("CQ DL1ABC JO62"), all, c);
    check(!h.external && h.matched, "another call is classified by the rules as before");
    h = Ft8Highlighter::classify(QStringLiteral("CQ <K1ABC> FN42"), all, c);
    check(h.external, "a hashed call is matched through its <>");
    h = Ft8Highlighter::classify(QStringLiteral("CQ K1ABCD FN42"), all, c);
    check(!h.external, "a whole word only: K1ABCD is not K1ABC");
    // A grid works as a word, as WSJT-X's own FN42 requests do.
    Ft8Highlighter::applyExternal(list, QStringLiteral("PM95"), QColor(1, 2, 3), QColor(), false, 1000);
    check(Ft8Highlighter::classify(QStringLiteral("CQ JA1XYZ PM95"), all, c).color == QStringLiteral("#010203"),
          "the newest request wins when two words match the message");

    // Replaced, canceled and cleared.
    Ft8Highlighter::applyExternal(list, QStringLiteral("K1ABC"), QColor(0, 128, 0), QColor(), false, 1000);
    check(list.size() == 3 && Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), all, c).color == QStringLiteral("#008000"),
          "a second request for a word replaces the first");
    Ft8Highlighter::applyExternal(list, QStringLiteral("K1ABC"), QColor(), QColor(), false, 1000);
    check(list.size() == 2 && !Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), all, c).external,
          "both colors invalid cancels the word");
    for (const char* ignored : {"", " ", "0"})
        Ft8Highlighter::applyExternal(list, QString::fromLatin1(ignored), bg, fg, false, 1000);
    check(list.size() == 2, "an empty word, a space and \"0\" are ignored");
    Ft8Highlighter::applyExternal(list, QStringLiteral("CLEARALL!"), QColor(), QColor(), false, 1000);
    check(list.isEmpty(), "CLEARALL! empties the list");

    // Last period only: it applies to that period's decodes, and goes when a newer period asks.
    Ft8Highlighter::applyExternal(list, QStringLiteral("K1ABC"), bg, fg, true, 15000);
    c.slotStartMs = 15000;
    check(Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), all, c).external, "a last-period request applies to its period");
    c.slotStartMs = 30000;
    check(!Ft8Highlighter::classify(QStringLiteral("CQ K1ABC FN42"), all, c).external,
          "... and not to a later one");
    Ft8Highlighter::applyExternal(list, QStringLiteral("W1AW"), bg, fg, false, 30000);
    check(list.size() == 1 && list[0].word == QStringLiteral("W1AW"), "a stale last-period entry is dropped by a newer request");
    for (int i = 0; i < Ft8Highlighter::kMaxExternal + 20; ++i)
        Ft8Highlighter::applyExternal(list, QStringLiteral("K%1AAA").arg(i), bg, fg, false, 30000);
    check(list.size() == Ft8Highlighter::kMaxExternal, "the list is capped");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    Fixture fx;
    testEveryRule(fx);
    testPriority(fx);
    testFilterRules(fx);
    testWinnerOnly(fx);
    testSchemes();
    testReadable();
    testEligibility(fx);
    testAllFromStation(fx);
    testOptions(fx);
    testLotwCsv();
    testExternal(fx);
    return failures == 0 ? 0 : 1;
}

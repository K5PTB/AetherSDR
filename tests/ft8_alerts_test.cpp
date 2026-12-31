#include "core/AdifParser.h"
#include "core/CtyDatParser.h"
#include "core/WorkedBefore.h"
#include "models/Ft8Alerts.h"
#include "models/Ft8Highlighter.h"
#include "models/Ft8LotwUsers.h"

#include <QCoreApplication>
#include <QFile>
#include <QSet>
#include <QTemporaryDir>

#include <cstdio>
#include <cstdlib>

// The FT8 alerts (Ft8Alerts, Ft8AlertGate, Ft8AlertTones): the category of a message against
// WSJT-X's rules, the Wanted list, the Ignore List mute, the priority, the one-alert-per-stage
// gate and the tones. Pure: no sound card is opened, no AppSettings.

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

// The log of the highlighter's test: K1ABC 20m FN42, G3ABC 40m IO91, JA1XYZ 20m (phone) PM95.
struct Fixture {
    CtyDatParser cty;
    WorkedBefore worked;
    Ft8LotwUsers lotw;
    Ft8ToolConfig::Filters filters;
    QTemporaryDir dir;
    bool workedBeforeRules = true;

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
        filters.ignoreList = {QStringLiteral("K2IGN")};
    }

    Ft8HighlightContext ctx() const
    {
        Ft8HighlightContext c;
        c.myCall = QStringLiteral("K5PTB");
        c.band = QStringLiteral("20m");
        c.worked = &worked;
        c.cty = &cty;
        c.lotw = &lotw;
        c.filters = &filters;
        c.workedBeforeRules = workedBeforeRules;
        return c;
    }
};

// Audio alerts on, with only `keys` checked.
Ft8ToolConfig::Alerts alerts(const QStringList& keys, const QStringList& wanted = {})
{
    Ft8ToolConfig::Alerts a;
    a.enabled = true;
    a.categories = keys;
    a.wanted = wanted;
    return a;
}

// Every color rule off: the alerts must not depend on the Colors page's switches.
Ft8ToolConfig::Highlight noRules()
{
    Ft8ToolConfig::Highlight h;
    for (auto& r : h.rules) r.enabled = false;
    return h;
}

QString cat(const Fixture& fx, const char* message, const Ft8ToolConfig::Alerts& a)
{
    return Ft8Alerts::category(QString::fromLatin1(message), a, noRules(), fx.ctx());
}

struct Case {
    const char* key;
    const char* applies;
    const char* doesNot;
};

void testEveryCategory(const Fixture& fx)
{
    // Log: K1ABC 20m FN42, G3ABC 40m IO91, JA1XYZ 20m (phone) PM95; band 20m.
    const Case cases[] = {
        {"myCall", "K5PTB K2ABC FN20", "K1ABC K2ABC FN20"},
        {"cq", "CQ K1ABC FN42", "K1ABC K2ABC FN42"},
        {"dxcc", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"dxccBand", "CQ G4XYZ IO91", "CQ K2ABC FN20"},
        {"continent", "CQ VK2ABC QF56", "CQ DL1ABC JO62"},
        {"continentBand", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"cqZone", "CQ VK2ABC QF56", "CQ DL1ABC JO62"},
        {"cqZoneBand", "CQ DL1ABC JO62", "CQ K2ABC FN20"},
        {"ituZone", "CQ DL1ABC JO62", "CQ G4XYZ IO91"},
        {"ituZoneBand", "CQ G4XYZ IO91", "CQ K2ABC FN20"},
        {"grid", "CQ K2ABC FN20", "CQ K2ABC FN42"},
        {"gridBand", "CQ K2ABC IO91", "CQ K2ABC FN42"},
    };
    for (const Case& c : cases) {
        const QString key = QString::fromLatin1(c.key);
        const Ft8ToolConfig::Alerts a = alerts({key});
        check(cat(fx, c.applies, a) == key, (std::string("category ") + c.key + ": applies").c_str());
        check(cat(fx, c.doesNot, a).isEmpty(), (std::string("category ") + c.key + ": does not apply").c_str());
        // Unchecked: no alert, though the message applies.
        const Ft8ToolConfig::Alerts other = alerts({QStringLiteral("wanted")});
        check(cat(fx, c.applies, other).isEmpty(),
              (std::string("category ") + c.key + ": unchecked is silent").c_str());
    }
    check(Ft8ToolConfig::Alerts::categoryKeys().size() == int(std::size(cases)) + 1,
          "the cases cover every category but Wanted (its own test)");
}

void testSwitchesAndRules(const Fixture& fx)
{
    Ft8ToolConfig::Alerts off = alerts({QStringLiteral("cq")});
    off.enabled = false;
    check(cat(fx, "CQ K1ABC FN42", off).isEmpty(), "Enable Audio Alerts off: silent");
    check(cat(fx, "CQ K1ABC FN42", alerts({})).isEmpty(), "nothing checked: silent");
    // The worked-before categories need the Decode Lists' "Show DXCC ..." as in WSJT-X.
    Fixture noDxcc;
    noDxcc.workedBeforeRules = false;
    check(cat(noDxcc, "CQ DL1ABC JO62", alerts({QStringLiteral("dxcc")})).isEmpty(),
          "Show DXCC and worked before off: no New DXCC alert");
    check(cat(noDxcc, "CQ DL1ABC JO62", alerts({QStringLiteral("cq")})) == QLatin1String("cq"),
          "Show DXCC and worked before off: CQ still alerts");
    // 73 and RR73 messages get the worked-before rules only while "also 73" is on (displaytext.cpp:505).
    Ft8ToolConfig::Highlight h = noRules();
    h.also73 = false;
    check(Ft8Alerts::category(QStringLiteral("K2ABC DL1ABC RR73"), alerts({QStringLiteral("dxcc")}), h, fx.ctx())
              .isEmpty(),
          "an RR73 message is no New DXCC alert with Highlight 73 off");
    h.also73 = true;
    check(Ft8Alerts::category(QStringLiteral("K2ABC DL1ABC RR73"), alerts({QStringLiteral("dxcc")}), h, fx.ctx())
              == QLatin1String("dxcc"),
          "an RR73 message is a New DXCC alert with Highlight 73 on");
    // Hashed or compound calls to me.
    check(cat(fx, "<K5PTB> K2ABC -10", alerts({QStringLiteral("myCall")})) == QLatin1String("myCall"),
          "a hashed call to me is My Call");
    // A message that only mentions me is not "My Call" (displaytext.cpp:638).
    check(cat(fx, "K1ABC K5PTB -10", alerts({QStringLiteral("myCall")})).isEmpty(),
          "a message FROM me is not My Call");
}

void testPriority(const Fixture& fx)
{
    const QStringList all = Ft8ToolConfig::Alerts::categoryKeys();
    // A CQ from a new DXCC, new grid: DXCC outranks Grid and CQ.
    check(cat(fx, "CQ DL1ABC JO62", alerts(all, {})) == QLatin1String("dxcc"), "new DXCC beats the rest");
    check(cat(fx, "CQ DL1ABC JO62", alerts({QStringLiteral("grid"), QStringLiteral("cq")})) == QLatin1String("grid"),
          "New Grid beats CQ");
    check(cat(fx, "CQ K1ABC FN42", alerts(all)) == QLatin1String("cq"), "a worked station's CQ is only CQ");
    check(cat(fx, "K5PTB DL1ABC JO62", alerts(all, {QStringLiteral("DL1ABC")})) == QLatin1String("myCall"),
          "My Call beats everything");
    check(cat(fx, "CQ DL1ABC JO62", alerts(all, {QStringLiteral("DL1ABC")})) == QLatin1String("wanted"),
          "Wanted beats the worked-before categories");
    check(all.first() == QLatin1String("myCall") && all.at(1) == QLatin1String("wanted") && all.last() == QLatin1String("cq"),
          "the priority list: My Call, Wanted, ..., CQ");
}

void testIgnoreMute(const Fixture& fx)
{
    const Ft8ToolConfig::Alerts a = alerts({QStringLiteral("cq"), QStringLiteral("wanted"), QStringLiteral("myCall")},
                                          {QStringLiteral("K2IGN")});
    check(cat(fx, "CQ K2IGN FN20", a).isEmpty(), "a station on the Ignore List is muted (CQ and Wanted)");
    check(cat(fx, "K5PTB K2IGN FN20", a) == QLatin1String("myCall"),
          "... except My Call, which WSJT-X does not mute");
    check(cat(fx, "CQ K2ABC FN20", a) == QLatin1String("cq"), "another station is not muted");
}

void testWanted()
{
    const auto w = [](const char* text, const char* message) {
        return Ft8Alerts::matchesWanted(QString::fromLatin1(message), Ft8Alerts::parseWanted(QString::fromLatin1(text)));
    };
    check(Ft8Alerts::parseWanted(QStringLiteral(" k1abc,vp8; ,  em13\nDX, k1abc")) ==
              QStringList({"K1ABC", "VP8;", "EM13", "DX"}),
          "the list is split at commas and spaces, upper-cased, without repeats");
    check(w("K1ABC", "CQ K1ABC FN42"), "a listed callsign");
    check(w("K1ABC", "W9XYZ K1ABC -12"), "a listed callsign, as the sender");
    check(!w("K1ABC", "K1ABC W9XYZ -12"), "a listed callsign addressed, not sending: no");
    check(!w("K1AB", "CQ K1ABC FN42"), "a call is matched whole");
    check(!w("<K1ABC>", "CQ K1ABC FN42"), "angle brackets in the list are not call text");
    check(w("EM13", "CQ W9XYZ EM13"), "a listed grid");
    check(w("EM13xx", "CQ W9XYZ EM13"), "a six-character grid is matched on its first four");
    check(!w("EM14", "CQ W9XYZ EM13"), "another grid: no");
    check(!w("EM13", "W9XYZ K1ABC -12"), "a grid needs the message to carry one");
    check(w("VP8;", "CQ VP8ABC GD18"), "a three-letter prefix");
    check(w("VK;", "CQ VK2ABC QF56"), "a two-letter prefix");
    check(!w("VP;", "CQ K1ABC FN42"), "a prefix of another country: no");
    check(!w("VP8", "CQ VP8ABC GD18"), "a prefix without ; is a call: no match of VP8ABC");
    check(w("DX", "CQ DX K1ABC FN42"), "a directional call");
    check(!w("DX", "CQ K1ABC FN42"), "no direction, no match");
    check(!w("DX", "K1ABC W9XYZ -12"), "directions only apply to CQ");
    check(!Ft8Alerts::matchesWanted(QStringLiteral("CQ K1ABC FN42"), {}), "an empty list matches nothing");
}

void testGate()
{
    Ft8AlertGate g;
    const QString cq = QStringLiteral("cq"), dxcc = QStringLiteral("dxcc"), my = QStringLiteral("myCall");
    // One stage: the highest priority of several decodes, once, at finish().
    check(g.offer(1000, 41, cq).isEmpty() && g.offer(1000, 41, QString()).isEmpty() &&
              g.offer(1000, 41, dxcc).isEmpty() && g.offer(1000, 41, cq).isEmpty(),
          "decodes of a stage are held until it ends");
    check(g.finish() == dxcc, "the highest priority of the stage wins");
    check(g.finish().isEmpty(), "nothing is due twice");
    // The next stage of the same slot: DXCC is not repeated, CQ is not played again...
    check(g.offer(1000, 46, dxcc).isEmpty() && g.offer(1000, 46, cq).isEmpty(), "a later stage offers");
    check(g.finish() == cq, "... a category already played in the slot is dropped, the next one stands");
    // ... but My Call, new in the slot, is.
    g.offer(1000, 50, my);
    check(g.finish() == my, "a category not yet played in the slot is played");
    // A new slot clears the memory.
    g.offer(16000, 41, cq);
    check(g.finish() == cq, "a new slot plays a category again");
    // A stage that is never finished is settled by the first decode of the next one.
    Ft8AlertGate h;
    h.offer(1000, 41, cq);
    check(h.offer(1000, 46, dxcc) == cq, "the first decode of a new stage settles the previous one");
    check(h.finish() == dxcc, "... and holds its own");
    // Nothing at all.
    Ft8AlertGate e;
    check(e.finish().isEmpty() && e.offer(5, 41, QString()).isEmpty() && e.finish().isEmpty(), "no decode, no alert");
    e.offer(5, 41, cq);
    e.reset();
    check(e.finish().isEmpty(), "reset forgets what is held");
}

void testTones()
{
    QSet<QByteArray> seen;
    bool allBounded = true, allAudible = true, allDistinct = true, endsQuiet = true;
    QStringList keys = Ft8ToolConfig::Alerts::categoryKeys();
    keys.append(QStringLiteral("test"));
    for (const QString& key : keys) {
        const QByteArray pcm = Ft8AlertTones::pcm(key);
        const int ms = Ft8AlertTones::durationMs(key);
        allBounded &= !pcm.isEmpty() && ms <= 1000
                      && pcm.size() == ms * Ft8AlertTones::kSampleRate / 1000 * int(sizeof(qint16));
        int peak = 0;
        const auto* p = reinterpret_cast<const qint16*>(pcm.constData());
        for (int i = 0; i < pcm.size() / 2; ++i) peak = std::max(peak, std::abs(int(p[i])));
        allAudible &= peak > 3000 && peak < 12000;   // 0.3 of full scale at most
        endsQuiet &= std::abs(int(p[0])) < 200 && std::abs(int(p[pcm.size() / 2 - 1])) < 200;
        allDistinct &= !seen.contains(pcm);
        seen.insert(pcm);
    }
    check(allBounded, "every tone exists, lasts at most a second and has the length its notes say");
    check(allAudible, "every tone is audible and not loud");
    check(endsQuiet, "every tone starts and ends at silence (no click)");
    check(allDistinct, "every category has a tone of its own");
    check(Ft8AlertTones::pcm(QStringLiteral("nonsense")).isEmpty(), "an unknown key has no tone");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    Fixture fx;
    testEveryCategory(fx);
    testSwitchesAndRules(fx);
    testPriority(fx);
    testIgnoreMute(fx);
    testWanted();
    testGate();
    testTones();
    std::printf("%s\n", failures == 0 ? "ft8_alerts_test: ok" : "ft8_alerts_test: FAILED");
    return failures == 0 ? 0 : 1;
}

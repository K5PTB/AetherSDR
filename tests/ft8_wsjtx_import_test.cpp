// FT8/FT4 tool, "Import from WSJT-X": what a WSJT-X.ini offers (Ft8WsjtxImport), on a made-up file.

#include "ft8_wsjtx_fixture.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8WsjtxImport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QSet>
#include <QSettings>
#include <QTemporaryDir>

#include <algorithm>
#include <cstdio>

using namespace AetherSDR;
namespace Fixture = Ft8WsjtxFixture;
using Item = Ft8WsjtxImport::Item;
using Scan = Ft8WsjtxImport::Scan;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

const Item* find(const Scan& scan, const char* key)
{
    for (const Item& i : scan.items)
        if (i.key == QLatin1String(key)) return &i;
    return nullptr;
}

QString theirs(const Scan& scan, const char* key)
{
    const Item* i = find(scan, key);
    return i ? i->theirs : QStringLiteral("(not listed)");
}

QString left(const Scan& scan, const char* key)
{
    for (const auto& l : scan.left)
        if (l.key == QLatin1String(key)) return l.reason;
    return QString();
}

Ft8ToolConfig with(const Scan& scan, const char* key, Ft8ToolConfig c = {})
{
    if (const Item* i = find(scan, key)) Ft8WsjtxImport::apply(c, {*i});
    c.normalize();
    return c;
}

QByteArray json(const Ft8ToolConfig& c)
{
    return QJsonDocument(Ft8ToolConfig::toDocument({}, c)).toJson(QJsonDocument::Compact);
}

struct File {
    QTemporaryDir dir;
    QString path;
    explicit File(const QByteArray& text = Fixture::contents()) : path(Fixture::write(dir.filePath(QStringLiteral("WSJT-X.ini")), text)) {}
    Scan scan(const Ft8ToolConfig& ours = {}, const char* configuration = "", bool keepsSecrets = true) const
    {
        return Ft8WsjtxImport::scan(path, QString::fromLatin1(configuration), ours, keepsSecrets);
    }
};

void whatIsListed()
{
    const File file;
    const Scan s = file.scan();
    check(s.error.isEmpty() && s.configurations == QStringList({QStringLiteral("Home"), QStringLiteral("Field")}) && s.configuration == QLatin1String("Home"),
          "the configurations, the current one first and listed");
    const Item* call = find(s, "Configuration/MyCall");
    check(call && call->page == QLatin1String("Station") && call->name == QLatin1String("My Call") && call->theirs == QLatin1String("K5TST")
              && call->ours == QLatin1String("(empty)") && call->checked && call->apply,
          "a setting that is not at WSJT-X's default, with the value here, checked");
    check(theirs(s, "Configuration/AutoGrid") == QLatin1String("on") && theirs(s, "Configuration/TxWatchdog") == QLatin1String("10")
              && theirs(s, "Configuration/TxDelay") == QLatin1String("0.3") && theirs(s, "Common/NDepth") == QLatin1String("Fast")
              && theirs(s, "MainWindow/RespondCQ") == QLatin1String("CQ: Max Dist") && find(s, "Common/NDepth")->ours == QLatin1String("Deep"),
          "a check box, numbers, and choices by name");
    check(!find(s, "Configuration/AutoLog") && !find(s, "Configuration/UDPServerPort") && !find(s, "Configuration/PSKReporter")
              && left(s, "Configuration/AutoLog").isEmpty(),
          "one at WSJT-X's default, or not in the file, is not listed anywhere");
    const Item* offset = find(s, "Common/RxFreq");
    const Item* sensitivity = find(s, "Common/FT8Sensitivity");
    check(offset && !offset->apply && !offset->checked && sensitivity && !sensitivity->apply,
          "a number that is none, or a choice there is not, cannot be chosen");
    bool sorted = true;
    for (int i = 1; i < s.items.size(); ++i)
        for (int k = 0; k < i - 1; ++k) sorted &= s.items[k].page != s.items[i].page || s.items[i - 1].page == s.items[i].page;
    check(sorted && s.items.first().page == QLatin1String("Station") && s.items.last().page == QLatin1String("Network Services"),
          "each page's settings together, in the settings window's order");

    const Scan again = file.scan(with(s, "Configuration/TxWatchdog"));
    check(find(again, "Configuration/TxWatchdog")->ours == QLatin1String("10"), "the value here is the settings window's");
}

void whatIsNot()
{
    const Scan s = File().scan();
    check(!find(s, "Configuration/AcceptUDPRequests") && left(s, "Configuration/AcceptUDPRequests").contains(QLatin1String("another program")),
          "Accept UDP requests is never offered");
    Ft8ToolConfig all;
    Ft8WsjtxImport::apply(all, s.items);
    check(!all.network.acceptRequests, "...and stays off with everything chosen");
    check(left(s, "Configuration/Rig").contains(QLatin1String("radio")) && left(s, "Configuration/CATSerialPort").contains(QLatin1String("radio"))
              && left(s, "Configuration/PTTMethod").contains(QLatin1String("radio")) && left(s, "Configuration/SoundInName").contains(QLatin1String("radio"))
              && left(s, "Common/DialFreq").contains(QLatin1String("radio")),
          "nor the radio's and the sound's");
    check(left(s, "Configuration/window/geometry") == QLatin1String("window layout") && left(s, "Common/JT65AP").contains(QLatin1String("mode"))
              && left(s, "Configuration/VHFUHF").contains(QLatin1String("mode")) && !left(s, "Configuration/SuperFox").isEmpty()
              && !left(s, "Configuration/MonitorOFF").isEmpty() && !left(s, "Configuration/HighlightOrange").isEmpty()
              && !left(s, "Configuration/SaveDir").isEmpty() && !left(s, "WideGraph/WaterfallPalette").isEmpty(),
          "nor window layout, other modes, and what is WSJT-X's only: each with its reason");
    bool once = true, others = false;
    QSet<QString> keys;
    for (const auto& l : s.left) {
        once &= !keys.contains(l.key) && !find(s, qPrintable(l.key));
        others |= l.key.startsWith(QLatin1String("MultiSettings"));
        keys.insert(l.key);
    }
    check(once && !others, "a key is listed or left out, not both; the other configuration's are not mixed in");
}

// Each plain setting of the file, away from its default. No two may end in the same place.
void everySetting()
{
    QByteArray text = "[Configuration]\n";
    const auto put = [&text](const char* keys, const char* value) {
        for (const QByteArray& k : QByteArray(keys).simplified().split(' ')) text += k + "=" + value + "\n";
    };
    const auto each = [&text](const char* keys, const char* value) {   // a value of its own
        for (const QByteArray& k : QByteArray(keys).simplified().split(' ')) text += k + "=" + value + k + "\n";
    };
    put("AutoGrid DecodesFromTop PrincipalPrefix AlwaysShowCountryNames Miles showDistance showAzimuth erase_BandActivity HighlightByMode "
        "IncludeWAEEntities OnlyFieldsSought Blacklisted Whitelisted AlwaysPass FiltersForWord2 TwoDays FiltersForWaitAndPounceOnly alert_Enabled "
        "MonitorLastUsed ForceCallFirst TxQSYAllowed set_RXtoTX clear_DXcall clear_DXgrid AlternateBindings pwrBandTxMemory pwrBandTuneMemory "
        "Individual_Contest_Name PromptToLog dBtoComments specOptoComments Log4digitGrids ZZ00 CloudLog EQSLSend BroadcastToN1MM udpWindowToFront "
        "udpWindowRestore PSKReporter PSKReporterTCPIP", "true");
    put("InsertBlank DetailedBlank DXCCEntity Tx2QSO AlternateEraseButtonBehavior Highlight73 TuneWatchdog 73TxDisable QuickCall ProgressBarRed "
        "WaitFeaturesEnabled AutoLog ContestingOnly", "false");
    put("LotWDaysSinceLastUpload TxWatchdog TuneWatchdogTime CloudLogStationID N1MMServerPort UDPServerPort UDPTTL", "42");
    put("TxDelay", "0.4");
    put("MyCall", "K5TST");
    put("MyGrid", "EM13");
    put("Field_Day_Exchange", "6A SNJ");
    put("RTTY_Exchange", "NJ");
    put("Contest_Name", "TEST");
    put("N1MMServer", "192.0.2.1");
    each("Territory1 Territory2 Territory3 Territory4 OpCall CloudLogApiUrl EQSLUser EQSLNick UDPServer", "X");
    text += "[Common]\n";
    put("FT8AP DisableClicksOnWaterfall reduceFalseDecodes HideAPInfo MultithreadedFT8decoder CQonly BypassFilters HideB4 HideToday HideIgnored "
        "HideTerritory1 HideTerritory2 HideTerritory3 HideTerritory4 IgnoreB4 IgnoreToday IgnoreIgnored AutoSeq HoldTxFreq RR73 RxAll RemoveAudioFiles",
        "true");
    put("FT8WideDXCallSearch HideFT8Dupes", "false");
    put("NDepth FT8threads NFT8Cycles FT8Sensitivity FT8DecoderStart NFT8QSORXfreqSensitivity", "1");
    put("RxFreq TxFreq", "900");
    put("OutAttenuation", "60");
    text += "[MainWindow]\nTxFirst=true\nRespondCQ=4\nSerialNumber=17\n[LogQSO]\n";
    put("SaveTxPower SaveComments SavePropMode SaveSatellite SaveSatMode SaveFreqRx", "true");
    each("TxPower LogComments PropMode Satellite SatMode FreqRx", "X");
    text += "[ExportCabrillo]\n";
    each("Location Contest Callsign Category-Operator Category-Transmitter Category-Power Category-Assisted Category-Band Claimed-Score "
         "Operators Club Name Address1 Address2", "X");
    text += "[WideGraph]\nStartFreq=400\n";

    const File file(text);
    const Scan s = file.scan();
    check(s.items.size() == 139 && s.left.isEmpty(), "every plain setting is known");
    QSet<QByteArray> results = {json({})};
    QStringList failed;
    Ft8ToolConfig all;
    for (const Item& i : s.items) {
        Ft8ToolConfig c;
        Ft8WsjtxImport::apply(c, {i});
        Ft8WsjtxImport::apply(all, {i});
        const Scan after = file.scan(c);
        const int before = int(results.size());
        results.insert(json(c));
        if (results.size() == before || !i.checked || i.ours == i.theirs || find(after, qPrintable(i.key))->ours != i.theirs) failed.append(i.key);
    }
    for (const QString& f : failed) std::printf("       %s\n", qPrintable(f));
    check(failed.isEmpty(), "each changes one setting here, not another one's, and is stored");
    const Scan after = file.scan(all);
    check(std::all_of(after.items.cbegin(), after.items.cend(), [](const Item& i) { return i.ours == i.theirs; }), "all of them together");
}

void lists()
{
    const Scan s = File().scan();
    check(with(s, "Configuration/Region").station.iaruRegion == 2 && theirs(s, "Configuration/Region") == QLatin1String("Region 2"), "the IARU region");

    const Item* freq = find(s, "Configuration/FrequenciesForRegionModes_v2");
    check(freq && freq->details.size() == 3 && freq->details.filter(QStringLiteral("Added")).size() == 2
              && freq->details.filter(QStringLiteral("Removed")).value(0).contains(QLatin1String("14.074")),
          "the frequency list, with what differs from WSJT-X's");
    Ft8ToolConfig mine;
    mine.frequencies.list = {{21074000, QStringLiteral("FT8")}, {1908000, QStringLiteral("JT65")}};
    const QList<Ft8FrequencyItem> list = with(s, "Configuration/FrequenciesForRegionModes_v2", mine).frequencies.list;
    QList<Ft8FrequencyItem> expected = Fixture::editedFrequencies();
    const Ft8FrequencyItem added = expected[expected.size() - 2];
    expected.removeIf([](const auto& i) { return i.mode != QLatin1String("FT8") && i.mode != QLatin1String("FT4") && i.mode != QLatin1String("All"); });
    check(list.size() == expected.size() + 1 && std::all_of(expected.cbegin(), expected.cend(), [&](const auto& i) { return list.contains(i); })
              && list.contains(added) && list.contains(mine.frequencies.list[1]) && std::is_sorted(list.cbegin(), list.cend(), [](auto& a, auto& b) { return a.hz < b.hz; }),
          "it replaces the FT8 and FT4 rows, with their dates and notes; another mode's row here stays");

    const Item* colors = find(s, "Configuration/DecodeHighlighting");
    check(colors && colors->theirs == QLatin1String("3 rules, 2 on") && colors->details.value(1).contains(QLatin1String("off, #00ffff")), "the highlight rules");
    mine = {};
    for (auto& r : mine.highlight.rules) if (r.key == QLatin1String("lotw")) r.color = QStringLiteral("#010203");
    const auto rules = with(s, "Configuration/DecodeHighlighting", mine).highlight.rules;
    const int first = int(std::count_if(rules.cbegin(), rules.cend(), [](const auto& r) { return Ft8ToolConfig::Highlight::isFilterRule(r.key); }));
    check(rules.size() == mine.highlight.rules.size() && first > 0 && !Ft8ToolConfig::Highlight::isFilterRule(rules.value(first).key)
              && rules.value(first) == Ft8ToolConfig::Highlight::Rule{QStringLiteral("cq"), true, QStringLiteral("#123456")}
              && rules.value(first + 1) == Ft8ToolConfig::Highlight::Rule{QStringLiteral("myCall"), false, QStringLiteral("#00ffff")}
              && rules.value(first + 2) == Ft8ToolConfig::Highlight::Rule{QStringLiteral("lotw"), true, QStringLiteral("#010203")}
              && rules.value(first + 3).key == mine.highlight.rules.value(first + 1).key,
          "in WSJT-X's order after the Filters page's, one color each: the background, or the foreground, or the one here; none is lost");

    const Ft8ToolConfig stations = with(s, "Configuration/stations");
    check(stations.frequencies.stations == QList<Ft8StationItem>({{QStringLiteral("20m"), QStringLiteral("A dipole")}, {QStringLiteral("2m"), QStringLiteral("A yagi")}}),
          "the antennas by band");
    check(with(s, "Configuration/Macros").transmit.macros == QStringList({QStringLiteral("73 TNX"), QStringLiteral("GL ES 73")}), "the macros");
    check(with(s, "Configuration/Blacklist1").filters.hideList == QStringList({QStringLiteral("K1ZZZ"), QStringLiteral("W2YYY")}), "a filter's twelve boxes as a list");
    check(with(s, "Common/pwrBandTxMemory").transmit.pwrBandTxTable == QMap<QString, int>({{QStringLiteral("20m"), 60}, {QStringLiteral("40m"), 75}}),
          "the Pwr slider by band");
    const Ft8ToolConfig font = with(s, "Configuration/DecodedTextFont");
    check(font.display.fontFamily == QLatin1String("Courier New") && font.display.fontPt == 12, "the font");
    check(with(s, "Configuration/UDPInterface").network.udpInterfaces == QStringList({QStringLiteral("en7"), QStringLiteral("en8")}), "the interfaces");

    mine = {};
    mine.filters.hideContinents = {QStringLiteral("AS")};
    mine.alerts.categories = {QStringLiteral("cq")};
    mine.alerts.wanted = {QStringLiteral("K9OLD")};
    check(with(s, "Common/HideEU", mine).filters.hideContinents == QStringList({QStringLiteral("EU"), QStringLiteral("AS")}) && !find(s, "Common/HideAN"),
          "a continent is added to those here");
    check(with(s, "Configuration/alert_DXCC", mine).alerts.categories.size() == 2 && with(s, "Configuration/alert_DXCC", mine).alerts.categories.contains(QStringLiteral("dxcc"))
              && !find(s, "Configuration/alert_CQ"),
          "an alert too");
    mine = with(s, "Configuration/HighlightOrangeCallsigns", mine);
    check(with(s, "Configuration/HighlightBlueCallsigns", mine).alerts.wanted
              == QStringList({QStringLiteral("K9OLD"), QStringLiteral("K1FOO"), QStringLiteral("W2BAR"), QStringLiteral("EM12")}),
          "both of WSJT-X's lists join the Wanted list, nothing twice");
    const auto worked = with(s, "Common/HighlightB4").highlight.rules;
    check(std::count_if(worked.cbegin(), worked.cend(), [](const auto& r) { return r.key == QLatin1String("workedBand") && r.enabled; }) == 1
              && theirs(s, "Common/HighlightB4") == QLatin1String("on") && find(s, "Common/HighlightB4")->ours == QLatin1String("off"),
          "a Highlight item of the Filters menu switches its rule on");
    check(with(s, "Common/SaveNone").saving.wav == Ft8ToolConfig::Saving::Wav::All
              && with(s, "Common/actionDontSplitALLTXT").saving.allTxt == Ft8ToolConfig::Saving::AllTxt::Monthly,
          "one of several menu items is one setting");
    check(with(s, "Common/Mode").decoder.mode == QLatin1String("FT4"), "FT4");
    const Item* hound = find(s, "Configuration/SpecialOpActivity");
    const Ft8ToolConfig::Contest contest = with(s, "Configuration/SpecialOpActivity").contest;
    check(hound && hound->theirs == QLatin1String("Hound") && hound->ours == QLatin1String("None") && hound->details.value(0).contains(QLatin1String("SuperFox"))
              && contest.enabled && contest.selected == 7,
          "the activity, and that SuperFox is not part of it");
    const File foxFile("[Configuration]\nMyCall=K1ABC\nSpecialOpActivity=true\nSelectedActivity=6\n[MainWindow]\nFoxNslots=5\nWorkDupes=true\n");
    const Scan fox = foxFile.scan();
    check(!find(fox, "Configuration/SpecialOpActivity") && left(fox, "Configuration/SpecialOpActivity").contains(QLatin1String("Fox"))
              && left(fox, "MainWindow/FoxNslots").contains(QLatin1String("Fox")) && left(fox, "MainWindow/WorkDupes").contains(QLatin1String("Fox")),
          "Fox and its options are left, and it says why");
}

void atTheDefault()
{
    QByteArray text = "[Configuration]\nMacros=TNX 73 GL\nDecodedTextFont=\"Courier,10,-1,5,50,0,0,0,0,0\"\nUDPInterface=lo0\nSelectedActivity=3\n"
                      "HighlightBlueCallsigns=\nBlacklist1=\nCloudLogApiKey=\n";
    text += Fixture::line("Region", "IARURegions::Region", [](QDataStream& s) { s << "ALL"; });
    text += Fixture::highlights(Fixture::standardHighlights());
    text += Fixture::frequencies("FrequenciesForRegionModes_v2", false, Ft8FrequencyList::defaults());
    text += Fixture::line("stations", "StationList::Stations", [](QDataStream& s) { s << quint32(0); });
    text += "[Common]\nMode=FT8\nSaveNone=true\nactionDontSplitALLTXT=true\n" + Fixture::hash("pwrBandTxMemory", {});
    const Scan s = File(text).scan();
    for (const Item& i : s.items) std::printf("       %s\n", qPrintable(i.key));
    check(s.error.isEmpty() && s.items.isEmpty() && s.left.isEmpty() && s.configurations == QStringList{QStringLiteral("Default")},
          "nothing is listed for a WSJT-X that was never set up");

    text = "[Configuration]\n" + Fixture::frequencies("FrequenciesForRegionModes", true, Ft8FrequencyList::defaults());
    check(File(text).scan().items.isEmpty(), "the older frequency list neither");
    text = "[Configuration]\n" + Fixture::highlights({});
    check(File(text).scan().items.isEmpty(), "an empty highlight list is WSJT-X's own");
}

void anotherConfiguration()
{
    const File file;
    const Scan s = file.scan({}, "Field");
    check(s.error.isEmpty() && s.configuration == QLatin1String("Field") && theirs(s, "Configuration/MyCall") == QLatin1String("K1ABC")
              && theirs(s, "Configuration/TxWatchdog") == QLatin1String("3") && !find(s, "Configuration/AutoGrid") && left(s, "Configuration/Rig").isEmpty(),
          "another configuration has its own settings only");
    const Item* freq = find(s, "Configuration/FrequenciesForRegionModes");
    check(freq && freq->apply && freq->details.size() == 3, "the older frequency list is read");
    const Item* colors = find(s, "Configuration/DecodeHighlighting");
    check(colors && !colors->apply && !colors->checked, "a list that ends too early cannot be chosen");
    check(!find(s, "Common/Mode") && left(s, "Common/Mode").contains(QLatin1String("Q65")) && !find(s, "Configuration/SpecialOpActivity")
              && !left(s, "Configuration/SpecialOpActivity").isEmpty() && !left(s, "Configuration/SelectedActivity").isEmpty(),
          "nor another mode or its activity");
    check(!file.scan({}, "Nowhere").error.isEmpty(), "a configuration that is not there");
    const Scan gradient = File("[Configuration]\n" + Fixture::highlights({{"CQ", true, {}, QBrush(QLinearGradient(0, 0, 1, 1))}})).scan();
    check(gradient.items.size() == 1 && !gradient.items.first().apply, "a color that is none");
    const Scan odd = File("[Configuration]\nRegion=R2\nDecodeHighlighting=5\nstations=x\nDecodedTextFont=\n").scan();
    check(odd.items.size() == 4 && std::none_of(odd.items.cbegin(), odd.items.cend(), [](const Item& i) { return bool(i.apply); }), "values of another kind");
    const Scan type = File("[Configuration]\n" + Fixture::line("Region", "IARURegions::Region", [](QDataStream& s) { s << "R2"; }).replace("\\x7f", "\\x5")).scan();
    check(type.items.size() == 1 && !type.items.first().apply, "nor one of another type");
}

void secrets()
{
    const File file;
    const Scan s = file.scan();
    const Item* key = find(s, "Configuration/CloudLogApiKey");
    const Item* password = find(s, "Configuration/EQSLPasswd");
    check(key && password && !key->checked && !password->checked && key->theirs == password->theirs && key->details.isEmpty()
              && !key->theirs.contains(QLatin1String("FAKE")),
          "the two secrets are not shown and not checked");
    Ft8ToolConfig c;
    const auto both = Ft8WsjtxImport::apply(c, {*key, *password});
    check(both.cloudlogApiKey == QStringLiteral("FAKE-KEY-0000") && both.eqslPassword == QStringLiteral("FAKE-PASSWORD") && c == Ft8ToolConfig{},
          "chosen, they come back for the keychain, and are not in the settings");
    const auto none = Ft8WsjtxImport::apply(c, {*find(s, "Configuration/MyCall")});
    check(!none.cloudlogApiKey && !none.eqslPassword, "not chosen, they don't");
    const Scan without = file.scan({}, "", false);
    check(!find(without, "Configuration/CloudLogApiKey") && !find(without, "Configuration/EQSLPasswd")
              && left(without, "Configuration/EQSLPasswd").contains(QLatin1String("keychain")),
          "without a keychain they are not offered");
}

void theFile()
{
    const File file;
    const auto state = [&file] {
        QFile f(file.path);
        return std::tuple(f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray(), QFileInfo(file.path).lastModified(), QDir(file.dir.path()).entryList(QDir::Files));
    };
    const auto before = state();
    file.scan();
    file.scan({}, "Field");
    check(!std::get<0>(before).isEmpty() && state() == before, "WSJT-X's file stays as it is");
    QFile::setPermissions(file.path, QFile::ReadOwner);
    check(file.scan().error.isEmpty(), "a write-protected one is read");
    QFile::setPermissions(file.path, QFile::Permissions());
    check(file.scan().error.startsWith(QLatin1String("Could not read")) || QFile(file.path).open(QIODevice::ReadOnly), "one that may not be read is said");
    QFile::setPermissions(file.path, QFile::ReadOwner | QFile::WriteOwner);

    const auto fails = [](const Scan& s) { return !s.error.isEmpty() && s.items.isEmpty() && s.left.isEmpty(); };
    check(fails(Ft8WsjtxImport::scan(file.dir.filePath(QStringLiteral("none.ini")), {}, {}, true)) && fails(Ft8WsjtxImport::scan(file.dir.path(), {}, {}, true))
              && Ft8WsjtxImport::scan(file.dir.path(), {}, {}, true).error.startsWith(QLatin1String("There is no file")),
          "no file, or a folder");
    check(fails(File("[General]\nx=1\n").scan()) && fails(File("\x01\x02 no settings").scan()) && fails(File("").scan()), "a file of something else");
    check(Ft8WsjtxImport::defaultPath().endsWith(QLatin1String("WSJT-X.ini")), "WSJT-X's own file has a place");
}

// The file as Qt writes it, which is how WSJT-X does: every text comes back as it was.
void whatQtWrites()
{
    const QStringList texts = {
        QStringLiteral("plain"), QStringLiteral("a, b"), QStringLiteral(" blanks "), QStringLiteral("semi;colon=equals"), QStringLiteral("a \"quote\" and '"),
        QStringLiteral("C:\\log\\new"), QString::fromUtf8("S\u00f8ren \u20ac \u65e5"), QStringLiteral("two\nlines\tand a tab"), QStringLiteral("@home"), QStringLiteral("@Variant(x)"), QStringLiteral("@Invalid()"), QStringLiteral("@@"),
        QString(QChar(1)) + QStringLiteral("f0"), QStringLiteral("100%"), QStringLiteral("[Common]"), QStringLiteral("#1"), QStringLiteral("a,,b")};
    QTemporaryDir dir;
    const QString path = dir.filePath(QStringLiteral("qt.ini"));
    bool same = true;
    for (const QString& text : texts) {
        QFile::remove(path);
        {
            QSettings file(path, QSettings::IniFormat);
            file.setValue(QStringLiteral("SubMode"), 3);
            file.setValue(QStringLiteral("Configuration/OpCall"), text);
            file.setValue(QStringLiteral("Configuration/Macros"), QStringList{text, QStringLiteral("x")});
            file.setValue(QStringLiteral("MultiSettings/CurrentName"), text);
            file.setValue(QStringLiteral("MultiSettings/Portable ") + QString::fromUtf8("\u00f8\u20ac") + QStringLiteral("/Configuration/OpCall"), QStringLiteral("W5OP"));
        }
        const Scan s = Ft8WsjtxImport::scan(path, {}, {}, true);
        Ft8ToolConfig c;
        Ft8WsjtxImport::apply(c, s.items);
        const bool ok = c.logging.opCall == text && c.transmit.macros == QStringList({text, QStringLiteral("x")}) && s.configuration == text
            && s.configurations.value(1) == QStringLiteral("Portable ") + QString::fromUtf8("\u00f8\u20ac") && s.left.size() == 1 && s.left.first().key == QLatin1String("SubMode");
        if (!ok) std::printf("       got \"%s\" for \"%s\"\n", qPrintable(c.logging.opCall), qPrintable(text));
        same &= ok;
    }
    check(same, "any text, list, configuration name and key that Qt wrote");
    {
        QFile::remove(path);
        QSettings file(path, QSettings::IniFormat);
        file.setValue(QStringLiteral("Configuration/Macros"), QStringList());
    }
    Ft8ToolConfig none;
    Ft8WsjtxImport::apply(none, Ft8WsjtxImport::scan(path, {}, {}, true).items);
    check(none.transmit.macros.isEmpty(), "an empty list is empty");
    const Scan windows = File("\xEF\xBB\xBF; a comment\r\n[Configuration]\r\nMyCall=K5TST\r\n;MyGrid=EM13\r\nnot a setting\r\n").scan();
    check(windows.items.size() == 1 && windows.left.isEmpty() && theirs(windows, "Configuration/MyCall") == QLatin1String("K5TST"), "Windows line ends, a comment, and a line that is nothing");
    // As older versions of Qt write it, and as a person might.
    const Scan byHand = File("[Configuration]\nOpCall=\\101\\x20ac\nMacros=73 TNX  ,  GL ES 73  \n").scan();
    check(theirs(byHand, "Configuration/OpCall") == QString::fromUtf8("A\u20ac") && with(byHand, "Configuration/Macros").transmit.macros.size() == 2
              && find(byHand, "Configuration/Macros")->details == QStringList({QStringLiteral("73 TNX"), QStringLiteral("GL ES 73")}),
          "characters by number, and blanks around a comma");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    whatIsListed();
    whatIsNot();
    everySetting();
    lists();
    atTheDefault();
    anotherConfiguration();
    secrets();
    theFile();
    whatQtWrites();
    return g_failures ? 1 : 0;
}

// FT8/FT4 tool "Import from WSJT-X", the model (Ft8WsjtxImport): the checklist built from a synthetic WSJT-X.ini
// (tests/data/ft8_wsjtx_import/WSJT-X.ini plus the binary values of ft8_wsjtx_fixture.h). Defaults are not listed,
// differences are, accept and skip work per row, a configuration is chosen, the binary values are parsed by hand, a
// secret is masked and unchecked, and the source file is never touched.

#include "ft8_wsjtx_fixture.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8WsjtxImport.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QCryptographicHash>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QTemporaryDir>

#include <cstdio>

using namespace AetherSDR;
using Item = Ft8WsjtxImport::Item;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

QByteArray sha(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256) : QByteArray();
}

const Item* find(const Ft8WsjtxImport::Scan& scan, const char* id)
{
    for (const Item& i : scan.items)
        if (i.id == QLatin1String(id)) return &i;
    return nullptr;
}

bool notImported(const Ft8WsjtxImport::Scan& scan, const char* key, const char* reasonPart)
{
    for (const auto& n : scan.notImported)
        if (n.key == QLatin1String(key)) return n.reason.contains(QLatin1String(reasonPart), Qt::CaseInsensitive);
    return false;
}

void listsDifferencesOnly()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    check(!path.isEmpty(), "the fixture is written");
    const Ft8ToolConfig mine;
    const auto scan = Ft8WsjtxImport::scan(path, QString(), mine, true);
    check(scan.ok && scan.configurations == QStringList({QStringLiteral("Default"), QStringLiteral("Second")})
              && scan.configuration == QLatin1String("Default"),
          "two configurations, the current one first, and it is the one scanned");

    // A value of each kind that differs from WSJT-X's default is a row, with WSJT-X's value and ours beside it.
    const Item* call = find(scan, "Configuration/MyCall");
    check(call && call->wsjtxValue == QLatin1String("K5TST") && call->page == QLatin1String("Station")
              && call->name == QLatin1String("My Call") && call->checkedByDefault && call->readable,
          "a string that differs is a row (My Call), checked");
    const Item* tx2qso = find(scan, "Configuration/Tx2QSO");
    check(tx2qso && tx2qso->page == QLatin1String("Decode Lists"),
          "Tx2QSO=false (Tx messages to Rx frequency window off) differs from our default and is a row");
    if (tx2qso) {
        Ft8ToolConfig off = mine;
        Ft8WsjtxImport::apply(off, {*tx2qso});
        check(!off.display.txToRxPane, "... and accepting it turns the option off");
    }
    const Item* autoGrid = find(scan, "Configuration/AutoGrid");
    check(autoGrid && autoGrid->wsjtxValue == QLatin1String("on") && autoGrid->currentValue == QLatin1String("off"),
          "a bool that differs is a row, with our current value beside it");
    const Item* watchdog = find(scan, "Configuration/TxWatchdog");
    check(watchdog && watchdog->wsjtxValue == QLatin1String("10") && watchdog->currentValue == QLatin1String("6"),
          "an int that differs is a row (Tx watchdog 10, ours 6)");
    const Item* delay = find(scan, "Configuration/TxDelay");
    check(delay && delay->wsjtxValue == QLatin1String("0.3"), "a double that differs is a row (Tx delay)");
    const Item* macros = find(scan, "Configuration/Macros");
    check(macros && macros->details == QStringList({QStringLiteral("73 TNX"), QStringLiteral("GL ES 73")}),
          "a list that differs is one row with its entries as details (Macros)");
    const Item* depth = find(scan, "Common/NDepth");
    check(depth && depth->wsjtxValue == QLatin1String("1 (Fast)"), "an int with names shows its name (Decode depth 1 Fast)");

    // At WSJT-X's default, or absent: not listed.
    check(!find(scan, "Configuration/AutoLog") && !find(scan, "Configuration/ContestingOnly") && !find(scan, "Configuration/UDPServerPort")
              && !find(scan, "Configuration/CloudLogStationID") && !find(scan, "Common/FT8AP") && !find(scan, "Common/HideAN")
              && !find(scan, "Configuration/PSKReporter") && !find(scan, "Configuration/DisableClicks"),
          "a key at WSJT-X's default (AutoLog on, port 2237, station 1, AP off, HideAN off) or absent is not listed");
    check(!find(scan, "Configuration/DecodedTextFont") || find(scan, "Configuration/DecodedTextFont")->wsjtxValue.startsWith(QLatin1String("Courier New")),
          "the font row, when listed, is the fixture's");
    const Item* font = find(scan, "Configuration/DecodedTextFont");
    check(font && font->wsjtxValue == QLatin1String("Courier New, 12"), "the font differs from \"Courier, 10\": family and size");
    check(find(scan, "Common/Mode") && find(scan, "Common/Mode")->wsjtxValue == QLatin1String("FT4"), "the FT4 mode is a row");

    // Not taken: it would transmit, or it belongs to the radio, or it is another mode's.
    check(!find(scan, "Configuration/AcceptUDPRequests") && notImported(scan, "Configuration/AcceptUDPRequests", "transmission"),
          "Accept UDP requests is never imported: it lets another program transmit");
    check(!find(scan, "Configuration/Rig") && notImported(scan, "Configuration/Rig", "radio")
              && notImported(scan, "Configuration/CATSerialPort", "radio") && notImported(scan, "Configuration/PTTMethod", "radio")
              && notImported(scan, "Configuration/SoundInName", "audio"),
          "rig, CAT, PTT and audio-device keys are listed as not imported, with the reason");
    check(notImported(scan, "Common/JT65AP", "mode"), "another mode's setting is listed as not imported (other mode)");
    check(notImported(scan, "Common/geometry", "window") && notImported(scan, "MainWindow/geometry", "window")
              && notImported(scan, "Configuration/window/geometry", "window"),
          "window geometry is listed as not imported (window layout)");
    check(notImported(scan, "Common/bh_160m", "no equivalent"), "a key with no equivalent says so");
    check(notImported(scan, "Configuration/alert_DXcall", "not built") && notImported(scan, "Configuration/SaveDir", "folder"),
          "unbuilt features and WSJT-X's own folders are listed with their reasons");
    check(!find(scan, "WideGraph/WaterfallPalette") && notImported(scan, "WideGraph/WaterfallPalette", "palette"),
          "the waterfall palette is not imported (the palettes differ)");

    // Everything the table reads is a key of WSJT-X: no key twice.
    const QStringList keys = Ft8WsjtxImport::mappedKeys();
    check(keys.size() > 200 && QSet<QString>(keys.begin(), keys.end()).size() == keys.size(),
          "the mapping table lists each WSJT-X key once");
    std::printf("mapped keys: %lld; rows in the fixture scan: %lld; not imported: %lld\n", qlonglong(keys.size()),
                qlonglong(scan.items.size()), qlonglong(scan.notImported.size()));
}

void binaryValues()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    const Ft8ToolConfig mine;
    const auto scan = Ft8WsjtxImport::scan(path, QString(), mine, true);

    const Item* region = find(scan, "Configuration/Region");
    check(region && region->readable && region->wsjtxValue == Ft8FrequencyList::regionName(2),
          "Region is parsed from its enumerator key (R2)");

    Ft8FrequencyItem added1, added2, dropped;
    Ft8WsjtxFixture::editedFrequencies(&added1, &added2, &dropped);
    const Item* freq = find(scan, "Configuration/FrequenciesForRegionModes_v2");
    check(freq && freq->readable, "the frequency list is parsed");
    if (freq) {
        int plus = 0, minus = 0;
        for (const QString& d : freq->details) { plus += d.startsWith(QLatin1String("+ ")); minus += d.startsWith(QLatin1String("- ")); }
        check(plus == 2 && minus == 1, "its details are the 2 rows added and the 1 row dropped against WSJT-X's defaults");
        Ft8ToolConfig c;
        Ft8WsjtxImport::apply(c, {*freq});
        c.normalize();
        check(c.frequencies.list.contains(added1) && c.frequencies.list.contains(added2) && !c.frequencies.list.contains(dropped),
              "applied: the added rows (with their start and end, UTC) are in the list and the dropped one is gone");
        int others = 0;
        for (const auto& i : c.frequencies.list) others += (i.mode != QLatin1String("FT8") && i.mode != QLatin1String("FT4"));
        int defaultOthers = 0;
        for (const auto& i : Ft8FrequencyList::defaults()) defaultOthers += (i.mode != QLatin1String("FT8") && i.mode != QLatin1String("FT4"));
        check(others == defaultOthers, "the other modes' rows of our list are kept");
    }

    const Item* hl = find(scan, "Configuration/DecodeHighlighting");
    check(hl && hl->readable && hl->details.size() == 16, "the highlight list is parsed: 16 rules, shown as details");
    if (hl) {
        check(hl->details.value(1).contains(QLatin1String("#00ffff")) && hl->details.value(1).contains(QLatin1String("background")),
              "a rule with both colors shows the color it takes (the background) and which it is");
        check(hl->details.value(0).contains(QLatin1String("#123456")) && hl->details.value(0).contains(QLatin1String("foreground")),
              "a rule with a foreground only takes the foreground");
        Ft8ToolConfig c;
        const QString lotwBefore = [&] { for (const auto& r : c.highlight.rules) if (r.key == QLatin1String("lotw")) return r.color; return QString(); }();
        Ft8WsjtxImport::apply(c, {*hl});
        c.normalize();
        QStringList order;
        QString myCall, cq, lotw, continent;
        bool continentOn = true;
        for (const auto& r : c.highlight.rules) {
            order.append(r.key);
            if (r.key == QLatin1String("myCall")) myCall = r.color;
            if (r.key == QLatin1String("cq")) cq = r.color;
            if (r.key == QLatin1String("lotw")) lotw = r.color;
            if (r.key == QLatin1String("continent")) { continent = r.color; continentOn = r.enabled; }
        }
        check(myCall == QLatin1String("#00ffff") && cq == QLatin1String("#123456") && !continentOn,
              "applied: colors (background, else foreground) and enabled flags");
        check(lotw == lotwBefore, "a rule with no color in WSJT-X keeps ours");
        const int firstDecode = int(order.indexOf(QLatin1String("cq")));
        check(firstDecode == 9 && order.value(10) == QLatin1String("myCall") && order.size() == Ft8ToolConfig::Highlight::ruleKeys().size(),
              "applied: WSJT-X's order, after the nine Filters rules, none lost");
    }

    const Item* st = find(scan, "Configuration/stations");
    check(st && st->readable && st->details.size() == 2 && st->details.value(1).contains(QLatin1String("116000000")),
          "Station Information is parsed (band, offset, antenna)");
    if (st) {
        Ft8ToolConfig c;
        Ft8WsjtxImport::apply(c, {*st});
        check(c.frequencies.stations.size() == 2 && c.frequencies.stations.value(1).band == QLatin1String("2m")
                  && c.frequencies.stations.value(1).offsetHz == 116000000,
              "applied: the stations");
    }
}

void secondConfiguration()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    const Ft8ToolConfig mine;
    const auto scan = Ft8WsjtxImport::scan(path, QStringLiteral("Second"), mine, true);
    check(scan.ok && scan.configuration == QLatin1String("Second"), "the second configuration can be scanned");
    const Item* call = find(scan, "Configuration/MyCall");
    check(call && call->wsjtxValue == QLatin1String("K1ABC") && !find(scan, "Configuration/AutoGrid") && !find(scan, "Configuration/OpCall"),
          "its own values are listed, not the current configuration's");
    check(find(scan, "Common/NDepth") && find(scan, "Common/NDepth")->wsjtxValue == QLatin1String("2 (Normal)")
              && find(scan, "Common/FT8AP") && find(scan, "Configuration/TxWatchdog")->wsjtxValue == QLatin1String("3"),
          "...including the keys of the Common group");
    const Item* hl = find(scan, "Configuration/DecodeHighlighting");
    check(hl && !hl->readable && !hl->checkedByDefault && !hl->apply && hl->wsjtxValue.contains(QLatin1String("could not be read")),
          "a highlight list that fails to parse is \"could not be read\", unchecked, with nothing to apply");
    const Item* freq = find(scan, "Configuration/FrequenciesForRegionModes");
    check(freq && freq->readable && !freq->details.isEmpty(), "the older frequency list (frequency, mode, region) is read");
    check(scan.notImported.isEmpty(), "the other configuration's not-imported list is its own (every key there is read)");
    const auto missing = Ft8WsjtxImport::scan(path, QStringLiteral("No such"), mine, true);
    check(!missing.ok && !missing.error.isEmpty(), "an unknown configuration is an error");
}

void secrets()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    const Ft8ToolConfig mine;
    {
        const auto scan = Ft8WsjtxImport::scan(path, QString(), mine, true);
        const Item* key = find(scan, "Configuration/CloudLogApiKey");
        const Item* pass = find(scan, "Configuration/EQSLPasswd");
        check(key && pass && !key->checkedByDefault && !pass->checkedByDefault
                  && key->secret == Ft8WsjtxImport::Secret::CloudlogApiKey && pass->secret == Ft8WsjtxImport::Secret::EqslPassword,
              "the two secrets are rows, unchecked by default");
        check(key && !key->wsjtxValue.contains(QLatin1String("FAKE")) && pass && !pass->wsjtxValue.contains(QLatin1String("FAKE"))
                  && !key->currentValue.contains(QLatin1String("FAKE")),
              "...and masked in what is shown");
        check(key && pass && !key->wsjtxValue.contains(QRegularExpression(QStringLiteral("[0-9]")))
                  && !pass->wsjtxValue.contains(QRegularExpression(QStringLiteral("[0-9]"))),
              "...without even their length");
        Ft8ToolConfig c;
        const auto secrets = Ft8WsjtxImport::apply(c, {*key, *pass});
        check(secrets.hasCloudlogApiKey && secrets.cloudlogApiKey == QLatin1String("FAKE-API-KEY-0000") && secrets.hasEqslPassword
                  && secrets.eqslPassword == QLatin1String("FAKE-EQSL-PASSWORD"),
              "accepted, they come back to the caller (for the keychain)...");
        const QByteArray json = QJsonDocument(Ft8ToolConfig::toDocument({}, c)).toJson(QJsonDocument::Compact);
        check(!json.contains("FAKE-"), "...and never reach the config's JSON");
        Ft8ToolConfig d;
        const auto none = Ft8WsjtxImport::apply(d, {*find(scan, "Configuration/MyCall")});
        check(!none.hasCloudlogApiKey && !none.hasEqslPassword, "a skipped secret returns nothing");
    }
    {
        const auto scan = Ft8WsjtxImport::scan(path, QString(), mine, false);
        check(!find(scan, "Configuration/CloudLogApiKey") && !find(scan, "Configuration/EQSLPasswd")
                  && notImported(scan, "Configuration/CloudLogApiKey", "keychain"),
              "without a keychain the secrets are not offered");
    }
}

void applyingRows()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    Ft8ToolConfig mine;
    mine.station.myCall = QStringLiteral("K9OLD");
    const auto scan = Ft8WsjtxImport::scan(path, QString(), mine, true);

    // Accept some rows, skip the others.
    QList<Item> accepted;
    for (const Item& i : scan.items)
        if (i.id == QLatin1String("Configuration/MyGrid") || i.id == QLatin1String("Common/NDepth")
            || i.id == QLatin1String("Configuration/TxDelay") || i.id == QLatin1String("Configuration/UDPServer")
            || i.id == QLatin1String("Common/RxFreq") || i.id == QLatin1String("Configuration/Macros"))
            accepted.append(i);
    check(accepted.size() == 6, "six rows picked");
    Ft8ToolConfig c = mine;
    Ft8WsjtxImport::apply(c, accepted);
    c.normalize();
    check(c.station.myGrid == QLatin1String("EM13AA") || c.station.myGrid == QLatin1String("EM13aa") || c.station.myGrid == QLatin1String("EM13"),
          "an accepted row is applied (My Grid)");
    check(c.station.myCall == QLatin1String("K9OLD") && !c.station.autoGrid && c.transmit.watchdogMinutes == 6,
          "a skipped row changes nothing (My Call, AutoGrid, Tx watchdog stay)");
    check(c.decoder.depth == 1 && c.decoder.rxOffsetHz == 1200 && c.transmit.txDelayS > 0.29 && c.transmit.txDelayS < 0.31
              && c.network.udpServer == QLatin1String("224.0.0.1") && c.transmit.macros == QStringList({QStringLiteral("73 TNX"), QStringLiteral("GL ES 73")}),
          "depth, Rx offset, Tx delay, UDP server and macros are applied");

    // Everything accepted: the other kinds land in their fields.
    Ft8ToolConfig all = mine;
    QList<Item> every;
    for (const Item& i : scan.items) if (i.checkedByDefault && i.readable) every.append(i);
    Ft8WsjtxImport::apply(all, every);
    all.normalize();
    check(all.station.autoGrid && all.logging.promptToLog && all.logging.opCall == QLatin1String("K5OP") && all.logging.cloudlog
              && all.logging.cloudlogUrl == QLatin1String("https://wavelog.example.invalid/"),
          "logging rows are applied");
    check(all.decoder.mode == QLatin1String("FT4") && all.transmit.holdTxFreq && all.transmit.txFirst && all.transmit.respondCq == 2
              && all.transmit.txOffsetHz == 1700 && all.transmit.outAttenuation == 60 && all.transmit.serialNumber == 17,
          "the main-window rows (Mode, Hold Tx Freq, Tx even/1st, respond, Tx offset, Pwr, serial number) are applied");
    check(all.fox.nSlots == 4 && all.fox.houndSort == 1 && all.contest.cabrillo.location == QLatin1String("DX")
              && all.contest.cabrillo.contest == QLatin1String("FIXTURE-TEST") && all.logging.remember.saveComments
              && all.logging.remember.comments == QLatin1String("fixture comment"),
          "Fox, Cabrillo and the Log QSO dialog's memory are applied");
    using W = Ft8ToolConfig::Saving;
    check(all.saving.wav == W::Wav::All && all.saving.allTxt == W::AllTxt::Yearly, "the save choices (several check marks) become one each");
    check(all.filters.hideListOn && all.filters.hideList == QStringList({QStringLiteral("K1ZZZ"), QStringLiteral("W2YYY")})
              && all.filters.hideContinents == QStringList({QStringLiteral("EU")}) && all.filters.cqOnly && all.filters.bypass,
          "filters: the twelve-entry list, a continent, CQ only, BP (BypassFilters)");
    bool workedBandOn = false;
    for (const auto& r : all.highlight.rules) if (r.key == QLatin1String("workedBand")) workedBandOn = r.enabled;
    check(workedBandOn && all.alerts.enabled && all.alerts.categories.contains(QStringLiteral("cq"))
              && all.alerts.categories.contains(QStringLiteral("dxcc")) && all.alerts.wanted.contains(QStringLiteral("K1FOO"))
              && all.alerts.wanted.contains(QStringLiteral("W2BAR")),
          "the Filters menu's highlight is a color rule's flag; alerts and the Wanted list are applied");
    check(all.waterfall.startHz == 200 && all.display.fontFamily == QLatin1String("Courier New") && all.display.fontPt == 12
              && all.network.udpInterfaces == QStringList({QStringLiteral("en0"), QStringLiteral("lo0")}),
          "waterfall start, font and the UDP interfaces are applied");
    check(!all.network.acceptRequests, "Accept UDP requests stays off");
}

void sourceUntouched()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    const QByteArray before = sha(path);
    const QDateTime mtime = QFileInfo(path).lastModified();
    const qint64 size = QFileInfo(path).size();
    const QStringList filesBefore = QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
    Ft8ToolConfig c;
    for (const QString& cfg : {QString(), QStringLiteral("Second")}) {
        const auto scan = Ft8WsjtxImport::scan(path, cfg, c, true);
        Ft8WsjtxImport::apply(c, scan.items);
    }
    Ft8WsjtxImport::configurations(path);
    check(!before.isEmpty() && sha(path) == before && QFileInfo(path).lastModified() == mtime && QFileInfo(path).size() == size
              && QDir(dir.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot) == filesBefore,
          "the source file is unchanged after scanning and applying (hash, time, size, no new file beside it)");

    // A read-only file reads the same.
    QFile::setPermissions(path, QFile::ReadOwner);
    const auto scan = Ft8WsjtxImport::scan(path, QString(), Ft8ToolConfig(), true);
    check(scan.ok && !scan.items.isEmpty() && sha(path) == before, "a read-only file is read, and still unchanged");
    QFile::setPermissions(path, QFile::ReadOwner | QFile::WriteOwner);

    const auto none = Ft8WsjtxImport::scan(dir.filePath(QStringLiteral("absent.ini")), QString(), Ft8ToolConfig(), true);
    check(!none.ok && !none.error.isEmpty() && Ft8WsjtxImport::configurations(dir.filePath(QStringLiteral("absent.ini"))).isEmpty(),
          "a file that is not there is an error, not a crash");
    QFile junk(dir.filePath(QStringLiteral("junk.ini")));
    junk.open(QIODevice::WriteOnly);
    junk.write("this is not an ini file\n\x01\x02\x03");
    junk.close();
    const auto empty = Ft8WsjtxImport::scan(junk.fileName(), QString(), Ft8ToolConfig(), true);
    check(!empty.ok || empty.items.isEmpty(), "a file that is no WSJT-X.ini lists nothing");
}

// "Monitor off at startup" is gone from the tool: the key is named as declined, never offered as a row.
void monitorOffIsDeclined()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    QFile f(path);
    check(f.open(QIODevice::Append), "(the fixture copy is writable)");
    f.write("\n[Configuration]\nMonitorOFF=true\n");
    f.close();
    const auto scan = Ft8WsjtxImport::scan(path, QString(), Ft8ToolConfig(), true);
    check(scan.ok && find(scan, "Configuration/MonitorOFF") == nullptr, "MonitorOFF is not offered as a row");
    check(notImported(scan, "Configuration/MonitorOFF", "starts decoding"), "...it is listed as not imported, with the reason");
    check(!Ft8WsjtxImport::mappedKeys().contains(QStringLiteral("Configuration/MonitorOFF")), "...and it is not a mapped key");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    listsDifferencesOnly();
    binaryValues();
    secondConfiguration();
    secrets();
    applyingRows();
    sourceUntouched();
    monitorOffIsDeclined();
    return g_failures ? 1 : 0;
}

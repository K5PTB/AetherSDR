// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool's stored settings. One
// compact JSON document under one AppSettings key (the AprsSettings pattern),
// written whole, so a later version's named sets and fields survive this one.

#include "Ft8MultithreadSettings.h"
#include "models/Ft8FrequencyList.h"

#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QString>
#include <QStringList>

#include <array>

namespace AetherSDR {

// Named Ft8PocConfig because core/Ft8Agent.h already owns AetherSDR::Ft8Config.
struct Ft8PocConfig {
    static constexpr int kSchema = 1;
    static constexpr const char* kSettingsKey = "Ft8Config";
    static constexpr const char* kLegacyGridKey = "Ft8PocMyGrid";   // PoC key, migrated
    static constexpr const char* kDefaultSet = "Default";

    struct Station {
        QString myCall;          // upper case
        QString myGrid;          // 4 or 6 characters, upper case
        bool autoGrid = false;   // use the radio's GPS grid when it has one
        int iaruRegion = 0;      // WSJT-X "Region": 0 All, 1, 2, 3; filters the band selector
        bool operator==(const Station&) const = default;
    } station;

    struct Decoder {
        int depth = 3;           // 1 Fast, 2 Normal, 3 Deep
        bool enableAp = false;
        QString jt9Path;         // empty: the platform default
        bool hideAp = false;     // strip a1..a9 and '?' from the displayed messages
        bool reduceFalseDecodes = false;   // WSJT-X's FDR rules (Ft8FalseDecodeFilter)
        // The Rx audio offset (WSJT-X's "RxFreq", default 1500): the Rx Frequency pane's
        // center and jt9's nfqso. Clamped inside the waterfall's Start..End (WSJT-X: 200..5000).
        int rxOffsetHz = 1500;
        // Ours (Paul, 2026-12-12): the receive audio's gain in dB, the window's "Rx" slider. WSJT-X has none: it
        // decodes whatever level the sound card gives, set outside it (for a Flex, the DAX slider). Here the audio
        // is the radio's own stream, so the window carries the control. Applied after resampling, to live audio
        // only (a replayed file is decoded as recorded, as WSJT-X decodes disk data).
        static constexpr int kMinRxGainDb = -50;
        static constexpr int kMaxRxGainDb = 20;
        int rxGainDb = 0;
        // WSJT-X's "DisableClicksOnWaterfall" (default off): a click then does not set the Rx offset.
        bool disableWaterfallClicks = false;
        // Ours (Paul, 2026-12-11), default off: a double-click on a waterfall callsign works that decode as a
        // double-click on its Band activity row does (Enable TX as "Double-click on call sets Tx enable" says).
        bool labelDoubleClick = false;
        // The Decode menu's multithreaded FT8 decoder and its parameters (WSJT-X's
        // defaults; needs jt9 3.0.2 or later). Ft8StageSchedule.h turns them into stages.
        Ft8MultithreadSettings multithread;
        QString mode = QStringLiteral("FT8");   // "FT8" or "FT4" (the FT8/FT4 window's Mode)
        bool operator==(const Decoder&) const = default;
    } decoder;

    // The display range is also the jt9 decode range (nfa/nfb).
    struct Waterfall {
        int startHz = 100;
        int endHz = 3100;
        int timeSpanS = 120;
        QString palette = QStringLiteral("glacier");
        QString levelMode = QStringLiteral("auto");   // "auto" or "manual"
        int autoOffsetDb = 3;
        int autoRangeDb = 30;
        double floorTrackS = 3.0;
        int manualBottomDb = -100;
        int manualRangeDb = 30;
        bool showLabels = true;
        QString labelKinds = QStringLiteral("all");   // "all", "cqAndMe", "meOnly"
        int labelFontPx = 11;
        bool operator==(const Waterfall&) const = default;
    } waterfall;

    // The map's live look controls (its Display panel).
    struct Map {
        int ageMinutes = 2;                 // a station leaves this long after its last decode, 1-30; 0 = Live: the last slot only
        QString show = QStringLiteral("all");   // "all", "highlighted" (a color rule matched), "cq" (last message a CQ)
        bool labels = true;                 // callsign labels on the markers
        QString view = QStringLiteral("hear");   // "hear" (stations I decode) or "heardBy" (PSK Reporter reports of me)
        // As AetherMap's: Globe off, Paths off, Day/night on, Dark map off, Brightness 100.
        bool globe = false;
        bool paths = false;                 // a line from My Grid to each station
        bool dayNight = true;               // the day/night terminator
        bool dark = false;                  // the dark basemap
        int brightness = 100;               // the basemap's brightness, 20-100 %
        bool operator==(const Map&) const = default;
    } map;

    // The Decode Lists page (WSJT-X's Settings > Display). Stored defaults are
    // WSJT-X v3.0.2's (Configuration.cpp), except the font: empty and 0 mean
    // AetherSDR's own monospace look rather than WSJT-X's "Courier, 10".
    struct Display {
        bool decodesFromTop = false;       // "DecodesFromTop"
        bool insertBlank = true;           // "InsertBlank": a separator row between periods
        bool detailedBlank = true;         // "DetailedBlank": ... with the period's time stamp
        bool showDxcc = true;              // "DXCCEntity": the Country column
        bool principalPrefix = false;      // "PrincipalPrefix"
        bool dxccAllMessages = false;      // "AlwaysShowCountryNames": not only on CQs
        bool miles = false;                // "Miles"
        bool showDistance = false;         // "showDistance"
        bool showAzimuth = false;          // "showAzimuth"
        bool eraseOnBandChange = false;    // "erase_BandActivity"
        bool alternateErase = true;        // "AlternateEraseButtonBehavior"
        bool txToRxPane = true;            // "Tx2QSO": "Tx messages to Rx frequency window"
        QString fontFamily;                // "DecodedTextFont"; empty: the default monospace
        int fontPt = 0;                    // 0: the default size
        bool operator==(const Display&) const = default;
    } display;

    // The Colors page (WSJT-X's Settings > Colors): the 16 highlight rules in
    // priority order, the options that change what a rule means, and the
    // Logbook of the World users list. Each rule has ONE color (WSJT-X's
    // foreground/background pair cannot show on the waterfall or the map): the
    // WSJT-X background, or its foreground where a scheme has no background.
    // Stored defaults are WSJT-X v3.0.2's (models/DecodeHighlightingModel.cpp
    // "Default 1", Configuration.cpp).
    struct Highlight {
        struct Rule {
            QString key;          // stable id, one of ruleKeys()
            bool enabled = false;
            QString color;        // "#rrggbb": the one color of the rule, in all three views
            bool operator==(const Rule&) const = default;
        };
        QList<Rule> rules = scheme1();   // first enabled match wins, in this order
        bool byMode = false;             // "HighlightByMode": worked means worked in this mode
        bool includeWae = false;         // "IncludeWAEEntities": WAE entities have their own name and are worked apart
        bool onlyFields = false;         // "OnlyFieldsSought": a new grid is a new grid field
        bool also73 = true;              // "Highlight73": 73 and RR73 messages are highlighted too
        // Not in WSJT-X: the worked-before and LoTW rules judge the sender of ANY message, not only
        // of CQ / QRZ (and 73 / RR73); the grid rules still need a grid, "CQ in message" stays CQ-only.
        bool allFromStation = false;
        QString lotwUrl = QStringLiteral("http://lotw.arrl.org/lotw-user-activity.csv");
        int lotwDays = 365;              // "LotWDaysSinceLastUpload"
        bool operator==(const Highlight&) const = default;

        // WSJT-X's two schemes, "Default 1" and "Default 2", in their own order.
        static QList<Rule> scheme1();
        static QList<Rule> scheme2();
        // Every stable id: WSJT-X's 16 ("myCall", "continent", "continentBand", "cqZone", ...)
        // and then the Filters menu's highlight items ("workedBand", "worked" (any band; ours, not WSJT-X's), "workedToday", "ignored",
        // "territory1".."territory4", "whitelist"), which are rules like the others, FIRST in the
        // default order (they outrank decode highlighting, as in WSJT-X); each id with WSJT-X's name (the extras with its menu's wording).
        static constexpr int kWsjtxRules = 16;
        static const QStringList& ruleKeys();
        static QString ruleName(const QString& key);
        // One of the Filters menu's highlight rules (worked before, ignore list,
        // territories, whitelist), which outrank WSJT-X's decode highlighting.
        static bool isFilterRule(const QString& key);
        // A rule's "Default 1" color; empty for an unknown key.
        static QString defaultColor(const QString& key);
    } highlight;

    // The Filters page (WSJT-X's Settings > Filters and its Filters menu). Stored
    // defaults are WSJT-X v3.0.2's (Configuration.cpp, mainwindow.cpp): everything off, the
    // lists empty. WSJT-X keeps twelve fixed entries per list; these are open lists. The
    // highlight half of the Filters menu is in `highlight` (extra rules).
    struct Filters {
        static constexpr int kMaxEntries = 100;      // per list
        bool hideListOn = false;                     // "Blacklisted": hide messages containing an entry
        QStringList hideList;                        // "Blacklist1-12"
        bool showOnlyOn = false;                     // "Whitelisted": show only messages containing an entry
        QStringList showOnly;                        // "Whitelist1-12"
        bool alwaysPassOn = false;                   // "AlwaysPass"
        QStringList alwaysPass;                      // "Pass1-12"
        bool callingOnly = false;                    // "FiltersForWord2": match the calling station's call only
        bool twoDays = false;                        // "TwoDays": "worked today" also means yesterday (UTC)
        std::array<QString, 4> territory;            // "Territory1-4": text found in the country name
        bool hideWorkedBand = false;                 // "HideB4": worked before on this band
        bool hideWorkedToday = false;                // "HideToday"
        bool hideIgnored = false;                    // "HideIgnored"
        QStringList hideContinents;                  // "HideEU" ... "HideAN", as "EU", "NA", ...
        std::array<bool, 4> hideTerritory{};         // "HideTerritory1-4"
        QStringList ignoreList;                      // WSJT-X's ignore.list file
        bool cqOnly = false;                         // "CQonly" (the Band Activity chip)
        // "BypassFilters" (the BP chip): the filters below stop hiding decodes and stop keeping them out of the picks;
        // CQ only is not bypassed (mainwindow.cpp:2705, 8454).
        bool bypass = false;
        // "FiltersForWaitAndPounceOnly" (Configuration.cpp:2649): a filtered decode stays on screen, and the
        // filters only keep it out of the Wait and pounce picks (CQ: First and the others).
        bool forWaitAndPounceOnly = false;
        // The "Ignore" items of WSJT-X's Filters menu (mainwindow.cpp:1640-1642, 2975-3012): a station that
        // is worked before on the band ("IgnoreB4", only while Enable Tx or pounce is on), worked today
        // ("IgnoreToday") or on the Ignore List ("IgnoreIgnored") is never picked or answered by the picks.
        bool ignoreWorkedBand = false;
        bool ignoreWorkedToday = false;
        bool ignoreIgnored = false;
        bool operator==(const Filters&) const = default;

        // The seven continents WSJT-X can hide, in its menu's order.
        static const QStringList& continents();
    } filters;

    // The Frequencies page (WSJT-X's Settings > Frequencies). The working list is
    // WSJT-X v3.0.2's built-in one until it is edited: it is stored only when it
    // differs from the defaults (toDocument), and "Reset to WSJT-X defaults" makes
    // it equal again. Station Information is stored for PSK Reporter's antenna field.
    struct Frequencies {
        QList<Ft8FrequencyItem> list = Ft8FrequencyList::defaults();
        QList<Ft8StationItem> stations;   // WSJT-X's default: none
        bool operator==(const Frequencies&) const = default;
    } frequencies;

    // The Transmit page, the Tx Macros page, and the main-window checkboxes WSJT-X persists.
    // Stored defaults are WSJT-X v3.0.2's (Configuration.cpp:2486-2683, mainwindow.cpp:1714-1963).
    struct Transmit {
        bool monitorLastUsed = false;   // "MonitorLastUsed": Start tunes to the last dial used
        qint64 lastDialHz = 0;          // the dial when the tool last stopped; 0: none yet
        bool singleDecode = false;      // "SingleDecode" (:2639): jt9's nexp_decode += 32 (FST4 only)
        int watchdogMinutes = 6;        // "TxWatchdog" (:2625); 0 = Disabled
        bool tuneWatchdog = true;       // "TuneWatchdog" (:2626)
        int tuneWatchdogS = 90;         // "TuneWatchdogTime" (:2627)
        bool disableTxAfter73 = true;   // "73TxDisable" (:2622)
        // "After73" (:2504) and "IDint" (:2481): stored so a later import keeps them. WSJT-X sends no CW ID
        // in FT8 or FT4 (mainwindow.cpp:7673), so nothing here is ever acted on.
        bool cwIdAfter73 = false;
        int cwIdIntervalMin = 0;
        bool quickCall = true;          // "QuickCall" (:2621): a double-click on a call enables Tx
        bool forceCall1st = false;      // "ForceCallFirst" (:2623)
        bool allowTxQsy = false;        // "TxQSYAllowed" (:2505)
        bool rxToTxAfterQso = false;    // "set_RXtoTX" (:2685)
        bool clearDxCall = false;       // "clear_DXcall" (:2681)
        bool clearDxGrid = false;       // "clear_DXgrid" (:2683)
        bool progressRed = true;        // "ProgressBarRed" (:2506)
        bool alternateBindings = false; // "AlternateBindings" (:2624)
        double txDelayS = 0.2;          // "TxDelay" (:2486), 0 to 0.5 s
        // The main window's own boxes (mainwindow.cpp:1714, 1885, 1548, 1723, 1901, 1963).
        bool autoSeq = false;           // "AutoSeq"
        // "RespondCQ" (mainwindow.cpp:1481, 1723): the respond combo, 0 "CQ: None", 1 "CQ: First", 2 "CQ: Max Dist",
        // 3 "CQ: Max dB", 4 "CQ: Min dB" (Ft8Respond). A stored "call1st" of an earlier version reads as 1.
        int respondCq = 0;
        bool waitFeatures = true;       // "WaitFeaturesEnabled" (Configuration.cpp:2633)
        bool holdTxFreq = false;        // "HoldTxFreq"
        bool txFirst = false;           // "TxFirst": Tx even/1st
        bool sendRR73 = false;          // "RR73"
        int txOffsetHz = 1500;          // "TxFreq"
        QStringList macros = {QStringLiteral("TNX 73 GL")};   // "Macros" (:2509)
        // The Pwr slider (item 12g): "OutAttenuation" (mainwindow.cpp:1975), tenths of a dB, 0..450; and
        // "Remember power settings by band" (Configuration.cpp:2678-2679) with its per-band tables
        // ("pwrBandTxMemory", "pwrBandTuneMemory", mainwindow.cpp:1994-1995), keyed by band name.
        int outAttenuation = 0;
        bool pwrBandTxMemory = false;
        bool pwrBandTuneMemory = false;
        // The serial number box (item 14): "SerialNumber" (mainwindow.cpp:1485, 1729), 1..4095.
        int serialNumber = 1;
        // Item 19, a PROTOTYPE: how a message becomes tones. "ft8code" runs WSJT-X's ft8code (the default and the
        // reference), "internal" packs in process (Ft8Pack77), "both" does both and refuses on any difference.
        QString encoder = QStringLiteral("ft8code");
        QMap<QString, int> pwrBandTxTable;
        QMap<QString, int> pwrBandTuneTable;
        bool operator==(const Transmit&) const = default;
    } transmit;

    // The Saving page (WSJT-X's Save menu): the .wav of each slot, and ALL.TXT. Stored defaults
    // are WSJT-X v3.0.2's (mainwindow.cpp:1867-1870, 1832-1835): Save None, no cleanup,
    // ALL.TXT not split. WSJT-X keeps ALL.TXT in its log directory and the .wav files in its
    // "save" directory (Configuration.cpp:1819); an empty path here means the same split under
    // the app's data location: <data>/ft8 and <data>/ft8/save (Ft8Saver::defaultAllTxtDir).
    struct Saving {
        enum class Wav { None, Decoded, All };                        // "SaveNone", "SaveDecoded", "SaveAll"
        enum class AllTxt { NoSplit, Yearly, Monthly, Disabled };     // "actionDontSplitALLTXT" ...
        Wav wav = Wav::None;
        bool removeOld = false;            // "RemoveAudioFiles": delete our .wav files older than 30 days
        AllTxt allTxt = AllTxt::NoSplit;
        QString saveDir;                   // the .wav directory; empty: the default
        QString allTxtDir;                 // the ALL.TXT directory; empty: the default
        bool operator==(const Saving&) const = default;
    } saving;

    // The Network Services page's UDP server (WSJT-X's Settings > Reporting > UDP Server).
    // Stored defaults are WSJT-X v3.0.2's (Configuration.cpp:2663-2672): 127.0.0.1 port 2237, the
    // loopback interface, a hop count of 1, requests not accepted. Set the server to a multicast
    // group such as 224.0.0.1 to reach other listeners (and AetherSDR's own WSJT-X spot listener).
    struct Network {
        QString udpServer = QStringLiteral("127.0.0.1");   // "UDPServer": an address or a host name; empty: off
        int udpPort = 2237;                // "UDPServerPort": 0 sends nothing
        QStringList udpInterfaces;         // "UDPInterface": outgoing interfaces for a multicast group; empty: loopback
        int udpTtl = 1;                    // "UDPTTL": multicast hop count
        bool acceptRequests = false;       // "AcceptUDPRequests"
        bool notify = false;               // "udpWindowToFront": an accepted request brings the window forward
        bool restoreWindow = false;        // "udpWindowRestore": ... and restores it when minimized
        bool operator==(const Network&) const = default;
    } network;

    // The Logging page (WSJT-X's Settings > Reporting > Logging, Configuration.cpp:2585-2612, 2653-2672
    // and the Log QSO dialog's own memory, widgets/logqso.cpp:131-212). Stored defaults are WSJT-X
    // v3.0.2's. The Cloudlog / Wavelog API key and the eQSL password are NOT here: they live in the
    // system keychain (Ft8LogSecrets) and never reach this document.
    struct Logging {
        bool promptToLog = false;          // "PromptToLog" (:2608)
        bool autoLog = true;               // "AutoLog" (:2609)
        bool contestingOnly = true;        // "ContestingOnly" (:2610)
        QString opCall;                    // "OpCall" (:2662): the operator, when not the station call
        bool logAsRtty = false;            // "toRTTY" (:2585)
        bool reportInComments = false;     // "dBtoComments" (:2586)
        bool log4DigitGrids = false;       // "Log4digitGrids" (:2612)
        bool zz00 = false;                 // "ZZ00" (:2611): log ZZ00 for a missing grid
        bool specOpInComments = false;     // "specOptoComments" (:2587): the activity's name goes in the comments
        // Not in WSJT-X (Paul, 2026-12-11): a logged QSO is also appended to the app's ADIF log, the file chosen in
        // SpotHub > Display that the spot colors and these highlights read, so it is current without a re-export.
        bool addToAppLog = true;
        bool cloudlog = false;             // "CloudLog" (:2653)
        QString cloudlogUrl;               // "CloudLogApiUrl" (:2654)
        int cloudlogStationId = 1;         // "CloudLogStationID" (:2656)
        bool eqsl = false;                 // "EQSLSend" (:2503)
        QString eqslUser;                  // "EQSLUser" (:2500)
        QString eqslNick;                  // "EQSLNick" (:2502): the QTH nickname
        bool n1mm = false;                 // "BroadcastToN1MM" (:2669)
        QString n1mmServer = QStringLiteral("127.0.0.1");   // "N1MMServer" (:2667)
        int n1mmPort = 2333;               // "N1MMServerPort" (:2668)
        // What the Log QSO dialog remembers between QSOs (logqso.cpp loadSettings / storeSettings).
        struct Remember {
            bool saveTxPower = false;      // "SaveTxPower"
            bool saveComments = false;     // "SaveComments"
            bool savePropMode = false;     // "SavePropMode"
            bool saveSatellite = false;    // "SaveSatellite"
            bool saveSatMode = false;      // "SaveSatMode"
            bool saveFreqRx = false;       // "SaveFreqRx"
            QString txPower;               // "TxPower"
            QString comments;              // "LogComments"
            QString propMode;              // "PropMode": an ADIF id, "SAT" ...
            QString satellite;             // "Satellite"
            QString satMode;               // "SatMode"
            QString freqRx;                // "FreqRx"
            bool operator==(const Remember&) const = default;
        } remember;
        bool operator==(const Logging&) const = default;
    } logging;

    // The Special Operating Activity page (item 14), FT8 / FT4 activities only: NA VHF, EU VHF, ARRL Field Day,
    // FT Roundup messages, WW Digi, ARRL Digi. Stored defaults are WSJT-X v3.0.2's (Configuration.cpp:2351-2353,
    // 2644-2645, 2657): no activity, the first one ("NA VHF") selected, the exchanges empty. Q65 Pileup, Fox and
    // Hound (ids 9, 6, 7): Fox and Hound are activities here (item 15), Q65 Pileup is kept as stored and activity() says None for it.
    struct Contest {
        bool enabled = false;               // "SpecialOpActivity": the group box
        int selected = 1;                   // "SelectedActivity": WSJT-X's SpecialOperatingActivity id
        QString fieldDayExchange;           // "Field_Day_Exchange": "6A SNJ"
        QString rttyExchange;               // "RTTY_Exchange": "NJ", "DX", "#", "0001"
        QString contestName;                // "Contest_Name", at most 4 characters, upper case
        bool individualContestName = false; // "Individual_Contest_Name": CQ <name> and the comments use it
        bool nccc = false;                  // "NCCC_Sprint": stored; the FT4 sprint sequencing is not ported
        // The Export Cabrillo dialog's memory (widgets/ExportCabrillo.cpp:27-56), one string per field.
        struct Cabrillo {
            QString location, contest, callsign, categoryOperator, categoryTransmitter, categoryPower,
                categoryAssisted, categoryBand, claimedScore, operators, club, name, address1, address2;
            bool operator==(const Cabrillo&) const = default;
        } cabrillo;
        bool operator==(const Contest&) const = default;
    } contest;

    // The FT8 DXpedition mode (item 15: Fox and Hound, not SuperFox): the options WSJT-X keeps in its own
    // settings (mainwindow.cpp:1483-1487, 1535, 1724-1732, 1886). Defaults are readSettings'.
    struct Fox {
        static constexpr int kMaxSlots = 5;        // sbNslots 1..5
        static constexpr int kMinList = 5;         // sbNlist 5..100
        static constexpr int kMaxList = 100;
        static constexpr int kSortCount = 8;       // Random, Call, Grid, S/N (dB), Distance, Age, Continent, Score
        int nSlots = 3;                            // "FoxNslots": Tx slots at once
        int nList = 12;                            // "FoxNlist": Hounds shown in the callers list
        int houndSort = 3;                         // "HoundSort"
        bool workDupes = false;                    // "WorkDupes" (Allow Dupes)
        bool rxAll = false;                        // "RxAll": a Hound's "Rx All Freqs", a Fox's "Show Already Worked"
        QString freeText;                          // "FoxTextMsg": the Fox's free text message, 13 characters
        bool operator==(const Fox&) const = default;
    } fox;

    // The Network Services page's PSK Reporter group (WSJT-X's Settings > Reporting). Stored defaults
    // are WSJT-X v3.0.2's (Configuration.cpp:2498-2499, PSKReporter.cpp:34-35): off, UDP, and
    // report.pskreporter.info port 4739. The host and port have no control in the settings window: they
    // exist so the tests can point the spotter at a localhost socket, and so a hand edit can too.
    struct PskReporter {
        static constexpr const char* kDefaultHost = "report.pskreporter.info";
        static constexpr int kDefaultPort = 4739;
        bool enabled = false;                          // "PSKReporter": spot decodes
        bool tcp = false;                              // "PSKReporterTCPIP"
        QString host = QLatin1String(kDefaultHost);    // hidden
        int port = kDefaultPort;                       // hidden
        bool operator==(const PskReporter&) const = default;
    } pskReporter;

    // The Alerts page (WSJT-X's Settings > Alerts). Stored defaults are WSJT-X v3.0.2's
    // (Configuration.cpp:2686-2701): audio alerts off and every category off. `categories` holds
    // the keys of the checked ones, in priority order (categoryKeys()); "DX Call or DX Grid" and
    // "Message received" have no key until they work. `wanted` is WSJT-X's "Highlight orange" and
    // "Highlight blue" lists in one: entries are a callsign, a grid, a 2-3 letter prefix ending
    // in ';' or the directional word of a "CQ DX ..." call.
    struct Alerts {
        static constexpr int kMaxWanted = 200;
        // Every category, highest priority first: the order WSJT-X plays them in (displaytext.cpp
        // AudioAlerts), with Wanted ahead of the rest as WSJT-X plays it at once
        // (mainwindow.cpp:7215) rather than on the period timer.
        static const QStringList& categoryKeys();
        static QString categoryName(const QString& key);   // WSJT-X's label for it
        bool enabled = false;              // "alert_Enabled"
        QStringList categories;            // "alert_CQ", "alert_MyCall", "alert_DXCC" ...
        QStringList wanted;                // "HighlightOrangeCallsigns" / "HighlightBlueCallsigns"
        bool operator==(const Alerts&) const = default;
    } alerts;

    // Clamps every field to its documented range and cases call and grid.
    void normalize();
    bool operator==(const Ft8PocConfig&) const = default;

    // Pure (no AppSettings), for tests. fromDocument reads the active set,
    // defaults for anything absent or invalid. toDocument overwrites only the
    // fields this version owns inside `existing`, keeping other sets, unknown
    // keys and a newer schema number.
    static Ft8PocConfig fromDocument(const QJsonObject& doc);
    static QJsonObject toDocument(const QJsonObject& existing, const Ft8PocConfig& cfg);

    // AppSettings wrappers.
    static Ft8PocConfig load();   // migrates kLegacyGridKey when no document exists yet
    void save() const;         // one setValue, drops the legacy key, then AppSettings::save()
};

} // namespace AetherSDR

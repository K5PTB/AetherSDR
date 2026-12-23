// The FT8/FT4 window, offscreen, with a stand-in decoder: what a decode does in the panes, on the waterfall and
// on the map, the band and mode controls, the layout it remembers, and that it decodes only while it is open.
// No radio, audio device or jt9; the UDP server talks to a loopback socket.
#include "core/AppSettings.h"
#include "core/DxccColorProvider.h"
#include "core/PskReporterClient.h"
#include "gui/Ft8WaterfallWidget.h"
#include "gui/Ft8Window.h"
#include "gui/map/MapDisplayWidget.h"
#include "core/ThemeManager.h"
#include "models/BandSettings.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8WsjtxCredit.h"
#include "models/RadioModel.h"

#include "Ft8WindowTestSupport.h"
#include "OfflineMapNetwork.h"
#include "TestSettingsProfile.h"

#include <QCheckBox>
#include <QApplication>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QHeaderView>
#include <QLabel>
#include <QSignalSpy>
#include <QSplitter>
#include <QTemporaryDir>
#include <QToolButton>

#include <cstdio>

namespace AetherSDR {
// Never on the network: start() runs, and reports come from the test.
class PskReporterClientTestAccess {
public:
    static void offline(PskReporterClient& c, const QString& cacheDir)
    {
        c.m_offline = true;
        c.m_cacheDirectoryOverride = cacheDir;
    }
    static void live(PskReporterClient& c, const QByteArray& json) { c.handleMqttMessage(QString(), json); }
    static bool sentOnly(const PskReporterClient& c) { return c.m_sentOnly; }
};
} // namespace AetherSDR

using namespace AetherSDR;

namespace {

struct Report {
    const char* receiver;
    const char* locator;
    const char* sender;
    const char* mode;
    qint64 hz;
    int snr;           // -999: none
    qint64 at;
    qint64 txStart = 0;
};

QByteArray json(const Report& r)
{
    QJsonObject o{{QStringLiteral("f"), double(r.hz)}, {QStringLiteral("md"), QLatin1String(r.mode)},
                  {QStringLiteral("t"), double(r.at)}, {QStringLiteral("sc"), QLatin1String(r.sender)},
                  {QStringLiteral("rc"), QLatin1String(r.receiver)}, {QStringLiteral("rl"), QLatin1String(r.locator)}};
    if (r.snr != -999) { o.insert(QStringLiteral("rp"), r.snr); }
    if (r.txStart > 0) { o.insert(QStringLiteral("t_tx"), double(r.txStart)); }
    return QJsonDocument(o).toJson(QJsonDocument::Compact);
}

QLabel* mapSummary(QWidget& w)
{
    for (QLabel* l : w.findChildren<QLabel*>()) {
        if (l->accessibleName() == QLatin1String("FT8 map summary")) { return l; }
    }
    return nullptr;
}

// The Sent view: whose reports, on which band and mode, how old, and when the client runs.
void sentView(Ft8ReceiveModel& model, DxccColorProvider& dxcc)
{
    QTemporaryDir cache;
    PskReporterClient client;
    PskReporterClientTestAccess::offline(client, cache.path());
    Ft8ToolConfig c = model.config();
    c.map = {};
    c.decoder.mode = QStringLiteral("FT8");
    c.map.ageMinutes = 30;
    c.station.myCall = QStringLiteral("VP2E/K1ABC");
    model.setConfig(c);
    Ft8Window window(&model, &dxcc);
    window.setMapBandWithoutSlice(QStringLiteral("20m"));
    window.setHeardByClient(&client);
    check(!client.isRunning(), "Sent: nothing is asked of PSK Reporter before the window opens");
    window.show();
    window.startMonitoringAtOpen();
    check(client.isRunning() && client.callsign() == QLatin1String("VP2E/K1ABC") && PskReporterClientTestAccess::sentOnly(client)
              && client.lookbackSeconds() == 1800,
          "Sent: with the window open, the reports of my whole call are asked for, 30 minutes back, and no others");

    auto* chip = window.findChild<QToolButton*>(QStringLiteral("ft8MapViewBtn"));
    auto* map = window.findChild<MapDisplayWidget*>();
    QLabel* sub = mapSummary(window);
    QVector<MapDisplayWidget::Marker> shown;
    const auto calls = [&] {
        settle(320);   // a tick
        shown = map->markers();
        QStringList out;
        for (const auto& m : shown) { out.append(m.id); }
        return out;
    };
    check(chip && chip->text() == QLatin1String("Heard"), "the map starts with the stations heard");
    const qint64 now = QDateTime::currentSecsSinceEpoch();
    for (const Report& r : std::initializer_list<Report>{
             {"G3AAA", "IO91", "VP2E/K1ABC", "FT8", 14074600, -12, now - 120},
             {"G3AAA", "IO91", "VP2E/K1ABC", "FT8", 14074600, -3, now - 30},
             {"DL1BBB", "JO62", "VP2E/K1ABC", "FT8", 14074600, -22, now - 60},
             {"LA1GGG", "JO59", "VP2E/K1ABC", "FT8", 14074600, -999, now - 60},
             {"F1CCC", "JN18", "W1AW", "FT8", 14074600, -5, now - 60},
             {"I1DDD", "JN45", "VP2E/K1ABC", "FT8", 7074500, -5, now - 60},
             {"OH1EEE", "KP20", "VP2E/K1ABC", "FT4", 14080000, -5, now - 60},
             {"SM1FFF", "", "VP2E/K1ABC", "FT8", 14074600, -5, now - 60},
             {"<b>EA1</b>", "IN73", "VP2E/K1ABC", "FT8", 14074600, -5, now - 600}}) {
        PskReporterClientTestAccess::live(client, json(r));
    }
    check(calls().isEmpty(), "...and a report does not put one there");
    chip->click();
    check(chip->text() == QLatin1String("Sent") && model.config().map.view == QLatin1String("heardBy"), "a click shows Sent, and it is kept");
    check(calls() == QStringList({QStringLiteral("BEA1/B"), QStringLiteral("DL1BBB"), QStringLiteral("G3AAA"), QStringLiteral("LA1GGG")}),
          "Sent: the stations that reported my signal on this band and in this mode, with a locator; no markup from a name");
    check(sub && sub->text() == QLatin1String("4 stations, last 30 min"), "...counted above the map");
    check(shown.value(2).tooltip.startsWith(QLatin1String("G3AAA  -3 dB\nheard me on 14.075 MHz")), "...each with its latest report");
    check(shown.value(3).tooltip.contains(QLatin1String("SNR not reported")), "...or none");
    const auto token = [](const char* t) { return ThemeManager::instance().color(QString::fromLatin1(t)); };
    check(shown.value(2).color == token("color.map.snr.good") && shown.value(1).color == token("color.map.snr.faint"),
          "...in the color of its SNR");
    window.setMapBandWithoutSlice(QStringLiteral("40m"));
    check(calls() == QStringList(QStringLiteral("I1DDD")), "a change of band shows that band's reports at once");
    window.setMapBandWithoutSlice(QStringLiteral("20m"));
    c = model.config();
    c.map.ageMinutes = 5;
    c.map.paths = true;
    model.setConfig(c);
    PskReporterClientTestAccess::live(client, json({"DL1BBB", "JO62", "VP2E/K1ABC", "FT8", 14074600, -8, now}));
    check(calls() == QStringList({QStringLiteral("DL1BBB"), QStringLiteral("G3AAA"), QStringLiteral("LA1GGG")}),
          "a report older than the stay is not shown");
    check(shown.value(0).tooltip.contains(QLatin1String("-8 dB")) && shown.value(0).hasPathOrigin, "a new report replaces the station's old one, with a path");
    c.map.ageMinutes = 0;
    model.setConfig(c);
    window.setMapBandWithoutSlice(QStringLiteral("40m"));
    window.setMapBandWithoutSlice(QStringLiteral("20m"));
    check(calls().isEmpty() && sub->text() == QLatin1String("0 stations, Live"), "Live, before my first over: none");
    auto* mode = window.findChild<QComboBox*>(QStringLiteral("ft8Mode"));
    c.map.ageMinutes = 30;
    model.setConfig(c);
    mode->setCurrentText(QStringLiteral("FT4"));
    emit mode->activated(mode->currentIndex());
    check(calls() == QStringList(QStringLiteral("OH1EEE")), "a change of mode shows that mode's reports");
    mode->setCurrentText(QStringLiteral("FT8"));
    emit mode->activated(mode->currentIndex());

    c = model.config();
    c.station.myCall = QStringLiteral("K1ABC");
    model.setConfig(c);
    check(calls().isEmpty() && client.isRunning() && client.callsign() == QLatin1String("K1ABC"), "a new My Call: its reports, not the old call's");
    c.station.myCall.clear();
    model.setConfig(c);
    check(calls().isEmpty() && !client.isRunning() && sub->text() == QLatin1String("My Call is not set"),
          "no My Call: nothing is asked for, and the map says why");
    c.station.myCall = QStringLiteral("K1ABC");
    model.setConfig(c);
    settle(320);
    chip->click();
    check(chip->text() == QLatin1String("Heard") && client.isRunning() && sub->text().contains(QLatin1String("station")),
          "back to Heard: the client goes on, for the next click");
    window.close();
    check(!client.isRunning(), "closing the window stops it");
    settle(320);
    check(!client.isRunning(), "...for good");
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    TestSettingsProfile profile(QStringLiteral("ft8-window"));
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    OfflineMapNetwork offline;
    UdpPeer peer;
    AppSettings::instance().load();
    {
        Ft8ToolConfig c;
        c.station.myCall = QStringLiteral("K1ABC");
        c.station.myGrid = QStringLiteral("FN42");
        c.saving.allTxt = Ft8ToolConfig::Saving::AllTxt::Disabled;
        c.network.udpPort = peer.socket.localPort();
        c.network.acceptRequests = true;
        c.save();
        // A LoTW list of today: the window doesn't download one.
        QFile lotw(Ft8LotwUsers::cachePath());
        check(QDir().mkpath(QFileInfo(lotw).absolutePath()) && lotw.open(QIODevice::WriteOnly)
                  && lotw.write("W1AW," + QDate::currentDate().toString(Qt::ISODate).toLatin1() + ",12:00:00\n") > 0,
              "(a LoTW list is in place)");
    }
    DxccColorProvider dxcc;
    check(dxcc.loadCtyDat(QStringLiteral(AETHER_SOURCE_DIR "/resources/cty.dat")), "(cty.dat loads)");
    RadioModel radio;
    auto* decoder = new FakeDecoder;
    Ft8ReceiveModel model(radio, std::unique_ptr<Ft8Decoder>(decoder));
    {
        Ft8Window window(&model, &dxcc);
        window.setMapBandWithoutSlice(BandSettings::bandForFrequency(0.0));   // as the decodes of a missing slice
        window.show();
        window.startMonitoringAtOpen();
        settle();
        check(model.isRunning() && window.warningText().contains(QLatin1String("no active slice")),
              "the window decodes when it opens, and says that there is no slice");
        auto* globe = window.findChild<QCheckBox*>(QStringLiteral("ft8MapGlobe"));
        globe->click();   // the first one: Qt hides the window and shows it again
        settle();
        check(model.isRunning() && window.isVisible(), "switching the map to the globe doesn't stop decoding");
        globe->click();
        settle();
        check(model.isRunning(), "...nor does switching back");
        auto* credit = window.findChild<QLabel*>(QStringLiteral("ft8WsjtxCredit"));
        check(credit && credit->accessibleDescription() == QLatin1String(Ft8WsjtxCredit::kNotice),
              "WSJT-X's copyright notice is in the header, word for word");

        {   // The smallest window, with the map's edge dragged as far left as it goes.
            const QSize before = window.size();
            window.resize(window.minimumSizeHint());
            settle();
            auto* waterfall = window.findChild<QWidget*>(QStringLiteral("ft8Waterfall"));
            auto* split = waterfall ? window.findChild<QSplitter*>(QStringLiteral("ft8TopSplit")) : nullptr;
            check(waterfall && split, "(the waterfall and the edge beside it are found)");
            if (waterfall && split) {
                const QList<int> sizes = split->sizes();
                split->setSizes({0, 10000});
                settle(50);
                check(waterfall->width() >= 480 && split->sizes().value(1) >= 240, "the waterfall is never narrower than a pixel for each FT8 tone");
                check(window.width() <= 1024 && window.height() <= 768, "and the smallest window still fits a 1024x768 screen");
                split->setSizes(sizes);
            }
            window.resize(before);
            settle(50);
        }

        QTableWidget* band = tableNamed(window, "FT8 Band activity");
        QTableWidget* rx = tableNamed(window, "FT8 RX/QSO");
        check(band && rx, "(both decode lists are found)");
        if (!band || !rx) { return 1; }

        // One slot of the present time, so the map keeps its stations.
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 slot = now - now % 15000;
        Ft8ReceiveModelTestAccess::feed(model, std::vector<float>(1200, 0.0f), slot);
        decoder->decode("CQ W1AW FN31", -5, 700);
        decoder->decode("K1ABC G3ABC -12", -14, 2400);
        decoder->decode("DL1ABC IT9XYZ JM68", -9, 1504);
        decoder->decode("CQ IT9XYZ JM68", -9, 900);
        decoder->finish(4);
        settle();
        check(rowOf(band, "CQ W1AW FN31") > 0 && band->rowCount() == 5, "Band activity: a slot header and every decode under it");
        check(rowOf(rx, "K1ABC G3ABC -12") > 0 && rowOf(rx, "DL1ABC IT9XYZ JM68") > 0 && rowOf(rx, "CQ W1AW FN31") < 0,
              "Rx Frequency: messages to me and those near the Rx offset, nothing else");
        bool fits = true;
        for (int c : {0, 1, 2, 3}) {
            fits = fits && static_cast<QAbstractItemView*>(band)->sizeHintForColumn(c) <= band->columnWidth(c);
        }
        check(fits, "the UTC, dB, DT and Hz columns show their contents whole");
        const auto country = [&](const char* message) { return band->item(rowOf(band, message), 5)->text(); };
        check(country("CQ W1AW FN31") == QLatin1String("United States"), "a CQ shows its country");
        check(country("CQ IT9XYZ JM68") == QLatin1String("Italy"), "Sicily shows as Italy, its DXCC entity");
        check(country("K1ABC G3ABC -12").isEmpty(), "a message that is no CQ shows none, unless asked to");
        auto* waterfall = window.findChild<Ft8WaterfallWidget*>();
        auto* mapSub = [&]() -> QLabel* {
            for (QLabel* l : window.findChildren<QLabel*>()) {
                if (l->accessibleName() == QLatin1String("FT8 map summary")) { return l; }
            }
            return nullptr;
        }();
        check(waterfall && waterfall->rxOffset() == 1500, "the waterfall shows the Rx offset");
        check(mapSub && mapSub->text().startsWith(QLatin1String("2 stations")),
              "the map has the two stations that sent a grid, and not the one that didn't");

        // Colors: the default rules, over an empty log.
        const auto ink = [](const QTableWidget* table, int row) {
            return row < 0 ? QColor() : table->item(row, 4)->foreground().color();
        };
        const QColor mine = ink(rx, rowOf(rx, "K1ABC G3ABC -12"));
        check(mine.isValid() && mine == ink(band, rowOf(band, "K1ABC G3ABC -12")) && mine != ink(band, rowOf(band, "CQ W1AW FN31")),
              "a message to me has its own color, the same in both lists");
        check(rx->item(rowOf(rx, "K1ABC G3ABC -12"), 4)->font().bold(), "...and is bold");
        bool legend = false;
        for (const QLabel* l : window.findChildren<QLabel*>()) {
            legend = legend || l->text().contains(QStringLiteral("color:%1;\">&#9679;</span> %2").arg(
                Ft8Window::mapMarkerColor(QColor(Ft8ToolConfig::Highlight::defaultColor(QStringLiteral("continent")))).name(),
                Ft8ToolConfig::Highlight::ruleName(QStringLiteral("continent")).toHtmlEscaped()));
        }
        check(legend, "the map's legend names the rule of its stations, in the color of their dots");

        // The UDP server hears what Band activity shows, and its requests act on the window.
        check(peer.count(Ft8Udp::Heartbeat) == 1 && peer.count(Ft8Udp::Status) >= 1 && peer.count(Ft8Udp::Decode) == 4,
              "the UDP server gets a Heartbeat, the Status and the four decodes");
        const QColor before = ink(band, rowOf(band, "CQ W1AW FN31"));
        peer.ask(Ft8Udp::HighlightCallsign, QByteArray("W1AW"), QColor(255, 255, 0), QColor(), false);
        check(ink(band, rowOf(band, "CQ W1AW FN31")) == QColor(255, 255, 0) && ink(band, rowOf(band, "CQ IT9XYZ JM68")) != QColor(255, 255, 0),
              "Highlight Callsign recolors the call's row, and no other");
        peer.ask(Ft8Udp::HighlightCallsign, QByteArray("W1AW"), QColor(), QColor(), false);
        check(ink(band, rowOf(band, "CQ W1AW FN31")) == before, "...and without a color gives it its own back");
        peer.ask(Ft8Udp::Location, QByteArray("GRID:EM10"));
        check(model.myGrid() == QLatin1String("EM10") && model.config().station.myGrid == QLatin1String("FN42"),
              "Location changes the grid for this session, not the setting");
        peer.ask(Ft8Udp::Configure, QByteArray(), Ft8Udp::kNotApplicable, QByteArray(), false, Ft8Udp::kNotApplicable, quint32(1800));
        check(waterfall && waterfall->rxOffset() == 1800, "Configure moves the receive offset");
        peer.ask(Ft8Udp::Configure, QByteArray(), Ft8Udp::kNotApplicable, QByteArray(), false, Ft8Udp::kNotApplicable, quint32(1500));

        // Filters apply from the next decode on; the rows shown stay.
        const int shown = band->rowCount();
        auto* cqOnly = window.findChild<QToolButton*>(QStringLiteral("ft8CqOnlyChip"));
        cqOnly->click();
        check(band->rowCount() == shown, "CQ only leaves the rows already shown");
        decoder->decode("W9XYZ N5OTH -08", -8, 1800);
        decoder->decode("CQ N5OTH EM12", -8, 1800);
        decoder->decode("W9XYZ W5ABC EM13", -8, 1850);
        check(rowOf(band, "W9XYZ N5OTH -08") < 0 && rowOf(band, "CQ N5OTH EM12") > 0, "...and hides the next decode that is no CQ");
        decoder->finish(3);
        settle();
        check(mapSub && mapSub->text().startsWith(QLatin1String("3 stations")), "...from the map as well");
        check(peer.count(Ft8Udp::Decode) == 5, "...and from the UDP server");
        cqOnly->click();
        {
            Ft8ToolConfig cfg = model.config();
            cfg.filters.hideListOn = true;
            cfg.filters.hideList = {QStringLiteral("N5OTH")};
            model.setConfig(cfg);
            decoder->decode("K1ABC N5OTH R-08", -8, 1800);
            check(rowOf(band, "K1ABC N5OTH R-08") < 0 && rowOf(rx, "K1ABC N5OTH R-08") < 0,
                  "the hide list keeps a decode out of both lists, even one to me");
            auto* bypass = window.findChild<QToolButton*>(QStringLiteral("ft8BypassChip"));
            bypass->click();
            decoder->decode("K1ABC N5OTH R-09", -8, 1800);
            check(rowOf(band, "K1ABC N5OTH R-09") > 0, "Bypass shows it");
            bypass->click();
        }

        {
            Ft8ToolConfig cfg = model.config();
            cfg.filters = {};
            model.setConfig(cfg);
            decoder->decode("CQ TA1XYZ KN41", -8, 1900);
            check(country("CQ TA1XYZ KN41") == QLatin1String("Turkey"), "European Turkey shows as the DXCC entity, Turkey");
            cfg.highlight.includeWae = true;
            model.setConfig(cfg);
            decoder->decode("CQ TA1ABC KN41", -8, 1950);
            decoder->decode("CQ IT9ABC JM68", -8, 2000);
            check(country("CQ TA1ABC KN41") == QLatin1String("European Turkey") && country("CQ IT9ABC JM68") == QLatin1String("Sicily"),
                  "...and under its own name with WAE entities included, as Sicily");
            cfg.highlight.includeWae = false;
            model.setConfig(cfg);
        }

        // Two hashed calls below -12 dB: WSJT-X takes them for a false decode.
        decoder->decode("<K1ABC> <W9XYZ> -13", -13, 1510);
        check(rowOf(band, "<K1ABC> <W9XYZ> -13") < 0 && rowOf(rx, "<K1ABC> <W9XYZ> -13") < 0, "a likely false decode goes nowhere");

        // The mode: the decoder's next slot is FT4.
        auto* mode = window.findChild<QComboBox*>(QStringLiteral("ft8Mode"));
        mode->setCurrentText(QStringLiteral("FT4"));
        emit mode->activated(mode->currentIndex());
        Ft8ReceiveModelTestAccess::feed(model, std::vector<float>(1200, 0.0f), slot + 7500);
        check(model.mode() == Ft8Mode::Ft4 && decoder->slot.mode == Ft8Mode::Ft4, "the Mode box switches the next slot to FT4");

        // The band selector asks for a tune; it never touches a slice itself. Without a slice it asks for nothing.
        QSignalSpy tune(&window, &Ft8Window::tuneRequested);
        auto* bandBox = window.findChild<QComboBox*>(QStringLiteral("ft8BandCombo"));
        emit bandBox->activated(1);
        check(bandBox->count() > 5 && tune.isEmpty(), "the band selector lists the bands, and tunes nothing without a slice");

        // Clear, then the layout the next window gets.
        auto* clear = window.findChild<QToolButton*>(QStringLiteral("ft8ClearChip"));
        clear->click();
        settle();
        check(peer.count(Ft8Udp::Clear) == 1, "Clear is sent to the UDP server");
        check(band->rowCount() == 0 && rx->rowCount() > 0, "Clear erases Band activity and leaves the Rx Frequency pane");
        band->horizontalHeader()->resizeSection(0, 140);
        settle(50);
        window.hide();
        settle(50);
        check(!model.isRunning(), "closing the window stops decoding");
        check(peer.count(Ft8Udp::Close) == 1, "...and says Close to the UDP server");
        Ft8Window again(&model, &dxcc);
        again.show();
        settle();
        QTableWidget* band2 = tableNamed(again, "FT8 Band activity");
        check(band2 && band2->columnWidth(0) == 140, "a column width set by hand comes back in the next window");
        check(AppSettings::instance().value(QStringLiteral("Ft8WindowLayout")).toString().startsWith(QLatin1Char('{')),
              "the layout is one JSON object");
        again.hide();
    }
    sentView(model, dxcc);
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

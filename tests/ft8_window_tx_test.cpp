// The FT8/FT4 window with its real transmit engine: what the operator does in the window reaches the radio, and
// everything that must stop transmit does. The radio is the production RadioModel and FlexBackend without a socket:
// each claim about keying is read off the "xmit" commands that got through the production writer.
#include "ft8_wsjtx_fixture.h"
#include "core/Ft8TxGenerator.h"
#include "gui/Ft8ConfigDialog.h"
#include "FlexCommandTestSupport.h"
#include "FlexSliceStatusTestSupport.h"
#include "FlexStatusTestSupport.h"
#include "Ft8FakeServices.h"
#include "Ft8WindowTestSupport.h"
#include "OfflineMapNetwork.h"
#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "core/AudioEngine.h"
#include "core/MaidenheadLocator.h"
#include "core/PskReporterClient.h"
#include "core/backends/flex/FlexBackend.h"
#include "core/backends/flex/RadioConnection.h"
#include "gui/Ft8LogQsoDialog.h"
#include "gui/Ft8QsoPanel.h"
#include "gui/Ft8WaterfallWidget.h"
#include "gui/Ft8Window.h"
#include "gui/KeyboardKeyingGuard.h"
#include "gui/map/MapDisplayWidget.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8TxController.h"
#include "models/RadioModel.h"
#include "models/SliceModel.h"

#include <QSignalSpy>
#include <QGeoView/QGVMap.h>
#include <QGeoView/QGVMapQGView.h>
#include <QGeoView/QGVProjection.h>

#include <QAction>
#include <QAction>
#include <QApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMenu>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QFileInfo>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QMouseEvent>
#include <QPointer>
#include <QPushButton>
#include <QSlider>
#include <QSpinBox>
#include <QTemporaryDir>
#include <QTest>
#include <QThreadPool>
#include <QToolButton>
#include <QTimer>
#include <QTimeZone>

#include <functional>
#include <memory>

namespace AetherSDR {
class TxOperationIntegrationTestAccess {
public:
    static void identity(RadioConnection& connection, std::function<void(quint32, const QString&)> sink)
    {
        connection.m_handle.store(0x12345678);
        connection.m_commandSinkForTest = std::move(sink);
        connection.m_state.store(ConnectionState::Connected);
    }
    static void drop(RadioConnection& connection) { connection.m_state.store(ConnectionState::Disconnected); }
};
class PskReporterClientTestAccess {   // never on the network
public:
    static void offline(PskReporterClient& c, const QString& cacheDir)
    {
        c.m_offline = true;
        c.m_cacheDirectoryOverride = cacheDir;
    }
    static void live(PskReporterClient& c, const QString& json) { c.handleMqttMessage(QString(), json.toUtf8()); }
};
} // namespace AetherSDR

namespace {

constexpr quint32 kStream = 0x4a000001;

struct Rig {
    RadioModel radio;
    AudioEngine audio;
    FlexBackend* backend{nullptr};
    // The engine's clock, 4 s into an odd slot: the next slot is an even one ("Tx even/1st").
    qint64 clock{0};
    QStringList xmits;
    std::vector<FlexBackend::CommandReply> replies;
    FakeDecoder* decoder{new FakeDecoder};
    std::unique_ptr<Ft8ReceiveModel> model;
    std::unique_ptr<Ft8TxController> engine;
    std::unique_ptr<Ft8Window> window;

    explicit Rig(const std::function<void(Ft8ToolConfig&)>& change = {})
    {
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        clock = now - now % 30000 + 15000 + 4000;
        radio.rebuildBackendForTest(QStringLiteral("flex"));
        backend = static_cast<FlexBackend*>(radio.backend());
        RadioConnection* connection = backend->connection();
        QMetaObject::invokeMethod(connection, [connection, this] {
            TxOperationIntegrationTestAccess::identity(*connection, [this](quint32, const QString& command) {
                if (command.startsWith(QLatin1String("xmit ")) && (xmits.isEmpty() || xmits.last() != command))
                    xmits << command;
            });
        }, Qt::BlockingQueuedConnection);
        FlexCommandTestAccess::establish(radio);
        FlexCommandTestAccess::bindSynchronous(radio, *backend);
        backend->setTxCommandSinkForTest([this](const QString& command, const TxCoordinator::Command& fence) {
            return FlexCommandTestAccess::tx(radio, command, fence);
        });
        backend->setDaxTxCommandSinkForTest([this](const QString&, FlexBackend::CommandReply reply, const DaxTxRequestGuard&) {
            replies.push_back(std::move(reply));
            return true;
        });
        QObject::connect(&radio, &RadioModel::daxTxAudioRouteChanged, &audio, &AudioEngine::setDaxTxAudioRoute);
        tune(14.074);
        stream(false);

        model = std::make_unique<Ft8ReceiveModel>(radio, std::unique_ptr<Ft8Decoder>(decoder));
        if (change) {
            Ft8ToolConfig c = model->config();
            change(c);
            model->setConfig(c);
        }
        model->setSlice(radio.slice(0));
        window = std::make_unique<Ft8Window>(model.get(), nullptr);
        engine = std::make_unique<Ft8TxController>(&radio, &audio);
        engine->setClock([this] { return clock; });
        window->setTxController(engine.get());
        // What MainWindow does with a tune request.
        QObject::connect(window.get(), &Ft8Window::tuneRequested, [this](double mhz, const QString&) { tune(mhz); });
        window->show();
        window->startMonitoringAtOpen();
        settle(50);
        const qint64 slot = now - now % 15000;
        Ft8ReceiveModelTestAccess::feed(*model, std::vector<float>(1200, 0.0f), slot);
    }
    // MainWindow's order: the engine goes before the model, the window last.
    ~Rig()
    {
        engine.reset();
        model.reset();
        window.reset();
        QObject::disconnect(&radio, nullptr, &audio, nullptr);
    }
    void tune(double mhz)
    {
        applyFlexSliceStatus(radio, 0, {{QStringLiteral("in_use"), QStringLiteral("1")},
            {QStringLiteral("client_handle"), QStringLiteral("0x12345678")}, {QStringLiteral("tx"), QStringLiteral("1")},
            {QStringLiteral("mode"), QStringLiteral("DIGU")}, {QStringLiteral("RF_frequency"), QString::number(mhz, 'f', 6)}});
    }
    void stream(bool tx)
    {
        FlexStatusTestPeer::status(radio, QStringLiteral("stream 0x%1").arg(kStream, 0, 16),
            {{QStringLiteral("client_handle"), QStringLiteral("0x12345678")},
             {QStringLiteral("tx"), tx ? QStringLiteral("1") : QStringLiteral("0")},
             {QStringLiteral("type"), QStringLiteral("dax_tx")}});
    }
    void released()   // the radio's answer to a halt: the stream is free again
    {
        grant();
        stream(false);
    }
    void grant()
    {
        for (auto& reply : replies) {
            if (reply) { auto r = std::move(reply); reply = nullptr; r(0, QString()); }
        }
        stream(true);
    }
    template <class W> W* w(const char* name) { return window->findChild<W*>(QLatin1String(name)); }
    QTableWidget* band() { return tableNamed(*window, "FT8 Band activity"); }
    QTableWidget* rx() { return tableNamed(*window, "FT8 RX/QSO"); }
    // The operator's double-click on a Band activity row, through the list's own signal.
    void doubleClick(const char* message)
    {
        const int row = rowOf(band(), message);
        check(row >= 0, "(the row is there)");
        if (row >= 0) { emit band()->cellDoubleClicked(row, 4); }
    }
    // Granted, and the engine's clock moved into the next Tx slot: the over keys.
    void keyNextSlot()
    {
        grant();
        const bool first = w<QPushButton>("ft8TxFirst")->isChecked();
        qint64 slot = clock - clock % 15000 + 15000;
        while (((slot / 15000) % 2 == 0) != first) { slot += 15000; }
        for (qint64 t : {slot - 500, slot, slot + 250, slot + 500}) {
            clock = t;
            engine->tick();
        }
    }
    // The transmission keyNextSlot() began, to its end.
    void playOver()
    {
        const qint64 slot = clock - clock % 15000;
        const auto echo = [this](bool on) {
            FlexStatusTestPeer::status(radio, QStringLiteral("interlock"),
                {{QStringLiteral("state"), on ? QStringLiteral("TRANSMITTING") : QStringLiteral("READY")},
                 {QStringLiteral("tx_client_handle"), on ? QStringLiteral("0x12345678") : QStringLiteral("0x00000000")}});
            radio.transmitModel().setTransmitting(on);
        };
        echo(true);
        std::vector<float> block(8192);
        for (int left = 12000 + 303360; left > 0; left -= int(block.size())) audio.ft8TxGenerator()->process(block.data(), int(block.size()), 1);
        for (int ms : {13140, 13340}) {
            clock = slot + ms;
            engine->tick();
        }
        echo(false);
    }
    bool keyed() const { return !xmits.isEmpty() && xmits.last() == QLatin1String("xmit 1"); }
};

QByteArray allTxt(const QString& dir)
{
    QThreadPool::globalInstance()->waitForDone();
    settle(200);
    QByteArray all;
    for (const QFileInfo& f : QDir(dir).entryInfoList({QStringLiteral("*ALL.TXT")}, QDir::Files)) {
        QFile file(f.filePath());
        if (file.open(QIODevice::ReadOnly)) { all += file.readAll(); }
    }
    return all;
}

void fromDoubleClickToTheRadio(const QString& dir)
{
    Rig r;
    check(r.w<QPushButton>("ft8EnableTx")->isEnabled() && !r.engine->isEnabled() && r.xmits.isEmpty(),
          "opening the window arms nothing and keys nothing");
    Ft8QsoState q = r.decoder->qso();
    check(q.dxCall.isEmpty() && q.progress == 0 && q.lastTxMs == 0 && q.searchBand, "...and the decoder knows of no QSO");
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.decoder->decode("W9XYZ N5OTH EM12", -8, 1200);
    check(!r.engine->isEnabled(), "decodes alone arm nothing");
    r.doubleClick("CQ W1AW FN31");
    check(r.engine->isEnabled() && r.w<QPushButton>("ft8EnableTx")->isChecked(), "a double-click on a CQ turns Enable Tx on");
    check(r.engine->settings().txFreqHz == 1000.0 && r.engine->settings().myCall == QLatin1String("K1ABC"),
          "...the engine has the Tx offset and My Call");
    q = r.decoder->qso();
    check(q.dxCall == QLatin1String("W1AW") && q.dxGrid == QLatin1String("FN31") && q.progress == 1 && q.txOffsetHz == 1000
              && !q.searchBand && QDateTime::currentMSecsSinceEpoch() - q.lastTxMs < 5000,
          "...and the decoder knows whom we call");
    check(r.xmits.isEmpty(), "...and nothing is keyed before the slot");
    const int rows = r.rx()->rowCount();
    r.keyNextSlot();
    check(r.keyed() && r.engine->currentMessage() == QLatin1String("W1AW K1ABC FN42"), "the over keys in its slot, with Tx1");
    check(r.model->isTxActive(), "the decoder is told at once, so it skips the slot");
    check(r.rx()->rowCount() == rows + 1 && r.rx()->item(rows, 1)->text() == QLatin1String("Tx")
              && r.rx()->item(rows, 4)->text() == QLatin1String("W1AW K1ABC FN42"),
          "the message is in the Rx Frequency pane, marked Tx");
    const QByteArray log = allTxt(dir);
    check(log.contains(" Tx FT8") && log.contains("W1AW K1ABC FN42"), "...and in ALL.TXT");
    check(!r.w<QComboBox>("ft8Mode") || [&] {
        auto* mode = r.w<QComboBox>("ft8Mode");
        mode->setCurrentText(QStringLiteral("FT4"));
        emit mode->activated(mode->currentIndex());
        return r.model->mode() == Ft8Mode::Ft8 && mode->currentText() == QLatin1String("FT8") && r.keyed();
    }(), "the mode cannot be changed during an over");
    emit r.rx()->cellDoubleClicked(rows, 4);
    check(r.engine->currentMessage() == QLatin1String("W1AW K1ABC FN42"), "a double-click on a message of ours does nothing");
    r.w<QPushButton>("ft8HaltTx")->click();
    check(!r.keyed() && !r.engine->isEnabled() && !r.w<QPushButton>("ft8EnableTx")->isChecked(), "Halt Tx unkeys at once");
    const qint64 halted = r.decoder->qso().lastTxMs;
    settle(30);
    q = r.decoder->qso();
    check(q.dxCall == QLatin1String("W1AW") && q.lastTxMs > 0 && q.lastTxMs == halted && q.searchBand,
          "...the decoder still knows the station, and when we last sent");
    r.w<QLineEdit>("ft8DxCall")->clear();
    emit r.w<QLineEdit>("ft8DxCall")->textEdited(QString());
    check(r.decoder->qso().dxCall.isEmpty(), "...until DX Call is cleared");
}

void closingStopsEverything()
{
    {
        Rig r;
        r.decoder->decode("CQ W1AW FN31", -8, 1000);
        r.doubleClick("CQ W1AW FN31");
        r.keyNextSlot();
        check(r.keyed(), "(an over is on the air)");
        r.w<QCheckBox>("ft8MapGlobe")->click();   // Qt hides the window and shows it again
        check(r.keyed() && r.engine->isEnabled() && r.model->isRunning(), "the map's first globe doesn't stop it");
        r.window->close();
        check(!r.keyed() && !r.engine->isEnabled() && !r.model->isRunning(), "closing the window unkeys, disables Tx and stops decoding");
    }
    {
        Rig r;
        r.decoder->decode("CQ W1AW FN31", -8, 1000);
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        r.w<QPushButton>("ft8Pounce")->click();
        check(r.window->qsoPanel()->sequencer().anyArmed(), "(Pounce is armed)");
        r.window->close();
        check(!r.window->qsoPanel()->sequencer().anyArmed(), "closing the window clears an arm that had not keyed yet");
        r.window->show();
        settle(20);
        check(!r.window->qsoPanel()->sequencer().anyArmed() && !r.w<QPushButton>("ft8Pounce")->isChecked(), "...and it does not come back");
    }
    {
        Rig r;
        r.decoder->decode("CQ W1AW FN31", -8, 1000);
        r.doubleClick("CQ W1AW FN31");
        r.keyNextSlot();
        r.window.reset();
        check(!r.keyed() && !r.engine->isEnabled(), "destroying the window unkeys too");
    }
}

void losingTheRadioClearsTheArms()
{
    const auto arm = [](Rig& r) {
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        r.w<QPushButton>("ft8Pounce")->click();
        return r.window->qsoPanel()->sequencer().anyArmed();
    };
    {
        Rig r;
        check(arm(r), "(Pounce is armed)");
        TxOperationIntegrationTestAccess::drop(*r.backend->connection());
        r.window->refreshSlice();   // MainWindow's connection to RadioModel::connectionStateChanged
        check(!r.window->qsoPanel()->sequencer().anyArmed() && !r.w<QPushButton>("ft8EnableTx")->isEnabled()
                  && r.w<QPushButton>("ft8EnableTx")->toolTip().contains(QLatin1String("Not connected")),
              "a disconnect clears the arm, and Enable Tx says why it is off");
    }
    {
        Rig r;
        check(arm(r), "(Pounce is armed)");
        r.model->setSlice(nullptr);
        r.window->refreshSlice();
        check(!r.window->qsoPanel()->sequencer().anyArmed() && !r.w<QPushButton>("ft8EnableTx")->isEnabled(), "so does having no slice");
    }
}

void retuning()
{
    Rig r;
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.doubleClick("CQ W1AW FN31");
    check(r.engine->isEnabled(), "(Enable Tx is on)");
    r.grant();
    r.tune(14.076);   // the operator turned the knob: the engine was not told
    r.keyNextSlot();
    check(!r.keyed() && !r.engine->isEnabled(), "a dial moved outside the window stops transmit before it keys");

    Rig b;
    b.decoder->decode("CQ W1AW FN31", -8, 1000);
    b.doubleClick("CQ W1AW FN31");
    auto* box = b.w<QComboBox>("ft8BandCombo");
    int other = -1;
    for (int i = 1; i < box->count(); ++i) {
        if (box->itemText(i).contains(QLatin1String("7.074"))) { other = i; }
    }
    check(other > 0, "(40 m is in the band selector)");
    emit box->activated(other);
    check(!b.engine->isEnabled() && b.window->warningText().contains(QLatin1String("Tx disabled")),
          "another band from the selector turns Enable Tx off, and the header says so");
}

void replaying()
{
    Rig r;
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.doubleClick("CQ W1AW FN31");
    QTemporaryDir files;
    QFile wav(files.filePath(QStringLiteral("261210_120000.wav")));
    check(wav.open(QIODevice::WriteOnly), "(a saved slot is there)");
    wav.close();
    QString why;
    check(!r.window->replayFiles(files.path(), true, &why) && why == QLatin1String("Halt Tx first"), "files are not decoded while Tx is on");
    r.grant();
    r.w<QPushButton>("ft8HaltTx")->click();
    r.released();
    emit r.model->replayChanged(true, QStringLiteral("Replay 1/2"));
    check(!r.w<QPushButton>("ft8EnableTx")->isEnabled() && !r.engine->enableTx(), "while files are decoded, neither the button nor the engine arms");
    emit r.model->replayChanged(false, QString());
    check(r.w<QPushButton>("ft8EnableTx")->isEnabled() && r.engine->enableTx(), "...and afterwards both do");
}

void replayedDecodes()
{
    Rig r([](Ft8ToolConfig& c) { c.transmit.respondCq = 1; });
    r.w<QPushButton>("ft8Pounce")->click();
    Ft8Decode d;
    d.slotStartMs = r.decoder->slot.startMs;
    d.slotUtc = Ft8ModeInfo::nutc(d.slotStartMs);
    d.snr = -8;
    d.hz = 1000;
    d.mode = QStringLiteral("FT8");
    d.message = QStringLiteral("CQ W1AW FN31");
    d.replayed = true;
    emit r.model->decoded(d);
    check(!r.engine->isEnabled() && r.w<QLineEdit>("ft8DxCall")->text().isEmpty(), "a decode from a saved file is not answered by an arm");
    r.doubleClick("CQ W1AW FN31");
    check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && !r.engine->isEnabled(),
          "a double-click on one chooses the station and does not turn Enable Tx on");
}

// The flat map as a mouse finds it.
struct FlatMap {
    QGVMap* map;
    explicit FlatMap(Rig& r) : map(r.w<MapDisplayWidget>("ft8Map")->findChild<QGVMap*>()) {}
    QPoint at(double lat, double lon) const
    {
        return map->geoView()->mapFromScene(map->getProjection()->geoToProj(QGV::GeoPos(lat, lon)));
    }
    void doubleClick(QPoint p) const { QTest::mouseDClick(map->geoView()->viewport(), Qt::LeftButton, Qt::NoModifier, p); }
};

// A double-click on a station's dot on the map: its last decode is worked, if the option is on.
void mapPicks()
{
    const auto on = [](Ft8ToolConfig& c) {   // every setting: a rig starts with what the one before it saved
        c.decoder.labelDoubleClick = true;
        c.decoder.disableWaterfallClicks = false;
        c.map = {};
    };
    const auto hear = [](Rig& r) {
        r.decoder->decode("CQ W1AW FN31", -8, 1000);
        r.decoder->decode("G3AAA W1AW FN31", -9, 1200);
        r.decoder->finish(2);
        settle(200);
    };
    const auto dx = [](Rig& r) { return r.w<QLineEdit>("ft8DxCall")->text(); };
    {
        Rig r(on);
        hear(r);
        const auto markers = r.w<MapDisplayWidget>("ft8Map")->markers();
        check(markers.size() == 1 && markers.first().id == QLatin1String("W1AW"), "(the station is on the map)");
        if (markers.isEmpty()) { return; }
        const FlatMap m(r);
        const QPoint dot = m.at(markers.first().lat, markers.first().lon);
        const QPointF p(dot);
        QMouseEvent made(QEvent::MouseButtonDblClick, p, m.map->geoView()->viewport()->mapToGlobal(p), Qt::LeftButton, Qt::LeftButton,
                         Qt::NoModifier);
        QCoreApplication::sendEvent(m.map->geoView()->viewport(), &made);
        check(dx(r).isEmpty() && !r.engine->isEnabled(), "a double-click no mouse made calls nobody");
        m.doubleClick(dot + QPoint(60, 60));
        check(dx(r).isEmpty(), "...nor does one beside the station");
        settle(600);   // those two zoomed the map
        m.doubleClick(m.at(markers.first().lat, markers.first().lon));
        check(dx(r) == QLatin1String("W1AW") && r.engine->isEnabled(), "a double-click on a station on the map is one on its line");
        check(r.w<QSpinBox>("ft8RxOffset")->value() == 1200, "...the line of its last decode");
    }
    const auto callsNobody = [&](const std::function<void(Ft8ToolConfig&)>& change, const char* what) {
        Rig r(change);
        hear(r);
        const FlatMap m(r);
        double lat = 0, lon = 0;
        MaidenheadLocator::toLatLon(QStringLiteral("FN31"), lat, lon);
        m.doubleClick(m.at(lat, lon));
        check(dx(r).isEmpty() && !r.engine->isEnabled(), what);
    };
    callsNobody([&](Ft8ToolConfig& c) { on(c); c.decoder.labelDoubleClick = false; }, "with the option off a double-click on a station calls nobody");
    callsNobody([&](Ft8ToolConfig& c) { on(c); c.decoder.disableWaterfallClicks = true; }, "...and with the clicks disabled");
}

// Sent, Live: the reports of my latest over, and of no other.
void sentLive()
{
    QTemporaryDir cache;
    PskReporterClient client;
    PskReporterClientTestAccess::offline(client, cache.path());
    Rig r([](Ft8ToolConfig& c) {
        c.map.view = QStringLiteral("heardBy");
        c.map.ageMinutes = 0;
        c.decoder.labelDoubleClick = true;
        c.decoder.disableWaterfallClicks = false;
    });
    r.window->setHeardByClient(&client);
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.decoder->decode("CQ W2AAA FN20", -8, 1400);
    r.doubleClick("CQ W1AW FN31");
    r.keyNextSlot();
    check(r.keyed(), "(an over is on the air)");
    const qint64 slotS = (r.clock - r.clock % 15000) / 1000;
    const auto report = [&](const char* call, qint64 at, qint64 txStart) {
        PskReporterClientTestAccess::live(client, QStringLiteral("{\"f\":14075000,\"md\":\"FT8\",\"rp\":-5,\"t\":%1,\"t_tx\":%2,"
            "\"sc\":\"K1ABC\",\"rc\":\"%3\",\"rl\":\"FN20\"}").arg(at).arg(txStart).arg(QLatin1String(call)));
    };
    report("W2AAA", slotS + 40, slotS);        // sent late, but it names the over
    report("W2BBB", slotS - 16, slotS - 30);   // the over before
    report("K2CCC", slotS + 16, 0);            // the time of decoding only
    settle(320);
    QStringList shown;
    const auto markers = r.w<MapDisplayWidget>("ft8Map")->markers();
    for (const auto& m : markers) { shown.append(m.id); }
    check(shown == QStringList({QStringLiteral("K2CCC"), QStringLiteral("W2AAA")}), "Sent, Live: the stations that reported this over, not the one before");
    // Both dots are at one place; the nearest is the last, W2AAA, which was decoded here too.
    const FlatMap m(r);
    if (!markers.isEmpty()) { m.doubleClick(m.at(markers.last().lat, markers.last().lon)); }
    check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW"), "Sent: a double-click on a station that reported me calls nobody");
    r.window->refreshSlice();   // the window's tick
    check(client.isRunning(), "(the reports are asked for)");
    auto* map = r.window->findChild<QAction*>(QStringLiteral("ft8ViewMap"));
    map->trigger();
    r.window->refreshSlice();
    check(!client.isRunning(), "with the map hidden PSK Reporter is not asked");
    map->trigger();
    r.window->refreshSlice();
    check(client.isRunning(), "...and is again with the map");
    r.window->setHeardByClient(nullptr);
}

void keysAndSettings()
{
    Rig r;
    check(blocksKeyboardKeying(r.w<QPushButton>("ft8HaltTx")) && !blocksKeyboardKeying(nullptr),
          "the app's Space PTT and CW keys are blocked while this window is active");
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.doubleClick("CQ W1AW FN31");
    r.keyNextSlot();
    QTest::keyClick(r.window.get(), Qt::Key_Escape);
    check(!r.keyed() && r.window->isVisible(), "Escape halts transmit and leaves the window open");

    r.w<QSpinBox>("ft8TxOffset")->setValue(1777);
    check(r.engine->settings().txFreqHz == 1777.0 && r.w<Ft8WaterfallWidget>("ft8Waterfall")->txOffset() == 1777,
          "the Tx offset box reaches the engine and the waterfall's marker");
    emit r.w<Ft8WaterfallWidget>("ft8Waterfall")->txOffsetClicked(1500);
    check(r.engine->settings().txFreqHz == 1500.0 && r.model->config().transmit.txOffsetHz == 1500, "a Tx click on the waterfall sets it, and it is kept");
    r.w<QSlider>("ft8Pwr")->setValue(100);
    check(r.engine->levelDb() == -10.0f, "the Pwr slider sets the engine's level");
    check(r.w<QWidget>("ft8BottomStrip")->isAncestorOf(r.w<QSlider>("ft8Pwr")), "...from the bottom strip");

    // The watchdog: any key or click in the window is an operator action.
    r.released();
    check(r.engine->enableTx() && r.engine->watchdogMinutesLeft() == 6, "(the Tx watchdog starts at 6 minutes)");
    for (int i = 0; i < 2; ++i) {
        r.clock += 60000;
        r.engine->tick();
    }
    const int left = r.engine->watchdogMinutesLeft();
    QTest::mouseClick(r.w<QWidget>("ft8Header"), Qt::LeftButton);
    std::printf("      minutes left %d, after a click %d\n", left, r.engine->watchdogMinutesLeft());
    check(left < 6 && r.engine->watchdogMinutesLeft() == 6, "a click in the window gives the Tx watchdog its full time");
}

void networkRequests(UdpPeer& peer)
{
    Rig r;
    settle();
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    settle();
    const auto reply = [&](const char* message, int hz) {
        const quint32 ms = quint32(QDateTime::fromMSecsSinceEpoch(r.decoder->slot.startMs, QTimeZone::UTC).time().msecsSinceStartOfDay());
        peer.ask(Ft8Udp::Reply, QTime::fromMSecsSinceStartOfDay(int(ms)), qint32(-8), 0.0, quint32(hz), QByteArray("~"),
                 QByteArray(message), false, quint8(0));
    };
    reply("CQ K9ZZZ EN50", 1000);
    check(!r.engine->isEnabled() && r.w<QLineEdit>("ft8DxCall")->text().isEmpty(), "a UDP Reply to a decode that is not in Band activity does nothing");
    reply("CQ W1AW FN31", 1000);
    check(r.engine->isEnabled() && r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW"), "a UDP Reply to one that is does what a double-click does");
    r.keyNextSlot();
    check(r.keyed(), "(the over keys)");
    settle(300);
    check(std::any_of(peer.received.cbegin(), peer.received.cend(), [](const QByteArray& d) { return d.contains("W1AW K1ABC FN42"); }),
          "the Status names the message on the air");
    peer.ask(Ft8Udp::HaltTx, false);
    check(!r.keyed() && !r.engine->isEnabled(), "a UDP Halt Tx unkeys at once");
    peer.ask(Ft8Udp::FreeText, QByteArray("TNX 73"), false);
    check(r.w<QLineEdit>("ft8Tx5Text")->text() == QLatin1String("TNX 73") && !r.engine->isEnabled(), "a UDP Free Text fills Tx5 and arms nothing");
}

void refusedNetworkRequests(UdpPeer& peer)
{
    Rig r([](Ft8ToolConfig& c) { c.network.acceptRequests = false; });
    settle();
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.doubleClick("CQ W1AW FN31");
    r.keyNextSlot();
    peer.ask(Ft8Udp::HaltTx, false);
    check(r.keyed(), "with \"Accept UDP requests\" off, not even Halt Tx is taken");
}

void picks()
{
    Rig r([](Ft8ToolConfig& c) {
        c.transmit.respondCq = 1;
        c.filters.hideListOn = true;
        c.filters.hideList = {QStringLiteral("N5OTH")};
        c.filters.forWaitAndPounceOnly = true;
        c.filters.cqOnly = true;
    });
    r.w<QPushButton>("ft8Pounce")->click();
    r.decoder->decode("CQ N5OTH EM12", -8, 1800);
    check(rowOf(r.band(), "CQ N5OTH EM12") > 0 && !r.engine->isEnabled(),
          "\"Use filters for Wait and Pounce only\": a filtered CQ is shown, and Pounce leaves it alone");
    r.decoder->decode("CQ W1AW FN31", -8, 1500);
    check(r.engine->isEnabled() && r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW"), "...and it answers the next one that is not filtered");
}

// From the last over to the log: the window, the file, worked-before and the "after QSO" settings.
void logQso(const QString& dir)
{
    const auto dialog = [](Rig& r) { settle(50); return r.window->findChild<Ft8LogQsoDialog*>(); };
    const QString path = dir + QStringLiteral("/wsjtx_log.adi");
    const auto log = [&path] {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    {
        Rig r([](Ft8ToolConfig& c) { c.transmit.clearDxCall = true; });
        r.decoder->decode("CQ W1AW FN31", -8, 1000);
        r.doubleClick("CQ W1AW FN31");
        r.w<QPushButton>("ft8LogQso")->click();
        r.w<QPushButton>("ft8LogQso")->click();
        Ft8LogQsoDialog* d = dialog(r);
        check(d && r.window->findChildren<Ft8LogQsoDialog*>().size() == 1, "Log QSO opens one window");
        if (!d) { return; }
        check(d->qso().freqHz == 14075000 && d->qso().band == QLatin1String("20m") && d->qso().myCall == QLatin1String("K1ABC"),
              "...with the dial plus the Tx offset, the band and My Call");
        // Another QSO ends meanwhile.
        Ft8QsoComplete next;
        next.dxCall = QStringLiteral("N5OTH");
        next.rptSent = QStringLiteral("-14");
        next.on = next.off = QDateTime::currentDateTimeUtc();
        emit r.window->qsoPanel()->logQsoRequested(next, false);
        settle(20);
        check(r.window->findChildren<Ft8LogQsoDialog*>().size() == 1, "a second QSO waits");
        d->findChild<QCheckBox*>(QStringLiteral("ft8LogSaveTxPower"))->setChecked(true);
        d->findChild<QLineEdit*>(QStringLiteral("ft8LogTxPower"))->setText(QStringLiteral("50"));
        d->findChild<QPushButton*>(QStringLiteral("ft8LogOk"))->click();
        check(log().contains("<call:4>W1AW") && log().contains("<tx_pwr:2>50") && r.w<QLineEdit>("ft8DxCall")->text().isEmpty(),
              "OK writes the QSO beside ALL.TXT, and Clear DX Call acts");
        QPointer<Ft8LogQsoDialog> second = dialog(r);
        check(second && second->qso().call == QLatin1String("N5OTH") && second->qso().txPower == QLatin1String("50"),
              "...then the second QSO gets its window, with the retained power");
        if (second) { second->findChild<QPushButton*>(QStringLiteral("ft8LogCancel"))->click(); }
        check(!dialog(r) && !log().contains("N5OTH"), "Cancel logs nothing");
    }
    {
        Rig r([](Ft8ToolConfig& c) { c.logging.contestingOnly = false; });
        Ft8QsoComplete done;
        done.dxCall = QStringLiteral("K9AUTO");
        done.on = done.off = QDateTime::currentDateTimeUtc();
        emit r.window->qsoPanel()->logQsoRequested(done, true);
        check(!dialog(r) && log().contains("<call:6>K9AUTO"), "an automatic log needs no window");
        // The band-wide search for DX Call: not for a station just logged on this band.
        const auto searched = [&r](const char* call) {
            r.w<QLineEdit>("ft8DxCall")->setText(QLatin1String(call));
            emit r.w<QLineEdit>("ft8DxCall")->textEdited(QLatin1String(call));
            return r.decoder->qso().searchBand;
        };
        check(searched("N5OTH") && !searched("K9AUTO"), "...and the decoder no longer searches the band for that station");
        r.tune(7.074);
        check(searched("K9AUTO"), "...until the band changes");
        r.tune(14.074);
        QFile::remove(path);
        check(QDir().mkdir(path), "(the log cannot be written)");
        emit r.window->qsoPanel()->logQsoRequested(done, true);
        Ft8LogQsoDialog* d = dialog(r);
        check(d && d->findChild<QLabel*>(QStringLiteral("ft8LogError"))->text().contains(QLatin1String("Not logged")),
              "...unless the log cannot be written: then the window opens and says so");
        QDir().rmdir(path);
        if (d) { d->findChild<QPushButton*>(QStringLiteral("ft8LogOk"))->click(); }
        check(log().contains("<call:6>K9AUTO") && !dialog(r), "...and OK logs it once it can be");
    }
}

// A logged QSO is uploaded: here to a server on 127.0.0.1, with a password from a keychain in memory.
// A contest from the settings to the contest log.
void contestQso(const QString& dir)
{
    const auto file = [](const QString& path) {
        QFile f(path);
        return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray();
    };
    const auto action = [](Rig& r, const char* name) {
        for (QAction* a : r.w<QPushButton>("ft8FileBtn")->menu()->actions()) {
            if (a->objectName() == QLatin1String(name)) { return a; }
        }
        return static_cast<QAction*>(nullptr);
    };
    const QString path = dir + QStringLiteral("/cabrillo_log.tsv");
    const auto fieldDay = [](Ft8ToolConfig& c) {
        c.contest = {};
        c.contest.enabled = true;
        c.contest.selected = int(Ft8SpecOp::FieldDay);
        c.contest.fieldDayExchange = QStringLiteral("6A SNJ");
        c.logging = {};
        c.transmit.serialNumber = 5;
        c.transmit.sendRR73 = true;
    };
    Rig r(fieldDay);
    check(r.w<QLabel>("ft8ContestChip")->isVisible() && r.w<QLabel>("ft8ContestChip")->text() == QLatin1String("Field Day"), "the header names the contest");
    check(r.decoder->settings.expectedExchange == 3, "the decoder is told which exchange to try");
    r.decoder->decode("CQ FD W1AW FN31", -8, 1000);
    r.doubleClick("CQ FD W1AW FN31");
    r.keyNextSlot();
    check(r.keyed() && r.engine->currentMessage() == QLatin1String("W1AW K1ABC 6A SNJ"), "a double-click sends the exchange");
    r.playOver();
    r.decoder->decode("K1ABC W1AW R 3A CT", -9, 1000);
    r.released();
    r.keyNextSlot();
    check(r.keyed() && r.engine->currentMessage() == QLatin1String("W1AW K1ABC RR73"), "their R and exchange get RR73");
    settle(50);
    check(!r.window->findChild<Ft8LogQsoDialog*>() && file(path).contains("\tW1AW\t6A SNJ\t3A CT\n"), "the QSO is in the contest log, without a window");
    check(file(dir + QStringLiteral("/wsjtx_log.adi")).contains("<class:2>3A <arrl_sect:2>CT"), "...and in the ADIF log");
    action(r, "ft8ContestLog")->trigger();
    auto* log = r.window->findChild<QTableWidget*>(QStringLiteral("ft8CabrilloTable"));
    check(log && log->rowCount() == 1 && log->item(0, 3)->text() == QLatin1String("W1AW"), "Contest log shows it");

    // The reset asks first.
    const auto answer = [&r, &action](const char* button) {
        QTimer::singleShot(0, [button] {
            for (QPushButton* b : QApplication::activeModalWidget()->findChildren<QPushButton*>()) {
                if (b->text() == QLatin1String(button)) { b->click(); }
            }
        });
        action(r, "ft8ResetContestLog")->trigger();
    };
    answer("Cancel");
    check(file(path).contains("W1AW") && log->rowCount() == 1, "Reset contest log asks, and Cancel leaves it");
    answer("Reset");
    check(file(path).isEmpty() && log->rowCount() == 0 && r.window->warningText().contains(QLatin1String("cabrillo_log_")), "Reset empties it, and says where the old one is");
    check(r.w<QSpinBox>("ft8Serial")->value() == 1, "...and the numbers start again");
    Ft8ToolConfig none = r.model->config();
    none.contest.enabled = false;
    none.save();   // for the rigs after this one
}

// A Hound in the window.
void houndWindow()
{
    {
        Rig r([](Ft8ToolConfig& c) {
            c.contest = {};
            c.contest.enabled = true;
            c.contest.selected = kFt8HoundId;
        });
        auto* all = r.w<QToolButton>("ft8RxAllChip");
        check(r.w<QLabel>("ft8ContestChip")->text() == QLatin1String("Hound") && all->isVisible() && r.decoder->settings.expectedExchange == 7
                  && r.decoder->settings.highHz == 1000, "Hound: decodes below 1000 Hz");
        all->click();
        check(r.decoder->settings.highHz == r.model->config().waterfall.endHz && r.model->config().contest.houndRxAll, "...or everything, with Rx All");
        r.w<QComboBox>("ft8Mode")->setCurrentText(QStringLiteral("FT4"));
        emit r.w<QComboBox>("ft8Mode")->activated(1);
        check(!all->isVisible() && !r.w<QLabel>("ft8ContestChip")->isVisible(), "in FT4 there is no Hound");
    }
    Rig r([](Ft8ToolConfig& c) {
        c.contest = {};
        c.decoder.mode = QStringLiteral("FT8");
    });
    check(!r.w<QToolButton>("ft8RxAllChip")->isVisible() && r.decoder->settings.highHz > 1000, "without it everything is decoded");
    r.model->config().save();   // for the rigs after this one
}

void uploads()
{
    Ft8Fake::HttpServer eqsl;
    eqsl.response = "Error: test";
    Ft8LogSecrets secrets(std::make_shared<Ft8Fake::MemoryStore>());
    secrets.setEqslPassword(QStringLiteral("pw"));
    Rig r([](Ft8ToolConfig& c) {
        c.contest.enabled = false;   // the contest log refuses a QSO without an exchange
        c.logging.contestingOnly = false;
        c.logging.eqsl = true;
        c.logging.eqslUser = QStringLiteral("K1ABC");
    });
    auto* u = r.window->findChild<Ft8LogUploads*>();
    check(u != nullptr, "(the window has its uploads)");
    if (!u) { return; }
    u->setSecrets(&secrets);
    u->setEqslUrl(QUrl(eqsl.url()));
    Ft8QsoComplete done;
    done.dxCall = QStringLiteral("K9AUTO");
    done.on = done.off = QDateTime::currentDateTimeUtc();
    emit r.window->qsoPanel()->logQsoRequested(done, true);
    check(Ft8Fake::waitFor([&] { return !eqsl.requests.isEmpty(); }) && eqsl.requests.first().target.contains("K9AUTO"), "a logged QSO goes to eQSL when that is on");
    check(Ft8Fake::waitFor([&] { return r.window->warningText().contains(QLatin1String("Error: test")); }), "...and the header says when it was not taken");
}

void labels()
{
    Rig r;
    r.decoder->decode("CQ W1AW FN31", -8, 1000);
    r.decoder->decode("CQ N5OTH EM12", -8, 1300);
    auto* waterfall = r.w<Ft8WaterfallWidget>("ft8Waterfall");
    emit waterfall->labelDoubleClicked(r.decoder->slot.startMs, QStringLiteral("N5OTH"), 1000);
    check(r.w<QLineEdit>("ft8DxCall")->text().isEmpty(), "a waterfall callsign with no such decode does nothing");
    emit waterfall->labelDoubleClicked(r.decoder->slot.startMs, QStringLiteral("N5OTH"), 1300);
    check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("N5OTH") && r.engine->isEnabled(), "a waterfall callsign works its own decode");
}

// A radio that sends no audio while it transmits (TCI): the waterfall stops for the over, no black rows.
void waterfallStopsForSilentOver()
{
    Rig r;
    auto* waterfall = r.w<Ft8WaterfallWidget>("ft8Waterfall");
    const QVector<float> line(500, -60.0f);
    const qint64 t0 = r.clock - r.clock % 15000;
    for (int i = 0; i <= 10; ++i) emit r.model->spectrumLine(t0 + i * 160, line);
    const qint64 last = t0 + 1600;
    r.radio.transmitModel().setTransmitting(true);
    r.radio.transmitModel().setTransmitting(false);
    emit r.model->spectrumLine(last + 13700, line);
    check(waterfall->shownMs(last) <= 320, "an over without audio takes no room on the waterfall");
    emit r.model->spectrumLine(last + 13700 + 1600, line);
    check(waterfall->shownMs(last) >= 1600, "...and a gap in receive still does");
}

// The control panel as the window's sheet draws it, at its smallest and larger.
void controlsLayout()
{
    Rig r;
    auto* w = r.window.get();
    const auto box = [&](const char* name) {
        QWidget* c = r.w<QWidget>(name);
        return QRect(c->mapTo(w, QPoint(0, 0)), c->size());
    };
    for (const QSize& size : {w->minimumSizeHint(), QSize(1280, 900)}) {
        w->resize(size);
        settle(100);
        const QRect enable = box("ft8EnableTx"), halt = box("ft8HaltTx");
        for (const char* name : {"ft8EnableTx", "ft8HaltTx", "ft8Tune", "ft8LogQso", "ft8CallCq", "ft8Reply", "ft8Pounce", "ft8AutoSeq", "ft8HoldTx", "ft8TxFirst"}) {
            const auto* b = r.w<QPushButton>(name);
            check(b->height() >= b->fontMetrics().height() + 4 && b->width() >= b->fontMetrics().horizontalAdvance(b->text()) + 4
                      && b->height() >= b->minimumSizeHint().height(), "a button has room for its text");
        }
        const auto row = [&](std::initializer_list<const char*> names) {
            int right = enable.left() - 5;
            for (const char* name : names) {
                const QRect b = box(name);
                check(b.left() > right && b.left() - right <= 5 && std::abs(b.center().y() - box(*names.begin()).center().y()) <= 1, "a row's controls are side by side");
                right = b.right();
            }
            check(right == halt.right(), "...and end where the buttons do");
        };
        row({"ft8BandCombo", "ft8Mode"});
        row({"ft8AutoSeq", "ft8HoldTx", "ft8TxFirst"});
        row({"ft8CallCq", "ft8CqField"});
        row({"ft8WaitCall", "ft8DxCall", "ft8Reply"});
        row({"ft8Pounce", "ft8Respond"});
        int above = -1;
        for (const char* name : {"ft8BandCombo", "ft8EnableTx", "ft8Tune", "ft8AutoSeq", "ft8CallCq", "ft8Pounce", "ft8WaitCall"}) {
            check(box(name).left() == enable.left() && box(name).top() > above && (above < 0 || box(name).top() - above <= 12),
                  "the rows start at one left edge, the band and mode first, with no empty rows between");
            above = box(name).bottom();
        }
        const QRect odd = [&] {   // the other label takes the same room
            r.w<QPushButton>("ft8TxFirst")->toggle();
            settle(50);
            const QRect b = box("ft8TxFirst");
            r.w<QPushButton>("ft8TxFirst")->toggle();
            settle(50);
            return b;
        }();
        check(odd == box("ft8TxFirst"), "TX even and TX odd take the same room");
        const QRect card = box("ft8QrzCard");
        check(card.top() == box("ft8BandCombo").top() && card.bottom() == std::max(box("ft8DxCall").bottom(), box("ft8WaitCall").bottom()), "the QRZ card is as tall as the controls");
        for (const char* name : {"ft8TxOffset", "ft8RxOffset", "ft8Report"})
            check(!r.w<QWidget>(name)->isVisible(), "the offsets and the report have no box");
    }
}

// View: every panel named, the ones that can be hidden, where RX/QSO is, and that the next window has it the same.
void viewMenu()
{
    const auto saved = [] {
        return Ft8Panels::fromJson(QJsonDocument::fromJson(AppSettings::instance().value(QStringLiteral("Ft8WindowLayout")).toString().toUtf8())
                                       .object().value(QLatin1String("panels")).toObject());
    };
    const auto plain = [](Ft8ToolConfig& c) {
        c.contest = {};
        c.transmit.autoSeq = true;
        c.decoder.labelDoubleClick = false;
        c.decoder.mode = QStringLiteral("FT8");
    };
    AppSettings::instance().setValue(QStringLiteral("Ft8WindowLayout"), QString());
    {
        Rig r(plain);
        auto* menu = r.w<QMenu>("ft8ViewMenu");
        check(menu && r.w<QPushButton>("ft8ViewBtn")->menu() == menu, "(View has its menu)");
        const auto act = [&](const char* name) {
            emit menu->aboutToShow();
            return menu->findChild<QAction*>(QLatin1String(name));
        };
        const auto pick = [&](const char* name) { act(name)->trigger(); settle(50); };
        const auto shown = [&](const char* name) { return r.w<QWidget>(name)->isVisible(); };
        for (const char* name : {"ft8ViewWaterfall", "ft8ViewRxQso", "ft8ViewControls"})
            check(act(name)->isChecked() && !act(name)->isEnabled() && act(name)->toolTip() == QLatin1String("Always shown"),
                  "the waterfall, RX/QSO and the controls: ticked, greyed, and why");
        check(shown("ft8Map") && r.band()->isVisible() && shown("ft8QrzCard") && !shown("ft8QsoTxColumn"), "at first all is shown but Tx1 to Tx6");
        check(act("ft8ViewMap")->isChecked() && act("ft8ViewActivity")->isChecked() && act("ft8ViewQrz")->isChecked()
                  && !act("ft8ViewTxRows")->isChecked() && act("ft8ViewRxBelow")->isChecked(), "...and the menu says so");
        auto* waterfall = r.w<Ft8WaterfallWidget>("ft8Waterfall");
        const auto at = [&](QWidget* w) { return w->mapTo(r.window.get(), QPoint(0, 0)); };
        check(at(r.rx()).y() > at(waterfall).y() + waterfall->height(), "RX/QSO is below the waterfall");

        check(!act("ft8ViewRxBeside")->isChecked(), "...one place for RX/QSO, not both");
        pick("ft8ViewRxBeside");
        check(at(r.rx()).x() > at(waterfall).x() + waterfall->width() - 1 && at(r.rx()).y() < at(waterfall).y() + waterfall->height(), "...or beside it");
        check(at(r.w<QWidget>("ft8Map")).y() > at(waterfall).y() + waterfall->height() && r.window->minimumSizeHint().width() <= 1024,
              "...with the map in its place below, still on a 1024-wide screen");
        check(act("ft8ViewRxBeside")->isChecked() && !act("ft8ViewRxBelow")->isChecked(), "...and only that is ticked");
        pick("ft8ViewRxBelow");
        check(at(r.rx()).y() > at(waterfall).y() + waterfall->height() && at(r.w<QWidget>("ft8Map")).y() < at(waterfall).y() + waterfall->height(), "...and back");

        // Auto off: nothing else picks the message, so the rows are there whatever the menu says.
        r.w<QPushButton>("ft8AutoSeq")->setChecked(false);
        check(shown("ft8QsoTxColumn") && act("ft8ViewTxRows")->isChecked() && !act("ft8ViewTxRows")->isEnabled(), "without Auto the Tx rows are shown, and can't be hidden");
        r.w<QPushButton>("ft8AutoSeq")->setChecked(true);
        check(!shown("ft8QsoTxColumn"), "...with it they go again");
        pick("ft8ViewTxRows");
        check(shown("ft8QsoTxColumn"), "the operator can have them all the time");
        pick("ft8ViewTxRows");

        // The three panels alone: one column.
        check(!waterfall->labelDoubleClickEnabled(), "(the callsigns on the waterfall can't be double-clicked: the setting is off)");
        for (const char* name : {"ft8ViewMap", "ft8ViewActivity", "ft8ViewQrz"}) pick(name);
        check(!shown("ft8Map") && !r.band()->isVisible() && !shown("ft8QrzCard") && shown("ft8Waterfall") && r.rx()->isVisible() && shown("ft8EnableTx"),
              "the map, Band activity and the QRZ card are hidden");
        check(waterfall->labelDoubleClickEnabled(), "without Band activity the callsigns on the waterfall can be double-clicked");
        r.window->resize(r.window->minimumSizeHint());
        settle();
        auto* strip = r.w<QWidget>("ft8BottomStrip");
        const auto y = [&](const char* name) { return r.w<QWidget>(name)->mapTo(strip, QPoint(0, 0)).y(); };
        check(r.window->width() <= 600 && waterfall->width() >= 480, "the window is one narrow column");
        check(y("ft8SlotClock") > y("ft8SettingsBtn") + r.w<QWidget>("ft8SettingsBtn")->height() / 2 && r.w<QWidget>("ft8SlotClock")->width() >= 225,
              "...its foot takes a second line, and the clock is whole");
        r.window->resize(1200, 800);
        settle();
        check(std::abs(y("ft8SlotClock") - y("ft8SettingsBtn")) < 10, "...and one line in a wide window");
        pick("ft8ViewRxBeside");
        check(!r.w<QWidget>("ft8BottomSplit")->isVisible() && r.rx()->isVisible(), "beside the waterfall with nothing below: one row");
        check(saved() == Ft8Panels{false, false, false, false, true}, "all of it is saved");
        r.window->hide();
    }
    {
        Rig r(plain);
        check(!r.w<QWidget>("ft8Map")->isVisible() && !r.band()->isVisible() && !r.w<QWidget>("ft8QrzCard")->isVisible() && r.rx()->isVisible(),
              "the next window has the same panels");
        {
            auto* menu = r.w<QMenu>("ft8ViewMenu");
            emit menu->aboutToShow();
            auto* waterfall = r.w<QWidget>("ft8Waterfall");
            check(r.rx()->mapTo(r.window.get(), QPoint(0, 0)).x() > waterfall->mapTo(r.window.get(), QPoint(0, 0)).x() + waterfall->width() - 1
                      && menu->findChild<QAction*>(QStringLiteral("ft8ViewRxBeside"))->isChecked()
                      && !menu->findChild<QAction*>(QStringLiteral("ft8ViewRxBelow"))->isChecked(),
                  "...and RX/QSO in the same place, the menu too");
        }
        r.window->findChild<QMenu*>(QStringLiteral("ft8ViewMenu"))->findChild<QAction*>(QStringLiteral("ft8ViewReset"))->trigger();
        settle();
        check(r.w<QWidget>("ft8Map")->isVisible() && r.band()->isVisible() && r.w<QWidget>("ft8QrzCard")->isVisible() && saved() == Ft8Panels{},
              "Reset layout brings everything back");
        auto* waterfall = r.w<Ft8WaterfallWidget>("ft8Waterfall");
        check(!waterfall->labelDoubleClickEnabled(), "...and the setting for the callsigns counts again");
        r.window->hide();
    }
    AppSettings::instance().setValue(QStringLiteral("Ft8WindowLayout"), QString());
}

// "Next:" under the RX/QSO pane.
void nextTransmission()
{
    Rig r([](Ft8ToolConfig& c) {   // the settings are the ones the tests before left
        c.decoder.mode = QStringLiteral("FT8");
        c.transmit.txFirst = true;
        c.contest.enabled = false;
    });
    auto* next = r.w<QLabel>("ft8NextTx");
    r.window->qsoPanel()->refreshState();
    check(next && next->isVisible() && next->text() == QLatin1String("Next: CQ K1ABC FN42 (TX is off)"), "Tx off: the message that would go out");
    r.w<QPushButton>("ft8CallCq")->click();
    check(r.engine->isEnabled() && next->text() == QLatin1String("Next: CQ K1ABC FN42"), "Call CQ: armed, and it goes out next");
    r.keyNextSlot();
    r.window->qsoPanel()->refreshState();
    check(r.engine->isTransmitting() && next->text().isEmpty(), "on the air it is empty: the pane lists what is being sent");
    r.w<QPushButton>("ft8HaltTx")->click();
    check(!next->text().isEmpty(), "and back after it");
    r.released();
    r.w<QComboBox>("ft8CqField")->setEditText(QStringLiteral("POTA"));
    r.w<QPushButton>("ft8CallCq")->click();
    check(next->text() == QLatin1String("Next: CQ POTA K1ABC FN42"), "(calling CQ POTA)");
    r.window->close();
    check(r.w<QComboBox>("ft8CqField")->currentText().isEmpty() && r.window->qsoPanel()->nextMessage() == QLatin1String("CQ K1ABC FN42"),
          "closing the window forgets the word");
}

void size()
{
    Rig r;
    const QSize min = r.window->minimumSizeHint();
    std::printf("      smallest size %d x %d\n", min.width(), min.height());
    check(min.width() <= 1024 && min.height() <= 690, "the window fits a 1024x768 screen less a menu bar and a taskbar");
}

// "Import from WSJT-X" brings the mode. It goes the Mode box's way.
void importedMode(const QString& dir)
{
    Rig r([](Ft8ToolConfig& c) {
        c.contest = {};
        c.decoder.mode = QStringLiteral("FT8");
    });
    const QString path = Ft8WsjtxFixture::write(dir + QStringLiteral("/WSJT-X.ini"), "[Configuration]\nTxWatchdog=9\n[Common]\nMode=FT4\nTxFreq=1700\n");
    const auto import = [&r, &path] {
        QTimer::singleShot(0, r.window.get(), [&path] {
            auto* settings = qobject_cast<Ft8ConfigDialog*>(QApplication::activeModalWidget());
            if (!settings) return;
            settings->openImport(path);
            settings->findChild<QPushButton*>(QStringLiteral("ft8ImportOk"))->click();
            settings->findChild<QPushButton*>(QStringLiteral("ft8CfgOk"))->click();
        });
        r.w<QPushButton>("ft8SettingsBtn")->click();
    };
    QSignalSpy tune(r.window.get(), &Ft8Window::tuneRequested);
    import();
    check(r.model->mode() == Ft8Mode::Ft4 && r.w<QComboBox>("ft8Mode")->currentText() == QLatin1String("FT4") && tune.size() == 1
              && r.model->config().transmit.watchdogMinutes == 9 && r.w<QSpinBox>("ft8TxOffset")->value() == 1700,
          "an imported FT4 switches the window, and asks for the band's FT4 frequency");
    import();
    check(tune.size() == 1, "...once: the settings again don't retune");
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    TestSettingsProfile profile(QStringLiteral("ft8-window-tx"));
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    OfflineMapNetwork offline;
    QTemporaryDir logs;
    UdpPeer peer;
    AppSettings::instance().load();
    Ft8ToolConfig c;
    c.station.myCall = QStringLiteral("K1ABC");
    c.station.myGrid = QStringLiteral("FN42");
    c.saving.allTxtDir = logs.path();
    c.network.udpPort = peer.socket.localPort();
    c.network.acceptRequests = true;
    c.transmit.autoSeq = true;
    c.save();
    // A LoTW list of today: the window doesn't download one.
    QFile lotw(Ft8LotwUsers::cachePath());
    check(QDir().mkpath(QFileInfo(lotw).absolutePath()) && lotw.open(QIODevice::WriteOnly)
              && lotw.write("W1AW," + QDate::currentDate().toString(Qt::ISODate).toLatin1() + ",12:00:00\n") > 0,
          "(a LoTW list is in place)");
    lotw.close();

    fromDoubleClickToTheRadio(logs.path());
    closingStopsEverything();
    losingTheRadioClearsTheArms();
    retuning();
    replaying();
    replayedDecodes();
    mapPicks();
    sentLive();
    keysAndSettings();
    networkRequests(peer);
    refusedNetworkRequests(peer);
    picks();
    labels();
    waterfallStopsForSilentOver();
    logQso(logs.path());
    contestQso(logs.path());
    houndWindow();
    importedMode(logs.path());
    uploads();
    size();
    controlsLayout();
    viewMenu();
    nextTransmission();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

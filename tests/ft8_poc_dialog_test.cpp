// FT8 PoC window (sprint item 17): what a simulated or replayed decode does in the real window, and the
// `get ft8` snapshot it builds. The window is built on a RadioModel with no radio; no jt9 runs (the model is
// not started), nothing is transmitted and nothing leaves the process.
#include "TestSettingsProfile.h"
#include "core/DxccColorProvider.h"
#include "core/TxKeyingMarker.h"
#include "gui/Ft8FoxLogWindow.h"
#include "gui/Ft8FoxWidgets.h"
#include "gui/Ft8InputMeter.h"
#include "gui/CanonMessageBox.h"
#include "gui/Ft8PocDialog.h"
#include "gui/Ft8QrzCard.h"
#include "gui/Ft8QsoPanel.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8UdpServer.h"
#include "models/RadioModel.h"

#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "gui/Ft8WaterfallWidget.h"
#include <QTimeZone>
#include "core/PskReporterClient.h"
#include "gui/map/MapDisplayWidget.h"
#include "gui/map/MapMarkerBatchItem.h"
#include "gui/map/MapMarkerItem.h"
#include <QGeoView/QGVMap.h>
#include "gui/map/MapView.h"
#include <QTest>
#include "core/MaidenheadLocator.h"
#include <QGeoView/QGVProjection.h>
#include <QGeoView/QGVMapQGView.h>
#include <QGeoView/QGVMap.h>

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QLayout>
#include <QStyle>
#include <QStyleOptionButton>
#include <QStyleOptionComboBox>
#include <QMenu>
#include <QMouseEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QFontInfo>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QMessageBox>
#include <QMouseEvent>
#include <QTimer>
#include <QDialog>
#include <QThread>
#include <QElapsedTimer>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include "gui/KeyboardKeyingGuard.h"
#include "models/Ft8Saver.h"
#include "models/Ft8WsjtxCredit.h"
#include "models/Ft8TxController.h"
#include <cstdlib>
#include <functional>
#include <vector>

namespace AetherSDR {
// The marker batch's label colors (the class names this friend; map_live_update_test has its own).
class MapBatchItemTestAccess {
public:
    static QColor labelText(const MapMarkerBatchItem& item) { return item.m_labelText; }
    static QColor labelHalo(const MapMarkerBatchItem& item) { return item.m_labelHalo; }
    // The map's marker batch: map items have their own tree (QGVItem), not QObject children.
    static MapMarkerBatchItem* batchOf(QWidget* view)
    {
        auto* map = view ? view->findChild<QGVMap*>() : nullptr;
        if (!map) return nullptr;
        std::function<MapMarkerBatchItem*(QGVItem*)> walk = [&](QGVItem* item) -> MapMarkerBatchItem* {
            if (auto* batch = dynamic_cast<MapMarkerBatchItem*>(item)) return batch;
            for (int i = 0; item && i < item->countItems(); ++i)
                if (auto* found = walk(item->getItem(i))) return found;
            return nullptr;
        };
        return walk(map->rootItem());
    }
    // The station's own marker labels (one per world copy).
    static QList<MapMarkerItem*> homeMarkersOf(QWidget* view)
    {
        QList<MapMarkerItem*> out;
        auto* map = view ? view->findChild<QGVMap*>() : nullptr;
        if (!map) return out;
        std::function<void(QGVItem*)> walk = [&](QGVItem* item) {
            if (auto* m = dynamic_cast<MapMarkerItem*>(item); m && m->marker().isHome) out << m;
            for (int i = 0; item && i < item->countItems(); ++i) walk(item->getItem(i));
        };
        walk(map->rootItem());
        return out;
    }
};
} // namespace AetherSDR

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}
void settle(int ms = 200)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}
} // namespace (helpers)

namespace AetherSDR {
// PskReporterClient's test friend (as psk_reporter_map_behavior_test has its own): feed one MQTT message, and keep the
// client's on-disk cache in a temporary folder so a test can never touch the operator's saved reports.
class PskReporterClientTestAccess {
public:
    static void mqtt(PskReporterClient& c, const QByteArray& payload) { c.handleMqttMessage(QString(), payload); }
    static void cacheDir(PskReporterClient& c, const QString& dir) { c.m_cacheDirectoryOverride = dir; }
};
} // namespace AetherSDR

namespace {

void QTest_mouseClick(QWidget* w)
{
    if (!w) return;
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), w->mapToGlobal(QPointF(5, 5)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &press);
}
QString readAll(const QString& path)
{
    QFile f(path);   // Text mode: ALL.TXT has CRLF line ends on Windows, as WSJT-X writes it
    return f.open(QIODevice::ReadOnly | QIODevice::Text) ? QString::fromLatin1(f.readAll()) : QString();
}
} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    TestSettingsProfile profile(QStringLiteral("ft8-poc-dialog"));
    QApplication app(argc, argv);
    QTemporaryDir dir;
    RadioModel radio;
    Ft8Jt9PocModel model(radio);
    Ft8PocConfig cfg;
    cfg.station.myCall = QStringLiteral("K5PTB");
    cfg.station.myGrid = QStringLiteral("EM10");
    cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
    cfg.saving.wav = Ft8PocConfig::Saving::Wav::None;
    cfg.saving.removeOld = false;
    cfg.logging.cloudlogUrl = QStringLiteral("https://op:hunter2@cloud.example/x?key=TOPSECRET");
    model.setConfig(cfg);
    DxccColorProvider dxcc;
    Ft8PocDialog dialog(&model, &dxcc);
    dialog.setMapBandWithoutSlice(QStringLiteral("20m"));   // no slice here: the band the map shows
    dialog.show();
    settle();

    // The snapshot's shape, before anything happens.
    const QJsonObject all = dialog.automationSnapshot(QString(), 50);
    check(all.contains(QStringLiteral("window")) && all.contains(QStringLiteral("decodes")) && all.contains(QStringLiteral("slots"))
              && all.contains(QStringLiteral("qso")) && all.contains(QStringLiteral("tx")) && all.contains(QStringLiteral("config")),
          "get ft8: no selector returns every part");
    const QJsonObject win = all.value(QStringLiteral("window")).toObject();
    check(win.value(QStringLiteral("open")).toBool() && !win.value(QStringLiteral("monitoring")).toBool()
              && win.value(QStringLiteral("mode")).toString() == QLatin1String("FT8") && win.contains(QStringLiteral("dialMhz"))
              && win.contains(QStringLiteral("band")) && win.value(QStringLiteral("rxOffsetHz")).toInt() == 1500
              && win.value(QStringLiteral("txOffsetHz")).toInt() == 1500 && win.value(QStringLiteral("mapStations")).toInt() == 0,
          "window: open, monitoring, mode, dial, band, offsets");
    const QJsonObject tx = all.value(QStringLiteral("tx")).toObject();
    check(tx.value(QStringLiteral("state")).toString() == QLatin1String("Off") && !tx.value(QStringLiteral("enabled")).toBool(),
          "tx: Off and not enabled with no engine");
    const QJsonObject qso = all.value(QStringLiteral("qso")).toObject();
    check(qso.value(QStringLiteral("tx")).toArray().size() == 6 && qso.contains(QStringLiteral("progress")) && qso.contains(QStringLiteral("dxCall"))
              && qso.contains(QStringLiteral("callingCq")) && qso.contains(QStringLiteral("txFirst")) && qso.contains(QStringLiteral("ntx"))
              && qso.value(QStringLiteral("respond")).toString() == QLatin1String("CQ: None")
              && !qso.value(QStringLiteral("pounce")).toBool() && !qso.value(QStringLiteral("waitCall")).toBool()
              && !qso.value(QStringLiteral("bestSp")).toBool(),
          "qso: progress, ntx, Tx1-Tx6, DX call and grid, callingCq, txFirst, the respond pick and the Wait features");
    // Paul (2026-12-12): the meter read 77 dB with no control for it in the window (WSJT-X's input level is the
    // sound card's; a Flex user's DAX slider is not in this window's path). The Rx slider sets the gain.
    {
        auto* rx = dialog.findChild<QSlider*>(QStringLiteral("ft8RxGain"));
        auto* value = dialog.findChild<QLabel*>(QStringLiteral("ft8RxGainValue"));
        check(rx && value && rx->minimum() == -50 && rx->maximum() == 20 && rx->value() == 0 && value->text() == QLatin1String("0"),
              "Rx gain: -50..+20 dB, at 0 by default");
        if (rx) rx->setValue(-20);
        check(model.config().decoder.rxGainDb == -20 && value && value->text() == QLatin1String("-20")
                  && dialog.automationSnapshot(QString(), 5).value(QStringLiteral("window")).toObject()
                         .value(QStringLiteral("rxGainDb")).toInt() == -20,
              "moving it sets the config's Rx gain at once, the read-out and get ft8's window.rxGainDb");
        if (rx) rx->setValue(5);
        check(value && value->text() == QLatin1String("+5"), "a gain above 0 reads with its sign");
        Ft8PocConfig cfg = model.config();
        cfg.decoder.rxGainDb = -7;
        model.setConfig(cfg);   // a whole new config, as Settings OK and Import bring one
        auto* displayBtn = dialog.findChild<QToolButton*>(QStringLiteral("ft8DisplayBtn"));
        if (displayBtn) displayBtn->click();   // syncDisplayControls, the path Settings OK takes too
        if (QWidget* popup = QApplication::activePopupWidget()) popup->close();
        check(rx && rx->value() == -7 && value && value->text() == QLatin1String("-7"), "a whole new config moves the slider");
        if (rx) rx->setValue(0);

        float x[3] = {1.0f, -0.5f, 0.25f};
        Ft8Jt9PocModel::applyRxGain(x, 3, -20);
        check(std::abs(x[0] - 0.1f) < 1e-6f && std::abs(x[1] + 0.05f) < 1e-6f && std::abs(x[2] - 0.025f) < 1e-6f,
              "the model scales live audio by 10^(dB/20): -20 dB is a tenth");
        float y[1] = {0.3f};
        Ft8Jt9PocModel::applyRxGain(y, 1, 0);
        check(y[0] == 0.3f, "0 dB leaves the audio as it is");
    }

    // T3 (2026-12-12): qso.txFirst read false while keying ran in the even slots. It is the box keying uses, not the
    // sequencer's last pick (which only a double-click or a reply sets).
    {
        auto* box = dialog.findChild<QCheckBox*>(QStringLiteral("ft8TxFirst"));
        const bool was = box && box->isChecked();
        bool follows = box != nullptr;
        for (const bool want : {!was, was}) {
            if (box) box->setChecked(want);
            follows = follows && dialog.automationSnapshot(QStringLiteral("qso"), 5).value(QStringLiteral("qso")).toObject()
                                         .value(QStringLiteral("txFirst")).toBool() == want;
        }
        check(follows, "qso.txFirst follows the TX even/1st box, both ways");
    }
    const QString dump = QString::fromUtf8(QJsonDocument(all.value(QStringLiteral("config")).toObject()).toJson());
    check(!dump.contains(QLatin1String("hunter2")) && !dump.contains(QLatin1String("TOPSECRET")), "config: no secret in the snapshot");
    check(dialog.automationSnapshot(QStringLiteral("tx"), 5).keys() == QStringList{QStringLiteral("tx")}
              && dialog.automationSnapshot(QStringLiteral("slots"), 5).keys() == QStringList{QStringLiteral("slots")},
          "a selector returns only its part");

    // A station no rule matched is drawn on the map in the decode tables' text color (readable on the dark basemap),
    // not the theme's blue, which read as New Call for a station already worked (Paul, 2026-12-19).
    {
        const QColor ink = ThemeManager::instance().color(QStringLiteral("color.canon.ink"));
        const QColor mapBg = ThemeManager::instance().color(QStringLiteral("color.map.darkBackground"));
        check(Ft8PocDialog::mapMarkerColor(QColor()) == Ft8Highlighter::readable(ink, mapBg)
                  && Ft8PocDialog::mapMarkerColor(QColor())
                         != ThemeManager::instance().color(QStringLiteral("color.canon.category.blue")),
              "map: a station no rule matched is in the tables' text color, not blue");
        check(Ft8PocDialog::mapMarkerColor(QColor(QStringLiteral("#ff00ff")))
                  == Ft8Highlighter::readable(QColor(QStringLiteral("#ff00ff")), mapBg),
              "map: a rule's color still wins");
    }

    // A simulated decode: shown, tagged, and nowhere else.
    QTableWidget* activity = nullptr;
    for (QTableWidget* t : dialog.findChildren<QTableWidget*>())
        if (t->accessibleName() == QLatin1String("FT8 Band activity")) activity = t;
    check(activity != nullptr, "(Band activity found)");
    QString why;
    Ft8Jt9PocModel::Injection inj;
    inj.message = QStringLiteral("CQ W1AW FN31");
    inj.snr = -6;
    check(model.injectDecode(inj, &why), "inject a simulated CQ with a grid");
    settle();
    bool tagged = false, toolTip = false;
    for (int r = 0; activity && r < activity->rowCount(); ++r) {
        const QTableWidgetItem* it = activity->item(r, 4);
        if (it && it->text().contains(QLatin1String("[SIM]")) && it->text().contains(QLatin1String("CQ W1AW FN31"))) {
            tagged = true;
            toolTip = it->toolTip().startsWith(QLatin1String("SIM"));
        }
    }
    check(tagged, "Band activity shows it with a [SIM] tag in the row");
    check(toolTip, "...and SIM in its tooltip");
    const QJsonObject after = dialog.automationSnapshot(QString(), 50);
    const QJsonArray rows = after.value(QStringLiteral("decodes")).toArray();
    check(rows.size() == 1 && rows[0].toObject().value(QStringLiteral("simulated")).toBool()
              && rows[0].toObject().value(QStringLiteral("message")).toString() == QLatin1String("CQ W1AW FN31")
              && rows[0].toObject().contains(QStringLiteral("filteredOut")) && rows[0].toObject().contains(QStringLiteral("highlight"))
              && rows[0].toObject().value(QStringLiteral("snr")).toInt() == -6,
          "get ft8 decodes: the row, flagged simulated, with its filter and highlight fields");
    check(after.value(QStringLiteral("window")).toObject().value(QStringLiteral("mapStations")).toInt() == 0,
          "the map has no station for it (its message carries a grid, which a real CQ would place)");
    settle(400);
    check(readAll(QDir(cfg.saving.allTxtDir).filePath(QStringLiteral("ALL.TXT"))).isEmpty(), "ALL.TXT has nothing from it");

    // The QSO area (layout + QRZ item): the six Tx rows, their markers and the QRZ card are in the real window;
    // a call heard only in a simulated decode is never looked up. The lookup is a fake: nothing reaches QRZ.
    {
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        check(panel && panel->qrzCard(), "the real window has the QSO panel and its QRZ card");
        bool rows = panel != nullptr;
        for (int n = 1; panel && n <= 6; ++n) {
            auto* now = panel->findChild<QPushButton*>(QStringLiteral("ft8TxNow%1").arg(n));
            rows = rows && panel->findChild<QRadioButton*>(QStringLiteral("ft8TxNext%1").arg(n))
                   && panel->findChild<QLineEdit*>(QStringLiteral("ft8Tx%1Text").arg(n))
                   && now && transmitControlMatch(now) == TransmitControlMatch::Marker;
        }
        check(rows, "the six Tx rows are present, each Now button with its TX-keying marker");
        // The window fits a 1024x768 screen less its taskbar (Windows 11: 48 px) or its menu bar and Dock (macOS:
        // about 95 px). The minimum is the layout's own, never a fixed size that could hide contents that need more;
        // the offscreen platform's font is wider than macOS's (966x662 there), so these bounds hold some slack.
        dialog.layout()->activate();
        std::printf("      window minimum %dx%d, layout needs %dx%d, panel %dx%d\n", dialog.minimumWidth(), dialog.minimumHeight(),
                    dialog.minimumSizeHint().width(), dialog.minimumSizeHint().height(),
                    panel ? panel->minimumSizeHint().width() : 0, panel ? panel->minimumSizeHint().height() : 0);
        check(dialog.minimumSize() == dialog.minimumSizeHint(),
              "the window's minimum size is what its layout needs, so it can never clip the panes");
        // Layout v3 took the header to a bar and the info row out: about 545 high (690 is the screen's limit; 600 keeps
        // the room that was won from creeping back unnoticed).
        check(dialog.minimumWidth() <= 1000 && dialog.minimumHeight() <= 600,
              "the window's minimum fits a 1024x768 screen less a taskbar or a menu bar and Dock (at most 1000x600)");

        // The credit to WSJT-X, in the header, right-justified against the close button. WSJT-X asks a derivative
        // work to display its copyright notice prominently (mainwindow.cpp, on_actionCopyright_Notice_triggered):
        // the notice, exactly, is the credit's tooltip and accessible description, and a click shows it.
        auto* credit = dialog.findChild<QLabel*>(QStringLiteral("ft8WsjtxCredit"));
        QToolButton* close = nullptr;
        for (auto* b : dialog.findChildren<QToolButton*>())
            if (b->accessibleName() == QLatin1String("Close") && b->isVisible()) close = b;
        const QString notice = QString::fromLatin1(Ft8WsjtxCredit::kNotice);
        check(credit && credit->isVisible() && credit->text().contains(QLatin1String("WSJT-X"))
                  && credit->text().contains(QLatin1String("WSJT Development Group")),
              "the header credits WSJT-X and the WSJT Development Group");
        check(notice.startsWith(QLatin1String("The algorithms, source code, look-and-feel of WSJT-X"))
                  && notice.endsWith(QLatin1String("and other members of the WSJT Development Group."))
                  && credit && credit->toolTip().contains(notice.toHtmlEscaped())
                  && credit->accessibleDescription() == notice,
              "its tooltip and accessible description are WSJT-X's whole copyright notice");
        if (credit && close) {
            const QRect c(credit->mapTo(&dialog, QPoint(0, 0)), credit->size());
            const QRect x(close->mapTo(&dialog, QPoint(0, 0)), close->size());
            std::printf("      credit %d..%d at y %d, close button %d..%d at y %d\n", c.left(), c.right(), c.center().y(),
                        x.left(), x.right(), x.center().y());
            check(c.right() < x.left() && x.left() - c.right() <= 48 && std::abs(c.center().y() - x.center().y()) <= 4,
                  "the credit ends just left of the close button, on its line");
        } else {
            check(false, "the credit ends just left of the close button, on its line (credit or close button missing)");
        }
        if (credit) {
            QMouseEvent press(QEvent::MouseButtonPress, QPointF(4, 4), credit->mapToGlobal(QPointF(4, 4)), Qt::LeftButton,
                              Qt::LeftButton, Qt::NoModifier);
            QCoreApplication::sendEvent(credit, &press);
            settle(100);
            auto* box = dialog.findChild<CanonMessageBox*>(QStringLiteral("ft8WsjtxNotice"));
            bool shown = false;
            for (QLabel* l : box ? box->findChildren<QLabel*>() : QList<QLabel*>()) shown = shown || l->text() == notice;
            check(box && box->isVisible() && shown, "a click on the credit shows the notice, in the window's own message box");
            bool ack = false;
            for (QLabel* l : box ? box->findChildren<QLabel*>() : QList<QLabel*>())
                ack = ack || (l->text().contains(QLatin1String("inspired by the FT8 page of the OpenX6X00 configurator"))
                              && l->text().contains(QLatin1String("AD1C")));
            check(ack && credit && !credit->text().contains(QLatin1String("OpenX6X00")),
                  "...with the other acknowledgments (OpenX6X00's UI, cty.dat ...), which the header's one line leaves out");
            if (box) box->close();
            settle(50);
        }
        // File > About FT8/FT4... (RFC #8044 D4): the notice word for word, in the window's own message box.
        {
            QAction* about = nullptr;
            for (QAction* a : dialog.findChildren<QAction*>(QStringLiteral("ft8AboutAction"))) about = a;
            check(about && about->text() == QLatin1String("About FT8/FT4..."), "the File menu has About FT8/FT4...");
            if (about) {
                about->trigger();
                settle(100);
                auto* box = dialog.findChild<CanonMessageBox*>(QStringLiteral("ft8About"));
                bool shown = false, versions = false, ack = false;
                for (QLabel* l : box ? box->findChildren<QLabel*>() : QList<QLabel*>()) {
                    shown = shown || l->text() == notice;
                    versions = versions || l->text().contains(QLatin1String("3.0.0, 3.0.1 and 3.0.2"));
                    ack = ack || l->text().contains(QLatin1String("inspired by the FT8 page of the OpenX6X00 configurator"));
                }
                check(box && box->isVisible() && shown && versions,
                      "About shows WSJT-X's notice word for word, and the supported WSJT-X releases");
                check(ack, "...and the other acknowledgments: the UI inspired by OpenX6X00");
                if (box) box->close();
                settle(50);
            }
        }
        if (panel) {
            QStringList asked;
            panel->setLookupFunction([&asked](const QString& c) { asked << c; });
            Ft8SeqDecode sim;
            sim.message = QStringLiteral("CQ W1AW FN31");
            sim.snr = -6;
            sim.hz = 1500;
            panel->onDecodeDoubleClicked(sim, Qt::NoModifier);
            check(panel->sequencer().dxCall() == QLatin1String("W1AW") && asked.isEmpty()
                      && panel->qrzCard()->state() == Ft8QrzCard::State::Simulated,
                  "a double-click on the simulated W1AW sets DX Call but makes no lookup");
            const QJsonObject q = dialog.automationSnapshot(QStringLiteral("qso"), 5).value(QStringLiteral("qso")).toObject();
            check(q.value(QStringLiteral("qrz")).toObject().value(QStringLiteral("state")).toString() == QLatin1String("simulated")
                      && !q.value(QStringLiteral("qrz")).toObject().contains(QStringLiteral("email")),
                  "get ft8 qso: the qrz object says simulated and has no e-mail");
            panel->onUdpConfigure(QStringLiteral("N0REAL"), QString(), false);
            check(asked == QStringList{QStringLiteral("N0REAL")}, "(control) a call never heard in a simulation is looked up");
            panel->setLookupFunction({});
            QKeyEvent f4(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
            panel->handleKey(&f4);   // F4: DX Call cleared again
        }
    }

    // Layout v2 (2026-12-10): three panels across the bottom, Tx fields sized to the content, decode columns
    // wide enough for their widest item, the footer strip in the header, problems in the header's chip.
    {
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        QWidget* left = panel ? panel->findChild<QWidget*>(QStringLiteral("ft8QsoLeft")) : nullptr;
        QWidget* middle = panel ? panel->findChild<QWidget*>(QStringLiteral("ft8QsoMiddle")) : nullptr;
        QWidget* right = panel ? panel->qrzCard() : nullptr;
        check(left && middle && right, "the three bottom panels are present");
        if (left && middle && right) {
            const int lx = left->mapTo(&dialog, QPoint(0, 0)).x();
            const int mx = middle->mapTo(&dialog, QPoint(0, 0)).x();
            const int rx = right->mapTo(&dialog, QPoint(0, 0)).x();
            check(lx < mx && mx < rx && left->geometry().right() <= middle->geometry().left()
                      && middle->geometry().right() <= right->geometry().left(),
                  "...in left, middle, right order and side by side");
            check(left->findChild<QPushButton*>(QStringLiteral("ft8EnableTx")) && left->findChild<QLineEdit*>(QStringLiteral("ft8DxCall"))
                      && left->findChild<QSpinBox*>(QStringLiteral("ft8TxOffset"))
                      && middle->findChild<QLineEdit*>(QStringLiteral("ft8Tx1Text")) && !middle->findChild<QPushButton*>(QStringLiteral("ft8EnableTx")),
                  "...the controls on the left, Tx1-Tx6 in the middle");
        }
        // Tx fields: about 26 characters, the same for the five boxes and the Tx5 combo, and not stretched.
        const QFontMetrics fm(panel ? panel->font() : dialog.font());
        const int chars26 = fm.horizontalAdvance(QString(Ft8QsoPanel::kTxBoxChars, QLatin1Char('0')));
        const auto txBox = [&](int n) -> QWidget* {
            if (!panel) return nullptr;
            return n == 5 ? static_cast<QWidget*>(panel->findChild<QComboBox*>(QStringLiteral("ft8Tx5")))
                          : static_cast<QWidget*>(panel->findChild<QLineEdit*>(QStringLiteral("ft8Tx%1Text").arg(n)));
        };
        const auto txWidths = [&] { QList<int> w; for (int n = 1; n <= 6; ++n) w << (txBox(n) ? txBox(n)->width() : 0); return w; };
        const QList<int> narrow = txWidths();
        bool sized = true, same = true;
        for (int w : narrow) {
            sized = sized && w >= chars26 && w <= chars26 + 60;
            same = same && w == narrow.first();
        }
        std::printf("      Tx box widths %d %d %d %d %d %d (22 chars = %d px)\n", narrow[0], narrow[1], narrow[2], narrow[3], narrow[4], narrow[5], chars26);
        check(sized && same, "the six Tx fields are about 22 characters wide, the Tx5 combo the same");
        const QSize before = dialog.size();
        dialog.resize(before.width() + 400, before.height());
        settle();
        check(txWidths() == narrow, "...and do not stretch when the window widens");
        dialog.resize(before);
        settle();
        if (QWidget* box = txBox(1)) {
            const QString contest = QStringLiteral("<PA9XYZ> <G4ABC/P> R 570007 JO22DB");
            static_cast<QLineEdit*>(box)->setText(contest);
            check(static_cast<QLineEdit*>(box)->text() == contest && box->toolTip() == contest && contest.size() > 26 && contest.size() <= 37,
                  "a 35-character contest exchange is held whole, with its text in the tooltip");
            static_cast<QLineEdit*>(box)->clear();
        }

        // Decode columns: each at least as wide as its widest item, in both tables.
        QTableWidget* rx = nullptr;
        for (QTableWidget* t : dialog.findChildren<QTableWidget*>())
            if (t->accessibleName() == QLatin1String("FT8 RX Frequency")) rx = t;
        check(activity && rx, "(both decode tables found)");
        for (QTableWidget* t : {activity, rx}) {
            if (!t) continue;
            const QFontMetrics tf(t->font());
            std::printf("      column widths:");
            for (int c = 0; c < t->columnCount(); ++c) std::printf(" %d", t->columnWidth(c));
            std::printf("\n");
            const auto wide = [&](int col, const QString& sample) { return t->columnWidth(col) >= tf.horizontalAdvance(sample) + 8; };
            check(wide(0, QStringLiteral("00:00:00")) && wide(1, QStringLiteral("-30")) && wide(2, QStringLiteral("-0.9"))
                      && wide(3, QStringLiteral("3200")),
                  "the UTC, dB, DT and Hz columns fit their widest item");
            check(wide(4, QString(37, QLatin1Char('0'))) && wide(5, QStringLiteral("Central African Republic")),
                  "...and the message column fits 37 characters, the Country column the longest entity name");
        }
        // The operator's widths are kept: a column dragged in Band activity is saved when the window hides, and
        // another window gets it back (the signature is the font; here the stylesheet's).
        if (activity) {
            activity->horizontalHeader()->resizeSection(0, 140);
            settle(50);
            dialog.hide();   // saves
            const QString saved = AppSettings::instance().value(QStringLiteral("Ft8PocDialogColsActivity")).toString();
            check(saved.contains(QLatin1String(";140,")), "a dragged column width is saved");
            dialog.show();
            settle();
            check(activity->columnWidth(0) == 140, "...and is still in force when the window comes back");
            Ft8PocDialog again(&model, &dxcc);
            again.show();
            settle(100);
            QTableWidget* a2 = nullptr;
            for (QTableWidget* t : again.findChildren<QTableWidget*>())
                if (t->accessibleName() == QLatin1String("FT8 Band activity")) a2 = t;
            check(a2 && a2->columnWidth(0) == 140, "another window restores the saved width");
            again.hide();
            AppSettings::instance().remove(QStringLiteral("Ft8PocDialogColsActivity"));   // the later checks use the defaults
            activity->setProperty("ft8UserCols", false);
        }

        // Layout v3: the header is a bar as tall as the close button holding the two badges; the band, mode, File
        // and Settings are row 0 of the left grid; Pwr, the input meter, the slot clock and the watchdog are a strip
        // along the foot.
        const auto inHeader = [&](const char* name) {
            QWidget* w = dialog.findChild<QWidget*>(QString::fromLatin1(name));
            for (QWidget* p = w ? w->parentWidget() : nullptr; p; p = p->parentWidget())
                if (p->objectName() == QLatin1String("ft8Header")) return true;
            return false;
        };
        QWidget* header = dialog.findChild<QWidget*>(QStringLiteral("ft8Header"));
        check(header != nullptr, "(the header bar is found)");
        if (header) {
            check(header->findChildren<QAbstractButton*>().isEmpty() && header->findChildren<QComboBox*>().isEmpty()
                      && header->findChildren<QLineEdit*>().isEmpty() && header->findChildren<QAbstractSpinBox*>().isEmpty(),
                  "the header bar has no button, combo, line edit or spin box");
            check(inHeader("ft8Activity") && inHeader("ft8Warning"), "the header bar holds the two badges");
            int closeHeight = 0;
            for (QToolButton* b : dialog.findChildren<QToolButton*>(QString(), Qt::FindDirectChildrenOnly)) closeHeight = b->height();
            std::printf("      header bar %d high, close button %d\n", header->height(), closeHeight);
            check(closeHeight > 0 && header->height() <= closeHeight + 10, "the header bar is at most the close button + 10 px high");
            check(!inHeader("ft8SlotClock") && !inHeader("ft8Mode") && !inHeader("ft8FileBtn") && !inHeader("ft8SettingsBtn"),
                  "the slot clock, mode, File and Settings are not in it");
        }
        check(dialog.findChild<QWidget*>(QStringLiteral("ft8StartBtn")) == nullptr, "there is no Start button anywhere in the window");
        check(dialog.findChild<QWidget*>(QStringLiteral("ft8Info")) == nullptr && dialog.findChild<QWidget*>(QStringLiteral("ft8TxState")) == nullptr
                  && dialog.findChild<QWidget*>(QStringLiteral("ft8RfPower")) == nullptr,
              "no info row, no state label, no RF read-out");
        const auto yOf = [&](const char* name) {
            QWidget* w = dialog.findChild<QWidget*>(QString::fromLatin1(name));
            return w ? w->mapTo(&dialog, QPoint(0, 0)).y() : -1;
        };
        const auto xOf = [&](const char* name) {
            QWidget* w = dialog.findChild<QWidget*>(QString::fromLatin1(name));
            return w ? w->mapTo(&dialog, QPoint(0, 0)).x() : -1;
        };
        if (left) {
            for (const char* n : {"ft8BandCombo", "ft8Mode"}) {
                QWidget* w = left->findChild<QWidget*>(QString::fromLatin1(n));
                check(w && yOf(n) >= yOf("ft8Respond") + left->findChild<QWidget*>(QStringLiteral("ft8Respond"))->height() + 3,
                      (std::string(n) + " is in the left grid, below the Auto Seq row").c_str());
            }
            check(xOf("ft8BandCombo") < xOf("ft8Mode") && yOf("ft8BandCombo") == yOf("ft8Mode"), "band, then mode, left to right");
            // At the foot (Paul, 2026-12-20): the band and mode end where Tx6 does, and so does the QRZ card.
            {
                QWidget* bandBox = left->findChild<QWidget*>(QStringLiteral("ft8BandCombo"));
                QWidget* tx6 = dialog.findChild<QWidget*>(QStringLiteral("ft8Tx6Text"));
                QWidget* card = panel->qrzCard();
                const int tx6Foot = yOf("ft8Tx6Text") + tx6->height();
                std::printf("      feet: band %d, Tx6 %d, QRZ card %d; tops: card %d, Generate %d\n", yOf("ft8BandCombo") + bandBox->height(),
                            tx6Foot, yOf("ft8QrzCard") + card->height(), yOf("ft8QrzCard"), yOf("ft8GenStd"));
                check(std::abs(yOf("ft8BandCombo") + bandBox->height() - tx6Foot) <= 1, "the band and mode end level with Tx6");
                check(std::abs(yOf("ft8QrzCard") + card->height() - tx6Foot) <= 1 && std::abs(yOf("ft8QrzCard") - yOf("ft8GenStd")) <= 1,
                      "the QRZ card runs from the top of the Tx column to the foot of Tx6");
            }
            // A divider at each column's right edge in Band activity and RX Frequency: where a drag resizes it.
            {
                bool dividers = true;
                QStringList missing;
                for (QTableWidget* t : dialog.findChildren<QTableWidget*>(QStringLiteral("ft8Table"))) {
                    if (!t->isVisible()) continue;
                    QHeaderView* h = t->horizontalHeader();
                    const QImage img = h->grab().toImage();
                    const qreal dpr = img.devicePixelRatio();
                    for (int c = 0; c + 1 < h->count(); ++c) {
                        if (h->isSectionHidden(c)) continue;
                        const int x = h->sectionViewportPosition(c) + h->sectionSize(c) - 1;
                        if (x <= 0 || x >= h->width()) continue;
                        // The divider stands out from the header beside it (by at least 60 in lightness).
                        const QColor at = img.pixelColor(int(x * dpr), int(h->height() / 2 * dpr));
                        const QColor beside = img.pixelColor(int((x - 3) * dpr), int(h->height() / 2 * dpr));
                        if (std::abs(at.lightness() - beside.lightness()) < 60) {
                            dividers = false;
                            missing << QStringLiteral("%1:%2").arg(t->accessibleName()).arg(c);
                        }
                    }
                }
                if (!dividers) std::printf("      no divider at: %s\n", qPrintable(missing.join(QLatin1String(", "))));
                check(dividers, "each column in Band activity and RX Frequency has a divider at its right edge in the header");
            }
            // The four buttons used most (Paul, 2026-12-11): half as tall again as DX Call, one width, kept when the
            // window is wider; the band and mode are as tall. Layout v4 (Paul, 2026-12-20): two to a row, Enable TX and
            // Halt TX over Tune and Log QSO, each pair as wide as the column's widest row.
            {
                auto* dxBtn = left->findChild<QPushButton*>(QStringLiteral("ft8WaitCall"));
                auto* pounce = left->findChild<QPushButton*>(QStringLiteral("ft8Pounce"));
                QList<QPushButton*> big;
                for (const char* n : {"ft8EnableTx", "ft8HaltTx", "ft8Tune", "ft8LogQso"}) big << left->findChild<QPushButton*>(QString::fromLatin1(n));
                const int bigH = qRound(dxBtn->sizeHint().height() * 1.5);
                bool tall = true, oneWidth = true;
                for (QPushButton* b : big) {
                    tall = tall && b && std::abs(b->height() - bigH) <= 1 && b->font().bold();
                    oneWidth = oneWidth && b && std::abs(b->width() - big.first()->width()) <= 1;   // (an odd column: 1 px)
                }
                check(big.first()->text() == QLatin1String("Enable TX") && big[1]->text() == QLatin1String("Halt TX"),
                      "the buttons read Enable TX and Halt TX");
                check(tall && oneWidth, "Enable TX, Halt TX, Tune and Log QSO: one width (to a pixel), 1.5 times the DX Call button's height, bold");
                check(yOf("ft8EnableTx") == yOf("ft8HaltTx") && xOf("ft8EnableTx") < xOf("ft8HaltTx")
                          && yOf("ft8Tune") == yOf("ft8LogQso") && xOf("ft8Tune") < xOf("ft8LogQso")
                          && yOf("ft8EnableTx") + big.first()->height() <= yOf("ft8Tune")
                          && xOf("ft8EnableTx") == xOf("ft8Tune") && xOf("ft8HaltTx") == xOf("ft8LogQso")
                          && yOf("ft8Tune") + big.first()->height() <= yOf("ft8WaitCall"),
                      "Enable TX and Halt TX on one row, Tune and Log QSO under them, above the DX Call row");
                // Layout v5 (Paul, 2026-12-20): Reply, Pounce (and Best S+P in FT4) on a compact row of their own between
                // Tune/Log QSO and the DX Call row; the DX Call row is DX Call, the call, the respond box; every row of the
                // column ends at one right edge.
                const auto rightOf = [&](const char* n) { QWidget* w = left->findChild<QWidget*>(QString::fromLatin1(n)); return w ? xOf(n) + w->width() : -1; };
                const int rowLeft = xOf("ft8WaitCall");
                const int rowRight = rightOf("ft8HaltTx");
                std::printf("      right edges: Halt %d, Log QSO %d, Pounce %d, respond %d, mode %d\n", rightOf("ft8HaltTx"),
                            rightOf("ft8LogQso"), rightOf("ft8Pounce"), rightOf("ft8Respond"), rightOf("ft8Mode"));
                bool edge = true;
                for (const char* n : {"ft8LogQso", "ft8Pounce", "ft8Respond", "ft8Mode"}) edge = edge && std::abs(rightOf(n) - rowRight) <= 1;
                check(edge, "every row of the column ends at one right edge");
                bool leftEdge = true;
                for (const char* n : {"ft8EnableTx", "ft8Tune", "ft8Reply", "ft8BandCombo"}) leftEdge = leftEdge && std::abs(xOf(n) - rowLeft) <= 1;
                check(leftEdge, "...and starts at one left edge");
                auto* replyBtn = left->findChild<QPushButton*>(QStringLiteral("ft8Reply"));
                check(replyBtn && replyBtn->text() == QLatin1String("Reply") && yOf("ft8Reply") == yOf("ft8Pounce")
                          && xOf("ft8Reply") < xOf("ft8Pounce") && yOf("ft8Tune") + big.first()->height() <= yOf("ft8Reply")
                          && yOf("ft8Reply") + replyBtn->height() <= yOf("ft8WaitCall")
                          && std::abs(replyBtn->height() - dxBtn->height()) <= 1,
                      "Reply and Pounce: a compact row between Tune/Log QSO and the DX Call row");
                check(std::abs(yOf("ft8WaitCall") - yOf("ft8Respond")) <= 3 && xOf("ft8DxCall") < xOf("ft8Respond"),
                      "the DX Call row: DX Call, the call, the respond box");
                // The respond box is narrowed to the row, but never so far that its longest item is cut.
                if (auto* rc = left->findChild<QComboBox*>(QStringLiteral("ft8Respond"))) {
                    QStyleOptionComboBox o;
                    o.initFrom(rc);
                    const int field = rc->style()->subControlRect(QStyle::CC_ComboBox, &o, QStyle::SC_ComboBoxEditField, rc).width();
                    int longest = 0;
                    for (int i = 0; i < rc->count(); ++i) longest = std::max(longest, rc->fontMetrics().horizontalAdvance(rc->itemText(i)));
                    std::printf("      respond box %d, text field %d, longest item %d\n", rc->width(), field, longest);
                    check(field >= longest, "the respond box shows its longest item whole");
                }
                (void)pounce;
                const int w0 = big.first()->width();
                const QSize before = dialog.size();
                dialog.resize(before.width() + 300, before.height());
                settle(100);
                check(big.first()->width() == w0, "a wider window leaves the big buttons as they are");
                dialog.resize(before);
                settle(100);
                for (const char* n : {"ft8BandCombo", "ft8Mode"}) {
                    QWidget* w = left->findChild<QWidget*>(QString::fromLatin1(n));
                    check(w && std::abs(w->height() - bigH) <= 1, (std::string(n) + " is as tall as the big buttons").c_str());
                }
                check(dialog.findChild<QLineEdit*>(QStringLiteral("ft8DxGrid")) && !dialog.findChild<QLineEdit*>(QStringLiteral("ft8DxGrid"))->isVisible(),
                      "the DX Grid box is kept but not shown");
            }
            // Each control is as wide as its content needs, however wide the window (Paul, 2026-12-11): a combo or
            // spin box or button no wider than its hint, DX Call and DX Grid no wider than their longest entry.
            {
                const QSize before = dialog.size();
                dialog.resize(before.width() + 400, before.height());
                settle(100);
                QStringList wide;
                for (QWidget* w : left->findChildren<QWidget*>()) {
                    if (!w->isVisible() || qobject_cast<QLineEdit*>(w)) continue;
                    if (!(qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QAbstractButton*>(w))) continue;
                    const int own = std::max({w->sizeHint().width(), w->minimumSizeHint().width(), w->minimumWidth()});
                    if (w->width() > own + 1) wide << QStringLiteral("%1 %2>%3").arg(w->objectName()).arg(w->width()).arg(own);
                }
                for (const char* n : {"ft8DxCall", "ft8DxGrid"}) {
                    auto* e = left->findChild<QLineEdit*>(QString::fromLatin1(n));
                    const int need = e ? e->fontMetrics().horizontalAdvance(QLatin1String(std::string(n) == "ft8DxCall" ? "VK9/WW9WWW/P" : "WW00WW00")) + 24 : 0;
                    if (e && e->width() > need) wide << QStringLiteral("%1 %2>%3").arg(e->objectName()).arg(e->width()).arg(need);
                }
                QStringList clipped;   // a check box's label must fit beside its indicator
                for (QCheckBox* b : left->findChildren<QCheckBox*>()) {
                    // Where the style starts the label (past the painted indicator and the spacing), and the label.
                    QStyleOptionButton opt;
                    opt.initFrom(b);
                    opt.text = b->text();
                    opt.rect = QRect(0, 0, 1000, b->height());
                    const int start = b->style()->subElementRect(QStyle::SE_CheckBoxContents, &opt, b).left();
                    const int need = start + b->fontMetrics().horizontalAdvance(b->text()) + 2;
                    if (b->isVisible() && b->width() < need)
                        clipped << QStringLiteral("%1 %2<%3").arg(b->objectName()).arg(b->width()).arg(need);
                }
                std::printf("      check boxes too narrow for their label: %s\n", qPrintable(clipped.join(QLatin1String(", "))));
                check(clipped.isEmpty(), "every check box is wide enough for its label");
                std::printf("      wider than their content: %s\n", qPrintable(wide.join(QLatin1String(", "))));
                check(wide.isEmpty(), "every control in the left grid is as wide as its content needs, not stretched");
                dialog.resize(before);
                settle(100);
            }
            // Each drop-down opens as a full list (the Mac's popup under the sheet was a 7 px strip showing one item).
            for (const char* n : {"ft8Mode", "ft8BandCombo", "ft8Respond"}) {
                auto* c = dialog.findChild<QComboBox*>(QString::fromLatin1(n));
                if (!c || c->count() == 0) continue;
                c->showPopup();
                settle(300);
                const int rows = std::min(c->count(), c->maxVisibleItems());
                const int need = rows * c->view()->sizeHintForRow(0);
                std::printf("      %s list %d high for %d row(s) of %d\n", n, c->view()->height(), rows, c->view()->sizeHintForRow(0));
                check(c->view()->height() >= need - 2, (std::string(n) + " opens showing its items").c_str());
                c->hidePopup();
                settle(100);
            }
            // One height for every control of the grid: no taller than the Enable Tx button + 2 px.
            const int limit = left->findChild<QPushButton*>(QStringLiteral("ft8EnableTx"))->height() + 2;
            QStringList tall;
            for (QWidget* w : left->findChildren<QWidget*>()) {
                if (!w->isVisible() || !(qobject_cast<QLineEdit*>(w) || qobject_cast<QAbstractSpinBox*>(w) || qobject_cast<QComboBox*>(w)
                                         || qobject_cast<QAbstractButton*>(w)))
                    continue;
                if (qobject_cast<QCheckBox*>(w)) continue;   // text boxes have their own, platform indicator height
                if (w->height() > limit) tall << QStringLiteral("%1 %2").arg(w->objectName()).arg(w->height());
            }
            std::printf("      left grid control height limit %d; too tall: %s\n", limit, qPrintable(tall.join(QLatin1String(", "))));
            check(tall.isEmpty(), "every control in the left grid is at most the Enable Tx button + 2 px high");
        }
        // The bottom strip: below the QSO panel, Pwr, the input meter, the slot clock (and the watchdog), at the right.
        {
            QWidget* strip = dialog.findChild<QWidget*>(QStringLiteral("ft8BottomStrip"));
            check(strip && panel && strip->mapTo(&dialog, QPoint(0, 0)).y() >= panel->mapTo(&dialog, QPoint(0, 0)).y() + panel->height(),
                  "the bottom strip is below the QSO panel");
            check(xOf("ft8FileBtn") < xOf("ft8SettingsBtn") && xOf("ft8SettingsBtn") < xOf("ft8Pwr")
                      && xOf("ft8Pwr") < xOf("ft8RxGain") && xOf("ft8RxGain") < xOf("ft8InputMeter")
                      && xOf("ft8InputMeter") < xOf("ft8SlotClock"),
                  "the strip reads File, Settings, Pwr, Rx gain, input meter, slot clock from left to right");
            check(strip && xOf("ft8FileBtn") - strip->mapTo(&dialog, QPoint(0, 0)).x() <= 2,
                  "File is at the strip's left end");
            auto* settingsBtn = dialog.findChild<QPushButton*>(QStringLiteral("ft8SettingsBtn"));
            check(settingsBtn && settingsBtn->text() == QLatin1String("Settings"), "the Settings button says Settings");
            QWidget* clk = dialog.findChild<QWidget*>(QStringLiteral("ft8SlotClock"));
            check(clk && clk->width() >= 255 && clk->minimumWidth() >= 225, "the slot clock is half as wide again (255, at least 225)");
            const int bottom = strip ? strip->mapTo(&dialog, QPoint(0, 0)).y() + strip->height() : 0;
            bool inStrip = strip != nullptr;
            for (const char* n : {"ft8FileBtn", "ft8SettingsBtn", "ft8Pwr", "ft8RxGain", "ft8InputMeter", "ft8SlotClock"}) {
                QWidget* w = dialog.findChild<QWidget*>(QString::fromLatin1(n));
                inStrip = inStrip && w && strip->isAncestorOf(w) && yOf(n) + w->height() <= bottom;
            }
            check(inStrip, "File, Settings, Pwr, Rx gain, the meter and the clock are in the strip");
            QWidget* clock = dialog.findChild<QWidget*>(QStringLiteral("ft8SlotClock"));
            check(clock && dialog.width() - (clock->mapTo(&dialog, QPoint(0, 0)).x() + clock->width()) <= 30,
                  "the slot clock's right edge is within about 20 px of the window's right edge");
            check(strip && strip->height() <= 32, "the strip is as short as its controls");
        }
        auto* fileBtn = dialog.findChild<QPushButton*>(QStringLiteral("ft8FileBtn"));
        bool outputAction = false;
        for (QAction* a : fileBtn ? fileBtn->menu()->actions() : QList<QAction*>{})
            outputAction = outputAction || a->text() == QLatin1String("Show jt9 working folder");
        check(outputAction, "the File menu has Show jt9 working folder (was \"Show output folder\")");
        // Queue (Paul, 2026-12-12): WSJT-X's File > Open log directory, the folder of ALL.TXT and wsjtx_log.adi.
        {
            QAction* logDir = fileBtn ? fileBtn->menu()->findChild<QAction*>(QStringLiteral("ft8OpenLogDir")) : nullptr;
            if (fileBtn) emit fileBtn->menu()->aboutToShow();
            check(logDir && logDir->text() == QLatin1String("Open log directory") && logDir->isEnabled()
                      && logDir->toolTip() == Ft8Saver::allTxtDir(model.config().saving)
                      && Ft8Saver::allTxtDir(model.config().saving) == cfg.saving.allTxtDir,
                  "the File menu has Open log directory, naming the folder of ALL.TXT and the log");
        }
        // Queue (Paul, 2026-12-19): the File menu and the map's Display popup drew without a background (the canon
        // sheet clears descendants to transparent, and both are windows of their own). Rendered, an empty corner of
        // each is the raised panel color, fully opaque.
        {
            const QColor raised = ThemeManager::instance().color(QStringLiteral("color.canon.raised"));
            const auto cornerOf = [](QWidget* w) {
                w->ensurePolished();
                w->adjustSize();
                const QImage img = w->grab().toImage();
                // Inside the border and the rounded corner, outside any content margin's widget.
                return img.isNull() ? QColor() : img.pixelColor(QPoint(img.width() - 6, 6));
            };
            QMenu* fileMenu = fileBtn ? fileBtn->menu() : nullptr;
            const QColor menuCorner = fileMenu ? cornerOf(fileMenu) : QColor();
            check(menuCorner.alpha() == 255 && menuCorner.rgb() == raised.rgb(),
                  "the File menu has an opaque background, the raised panel color");
            auto* mapPanel = dialog.findChild<QFrame*>(QStringLiteral("ft8MapPanel"));
            const QColor mapCorner = mapPanel ? cornerOf(mapPanel) : QColor();
            check(mapPanel && mapCorner.alpha() == 255 && mapCorner.rgb() == raised.rgb(),
                  "the map's Display popup has an opaque background, the raised panel color");
            if (!(menuCorner.alpha() == 255 && menuCorner.rgb() == raised.rgb()) || mapCorner.rgb() != raised.rgb())
                std::printf("      corners: menu %s a%d, map %s a%d, raised %s\n", qPrintable(menuCorner.name()),
                            menuCorner.alpha(), qPrintable(mapCorner.name()), mapCorner.alpha(), qPrintable(raised.name()));
        }
        // Item 14: the contest log is reached from the File menu, not from new buttons.
        QStringList fileItems;
        for (QAction* a : fileBtn ? fileBtn->menu()->actions() : QList<QAction*>{}) fileItems << a->text();
        check(fileItems.contains(QStringLiteral("Contest log...")) && fileItems.contains(QStringLiteral("Export Cabrillo log..."))
                  && fileItems.contains(QStringLiteral("Reset Cabrillo log...")),
              "the File menu has the contest log, its export and its reset");
        check(!dialog.findChild<QLabel*>(QStringLiteral("ft8Activity"))->isVisible(),
              "the activity indicator is hidden with no activity");
        check(!dialog.findChild<QLabel*>(QStringLiteral("ft8Muted")) || dialog.findChild<QLabel*>(QStringLiteral("ft8Muted"))->text().isEmpty()
                  || !dialog.findChild<QLabel*>(QStringLiteral("ft8Muted"))->text().startsWith(QLatin1String("Logging to")),
              "no \"Logging to <folder>\" line");

        // A problem shows in the header's chip, the whole text in its tooltip; a clear empties it.
        auto* chip = dialog.findChild<QLabel*>(QStringLiteral("ft8Warning"));
        check(chip && !chip->isVisible() && dialog.warningText().isEmpty(), "the warning chip is hidden while there is nothing to say");
        const QString problem = QStringLiteral("jt9 not found at /nowhere/jt9. Install WSJT-X 3.0, or set its path in FT8 Settings. ")
                                + QString(300, QLatin1Char('x'));
        emit model.statusChanged(problem);
        settle(50);
        check(chip && chip->isVisible() && chip->toolTip().contains(problem) && dialog.warningText() == problem,
              "a model error shows in the warning chip with its whole text in the tooltip");
        check(chip && chip->text().size() < problem.size() && chip->text().startsWith(QLatin1String("jt9 not found")),
              "...elided to one line in the chip");
        // A short problem is shown whole: the chip is never narrower than its text while the header has room for it
        // (Paul, 2026-12-20: "Running, but there is no active slice." was cut short, with space to spare beside it).
        for (const QString& shortText : {QStringLiteral("Running, but there is no active slice."),
                                         QStringLiteral("Saving failed: disk full"), QStringLiteral("My Call is not set.")}) {
            emit model.statusChanged(shortText);
            settle(100);
            std::printf("      short warning \"%s\": chip %d wide, shows \"%s\"\n", qPrintable(shortText), chip ? chip->width() : 0,
                        chip ? qPrintable(chip->text()) : "");
            check(chip && chip->isVisible() && chip->text() == shortText,
                  qPrintable(QStringLiteral("a short warning is shown whole: %1").arg(shortText)));
        }
        emit model.statusChanged(QStringLiteral("Saving failed: disk full"));
        check(dialog.warningText() == QLatin1String("Saving failed: disk full"), "a later problem replaces it");
        QTest_mouseClick(chip);
        check(chip && !chip->isVisible() && dialog.warningText().isEmpty(), "a click on the chip dismisses it");

        // With no My Call the chip says so (the info row that used to say it is gone), but never over another problem.
        const Ft8PocConfig withCall = model.config();
        Ft8PocConfig noCall = withCall;
        noCall.station.myCall.clear();
        model.setConfig(noCall);
        settle(1300);   // the window's 1 s tick
        check(chip && chip->isVisible() && dialog.warningText().startsWith(QLatin1String("My Call is not set")),
              "with no My Call the warning chip asks for it");
        emit model.statusChanged(QStringLiteral("Saving failed: disk full"));
        settle(1300);
        check(dialog.warningText() == QLatin1String("Saving failed: disk full"), "...but never replaces another problem");
        model.setConfig(withCall);
        QTest_mouseClick(chip);
        settle(1300);
        check(withCall.station.myCall.isEmpty() || dialog.warningText().isEmpty(), "...and is gone once My Call is set");
    }

    // Layout v3: the slot clock's tooltip is the QSO panel's state text (the "Receiving" label is gone).
    {
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        QWidget* clock = dialog.findChild<QWidget*>(QStringLiteral("ft8SlotClock"));
        check(panel && clock, "(panel and slot clock found)");
        if (panel && clock) {
            panel->refreshState();
            check(clock->toolTip() == QLatin1String("Receiving"), "the slot clock's tooltip says Receiving with nothing keyed");
            panel->onEngineStatus(QStringLiteral("Tx disabled: no slice"));
            check(clock->toolTip() == QLatin1String("Tx disabled: no slice"), "...and carries the engine's status after a state change");
            panel->onEngineStatus(QString());
        }
    }

    // The input level: WSJT-X's symspec on a block of int16 values, and the meter that shows it.
    {
        float px = -1, pxMax = -1;
        std::vector<qint16> block(3456, 0);
        Ft8Jt9PocModel::blockLevel(block.data(), int(block.size()), &px, &pxMax);
        check(px == 0.0f && pxMax == 0.0f, "level: silence reads 0 and 0");
        for (size_t i = 0; i < block.size(); ++i) block[i] = i % 2 ? 1000 : -1000;
        Ft8Jt9PocModel::blockLevel(block.data(), int(block.size()), &px, &pxMax);
        check(std::abs(px - 60.0f) < 0.01f && std::abs(pxMax - 60.0f) < 0.01f, "level: a +/-1000 square wave is 60.0 dB and 60.0 dB peak");
        for (size_t i = 0; i < block.size(); ++i) block[i] = i % 2 ? 32767 : -32767;
        Ft8Jt9PocModel::blockLevel(block.data(), int(block.size()), &px, &pxMax);
        check(pxMax > 85.0f, "level: a full-scale square wave peaks above 85 dB");

        Ft8InputMeter meter;
        check(meter.objectName() == QLatin1String("ft8InputMeter") && meter.accessibleName() == QLatin1String("Rx Signal")
                  && meter.toolTip() == QLatin1String("30dB recommended when only noise present\nGreen when good\n"
                                                      "Red when clipping may occur\nYellow when too low"),
              "meter: its name, accessible name and WSJT-X's tooltip");
        const QColor danger = ThemeManager::instance().color(QStringLiteral("color.accent.danger"));
        const QColor warning = ThemeManager::instance().color(QStringLiteral("color.accent.warning"));
        const QColor success = ThemeManager::instance().color(QStringLiteral("color.accent.success"));
        meter.setLevel(60.0f, 86.0f);
        check(meter.state() == Ft8InputMeter::Level::Clipping && meter.barColor() == danger, "meter: a peak above 85 dB is the danger color");
        meter.setLevel(60.0f, 85.0f);
        check(meter.state() == Ft8InputMeter::Level::Good && meter.barColor() == success, "meter: 85 dB exactly is not clipping; a good level is success");
        Ft8InputMeter low;
        for (int i = 0; i < 10; ++i) low.setLevel(10.0f, 20.0f);
        check(low.state() == Ft8InputMeter::Level::TooLow && low.barColor() == warning, "meter: a 10-reading peak under 15 dB is the warning color");
        low.setLevel(40.0f, 45.0f);
        check(low.peakHold() == 40.0f && low.state() == Ft8InputMeter::Level::Good, "meter: one good reading lifts the peak hold and the color");
        for (int i = 0; i < 9; ++i) low.setLevel(10.0f, 20.0f);
        check(low.peakHold() == 40.0f, "meter: the peak is held for 10 readings");
        low.setLevel(10.0f, 20.0f);
        check(low.peakHold() == 10.0f && low.state() == Ft8InputMeter::Level::TooLow, "meter: ...and then falls to the new maximum");
        check(Ft8InputMeter::readingText(29.4f) == QLatin1String("29 dB") && Ft8InputMeter::readingText(29.5f) == QLatin1String("30 dB")
                  && Ft8InputMeter::readingText(0.0f) == QLatin1String("0 dB"),
              "meter: the reading is int(px + 0.5) dB");
        meter.setLevel(61.2f, 70.0f);
        check(meter.readingText() == QLatin1String("61 dB"), "meter: it shows the last reading");
        meter.setLevel(0.0f, 0.0f);
        check(meter.readingText() == QLatin1String("0 dB"), "meter: stopping shows 0");
    }

    // The window decodes when it opens: an old "monitorOff": true in the settings file is ignored, and the old
    // Start button is not there to be pressed.
    {
        const Ft8PocConfig saved = model.config();
        QJsonObject doc = Ft8PocConfig::toDocument({}, saved);
        QJsonObject set = doc.value(QStringLiteral("sets")).toObject().value(QStringLiteral("Default")).toObject();
        QJsonObject txo = set.value(QStringLiteral("transmit")).toObject();
        txo.insert(QStringLiteral("monitorOff"), true);
        set.insert(QStringLiteral("transmit"), txo);
        QJsonObject sets = doc.value(QStringLiteral("sets")).toObject();
        sets.insert(QStringLiteral("Default"), set);
        doc.insert(QStringLiteral("sets"), sets);
        const Ft8PocConfig old = Ft8PocConfig::fromDocument(doc);
        check(old.station.myCall == saved.station.myCall, "a settings file that still has monitorOff loads");
        model.setConfig(old);
        model.stop();
        dialog.startMonitoringAtOpen();
        check(model.isRunning() || !dialog.warningText().isEmpty(),
              "startMonitoringAtOpen() starts decoding (or says why it cannot) whatever the old file said");
        model.stop();
        model.setConfig(saved);
    }

    // The control: the same decode, live, does place a station on the map and is written.
    Ft8PocDecode live;
    live.mode = QStringLiteral("FT8");
    live.slotUtc = 120000;
    live.slotStartMs = QDateTime::currentMSecsSinceEpoch() / 15000 * 15000;
    live.dialMhz = 14.074;
    live.snr = -6;
    live.hz = 1500;
    live.message = QStringLiteral("CQ W1AW FN31");
    live.raw = QStringLiteral("120000  -6  0.0 1500 ~  CQ W1AW FN31");
    emit model.decoded(live);
    settle(400);
    check(dialog.automationSnapshot(QStringLiteral(""), 50).value(QStringLiteral("window")).toObject().value(QStringLiteral("mapStations")).toInt() == 1,
          "(control) the same decode, live, puts W1AW on the map");
    check(readAll(QDir(cfg.saving.allTxtDir).filePath(QStringLiteral("ALL.TXT"))).contains(QLatin1String("CQ W1AW FN31")),
          "(control) ...and is written to ALL.TXT");

    // WSJT-X's false decode step 1 repeat check (mainwindow.cpp:6189-6191, 6945): above 45 MHz the same message twice
    // in one period is shown and written once; on 20 m with the single-threaded decoder, twice.
    {
        const QString allPath = QDir(cfg.saving.allTxtDir).filePath(QStringLiteral("ALL.TXT"));
        auto* activity = dialog.findChild<QTableWidget*>(QStringLiteral("ft8Table"));
        auto rowsWith = [&](const QString& text) {
            int n = 0;
            for (QTableWidget* t : dialog.findChildren<QTableWidget*>(QStringLiteral("ft8Table")))
                if (t->accessibleName().contains(QLatin1String("Band activity")))
                    for (int r = 0; r < t->rowCount(); ++r)
                        n += t->item(r, 4) && t->item(r, 4)->text() == text;
            return n;
        };
        check(activity != nullptr, "(Band activity)");
        Ft8PocDecode six = live;
        six.slotStartMs = live.slotStartMs + 15000;
        six.slotUtc = 120015;
        six.dialMhz = 50.313;
        six.band = QStringLiteral("6m");
        six.snr = -10;
        six.hz = 1200;
        six.message = QStringLiteral("CQ W6REP DM13");
        six.raw = QStringLiteral("120015 -10  0.1 1200 ~  CQ W6REP DM13");
        emit model.decoded(six);
        six.snr = -7;
        six.hz = 1201;
        six.raw = QStringLiteral("120015  -7  0.2 1201 ~  CQ W6REP DM13");   // the later stage's copy
        emit model.decoded(six);
        settle(300);
        check(readAll(allPath).count(QLatin1String("CQ W6REP DM13")) == 1 && rowsWith(QStringLiteral("CQ W6REP DM13")) == 1,
              "6 m: a message repeated in the period is shown and written once (WSJT-X earlyDecodes)");
        Ft8PocDecode twenty = six;
        twenty.dialMhz = 14.074;
        twenty.band = QStringLiteral("20m");
        twenty.message = QStringLiteral("CQ W2REP FN20");
        twenty.raw = QStringLiteral("120015 -10  0.1 1200 ~  CQ W2REP FN20");
        emit model.decoded(twenty);
        twenty.raw = QStringLiteral("120015  -7  0.2 1201 ~  CQ W2REP FN20");
        emit model.decoded(twenty);
        settle(300);
        check(readAll(allPath).count(QLatin1String("CQ W2REP FN20")) == 2,
              "(control) 20 m, single-threaded: both copies are written, as WSJT-X does");

        // The ALLCALL7.TXT check hides a decode from Band activity but it is still written to ALL.TXT, as WSJT-X's
        // `filtered` (mainwindow.cpp:6267 write_all before the check at :6276); "Wait and Pounce only" shows it.
        QTemporaryDir jt9Dir;
        QFile list(jt9Dir.filePath(QStringLiteral("ALLCALL7.TXT")));
        check(list.open(QIODevice::WriteOnly) && list.write("K1ABC,\nW9XYZ,\n") > 0, "(an ALLCALL7.TXT)");
        list.close();
        Ft8PocConfig withList = model.config();
        withList.decoder.jt9Path = jt9Dir.filePath(QStringLiteral("jt9"));
        withList.decoder.reduceFalseDecodes = true;
        model.setConfig(withList);
        Ft8PocDecode junk = twenty;
        junk.slotStartMs += 15000;
        junk.slotUtc = 120030;
        junk.snr = -22;
        junk.message = QStringLiteral("QQQQ ZZZZ -22");
        junk.raw = QStringLiteral("120030 -22  0.1 1300 ~  QQQQ ZZZZ -22");
        emit model.decoded(junk);
        settle(300);
        check(readAll(allPath).contains(QLatin1String("QQQQ ZZZZ -22")) && rowsWith(QStringLiteral("QQQQ ZZZZ -22")) == 0,
              "a decode failing the ALLCALL7 check is written to ALL.TXT but not shown");
        Ft8PocConfig wp = withList;
        wp.filters.forWaitAndPounceOnly = true;
        model.setConfig(wp);
        junk.message = QStringLiteral("QQQQ YYYY -22");
        junk.raw = QStringLiteral("120030 -22  0.1 1310 ~  QQQQ YYYY -22");
        emit model.decoded(junk);
        settle(300);
        check(rowsWith(QStringLiteral("QQQQ YYYY -22")) == 1, "... with \"Use filters for Wait and Pounce only\" it is shown");
        Ft8PocConfig back = model.config();
        back.decoder.jt9Path = cfg.decoder.jt9Path;
        back.decoder.reduceFalseDecodes = cfg.decoder.reduceFalseDecodes;
        back.filters.forWaitAndPounceOnly = cfg.filters.forWaitAndPounceOnly;
        model.setConfig(back);
    }

    // Paul (2026-12-11): a double-clicked waterfall label works the decode it names (slot, sender, offset), as its
    // Band activity row would: two calls in one slot, each found; an offset with no decode does nothing.
    {
        auto* wf = dialog.findChild<Ft8WaterfallWidget*>();
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        auto* dx = dialog.findChild<QLineEdit*>(QStringLiteral("ft8DxCall"));
        auto* rx = dialog.findChild<QSpinBox*>(QStringLiteral("ft8RxOffset"));
        check(wf && panel && dx && rx, "(the waterfall, panel, DX Call and RX boxes)");
        if (wf && panel && dx && rx) {
            Ft8PocDecode a = live;
            a.hz = 1510;
            a.message = QStringLiteral("CQ K1ABC FN42");
            a.raw = QStringLiteral("120000  -6  0.0 1510 ~  CQ K1ABC FN42");
            Ft8PocDecode b = live;
            b.hz = 1530;
            b.message = QStringLiteral("CQ N0XYZ EN34");
            b.raw = QStringLiteral("120000  -6  0.0 1530 ~  CQ N0XYZ EN34");
            emit model.decoded(a);
            emit model.decoded(b);
            settle(200);
            auto* tx = dialog.findChild<QSpinBox*>(QStringLiteral("ft8TxOffset"));
            auto* hold = dialog.findChild<QCheckBox*>(QStringLiteral("ft8HoldTx"));
            hold->setChecked(false);
            emit wf->labelDoubleClicked(live.slotStartMs, QStringLiteral("N0XYZ"), 1530);
            settle(100);
            check(dx->text() == QLatin1String("N0XYZ") && rx->value() == 1530 && tx->value() == 1530,
                  "a double-clicked label works its decode: DX Call N0XYZ, RX and TX on its offset (Hold TX Freq off)");
            hold->setChecked(true);
            emit wf->labelDoubleClicked(live.slotStartMs, QStringLiteral("K1ABC"), 1510);
            settle(100);
            check(dx->text() == QLatin1String("K1ABC") && rx->value() == 1510 && tx->value() == 1530,
                  "...and the other label in the slot, K1ABC: RX moves, TX stays with Hold TX Freq on");
            hold->setChecked(false);
            emit wf->labelDoubleClicked(live.slotStartMs, QStringLiteral("N0XYZ"), 1999);
            settle(100);
            check(dx->text() == QLatin1String("K1ABC"), "a label with no decode at its offset does nothing");
            QKeyEvent f4(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);   // clear DX Call for what follows
            panel->handleKey(&f4);
        }
    }

    // Paul (2026-12-11): while we transmit the waterfall pauses (the line that comes back is our own signal).
    {
        auto* wf = dialog.findChild<Ft8WaterfallWidget*>();
        const QVector<float> line(Ft8Jt9PocModel::kSpecBins, -120.0f);
        const qint64 t0 = live.slotStartMs + 600000;
        emit model.spectrumLine(t0, line);
        model.setTxActive(true);
        for (qint64 t = t0 + 160; t < t0 + 10000; t += 160) emit model.spectrumLine(t, line);
        model.setTxActive(false);
        emit model.spectrumLine(t0 + 10000, line);
        settle(50);
        check(wf && wf->shownMs(t0) == 160, "transmitting: the waterfall left those lines out, and the time with them");
    }

    // Paul (2026-12-11): the map's Live interval (only the last slot decoded to the end, replaced when the next one
    // ends), the grid cache (a station is placed by the grid it sent earlier, even after it aged off the map), and a
    // double-click on a station marker (the shared option, default off; a real mouse double-click only).
    {
        auto* age = dialog.findChild<QSpinBox*>(QStringLiteral("ft8MapAge"));
        check(age && age->minimum() == 0 && age->specialValueText() == QLatin1String("Live"), "the map's Stations stay goes down to Live");
        const auto shown = [&] {
            QStringList l;
            for (const QJsonValue& v : dialog.automationSnapshot(QString(), 50).value(QStringLiteral("window")).toObject()
                                           .value(QStringLiteral("mapShown")).toArray())
                l << v.toString();
            l.sort();
            return l;
        };
        const Ft8PocConfig before = model.config();
        Ft8PocConfig c = before;
        c.map.ageMinutes = 0;
        model.setConfig(c);
        const auto dec = [&](const QString& message, int hz, qint64 slotMs) {
            Ft8PocDecode d = live;
            d.slotStartMs = slotMs;
            d.slotUtc = int(QDateTime::fromMSecsSinceEpoch(slotMs, QTimeZone::UTC).toString(QStringLiteral("hhmmss")).toInt());
            d.hz = hz;
            d.message = message;
            d.raw = QStringLiteral("%1  -6  0.0 %2 ~  %3").arg(d.slotUtc, 6, 10, QLatin1Char('0')).arg(hz).arg(message);
            emit model.decoded(d);
        };
        const qint64 slotA = live.slotStartMs + 60000, slotB = slotA + 15000, slotC = slotB + 15000;
        dec(QStringLiteral("CQ KA1AAA FN42"), 600, slotA);
        dec(QStringLiteral("CQ KB2BBB EM12"), 900, slotA);
        emit model.slotDecodesFinal(slotA);
        settle(100);
        check(shown() == (QStringList{QStringLiteral("KA1AAA"), QStringLiteral("KB2BBB")}), "Live: the slot decoded to the end is shown");
        dec(QStringLiteral("K5PTB KA1AAA -10"), 600, slotB);    // no grid now: placed by the one it sent
        dec(QStringLiteral("CQ KC3CCC"), 1200, slotB);          // never sent a grid: not on the map
        dec(QStringLiteral("KD4DDD KE5EEE EM10"), 1500, slotB);
        settle(100);
        check(shown() == (QStringList{QStringLiteral("KA1AAA"), QStringLiteral("KB2BBB")}),
              "...and stays until the next slot's decoding ends");
        emit model.slotDecodesFinal(slotB);
        settle(100);
        check(shown() == (QStringList{QStringLiteral("KA1AAA"), QStringLiteral("KE5EEE")}),
              "...then the next slot's replace them: KA1AAA by its earlier grid, KC3CCC (no grid ever) not at all");
        // The cache outlives the station: a grid heard 40 min ago, the station gone from the map, then heard without one.
        dec(QStringLiteral("CQ KF6FFF DM79"), 700, live.slotStartMs - 40 * 60000);
        emit model.slotDecodesFinal(slotB);   // a refresh: KF6FFF (40 min old) leaves the station list
        settle(100);
        dec(QStringLiteral("K5PTB KF6FFF R-12"), 700, slotC);
        emit model.slotDecodesFinal(slotC);
        settle(100);
        check(shown() == (QStringList{QStringLiteral("KF6FFF")}), "a grid from 40 minutes ago still places the station (the cache)");
        c.map.ageMinutes = 2;
        model.setConfig(c);
        emit model.slotDecodesFinal(slotC);
        settle(100);
        check(shown().contains(QLatin1String("KA1AAA")) && shown().contains(QLatin1String("KF6FFF")) && !shown().contains(QLatin1String("KC3CCC")),
              "2 min: every station of the last 2 minutes with a grid, sent now or earlier");

        // The map double-click. The shared map reports the press on a marker; the double-click follows on the map.
        auto* map = dialog.findChild<QWidget*>(QStringLiteral("ft8Map"));
        auto* dx = dialog.findChild<QLineEdit*>(QStringLiteral("ft8DxCall"));
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        // Real clicks on the real marker of KE5EEE (EM10) in the flat map's viewport (the stand-in signal of the first
        // version passed while the real map never reported marker presses: Paul found it).
        auto* qgv = map->findChild<QGVMap*>();
        check(qgv != nullptr, "(the flat map)");
        double kLat = 0, kLon = 0;
        MaidenheadLocator::toLatLon(QStringLiteral("EM10"), kLat, kLon);
        QWidget* vp = qgv ? qgv->geoView()->viewport() : nullptr;
        const auto doubleClickMarker = [&](bool real, QPoint offset = {}) {
            if (!vp) return;
            const QPoint at = qgv->geoView()->mapFromScene(qgv->getProjection()->geoToProj(QGV::GeoPos(kLat, kLon))) + offset;
            if (real) {
                QTest::mouseClick(vp, Qt::LeftButton, Qt::NoModifier, at);
                QTest::mouseDClick(vp, Qt::LeftButton, Qt::NoModifier, at);
            } else {
                QMouseEvent dbl(QEvent::MouseButtonDblClick, QPointF(at), vp->mapToGlobal(QPointF(at)), Qt::LeftButton,
                                Qt::LeftButton, Qt::NoModifier);
                QApplication::sendEvent(vp, &dbl);
            }
            settle(150);
        };
        QKeyEvent f4(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
        panel->handleKey(&f4);
        doubleClickMarker(true);
        check(dx->text().isEmpty(), "map double-click: off by default, nothing");
        c.decoder.labelDoubleClick = true;
        model.setConfig(c);
        doubleClickMarker(false);
        check(dx->text().isEmpty(), "...the automation bridge's (synthetic) double-click never works a station");
        doubleClickMarker(true, QPoint(60, 60));
        check(dx->text().isEmpty(), "...a real double-click away from every marker works nothing");
        doubleClickMarker(true);
        check(dx->text() == QLatin1String("KE5EEE"), "...a real double-click on a marker works the station's latest decode");
        panel->handleKey(&f4);
        model.setConfig(before);
        settle(50);
    }

    // Item 12h, through the real window: a pounce picks a live CQ and never a simulated one, and "Use filters for Wait
    // and Pounce only" leaves a filtered decode on screen while keeping it out of the picks. Nothing arms: the window
    // has no slice here, so the panel refuses Enable Tx; the pick is read off the sequencer's DX Call.
    {
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        check(panel != nullptr, "(the QSO panel for the 12h checks)");
        if (panel) {
            panel->findChild<QCheckBox*>(QStringLiteral("ft8AutoSeq"))->setChecked(true);
            panel->findChild<QComboBox*>(QStringLiteral("ft8Respond"))->setCurrentIndex(1);
            auto pounceOn = [&] {
                panel->sequencer().onClearDx();
                if (!panel->sequencer().pounce()) panel->sequencer().onPounceToggle();
            };
            const auto rowsWith = [&](const QString& text) {
                int n = 0;
                for (int r = 0; activity && r < activity->rowCount(); ++r)
                    if (activity->item(r, 4) && activity->item(r, 4)->text().contains(text)) ++n;
                return n;
            };
            auto live2 = [&](const char* msg, qint64 slotOffset) {
                Ft8PocDecode d;
                d.mode = QStringLiteral("FT8");
                d.slotUtc = 120000 + int(slotOffset) * 15;
                d.slotStartMs = QDateTime::currentMSecsSinceEpoch() / 15000 * 15000 + slotOffset * 15000;
                d.dialMhz = 14.074;
                d.snr = -8;
                d.hz = 1700;
                d.message = QString::fromLatin1(msg);
                d.raw = QStringLiteral("120000  -8  0.0 1700 ~  ") + d.message;
                return d;
            };
            pounceOn();
            Ft8Jt9PocModel::Injection sim;
            sim.message = QStringLiteral("CQ K6XX CM87");
            sim.snr = -8;
            check(model.injectDecode(sim, &why), "inject a simulated CQ for the pounce");
            settle();
            check(panel->sequencer().dxCall().isEmpty() && panel->sequencer().pounce(), "a pounce does not pick a simulated CQ");
            emit model.decoded(live2("CQ K6XX CM87", 1));
            settle(300);
            check(panel->sequencer().dxCall() == QLatin1String("K6XX"), "...and picks the same CQ when it is live");

            // filters: the hide list names DL1ABC
            Ft8PocConfig c2 = model.config();
            c2.filters.hideListOn = true;
            c2.filters.hideList = {QStringLiteral("DL1ABC")};
            c2.filters.forWaitAndPounceOnly = false;
            model.setConfig(c2);
            pounceOn();
            emit model.decoded(live2("CQ DL1ABC JO62", 2));
            settle(300);
            check(rowsWith(QStringLiteral("CQ DL1ABC JO62")) == 0 && panel->sequencer().dxCall().isEmpty(),
                  "a filtered CQ is not on screen and is not picked");
            c2.filters.forWaitAndPounceOnly = true;
            model.setConfig(c2);
            pounceOn();
            emit model.decoded(live2("CQ DL1ABC JO62", 3));
            settle(300);
            check(rowsWith(QStringLiteral("CQ DL1ABC JO62")) == 1,
                  "Use filters for Wait and Pounce only: the filtered CQ stays on screen");
            check(panel->sequencer().dxCall().isEmpty(), "...and is still not picked");
            c2.filters.hideListOn = false;
            c2.filters.forWaitAndPounceOnly = false;
            model.setConfig(c2);
            pounceOn();
            emit model.decoded(live2("CQ DL1ABC JO62", 4));
            settle(300);
            check(panel->sequencer().dxCall() == QLatin1String("DL1ABC"), "(control) with the filter off it is picked");
            panel->sequencer().onHalt();
            QKeyEvent f4(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
            panel->handleKey(&f4);   // F4: DX Call and the QRZ card cleared again, as before
        }
    }

    // Layout v4 (Paul, 2026-12-11): the band selector's "Other", Generate Std Msgs above Tx1, the new group at the right
    // of the left panel, the BP chip and the CQ/73 label.
    {
        auto* panel = dialog.findChild<Ft8QsoPanel*>();
        auto* left = dialog.findChild<QWidget*>(QStringLiteral("ft8QsoLeft"));
        auto* band = dialog.findChild<QComboBox*>(QStringLiteral("ft8BandCombo"));
        const QColor danger = ThemeManager::instance().color(QStringLiteral("color.accent.danger"));
        if (band) {
            // No slice here, so the dial is on none of the list's entries: "Other" is current.
            check(band->currentText() == QLatin1String("Other") && band->property("offList").toBool(), "the band selector reads Other off the list");
            band->ensurePolished();
            check(band->font().bold() && band->palette().color(QPalette::ButtonText) == danger,
                  "...in bold, in the danger color");
            check(band->toolTip().contains(QLatin1String("The dial is not on a frequency in the list (Settings, Frequencies)")),
                  "...and its tooltip says why");
            int listed = -1;
            for (int i = 0; i < band->count(); ++i)
                if (band->itemData(i).toInt() >= 0) { listed = i; break; }
            check(listed > 0, "(the list has an entry)");
            // Checked at once: with no slice the window's tick puts "Other" back within a second (as it should).
            band->setCurrentIndex(listed);
            band->ensurePolished();
            std::printf("      listed: offList %d bold %d weight %d color %s tip %d\n", band->property("offList").toBool(), band->font().bold(),
                        int(band->font().weight()), qPrintable(band->palette().color(QPalette::ButtonText).name()),
                        band->toolTip().contains(QLatin1String("not on a frequency")));
            // (bold either way now: the band and mode are large, like the four big buttons; red marks "Other")
            check(!band->property("offList").toBool() && band->palette().color(QPalette::ButtonText) != danger
                      && !band->toolTip().contains(QLatin1String("not on a frequency")),
                  "on a listed frequency it is the ordinary color, with the ordinary tooltip");
            band->setCurrentIndex(0);
            settle(150);
            check(band->font().bold(), "...and back to Other it is bold again");
        }

        QWidget* txCol = dialog.findChild<QWidget*>(QStringLiteral("ft8QsoTxColumn"));
        if (left && panel)
            std::printf("      panel parts: left %d, Tx column %d, card %d\n", left->minimumSizeHint().width(),
                        dialog.findChild<QWidget*>(QStringLiteral("ft8QsoTxColumn"))->minimumSizeHint().width(),
                        panel->qrzCard()->minimumSizeHint().width());
        QWidget* gen = dialog.findChild<QWidget*>(QStringLiteral("ft8GenStd"));
        auto yIn = [&](QWidget* w) { return w->mapTo(&dialog, QPoint(0, 0)).y(); };
        auto xIn = [&](QWidget* w) { return w->mapTo(&dialog, QPoint(0, 0)).x(); };
        QWidget* tx1 = dialog.findChild<QWidget*>(QStringLiteral("ft8TxNext1"));
        QWidget* tx1Text = dialog.findChild<QWidget*>(QStringLiteral("ft8Tx1Text"));
        check(txCol && gen && txCol->isAncestorOf(gen) && !(left && left->isAncestorOf(gen)),
              "Generate Std Msgs is in the Tx column, not in the left panel");
        check(gen && tx1 && tx1Text && yIn(gen) + gen->height() <= yIn(tx1) && yIn(gen) + gen->height() <= yIn(tx1Text),
              "...above Tx1");
        check(gen && tx1Text && xIn(gen) == xIn(tx1Text), "...left-aligned with the Tx text boxes");
        if (gen) check(gen->width() <= gen->sizeHint().width() + 1, "...as wide as its own label");
        // Tx5 (an editable drop-down) shows its text in the same font as the other Tx boxes (Paul, 2026-12-20).
        {
            auto* tx5 = dialog.findChild<QComboBox*>(QStringLiteral("ft8Tx5"));
            auto* tx1Edit = qobject_cast<QLineEdit*>(tx1Text);
            QLineEdit* tx5Edit = tx5 ? tx5->lineEdit() : nullptr;
            const QFontInfo f1 = tx1Edit ? QFontInfo(tx1Edit->font()) : QFontInfo(QFont());
            const QFontInfo f5 = tx5Edit ? QFontInfo(tx5Edit->font()) : QFontInfo(QFont());
            std::printf("      Tx1 font %s %dpx, Tx5 font %s %dpx\n", qPrintable(f1.family()), f1.pixelSize(),
                        qPrintable(f5.family()), f5.pixelSize());
            check(tx1Edit && tx5Edit && f1.family() == f5.family() && f1.pixelSize() == f5.pixelSize() && f1.fixedPitch(),
                  "Tx5's text is in the Tx boxes' monospace font and size");
        }

        // The group at the right of the left panel.
        const char* const names[] = {"ft8TxFirst", "ft8HoldTx", "ft8TxOffset", "ft8RxOffset", "ft8Report"};
        QWidget* g[5] = {};
        bool found = left != nullptr;
        for (int i = 0; i < 5; ++i) {
            g[i] = dialog.findChild<QWidget*>(QString::fromLatin1(names[i]));
            found = found && g[i] && left->isAncestorOf(g[i]);
        }
        check(found, "the group is in the left panel");
        if (found) {
            bool ordered = true;
            for (int i = 1; i < 5; ++i) ordered = ordered && yIn(g[i - 1]) < yIn(g[i]) && xIn(g[i]) == xIn(g[0]);
            for (int i = 0; i < 5; ++i)
                std::printf("      %s geometry %dx%d+%d+%d hint %dx%d min %dx%d\n", names[i], g[i]->width(), g[i]->height(), g[i]->x(), g[i]->y(),
                            g[i]->sizeHint().width(), g[i]->sizeHint().height(), g[i]->minimumSizeHint().width(), g[i]->minimumSizeHint().height());
            check(ordered, "TX even/1st, Hold TX Freq, TX, RX, Report: one column, top to bottom");
            // Each on the line of a Tx row (Paul, 2026-12-20): TX even/1st and Hold TX Freq on Tx1 and Tx2; TX, RX and
            // Report on Tx4 to Tx6, so Report ends where the band and mode do; the Tx3 line is left empty.
            bool level = true;
            const int lineOf[5] = {1, 2, 4, 5, 6};
            for (int i = 0; i < 5; ++i) {
                const int n = lineOf[i];
                QWidget* box = dialog.findChild<QWidget*>(n == 5 ? QStringLiteral("ft8Tx5") : QStringLiteral("ft8Tx%1Text").arg(n));
                const int a = yIn(g[i]) + g[i]->height() / 2, b = box ? yIn(box) + box->height() / 2 : -100;
                std::printf("      %s center %d, Tx%d center %d\n", names[i], a, n, b);
                level = level && std::abs(a - b) <= 1;
            }
            check(level, "...TX even/1st and Hold on the Tx1 and Tx2 lines, TX, RX and Report on Tx4 to Tx6");
            QWidget* bandBox = dialog.findChild<QWidget*>(QStringLiteral("ft8BandCombo"));
            const int reportFoot = yIn(g[4]) + g[4]->height(), bandFoot = bandBox ? yIn(bandBox) + bandBox->height() : -100;
            std::printf("      Report foot %d, band foot %d\n", reportFoot, bandFoot);
            check(std::abs(reportFoot - bandFoot) <= 1, "...so Report ends where the band and mode boxes do");
            // Auto Seq above them, level with Generate Std Msgs (Paul, 2026-12-20).
            QWidget* autoSeq = dialog.findChild<QWidget*>(QStringLiteral("ft8AutoSeq"));
            const int a = autoSeq ? yIn(autoSeq) + autoSeq->height() / 2 : -100, b = gen ? yIn(gen) + gen->height() / 2 : -200;
            std::printf("      ft8AutoSeq center %d, Generate Std Msgs center %d\n", a, b);
            check(autoSeq && left->isAncestorOf(autoSeq) && std::abs(a - b) <= 1 && xIn(autoSeq) == xIn(g[0]),
                  "Auto Seq heads the group, level with Generate Std Msgs");
            check(static_cast<QCheckBox*>(g[0])->text() == QLatin1String("TX even/1st")
                      && static_cast<QCheckBox*>(g[1])->text() == QLatin1String("Hold TX Freq")
                      && static_cast<QSpinBox*>(g[2])->prefix() == QLatin1String("TX ")
                      && static_cast<QSpinBox*>(g[3])->prefix() == QLatin1String("RX ")
                      && static_cast<QSpinBox*>(g[4])->prefix() == QLatin1String("Report ")
                      && static_cast<QSpinBox*>(g[2])->suffix() == QLatin1String(" Hz"),
                  "labels and prefixes exactly: TX even/1st, Hold TX Freq, \"TX \", \"RX \", \"Report \"");
            auto* t = static_cast<QSpinBox*>(g[2]);
            auto* rx = static_cast<QSpinBox*>(g[3]);
            auto* rp = static_cast<QSpinBox*>(g[4]);
            const int need = std::max({t->sizeHint().width(), rx->sizeHint().width(), rp->sizeHint().width()});
            std::printf("      TX/RX/Report widths %d %d %d (largest hint %d)\n", t->width(), rx->width(), rp->width(), need);
            check(t->width() == rx->width() && rx->width() == rp->width() && t->width() >= need,
                  "TX, RX and Report are one width: the largest of their size hints");
            bool right = true;
            QStringList rest;
            for (QWidget* w : left->findChildren<QWidget*>()) {
                if (!w->isVisibleTo(left) || w->parentWidget() != left) continue;
                bool inGroup = false;
                for (QWidget* x : g) inGroup = inGroup || x == w;
                if (inGroup) continue;
                // Only what shares the group's rows (the big buttons and the DX row span the panel above it).
                const int top = g[0]->mapTo(&dialog, QPoint(0, 0)).y();
                if (w->mapTo(&dialog, QPoint(0, 0)).y() + w->height() <= top) continue;
                if (xIn(w) + w->width() > xIn(g[0])) { right = false; rest << w->objectName(); }
            }
            check(right, "the group is right of every remaining left control");
            if (!right) std::printf("      overlapping: %s\n", qPrintable(rest.join(QLatin1String(", "))));
        }
        // No two visible controls of the left panel overlap (the check-box label overlap was the old bug).
        if (left) {
            QStringList overlaps;
            const QList<QWidget*> kids = left->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
            for (int i = 0; i < kids.size(); ++i)
                for (int j = i + 1; j < kids.size(); ++j)
                    if (kids[i]->isVisibleTo(left) && kids[j]->isVisibleTo(left) && kids[i]->geometry().intersects(kids[j]->geometry()))
                        overlaps << QStringLiteral("%1 %2x%3+%4+%5 / %6 %7x%8+%9+%10")
                                       .arg(kids[i]->objectName()).arg(kids[i]->width()).arg(kids[i]->height()).arg(kids[i]->x()).arg(kids[i]->y())
                                       .arg(kids[j]->objectName()).arg(kids[j]->width()).arg(kids[j]->height()).arg(kids[j]->x()).arg(kids[j]->y());
            check(overlaps.isEmpty(), "no two visible controls of the left panel overlap");
            if (!overlaps.isEmpty()) std::printf("      overlaps: %s\n", qPrintable(overlaps.join(QLatin1String(", "))));
            // FT4 shows Best S+P in a row of its own: the panel makes room for it instead of squeezing its rows.
            auto* modeBox = dialog.findChild<QComboBox*>(QStringLiteral("ft8Mode"));
            const int ft8Index = modeBox ? modeBox->currentIndex() : -1;
            if (modeBox) {
                modeBox->setCurrentIndex(modeBox->findText(QStringLiteral("FT4")));
                emit modeBox->activated(modeBox->currentIndex());
                settle(300);
            }
            auto* bestSp = left->findChild<QPushButton*>(QStringLiteral("ft8BestSp"));
            check(modeBox && modeBox->currentText() == QLatin1String("FT4") && bestSp && bestSp->isVisible(), "(in FT4, Best S+P is shown)");
            if (bestSp) {
                QWidget* pounceBtn = left->findChild<QWidget*>(QStringLiteral("ft8Pounce"));
                QWidget* halt = left->findChild<QWidget*>(QStringLiteral("ft8HaltTx"));
                const int bx = bestSp->mapTo(&dialog, QPoint(0, 0)).x(), by = bestSp->mapTo(&dialog, QPoint(0, 0)).y();
                const int haltRight = halt->mapTo(&dialog, QPoint(0, 0)).x() + halt->width();
                check(by == pounceBtn->mapTo(&dialog, QPoint(0, 0)).y() && bx > pounceBtn->mapTo(&dialog, QPoint(0, 0)).x()
                          && std::abs(bx + bestSp->width() - haltRight) <= 1,
                      "in FT4 Best S+P joins Reply and Pounce, and the row still ends at the column's edge");
            }
            QStringList ft4Overlaps;
            const QList<QWidget*> ft4Kids = left->findChildren<QWidget*>(QString(), Qt::FindDirectChildrenOnly);
            for (int i = 0; i < ft4Kids.size(); ++i)
                for (int j = i + 1; j < ft4Kids.size(); ++j)
                    if (ft4Kids[i]->isVisibleTo(left) && ft4Kids[j]->isVisibleTo(left) && ft4Kids[i]->geometry().intersects(ft4Kids[j]->geometry()))
                        ft4Overlaps << ft4Kids[i]->objectName() + QLatin1Char('/') + ft4Kids[j]->objectName();
            std::printf("      FT4 overlaps: %s\n", qPrintable(ft4Overlaps.join(QLatin1String(", "))));
            check(ft4Overlaps.isEmpty(), "in FT4 no two visible controls of the left panel overlap either");
            if (modeBox && ft8Index >= 0) {
                modeBox->setCurrentIndex(ft8Index);
                emit modeBox->activated(ft8Index);
                settle(300);
            }
        }

        // BP and the CQ chip. Hide list names DL2XYZ; a live decode is fed in.
        auto* bp = dialog.findChild<QToolButton*>(QStringLiteral("ft8BypassChip"));
        auto* cq = dialog.findChild<QToolButton*>(QStringLiteral("ft8CqOnlyChip"));
        check(bp && cq && bp->isCheckable() && bp->text() == QLatin1String("Bypass")
                  && bp->toolTip() == QLatin1String("Bypass Filters toggled via Settings or the Filters menu."),
              "the BP chip: its text and WSJT-X's tooltip");
        if (bp && cq && activity) {
            auto rowsWith = [&](const QString& text) {
                int n = 0;
                for (int r = 0; r < activity->rowCount(); ++r)
                    if (activity->item(r, 4) && activity->item(r, 4)->text().contains(text)) ++n;
                return n;
            };
            auto live = [&](const char* msg, int slotOffset) {
                Ft8PocDecode d;
                d.mode = QStringLiteral("FT8");
                d.slotUtc = 130000 + slotOffset * 15;
                d.slotStartMs = QDateTime::currentMSecsSinceEpoch() / 15000 * 15000 + qint64(slotOffset) * 15000;
                d.dialMhz = 14.074;
                d.snr = -8;
                d.hz = 1700;
                d.message = QString::fromLatin1(msg);
                d.raw = QStringLiteral("130000  -8  0.0 1700 ~  ") + d.message;
                emit model.slotStarted(d.slotUtc, QStringLiteral("20m"), 14.074, true);   // the slot's header, as a real one has
                emit model.decoded(d);
                settle(250);
            };
            Ft8PocConfig bc = model.config();
            bc.filters.hideListOn = true;
            bc.filters.hideList = {QStringLiteral("DL2XYZ")};
            bc.filters.forWaitAndPounceOnly = false;
            bc.filters.cqOnly = false;
            bc.filters.bypass = false;
            model.setConfig(bc);
            live("CQ DL2XYZ JO62", 20);
            check(rowsWith(QStringLiteral("CQ DL2XYZ JO62")) == 0, "(control) the hide list keeps the decode off the screen");
            // WSJT-X has no handler for cbBypass or cbCQonly: both apply to decodes as they arrive, and a row already
            // hidden or shown stays so (Paul's ruling 2026-12-19, after a redraw held the event loop 12 s).
            bp->setChecked(true);
            settle(250);
            check(rowsWith(QStringLiteral("CQ DL2XYZ JO62")) == 0, "BP on: the decode the hide list hid stays hidden (no redraw)");
            check(model.config().filters.bypass, "...and BP is in the config");
            Ft8PocConfig rt = Ft8PocConfig::fromDocument(Ft8PocConfig::toDocument(QJsonObject(), model.config()));
            check(rt.filters.bypass, "...and it survives a config round trip");
            live("DL2XYZ W9XYZ -10", 21);
            check(rowsWith(QStringLiteral("DL2XYZ W9XYZ -10")) == 1, "BP on: a new decode on the hide list is shown");
            cq->setChecked(true);
            settle(250);
            check(rowsWith(QStringLiteral("DL2XYZ W9XYZ -10")) == 1, "CQ only on: the non-CQ row already shown stays (no redraw)");
            live("DL2XYZ K6XX -11", 22);
            check(rowsWith(QStringLiteral("DL2XYZ K6XX -11")) == 0,
                  "CQ only with BP on: a new non-CQ decode is hidden (BP does not bypass CQ only)");
            cq->setChecked(false);
            bp->setChecked(false);
            settle(250);
            check(rowsWith(QStringLiteral("DL2XYZ W9XYZ -10")) == 1, "BP off again: the row already shown stays");
            // WSJT-X drops a list hit outright (mainwindow.cpp:6522 `return`): a station on the hide list calling me
            // is not in the RX Frequency pane either, unless Bypass is on (E2E T1 filter comparison, Paul 2026-12-11).
            QTableWidget* rxPane = nullptr;
            for (QTableWidget* t : dialog.findChildren<QTableWidget*>())
                if (t->accessibleName() == QLatin1String("FT8 RX Frequency")) rxPane = t;
            const auto rxWith = [&](const QString& text) {
                int n = 0;
                for (int r = 0; rxPane && r < rxPane->rowCount(); ++r)
                    if (rxPane->item(r, 4) && rxPane->item(r, 4)->text().contains(text)) ++n;
                return n;
            };
            live("K5PTB DL2XYZ -10", 23);
            check(rxPane && rxWith(QStringLiteral("K5PTB DL2XYZ -10")) == 0,
                  "a hide-listed station calling me is kept out of the RX Frequency pane too");
            bp->setChecked(true);
            settle(250);
            live("K5PTB DL2XYZ -11", 24);
            check(rxWith(QStringLiteral("K5PTB DL2XYZ -11")) == 1, "...and with BP on it is there");
            bp->setChecked(false);
            settle(250);
            // displaytext.cpp:505-511: with "Highlight also 73" a 73 / RR73 message is a CQ call, and gets its
            // sender's country (E2E T1 highlight comparison, Paul 2026-12-11).
            {
                QFile ctyFile(dir.filePath(QStringLiteral("cty-73.dat")));
                ctyFile.open(QIODevice::WriteOnly);
                ctyFile.write("Fed. Rep. of Germany:     14:  28:  EU:   51.00:   -10.00:    -1.0:  DL:\n    DL;\n");
                ctyFile.close();
                dxcc.loadCtyDat(ctyFile.fileName());
                Ft8PocConfig c73 = model.config();
                c73.filters.hideListOn = false;
                c73.display.showDxcc = true;
                c73.display.dxccAllMessages = false;
                c73.highlight.also73 = true;
                model.setConfig(c73);
                const auto countryOf = [&](const QString& text) {
                    for (int r = 0; r < activity->rowCount(); ++r)
                        if (activity->item(r, 4) && activity->item(r, 4)->text().contains(text))
                            return activity->item(r, 5) ? activity->item(r, 5)->text() : QString();
                    return QStringLiteral("(no row)");
                };
                live("W9XYZ DL7ABC RR73", 25);
                check(countryOf(QStringLiteral("W9XYZ DL7ABC RR73")) == QLatin1String("Fed. Rep. of Germany"),
                      "Highlight also 73: an RR73 line shows its sender's country");
                c73.highlight.also73 = false;
                model.setConfig(c73);
                live("W9XYZ DL7ABD RR73", 26);
                check(countryOf(QStringLiteral("W9XYZ DL7ABD RR73")).isEmpty(), "...and without it, none (as WSJT-X)");
            }
            bc = model.config();
            bc.filters.hideListOn = false;
            model.setConfig(bc);

            // A log reload or a LoTW list load colors the decodes that arrive, not the rows shown: the same items,
            // untouched (WSJT-X's Rescan only rereads the log). Each redraw of a few thousand rows held the event
            // loop for 9-14 s on Paul's Mac, twice per logged QSO (2026-12-19).
            const int lastRow = activity->rowCount() - 1;
            QTableWidgetItem* lastItem = lastRow >= 0 ? activity->item(lastRow, 4) : nullptr;
            emit dxcc.importFinished(1, 1);
            auto* lotw = dialog.findChild<Ft8LotwUsers*>();
            check(lotw != nullptr, "(the LoTW users list found)");
            if (lotw) emit lotw->loaded(1);
            settle(100);
            check(lastItem && activity->rowCount() == lastRow + 1 && activity->item(lastRow, 4) == lastItem,
                  "a log reload and a LoTW list load leave the shown rows as they were (the same items)");

            // A selected row keeps its own colour (Paul, 2026-12-20: a double-clicked decode turned the default
            // colour). A test row in a vivid colour, selected; its text must still be drawn in that colour.
            {
                const QColor vivid(255, 60, 200);
                const int r = activity->rowCount();
                activity->insertRow(r);
                for (int c = 0; c < activity->columnCount(); ++c) {
                    auto* item = new QTableWidgetItem(c == 4 ? QStringLiteral("CQ WWWWWW MMMM") : QStringLiteral("8888"));
                    item->setForeground(vivid);
                    activity->setItem(r, c, item);
                }
                activity->scrollToItem(activity->item(r, 4));
                activity->selectRow(r);
                settle(50);
                const QRect rect = activity->visualItemRect(activity->item(r, 4));
                const QImage img = activity->viewport()->grab(rect).toImage();
                int near = 0;
                for (int y = 0; y < img.height(); ++y)
                    for (int x = 0; x < img.width(); ++x) {
                        const QColor p = img.pixelColor(x, y);
                        if (std::abs(p.red() - vivid.red()) + std::abs(p.green() - vivid.green())
                                + std::abs(p.blue() - vivid.blue()) < 90)
                            ++near;
                    }
                std::printf("      selected row: %d pixels near its colour in a %dx%d cell\n", near, img.width(), img.height());
                check(activity->item(r, 4)->isSelected() && near >= 20, "a selected decode keeps its highlight colour");
                activity->clearSelection();
                activity->removeRow(r);
            }

            // A UDP HighlightCallsign recolors the shown rows carrying the call as a word, and only those
            // (displaytext.cpp:822 highlight_callsign, FindWholeWords); "last period only" looks in the newest one.
            auto* udp = dialog.findChild<Ft8UdpServer*>();
            check(udp != nullptr, "(the UDP server found)");
            const auto rowOf = [&](const QString& text) -> QTableWidgetItem* {
                for (int r = 0; r < activity->rowCount(); ++r)
                    if (activity->item(r, 4) && activity->item(r, 4)->text().contains(text)) return activity->item(r, 4);
                return nullptr;
            };
            QTableWidgetItem* abc = rowOf(QStringLiteral("W9XYZ DL7ABC RR73"));
            QTableWidgetItem* abd = rowOf(QStringLiteral("W9XYZ DL7ABD RR73"));
            QTableWidgetItem* xyz = rowOf(QStringLiteral("DL2XYZ W9XYZ -10"));
            check(abc && abd && xyz, "(the three rows found)");
            if (udp && abc && abd && xyz) {
                const QVariant abcFg = abc->data(Qt::ForegroundRole);
                const QVariant abdFg = abd->data(Qt::ForegroundRole);
                const QVariant xyzFg = xyz->data(Qt::ForegroundRole);
                const QColor magenta(QStringLiteral("#ff00ff"));
                // Last period only: the newest period (DL7ABD's row) is looked in, an older one (DL2XYZ's) is not,
                // so an older row keeps what an earlier request gave it.
                emit udp->highlightRequested(QStringLiteral("DL2XYZ"), QColor(QStringLiteral("#00c0ff")), QColor(), false);
                settle(50);
                const QVariant xyzLit = xyz->data(Qt::ForegroundRole);
                check(xyzLit != xyzFg, "(control) a highlight for every period recolors DL2XYZ's older row");
                emit udp->highlightRequested(QStringLiteral("DL7ABD"), magenta, QColor(), true);
                emit udp->highlightRequested(QStringLiteral("DL2XYZ"), magenta, QColor(), true);
                settle(50);
                check(abd->data(Qt::ForegroundRole) != abdFg && xyz->data(Qt::ForegroundRole) == xyzLit,
                      "UDP highlight, last period only: the newest period's row is recolored, an older one is left as it is");
                emit udp->highlightRequested(QStringLiteral("DL7ABD"), QColor(), QColor(), true);
                emit udp->highlightRequested(QStringLiteral("DL2XYZ"), QColor(), QColor(), false);
                settle(50);
                check(abd->data(Qt::ForegroundRole) == abdFg && xyz->data(Qt::ForegroundRole) == xyzFg,
                      "...and cleared, both are back as they were drawn");
                emit udp->highlightRequested(QStringLiteral("DL7ABC"), magenta, QColor(), false);
                settle(50);
                check(rowOf(QStringLiteral("W9XYZ DL7ABC RR73")) == abc && abc->data(Qt::ForegroundRole) != abcFg,
                      "UDP highlight: the row with the call is recolored in place");
                check(abd->data(Qt::ForegroundRole) == abdFg && xyz->data(Qt::ForegroundRole) == xyzFg,
                      "...and rows without it as a word (DL7ABD) keep their colors");
                // Drawn while Highlight also 73 was on, which is off now: a clear restores the row as drawn
                // (reset_selection), not as today's rules would color it.
                emit udp->highlightRequested(QStringLiteral("DL7ABC"), QColor(), QColor(), false);
                settle(50);
                check(abc->data(Qt::ForegroundRole) == abcFg, "UDP highlight cleared: the row is back as it was drawn");
            }
        }
        // The CQ chip follows Settings, Highlight also 73 (WSJT-X: "CQ/73", "CQ or 73 messages only.").
        if (cq) {
            auto* settingsBtn = dialog.findChild<QPushButton*>(QStringLiteral("ft8SettingsBtn"));
            auto viaSettings = [&](bool also73) {
                QTimer drive;
                drive.setInterval(200);
                int tries = 0;
                QObject::connect(&drive, &QTimer::timeout, [&] {
                    for (QWidget* w : QApplication::topLevelWidgets()) {
                        if (auto* c = w->findChild<QCheckBox*>(QStringLiteral("ft8CfgHl73"))) {
                            c->setChecked(also73);
                            if (auto* ok = w->findChild<QPushButton*>(QStringLiteral("ft8CfgOk"))) ok->click();
                            drive.stop();
                            return;
                        }
                    }
                    if (++tries > 25) {   // never leave a modal dialog up
                        for (QWidget* w : QApplication::topLevelWidgets())
                            if (auto* d = qobject_cast<QDialog*>(w)) d->reject();
                        std::printf("      (the Settings window was not found)\n");
                        drive.stop();
                    }
                });
                drive.start();
                settingsBtn->click();
                settle(100);
            };
            if (settingsBtn) {
                viaSettings(true);
                check(model.config().highlight.also73 && cq->text() == QLatin1String("CQ/73")
                          && cq->toolTip() == QLatin1String("CQ or 73 messages only."),
                      "Highlight 73 on: the chip reads CQ/73, with WSJT-X's tooltip");
                viaSettings(false);
                check(!model.config().highlight.also73 && cq->text() == QLatin1String("CQ only")
                          && cq->toolTip() == QLatin1String("CQ messages only."),
                      "Highlight 73 off: the chip reads CQ only, with WSJT-X's tooltip");
            }
        }
    }

    // The two main splitters come back as they were left, scaled to the window's size. Dragging is
    // what saves them (debounced) and so is closing; here the positions are set and the window
    // closed. The second window is built at another size, so a pixel state would not fit it.
    {
        const auto splitters = [](Ft8PocDialog& d, QSplitter** top, QSplitter** panes) {
            *top = *panes = nullptr;
            for (QSplitter* sp : d.findChildren<QSplitter*>()) {
                if (sp->orientation() == Qt::Vertical) *panes = sp;
                else if (!*top && sp->findChild<Ft8WaterfallWidget*>()) *top = sp;
            }
        };
        QSplitter *top = nullptr, *panes = nullptr;
        splitters(dialog, &top, &panes);
        check(top && panes, "(the two main splitters found)");
        if (top && panes) {
            top->setSizes({top->width() * 7 / 10, top->width() * 3 / 10});
            panes->setSizes({panes->height() * 35 / 100, panes->height() * 65 / 100});
            const int topShare = top->sizes().value(0) * 1000 / (top->sizes().value(0) + top->sizes().value(1));
            const int paneShare = panes->sizes().value(0) * 1000 / (panes->sizes().value(0) + panes->sizes().value(1));
            dialog.hide();   // closing saves them
            AppSettings::instance().setValue(QStringLiteral("Ft8PocDialogGeometry"), QStringLiteral("60,60,1500,1100"));
            Ft8PocDialog second(&model, &dxcc);
            second.show();
            settle(400);
            QSplitter *top2 = nullptr, *panes2 = nullptr;
            splitters(second, &top2, &panes2);
            check(top2 && panes2 && second.width() > 1400, "(the second window is at the other size)");
            if (top2 && panes2) {
                const int t2 = top2->sizes().value(0) * 1000 / (top2->sizes().value(0) + top2->sizes().value(1));
                const int p2 = panes2->sizes().value(0) * 1000 / (panes2->sizes().value(0) + panes2->sizes().value(1));
                std::printf("      top %d -> %d, panes %d -> %d (thousandths)\n", topShare, t2, paneShare, p2);
                check(std::abs(t2 - topShare) <= 15, "the waterfall | map splitter is restored, scaled to the new size");
                check(std::abs(p2 - paneShare) <= 15, "the waterfall row | lower panes splitter is restored, scaled");
                check(std::abs(p2 - 500) > 30, "(it differs from the default layout, so it was restored)");
            }
        }
    }

    // Item 14: a window opened with an activity selected shows it in the header, with its serial box rules.
    {
        Ft8PocConfig withActivity = model.config();
        withActivity.contest.enabled = true;
        withActivity.contest.selected = 3;     // Field Day
        withActivity.contest.fieldDayExchange = QStringLiteral("6A SNJ");
        model.setConfig(withActivity);
        Ft8PocDialog contestWin(&model, &dxcc);
        contestWin.show();
        settle();
        auto* chip = contestWin.findChild<QLabel*>(QStringLiteral("ft8Activity"));
        check(chip && chip->isVisible() && chip->text() == QLatin1String("Field Day") && chip->toolTip().contains(QLatin1String("ARRL Field Day")),
              "the header shows \"Field Day\" with a tooltip while the activity is selected");
        auto* tx1 = contestWin.findChild<QLineEdit*>(QStringLiteral("ft8Tx1Text"));
        check(tx1 && !tx1->isEnabled(), "Field Day leaves Tx1 out in the real window");
        auto* serial = contestWin.findChild<QSpinBox*>(QStringLiteral("ft8Serial"));
        check(serial && !serial->isVisible(), "Field Day has no serial number box");
        contestWin.hide();
        withActivity.contest.enabled = false;
        model.setConfig(withActivity);
    }

    // Item 15: the real window in Hound mode and in Fox mode.
    {
        Ft8PocConfig hc = model.config();
        hc.station.myCall = QStringLiteral("K5PTB");
        hc.station.myGrid = QStringLiteral("EM10");
        hc.contest.enabled = true;
        hc.contest.selected = 7;     // Hound
        model.setConfig(hc);
        {
            Ft8PocDialog houndWin(&model, &dxcc);
            houndWin.show();
            settle();
            auto* chip = houndWin.findChild<QLabel*>(QStringLiteral("ft8Activity"));
            check(chip && chip->isVisible() && chip->text() == QLatin1String("Hound"), "Hound: the header shows \"Hound\"");
            auto* panel = houndWin.findChild<Ft8QsoPanel*>();
            check(panel && panel->specOp() == Ft8SpecOp::Hound, "Hound: the real QSO panel is in Hound mode");
            auto* next4 = houndWin.findChild<QRadioButton*>(QStringLiteral("ft8TxNext4"));
            auto* next3 = houndWin.findChild<QRadioButton*>(QStringLiteral("ft8TxNext3"));
            auto* autoSeq = houndWin.findChild<QCheckBox*>(QStringLiteral("ft8AutoSeq"));
            auto* rxAll = houndWin.findChild<QCheckBox*>(QStringLiteral("ft8RxAll"));
            check(next4 && !next4->isEnabled() && next3 && next3->isEnabled() && autoSeq && !autoSeq->isEnabled()
                      && rxAll && rxAll->isVisible(),
                  "Hound: Tx2/4/5/6 and Auto Seq are locked, Tx3 is not, Rx All Freqs is shown");
            auto* stack = houndWin.findChild<QStackedWidget*>(QStringLiteral("ft8ActivityStack"));
            check(stack && stack->currentIndex() == 0, "Hound: Band activity stays");
            houndWin.hide();
        }
        hc.contest.selected = 6;     // Fox
        model.setConfig(hc);
        {
            Ft8PocDialog foxWin(&model, &dxcc);
            foxWin.show();
            settle();
            auto* chip = foxWin.findChild<QLabel*>(QStringLiteral("ft8Activity"));
            check(chip && chip->isVisible() && chip->text() == QLatin1String("Fox"), "Fox: the header shows \"Fox\"");
            auto* panel = foxWin.findChild<Ft8QsoPanel*>();
            check(panel && panel->foxMode(), "Fox: the real QSO panel is in Fox mode");
            auto* middle = foxWin.findChild<QStackedWidget*>(QStringLiteral("ft8QsoMiddle"));
            auto* stack = foxWin.findChild<QStackedWidget*>(QStringLiteral("ft8ActivityStack"));
            check(middle && middle->currentIndex() == 1 && stack && stack->currentIndex() == 1,
                  "Fox: the Fox page replaces Tx1-Tx6 and the callers list replaces Band activity");
            auto* callers = foxWin.findChild<Ft8FoxCallersTable*>();
            check(callers && callers->isVisible() && transmitControlMatch(callers) == TransmitControlMatch::Marker,
                  "Fox: the callers list is shown and carries the TX-keying marker");
            bool titled = false;
            for (auto* l : foxWin.findChildren<QLabel*>(QStringLiteral("ft8CardTitle")))
                titled |= l->text() == QLatin1String("Stations calling DXpedition K5PTB");
            check(titled, "Fox: the card is titled \"Stations calling DXpedition K5PTB\"");
            // A simulated Hound's call is listed (and stays out of every real log, as every simulated decode does)
            Ft8Jt9PocModel::Injection sim;
            sim.message = QStringLiteral("K5PTB W9XYZ EM10");
            sim.snr = -9;
            sim.hz = 1250;
            QString why;
            check(model.injectDecode(sim, &why), "Fox: inject a simulated Hound's call");
            settle();
            panel->foxEndPeriod(QDateTime::currentMSecsSinceEpoch());
            settle(100);
            check(callers && callers->rowCount() == 1 && callers->item(0, 0)->text() == QLatin1String("W9XYZ"),
                  "Fox: the simulated call is in the callers list");
            check(panel->foxSelectHound(QStringLiteral("W9XYZ"), false)
                      && foxWin.findChild<QTableWidget*>(QStringLiteral("ft8FoxQueue"))->rowCount() == 1,
                  "Fox: a double-click queues it");
            // The File menu has the Fox log; it opens its window.
            QAction* foxLogAction = nullptr;
            for (auto* menu : foxWin.findChildren<QMenu*>())
                for (QAction* a : menu->actions())
                    if (a->text() == QLatin1String("Fox log...")) foxLogAction = a;
            check(foxLogAction != nullptr, "Fox: the File menu has \"Fox log...\"");
            if (foxLogAction) {
                foxLogAction->trigger();
                settle();
                auto* logWin = foxWin.findChild<Ft8FoxLogWindow*>();
                check(logWin && logWin->isVisible() && logWin->rows() == 0, "Fox: the Fox log window opens, empty");
                if (logWin) logWin->close();
            }
            foxWin.hide();
        }
        hc.contest.enabled = false;
        model.setConfig(hc);
    }


    // The map's two views (Paul, 2026-12-11; renamed later that day): "Heard" and "Sent", the Globe/Paths/Day-night/Dark controls, and the
    // band the map shows. No PSK Reporter client is ever given to the window here: spots are fed straight in.
    {
        const Ft8PocConfig before = model.config();
        Ft8PocConfig c = before;
        c.map.view = QStringLiteral("hear");
        c.map.ageMinutes = 30;
        c.map.show = QStringLiteral("all");
        c.map.labels = true;
        c.decoder.mode = QStringLiteral("FT8");
        model.setConfig(c);
        dialog.setMapBandWithoutSlice(QStringLiteral("20m"));
        settle(50);
        const auto shown = [&] {
            QStringList l;
            for (const QJsonValue& v : dialog.automationSnapshot(QString(), 50).value(QStringLiteral("window")).toObject()
                                           .value(QStringLiteral("mapShown")).toArray())
                l << v.toString();
            l.sort();
            return l;
        };
        const auto view = [&] {
            return dialog.automationSnapshot(QString(), 50).value(QStringLiteral("window")).toObject()
                .value(QStringLiteral("mapView")).toString();
        };
        auto* sub = dialog.findChild<QLabel*>(QStringLiteral("ft8MapSub"));
        const auto subtitle = [&] {
            for (QLabel* l : dialog.findChildren<QLabel*>())
                if (l->accessibleName() == QLatin1String("FT8 map summary")) return l->text();
            return QString();
        };
        Q_UNUSED(sub);

        // The chip: right of the span chip, before Display; its text names the view shown; persisted.
        auto* chip = dialog.findChild<QToolButton*>(QStringLiteral("ft8MapViewBtn"));
        auto* display = dialog.findChild<QToolButton*>(QStringLiteral("ft8MapDisplayBtn"));
        auto* span = dialog.findChild<QToolButton*>(QStringLiteral("ft8MapSpanBtn"));
        check(chip && span && display && chip->mapTo(&dialog, QPoint(0, 0)).x() > span->mapTo(&dialog, QPoint(0, 0)).x()
                  && chip->mapTo(&dialog, QPoint(0, 0)).x() < display->mapTo(&dialog, QPoint(0, 0)).x(),
              "map view chip: right of the span chip, before Display");
        // Queue (Paul, 2026-12-12): Near and World are one chip that alternates.
        {
            int nearOrWorld = 0;
            for (auto* b : dialog.findChildren<QToolButton*>())
                if (b != span && (b->text() == QLatin1String("Near") || b->text() == QLatin1String("World"))) ++nearOrWorld;
            const bool startsNear = span && span->text() == QLatin1String("Near");
            if (span) span->click();
            const bool thenWorld = span && span->text() == QLatin1String("World");
            if (span) span->click();
            check(nearOrWorld == 0 && startsNear && thenWorld && span->text() == QLatin1String("Near") && !span->isCheckable(),
                  "the map span is one chip: Near, a click World, a click Near again");
        }
        check(chip && chip->text() == QLatin1String("Heard") && view() == QLatin1String("hear"), "map view chip: starts on Heard");

        // Heard is per band: a station decoded on 40 m is not shown while the slice is on 20 m.
        const qint64 slot = QDateTime::currentMSecsSinceEpoch() / 15000 * 15000;
        const auto decode = [&](const QString& message, double mhz) {
            Ft8PocDecode d;
            d.mode = QStringLiteral("FT8");
            d.slotStartMs = slot;
            d.slotUtc = QDateTime::fromMSecsSinceEpoch(slot, QTimeZone::UTC).toString(QStringLiteral("hhmmss")).toInt();
            d.dialMhz = mhz;
            d.snr = -8;
            d.hz = 1000;
            d.message = message;
            d.raw = QStringLiteral("%1  -8  0.0 1000 ~  %2").arg(d.slotUtc, 6, 10, QLatin1Char('0')).arg(message);
            emit model.decoded(d);
        };
        decode(QStringLiteral("CQ KG7GGG DM33"), 14.074);
        decode(QStringLiteral("CQ KH8HHH BL11"), 7.074);
        emit model.slotDecodesFinal(slot);
        settle(100);
        check(shown().contains(QLatin1String("KG7GGG")) && !shown().contains(QLatin1String("KH8HHH")),
              "Heard: the 40 m station is not shown on 20 m");
        dialog.setMapBandWithoutSlice(QStringLiteral("40m"));
        check(shown().contains(QLatin1String("KH8HHH")) && !shown().contains(QLatin1String("KG7GGG")),
              "Heard: ...and is shown when the band changes to 40 m, the 20 m one is not");
        dialog.setMapBandWithoutSlice(QStringLiteral("20m"));
        const QStringList hearShown = shown();
        check(subtitle() == QString::number(hearShown.size()) + (hearShown.size() == 1 ? QLatin1String(" station") : QLatin1String(" stations"))
                                + QLatin1String(", last 30 min"),
              "subtitle: \"N stations, last M min\"");

        // Sent.
        chip->click();
        settle(50);
        check(chip->text() == QLatin1String("Sent") && view() == QLatin1String("heardBy")
                  && model.config().map.view == QLatin1String("heardBy"),
              "map view chip: a click shows Sent, in the chip, the snapshot and the config");
        check(shown().isEmpty(), "Sent: empty with no reports (and no client)");
        const qint64 now = QDateTime::currentSecsSinceEpoch();
        const auto spot = [&](const QString& rx, const QString& loc, const QString& sender, const QString& mode,
                              qint64 hz, int snr, qint64 when) {
            PskReporterSpot sp;
            sp.receiverCallsign = rx;
            sp.receiverLocator = loc;
            sp.senderCallsign = sender;
            sp.mode = mode;
            sp.frequencyHz = hz;
            sp.snr = snr;
            sp.flowStartSeconds = when;
            return sp;
        };
        QVector<PskReporterSpot> spots{
            spot(QStringLiteral("G3AAA"), QStringLiteral("IO91"), QStringLiteral("K5PTB"), QStringLiteral("FT8"), 14074500, -12, now - 120),
            spot(QStringLiteral("G3AAA"), QStringLiteral("IO91"), QStringLiteral("K5PTB"), QStringLiteral("ft8"), 14074500, -3, now - 30),
            spot(QStringLiteral("DL1BBB"), QStringLiteral("JO62"), QStringLiteral("K5PTB/P"), QStringLiteral("FT8"), 14074500, -22, now - 60),
            spot(QStringLiteral("F1CCC"), QStringLiteral("JN18"), QStringLiteral("W1AW"), QStringLiteral("FT8"), 14074500, -5, now - 60),
            spot(QStringLiteral("I1DDD"), QStringLiteral("JN45"), QStringLiteral("K5PTB"), QStringLiteral("FT8"), 7074500, -5, now - 60),
            spot(QStringLiteral("OH1EEE"), QStringLiteral("KP20"), QStringLiteral("K5PTB"), QStringLiteral("FT4"), 14080000, -5, now - 60),
            spot(QStringLiteral("SM1FFF"), QString(), QStringLiteral("K5PTB"), QStringLiteral("FT8"), 14074500, -5, now - 60),
            spot(QStringLiteral("LA1GGG"), QStringLiteral("JO59"), QStringLiteral("K5PTB"), QStringLiteral("FT8"), 14074500, -999, now - 60),
        };
        dialog.onHeardBySpots(spots);
        check(shown() == (QStringList{QStringLiteral("DL1BBB"), QStringLiteral("G3AAA"), QStringLiteral("LA1GGG")}),
              "Sent: my reports on this band and mode, with a locator; not another sender, band, mode or no locator");
        check(subtitle() == QLatin1String("3 stations, last 30 min"), "Sent subtitle: 3 stations, last 30 min");
        // Band change: the 40 m report shows at once, no new spots.
        dialog.setMapBandWithoutSlice(QStringLiteral("40m"));
        check(shown() == QStringList{QStringLiteral("I1DDD")} && subtitle() == QLatin1String("1 station, last 30 min"),
              "Sent: a band change shows that band's reports without new spots");
        dialog.setMapBandWithoutSlice(QStringLiteral("20m"));
        // Live: only the reports of my last over's slot.
        c = model.config();
        c.map.ageMinutes = 0;
        model.setConfig(c);
        dialog.noteMyOver(-1);
        dialog.onHeardBySpots(spots);
        check(shown().isEmpty() && subtitle() == QLatin1String("0 stations, Live"), "Sent Live: no transmission yet, none");
        dialog.noteMyOver((now - 60) * 1000 / 15000 * 15000);
        const qint64 overS = (now - 60) / 15 * 15;
        spots[0].flowStartSeconds = overS;
        spots[2].flowStartSeconds = overS + 14;
        spots[7].flowStartSeconds = overS - 2;   // outside the slot and its slack
        dialog.onHeardBySpots(spots);
        check(shown() == (QStringList{QStringLiteral("DL1BBB"), QStringLiteral("G3AAA")}),
              "Sent Live: the reports of my last over's slot (1 s slack)");
        c.map.ageMinutes = 30;
        model.setConfig(c);
        dialog.onHeardBySpots(spots);

        // Through the real client (E2E-TEST-PLAN 3, Sent view): PSK Reporter MQTT messages in their published JSON
        // ("sq","f","md","rp","t","sc","sl","rc","rl","b") parsed by PskReporterClient, which is never started (nothing
        // is contacted), then handed to the window as its spotsUpdated connection hands them.
        {
            QTemporaryDir cache;
            PskReporterClient client;
            PskReporterClientTestAccess::cacheDir(client, cache.path());
            client.setCallsign(QStringLiteral("K5PTB"));
            const auto mqtt = [&](const QString& sc, const QString& rc, const QString& rl, const QString& md, qint64 f,
                                  const QString& rp, qint64 t) {
                QString json = QStringLiteral("{\"sq\":30142870791,\"f\":%1,\"md\":\"%2\",%3\"t\":%4,\"t_tx\":%5,"
                                              "\"sc\":\"%6\",\"sl\":\"EM10\",\"rc\":\"%7\",\"rl\":\"%8\",\"sa\":291,\"ra\":223,\"b\":\"20m\"}")
                                   .arg(f).arg(md).arg(rp.isEmpty() ? QString() : QStringLiteral("\"rp\":%1,").arg(rp))
                                   .arg(t).arg(t - 15).arg(sc, rc, rl);
                PskReporterClientTestAccess::mqtt(client, json.toUtf8());
            };
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("G4AAA"), QStringLiteral("IO91wm"), QStringLiteral("FT8"), 14075623, QStringLiteral("-14"), now - 50);
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("VK2BBB"), QStringLiteral("QF56"), QStringLiteral("FT8"), 14075623, QStringLiteral("-21"), now - 40);
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("ZL1CCC"), QStringLiteral("RF73"), QStringLiteral("FT8"), 14075623, QString(), now - 40);
            mqtt(QStringLiteral("W9XYZ"), QStringLiteral("K5PTB"), QStringLiteral("EM10"), QStringLiteral("FT8"), 14074500, QStringLiteral("-3"), now - 30);   // I heard them
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("JA1DDD"), QStringLiteral("PM95"), QStringLiteral("FT8"), 7075623, QStringLiteral("-9"), now - 30);
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("EA1EEE"), QStringLiteral("IN73"), QStringLiteral("FT4"), 14081623, QStringLiteral("-9"), now - 30);
            mqtt(QStringLiteral("K5PTB"), QStringLiteral("OK1FFF"), QString(), QStringLiteral("FT8"), 14075623, QStringLiteral("-9"), now - 30);
            check(client.spots().size() == 7, "Sent via the client: seven MQTT messages parsed into spots");
            dialog.onHeardBySpots(client.spots());
            check(shown() == (QStringList{QStringLiteral("G4AAA"), QStringLiteral("VK2BBB"), QStringLiteral("ZL1CCC")}),
                  "Sent via the client: reports of my signal on 20 m FT8 with a locator; not where I was the receiver, "
                  "not 40 m, FT4 or without a locator");
            const QJsonArray rows = dialog.automationSnapshot(QString(), 50).value(QStringLiteral("window")).toObject()
                                        .value(QStringLiteral("mapShown")).toArray();
            check(rows.size() == 3, "(snapshot)");
            dialog.onHeardBySpots(spots);   // back to the earlier set
        }

        // The SNR token of a report drives its color (the function is tested in ft8_map_selection_test); the double
        // click does nothing here, and the Heard view comes back with its stations.
        auto* map = dialog.findChild<QWidget*>(QStringLiteral("ft8Map"));
        check(map != nullptr, "(the map)");
        chip->click();
        settle(50);
        check(chip->text() == QLatin1String("Heard") && view() == QLatin1String("hear") && shown() == hearShown
                  && model.config().map.view == QLatin1String("hear"),
              "switching back to Heard shows the decoded stations again");

        // The Display panel's controls apply at once and are saved.
        auto* mapWidget = dialog.findChild<MapDisplayWidget*>();
        auto* globe = dialog.findChild<QCheckBox*>(QStringLiteral("ft8MapGlobe"));
        auto* paths = dialog.findChild<QCheckBox*>(QStringLiteral("ft8MapPaths"));
        auto* dayNight = dialog.findChild<QCheckBox*>(QStringLiteral("ft8MapDayNight"));
        auto* dark = dialog.findChild<QCheckBox*>(QStringLiteral("ft8MapDark"));
        auto* bright = dialog.findChild<QSlider*>(QStringLiteral("ft8MapBrightness"));
        check(mapWidget && globe && paths && dayNight && dark && bright, "Display panel: the new controls exist");
        if (mapWidget && globe && paths && dayNight && dark && bright) {
            display->click();   // syncs the panel to the config
            settle(50);
            check(!globe->isChecked() && !paths->isChecked() && dayNight->isChecked() && !dark->isChecked()
                      && bright->value() == 100 && bright->minimum() == 20 && bright->maximum() == 100,
                  "Display panel: AetherMap's defaults");
            check(mapWidget->projectionMode() == MapDisplayWidget::ProjectionMode::Flat && !mapWidget->pathsVisible()
                      && mapWidget->dayNightTerminatorVisible(),
                  "the map starts flat, no paths, day/night on");
            globe->setChecked(true);
            check(mapWidget->projectionMode() == MapDisplayWidget::ProjectionMode::Globe && model.config().map.globe, "Globe applies and is saved");
            paths->setChecked(true);
            check(mapWidget->pathsVisible() && model.config().map.paths, "Paths applies and is saved");
            dayNight->setChecked(false);
            check(!mapWidget->dayNightTerminatorVisible() && !model.config().map.dayNight, "Day/night applies and is saved");
            dark->setChecked(true);
            check(model.config().map.dark, "Dark map is saved");
            // Each callsign in its dot and path colour, with no outline, on either basemap; the station's own in the
            // plain colour (Paul, 2026-12-20). The flat view's marker batch draws them so.
            auto* flat = mapWidget->findChild<MapView*>();
            const QColor plain = Ft8PocDialog::mapMarkerColor(QColor());
            auto checkColored = [&](const char* what) {
                if (!flat) return;
                check(flat->coloredMarkerLabels(), (std::string(what) + ": the flat map's callsigns are coloured").c_str());
                flat->setMarkers({MapView::Marker{30.0, -97.0, QStringLiteral("W1AW"), {}, QColor(255, 200, 0)}});
                auto* batch = MapBatchItemTestAccess::batchOf(flat);
                check(batch && !MapBatchItemTestAccess::labelText(*batch).isValid()
                          && !MapBatchItemTestAccess::labelHalo(*batch).isValid(),
                      "...in each marker's own colour (no fixed text colour), with no outline");
                flat->setHomePosition(30.2, -97.7, QStringLiteral("K5PTB"));
                const QList<MapMarkerItem*> homes = MapBatchItemTestAccess::homeMarkersOf(flat);
                bool home = !homes.isEmpty();
                for (MapMarkerItem* h : homes) home = home && h->labelColor() == plain;
                check(home && plain.isValid(), "...and the station's own callsign in the plain colour, no outline");
            };
            checkColored("Dark map");
            {   // A home marker made after the option is set (a fresh map: the create path).
                MapView fresh;
                fresh.setColoredMarkerLabels(true, plain);
                fresh.setHomePosition(30.2, -97.7, QStringLiteral("K5PTB"));
                const QList<MapMarkerItem*> made = MapBatchItemTestAccess::homeMarkersOf(&fresh);
                bool all = !made.isEmpty();
                for (MapMarkerItem* h : made) all = all && h->labelColor() == plain;
                check(all, "...also when the station's marker is made after the option is on");
            }
            {   // A map that does not ask keeps the old look: dark text, light outline.
                MapView other;
                other.setMarkers({MapView::Marker{30.0, -97.0, QStringLiteral("W1AW")}});
                other.setHomePosition(30.2, -97.7, QStringLiteral("K5PTB"));
                auto* batch = MapBatchItemTestAccess::batchOf(&other);
                bool homeDefault = !MapBatchItemTestAccess::homeMarkersOf(&other).isEmpty();
                for (MapMarkerItem* h : MapBatchItemTestAccess::homeMarkersOf(&other))
                    homeDefault = homeDefault && !h->labelColor().isValid();
                check(!other.coloredMarkerLabels() && batch && MapBatchItemTestAccess::labelText(*batch).isValid()
                          && MapBatchItemTestAccess::labelHalo(*batch).isValid() && homeDefault,
                      "other maps keep dark labels with a light outline");
            }
            bright->setValue(55);
            check(model.config().map.brightness == 55, "Brightness is saved");
            globe->setChecked(false);
            paths->setChecked(false);
            dayNight->setChecked(true);
            dark->setChecked(false);
            checkColored("Light map");   // the same on the light basemap (Paul, 2026-12-20)
            if (flat) flat->setMarkers({});
            bright->setValue(100);
            check(mapWidget->projectionMode() == MapDisplayWidget::ProjectionMode::Flat && !mapWidget->pathsVisible()
                      && mapWidget->dayNightTerminatorVisible(),
                  "...and back");
            dialog.findChild<QWidget*>(QStringLiteral("ft8MapPanel"))->hide();
        }
        check(dialog.heardByClientForTest() == nullptr, "no PSK Reporter client is given to the window in the test: nothing is contacted");
        model.setConfig(before);
    }

    // T3 (2026-12-12): Space keyed MOX with this window focused. The window marks itself so MainWindow's keyboard
    // keying (Space PTT hold, CW key shortcuts) takes no press while it is active (gui/KeyboardKeyingGuard.h).
    {
        QWidget plain;
        auto* child = new QWidget(&dialog);
        check(blocksKeyboardKeying(&dialog) && blocksKeyboardKeying(child) && !blocksKeyboardKeying(&plain)
                  && !blocksKeyboardKeying(nullptr),
              "the FT8 window (and anything in it) blocks keyboard keying; another window does not");
        delete child;
    }

    // T3 (2026-12-12): Fox could not transmit, its plan went to the single-message encoder. The engine is told.
    {
        const Ft8PocConfig before = model.config();
        Ft8TxController ctl(&radio, nullptr);
        Ft8PocConfig fox = before;
        fox.contest.enabled = true;
        fox.contest.selected = 6;   // Fox
        model.setConfig(fox);
        dialog.setTxController(&ctl);
        check(ctl.settings().fox, "with Fox selected the engine sends a Fox's plan as foxgen's sum (Settings::fox)");
        model.setConfig(before);
        dialog.setTxController(&ctl);
        check(!ctl.settings().fox, "... and not without it");
        dialog.setTxController(nullptr);
    }

    // Queue (Paul, 2026-12-12): a message sent showed nowhere and ALL.TXT had no Tx lines. WSJT-X at PTT on
    // (mainwindow.cpp:8185-8200) writes write_all("Tx", ...) and, with "Tx messages to Rx frequency window",
    // shows "hhmmss  Tx  <TxFreq> ~  message" in the Rx Frequency pane (not for a Fox).
    {
        QTableWidget* rxPane = nullptr;
        for (QTableWidget* t : dialog.findChildren<QTableWidget*>())
            if (t->accessibleName() == QLatin1String("FT8 RX Frequency")) rxPane = t;
        const QString allPath = QDir(cfg.saving.allTxtDir).filePath(QStringLiteral("ALL.TXT"));
        const Ft8PocConfig before = model.config();
        Ft8TxController ctl(&radio, nullptr);
        dialog.setTxController(&ctl);
        const int rows0 = rxPane ? rxPane->rowCount() : -1;
        emit ctl.overStarted(QStringLiteral("K1ABC K5PTB -10"), QDateTime::currentMSecsSinceEpoch() / 15000 * 15000);
        settle(300);
        const int r = rxPane ? rxPane->rowCount() - 1 : -1;
        const auto cell = [&](int c) { return rxPane && r >= 0 && rxPane->item(r, c) ? rxPane->item(r, c)->text() : QString(); };
        QString txColor;
        for (const auto& rule : model.config().highlight.rules)
            if (rule.key == QLatin1String("tx") && rule.enabled) txColor = rule.color;
        check(rxPane && rxPane->rowCount() == rows0 + 1 && cell(1) == QLatin1String("Tx") && cell(4) == QLatin1String("K1ABC K5PTB -10")
                  && cell(3).toInt() > 0 && cell(0).size() == 6,
              "a message sent is a row of the Rx Frequency pane: time, Tx, the Tx frequency, the message");
        check(!txColor.isEmpty() && rxPane && r >= 0 && rxPane->item(r, 4)->data(Qt::ForegroundRole).isValid(),
              "... in the Transmitted message color (the rule is on by default)");
        const QStringList txLines = readAll(allPath).split(QLatin1Char('\n')).filter(QStringLiteral(" Tx FT8 "));
        check(!txLines.isEmpty() && txLines.last().endsWith(QLatin1String(" K1ABC K5PTB -10"))
                  && txLines.last().contains(QLatin1String(" Tx FT8      0  0.0 ")),
              "... and a Tx line in ALL.TXT, as WSJT-X writes it");

        Ft8PocConfig off = before;
        off.display.txToRxPane = false;
        model.setConfig(off);
        const int rows1 = rxPane ? rxPane->rowCount() : -1;
        emit ctl.overStarted(QStringLiteral("K1ABC K5PTB RR73"), QDateTime::currentMSecsSinceEpoch() / 15000 * 15000);
        settle(300);
        check(rxPane && rxPane->rowCount() == rows1 && readAll(allPath).contains(QLatin1String(" K1ABC K5PTB RR73")),
              "with Tx messages to Rx frequency window off: no row, but still the ALL.TXT line");

        Ft8PocConfig fox = before;
        fox.contest.enabled = true;
        fox.contest.selected = 6;   // Fox
        model.setConfig(fox);
        const int rows2 = rxPane ? rxPane->rowCount() : -1;
        emit ctl.overStarted(QStringLiteral("W9XYZ K5PTB -14|K2DEF K5PTB +02"), QDateTime::currentMSecsSinceEpoch() / 15000 * 15000);
        settle(300);
        const QString all = readAll(allPath);
        check(rxPane && rxPane->rowCount() == rows2 && all.contains(QLatin1String(" Tx FT8      0  0.0 ")) && all.contains(QLatin1String(" W9XYZ K5PTB -14\n"))
                  && all.contains(QLatin1String(" K2DEF K5PTB +02\n")) && !all.contains(QLatin1String("|")),
              "a Fox: one ALL.TXT line per message of the plan, and no row");
        model.setConfig(before);
        dialog.setTxController(nullptr);
    }

    // Queue (Paul, 2026-12-12): the RX Frequency pane gets a Clear of its own, at its top right like Band activity's.
    {
        QTableWidget* rxPane = nullptr;
        QTableWidget* activity = nullptr;
        for (QTableWidget* t : dialog.findChildren<QTableWidget*>()) {
            if (t->accessibleName() == QLatin1String("FT8 RX Frequency")) rxPane = t;
            if (t->accessibleName() == QLatin1String("FT8 Band activity")) activity = t;
        }
        auto* clear = dialog.findChild<QToolButton*>(QStringLiteral("ft8RxClearChip"));
        QLabel* rxTitle = nullptr;
        for (QLabel* l : dialog.findChildren<QLabel*>(QStringLiteral("ft8CardTitle")))
            if (l->text() == QLatin1String("RX Frequency")) rxTitle = l;
        check(clear && rxTitle && clear->text() == QLatin1String("Clear") && !clear->isHidden()
                  && clear->mapTo(&dialog, QPoint(0, 0)).x() > rxTitle->mapTo(&dialog, QPoint(0, 0)).x()
                  && std::abs(clear->mapTo(&dialog, QPoint(0, clear->height() / 2)).y()
                              - rxTitle->mapTo(&dialog, QPoint(0, rxTitle->height() / 2)).y()) <= 6,
              "the RX Frequency card has a Clear chip on its title row, right of the title");
        const int activityRows = activity ? activity->rowCount() : -1;
        if (rxPane && rxPane->rowCount() == 0) {   // make sure there is something to clear
            Ft8TxController ctl(&radio, nullptr);
            dialog.setTxController(&ctl);
            emit ctl.overStarted(QStringLiteral("CQ K5PTB EM10"), QDateTime::currentMSecsSinceEpoch() / 15000 * 15000);
            dialog.setTxController(nullptr);
        }
        const bool hadRows = rxPane && rxPane->rowCount() > 0;
        if (clear) clear->click();
        check(hadRows && rxPane->rowCount() == 0 && activity && activity->rowCount() == activityRows,
              "a click erases the RX Frequency pane only");
    }

    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

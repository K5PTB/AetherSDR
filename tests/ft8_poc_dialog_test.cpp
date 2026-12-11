// FT8 PoC window (sprint item 17): what a simulated or replayed decode does in the real window, and the
// `get ft8` snapshot it builds. The window is built on a RadioModel with no radio; no jt9 runs (the model is
// not started), nothing is transmitted and nothing leaves the process.
#include "TestSettingsProfile.h"
#include "core/DxccColorProvider.h"
#include "core/TxKeyingMarker.h"
#include "gui/Ft8FoxLogWindow.h"
#include "gui/Ft8FoxWidgets.h"
#include "gui/Ft8InputMeter.h"
#include "gui/Ft8PocDialog.h"
#include "gui/Ft8QrzCard.h"
#include "gui/Ft8QsoPanel.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/RadioModel.h"

#include "core/AppSettings.h"
#include "core/ThemeManager.h"
#include "gui/Ft8WaterfallWidget.h"

#include <QAbstractButton>
#include <QAbstractSpinBox>
#include <QAction>
#include <QApplication>
#include <QLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QCheckBox>
#include <QComboBox>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QToolButton>
#include <QThread>
#include <QElapsedTimer>

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <vector>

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
void QTest_mouseClick(QWidget* w)
{
    if (!w) return;
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(5, 5), w->mapToGlobal(QPointF(5, 5)), Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(w, &press);
}
QString readAll(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QString::fromLatin1(f.readAll()) : QString();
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
    const QString dump = QString::fromUtf8(QJsonDocument(all.value(QStringLiteral("config")).toObject()).toJson());
    check(!dump.contains(QLatin1String("hunter2")) && !dump.contains(QLatin1String("TOPSECRET")), "config: no secret in the snapshot");
    check(dialog.automationSnapshot(QStringLiteral("tx"), 5).keys() == QStringList{QStringLiteral("tx")}
              && dialog.automationSnapshot(QStringLiteral("slots"), 5).keys() == QStringList{QStringLiteral("slots")},
          "a selector returns only its part");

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
        const int chars26 = fm.horizontalAdvance(QString(26, QLatin1Char('0')));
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
        std::printf("      Tx box widths %d %d %d %d %d %d (26 chars = %d px)\n", narrow[0], narrow[1], narrow[2], narrow[3], narrow[4], narrow[5], chars26);
        check(sized && same, "the six Tx fields are about 26 characters wide, the Tx5 combo the same");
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
            if (t->accessibleName() == QLatin1String("FT8 Rx Frequency")) rx = t;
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
            for (const char* n : {"ft8BandCombo", "ft8Mode", "ft8FileBtn", "ft8SettingsBtn"}) {
                QWidget* w = left->findChild<QWidget*>(QString::fromLatin1(n));
                check(w && yOf(n) + w->height() <= yOf("ft8DxCall"), (std::string(n) + " is in the left grid, above DX Call").c_str());
            }
            check(xOf("ft8BandCombo") < xOf("ft8Mode") && xOf("ft8Mode") < xOf("ft8FileBtn") && xOf("ft8FileBtn") < xOf("ft8SettingsBtn"),
                  "band, mode, File, Settings: left to right");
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
            check(xOf("ft8Pwr") < xOf("ft8InputMeter") && xOf("ft8InputMeter") < xOf("ft8SlotClock"),
                  "the strip reads Pwr, input meter, slot clock from left to right");
            const int bottom = strip ? strip->mapTo(&dialog, QPoint(0, 0)).y() + strip->height() : 0;
            bool inStrip = strip != nullptr;
            for (const char* n : {"ft8Pwr", "ft8InputMeter", "ft8SlotClock"}) {
                QWidget* w = dialog.findChild<QWidget*>(QString::fromLatin1(n));
                inStrip = inStrip && w && strip->isAncestorOf(w) && yOf(n) + w->height() <= bottom;
            }
            check(inStrip, "Pwr, the meter and the clock are in the strip");
            QWidget* clock = dialog.findChild<QWidget*>(QStringLiteral("ft8SlotClock"));
            check(clock && dialog.width() - (clock->mapTo(&dialog, QPoint(0, 0)).x() + clock->width()) <= 30,
                  "the slot clock's right edge is within about 20 px of the window's right edge");
            check(strip && strip->height() <= 32, "the strip is as short as its controls");
        }
        auto* fileBtn = dialog.findChild<QToolButton*>(QStringLiteral("ft8FileBtn"));
        bool outputAction = false;
        for (QAction* a : fileBtn ? fileBtn->menu()->actions() : QList<QAction*>{})
            outputAction = outputAction || a->text() == QLatin1String("Show output folder");
        check(outputAction, "the File menu has Show output folder");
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
        check(meter.state() == Ft8InputMeter::Level::Clipping && meter.barColor() == danger, "meter: a peak above 85 dB is the danger colour");
        meter.setLevel(60.0f, 85.0f);
        check(meter.state() == Ft8InputMeter::Level::Good && meter.barColor() == success, "meter: 85 dB exactly is not clipping; a good level is success");
        Ft8InputMeter low;
        for (int i = 0; i < 10; ++i) low.setLevel(10.0f, 20.0f);
        check(low.state() == Ft8InputMeter::Level::TooLow && low.barColor() == warning, "meter: a 10-reading peak under 15 dB is the warning colour");
        low.setLevel(40.0f, 45.0f);
        check(low.peakHold() == 40.0f && low.state() == Ft8InputMeter::Level::Good, "meter: one good reading lifts the peak hold and the colour");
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

    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

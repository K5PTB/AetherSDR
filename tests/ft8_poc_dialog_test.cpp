// FT8 PoC window (sprint item 17): what a simulated or replayed decode does in the real window, and the
// `get ft8` snapshot it builds. The window is built on a RadioModel with no radio; no jt9 runs (the model is
// not started), nothing is transmitted and nothing leaves the process.
#include "TestSettingsProfile.h"
#include "core/DxccColorProvider.h"
#include "core/TxKeyingMarker.h"
#include "gui/Ft8PocDialog.h"
#include "gui/Ft8QrzCard.h"
#include "gui/Ft8QsoPanel.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/RadioModel.h"

#include "core/AppSettings.h"
#include "gui/Ft8WaterfallWidget.h"

#include <QApplication>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSplitter>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>
#include <QElapsedTimer>

#include <cstdio>
#include <cstdlib>
#include <functional>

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
              && qso.contains(QStringLiteral("callingCq")) && qso.contains(QStringLiteral("txFirst")) && qso.contains(QStringLiteral("ntx")),
          "qso: progress, ntx, Tx1-Tx6, DX call and grid, callingCq, txFirst");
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
        // The declared minimum is unchanged; the six rows are compact (the panel's own hint stays low, which the
        // window's compact rule is for: 6 rows of ~21 px plus the two control rows, not 6 rows of ~39 px).
        std::printf("      window hint %dx%d, panel hint %dx%d\n", dialog.minimumSizeHint().width(), dialog.minimumSizeHint().height(),
                    panel ? panel->minimumSizeHint().width() : 0, panel ? panel->minimumSizeHint().height() : 0);
        check(dialog.minimumSize() == QSize(900, 780) && panel && panel->minimumSizeHint().height() <= 270,
              "the window's minimum size stayed 900x780 and the six compact Tx rows keep the panel under 270 px");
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

    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

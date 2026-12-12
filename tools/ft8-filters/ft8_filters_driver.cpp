// FT8 decode-filter interoperability driver (E2E-TEST-PLAN row "Filters and BP"). Builds an offscreen Ft8PocDialog, as
// tests/ft8_poc_dialog_test.cpp does, gives it the Filters page of each case, My Call, cty.dat and an ADIF log, injects the
// decode lines through `ft8 inject` (Ft8Jt9PocModel::injectDecode) and prints, per line, whether the line is a row of Band
// activity and of the RX Frequency pane. `act` and `ignored` are not read from the window (the sequencer's inputs are not
// exposed): they are computed with the same model calls Ft8PocDialog::sequencerDecode() makes, and so are a model-level check.
//   ft8_filters_driver <input.json>      (written by tools/ft8-filters/make_cases.py)
// Nothing leaves the process: the window gets a private settings home, and no radio, jt9 or network is started.
#include "TestSettingsProfile.h"
#include "core/DxccColorProvider.h"
#include "gui/Ft8PocDialog.h"
#include "models/Ft8DecodeFilter.h"
#include "models/Ft8FalseDecodeFilter.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/RadioModel.h"
#include "models/SliceModel.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QThread>

#include <cstdio>

using namespace AetherSDR;

static void out(const QJsonObject& o)
{
    std::printf("%s\n", QJsonDocument(o).toJson(QJsonDocument::Compact).constData());
    std::fflush(stdout);
}

[[noreturn]] static void die(int code, const QString& why)
{
    std::fprintf(stderr, "driver: %s\n", why.toLocal8Bit().constData());
    std::exit(code);
}

static void settle(int ms)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

static QStringList strings(const QJsonValue& v)
{
    QStringList l;
    for (const QJsonValue& x : v.toArray()) l.append(x.toString());
    return l;
}

// jt9's line: "hhmmss snr dt hz ~  message" (message from column 24): the key a row is matched back to its line by.
static QString keyOf(int hz, const QString& message)
{
    return QString::number(hz) + QLatin1Char('|') + message.simplified().toUpper();
}

int main(int argc, char** argv)
{
    if (argc < 2) die(2, "usage: ft8_filters_driver <input.json>");
    TestSettingsProfile profile(QStringLiteral("ft8-filters"));   // a private HOME and settings: the real ones are never read
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QFile in(QString::fromLocal8Bit(argv[1]));
    if (!in.open(QIODevice::ReadOnly)) die(2, "cannot read input");
    const QJsonObject doc = QJsonDocument::fromJson(in.readAll()).object();

    QTemporaryDir dir;
    RadioModel radio;
    DxccColorProvider dxcc;
    if (!dxcc.loadCtyDat(doc.value("ctyFile").toString())) die(2, "cty.dat did not load");
    if (!doc.value("adif").toString().isEmpty()) {
        bool done = false;
        QObject::connect(&dxcc, &DxccColorProvider::importFinished, [&](int, int) { done = true; });
        dxcc.importAdifFile(doc.value("adif").toString());
        QElapsedTimer t;
        t.start();
        while (!done && t.elapsed() < 20000) settle(20);
        if (!done) die(3, "the ADIF log did not import");
    }
    out({{"qsos", dxcc.qsoCount()}, {"entities", dxcc.entityCount()}});

    Ft8FalseDecodeFilter fdr;
    fdr.loadAllCallFor(doc.value("jt9").toString());

    for (const QJsonValue& cv : doc.value("cases").toArray()) {
        const QJsonObject c = cv.toObject();
        const QJsonObject o = c.value("ours").toObject();
        const QJsonObject fo = o.value("filters").toObject();
        Ft8PocConfig cfg;
        cfg.station.myCall = doc.value("myCall").toString();
        cfg.station.myGrid = doc.value("myGrid").toString();
        cfg.decoder.rxOffsetHz = doc.value("rxOffset").toInt(1500);
        cfg.decoder.reduceFalseDecodes = o.value("reduceFalseDecodes").toBool();
        cfg.decoder.jt9Path = doc.value("jt9").toString();
        cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
        cfg.saving.wav = Ft8PocConfig::Saving::Wav::None;
        cfg.saving.removeOld = false;
        cfg.display.eraseOnBandChange = false;   // a slot start would otherwise clear Band activity under the read
        cfg.highlight.also73 = o.value("also73").toBool(true);
        cfg.highlight.byMode = o.value("byMode").toBool();
        Ft8PocConfig::Filters& f = cfg.filters;
        f.hideListOn = fo.value("hideListOn").toBool();
        f.hideList = strings(fo.value("hideList"));
        f.showOnlyOn = fo.value("showOnlyOn").toBool();
        f.showOnly = strings(fo.value("showOnly"));
        f.alwaysPassOn = fo.value("alwaysPassOn").toBool();
        f.alwaysPass = strings(fo.value("alwaysPass"));
        f.callingOnly = fo.value("callingOnly").toBool();
        f.twoDays = fo.value("twoDays").toBool();
        const QStringList terr = strings(fo.value("territory"));
        for (int i = 0; i < 4 && i < terr.size(); ++i) f.territory[size_t(i)] = terr[i];
        f.hideWorkedBand = fo.value("hideWorkedBand").toBool();
        f.hideWorkedToday = fo.value("hideWorkedToday").toBool();
        f.hideIgnored = fo.value("hideIgnored").toBool();
        f.hideContinents = strings(fo.value("hideContinents"));
        const QJsonArray ht = fo.value("hideTerritory").toArray();
        for (int i = 0; i < 4 && i < ht.size(); ++i) f.hideTerritory[size_t(i)] = ht.at(i).toBool();
        f.ignoreList = strings(fo.value("ignoreList"));
        f.cqOnly = fo.value("cqOnly").toBool();
        f.bypass = fo.value("bypass").toBool();
        f.forWaitAndPounceOnly = fo.value("forWaitAndPounceOnly").toBool();
        f.ignoreWorkedBand = fo.value("ignoreWorkedBand").toBool();
        f.ignoreWorkedToday = fo.value("ignoreWorkedToday").toBool();
        f.ignoreIgnored = fo.value("ignoreIgnored").toBool();
        cfg.normalize();

        Ft8Jt9PocModel model(radio);
        model.setConfig(cfg);
        SliceModel slice(0);
        slice.setFrequency(doc.value("dialMhz").toDouble(14.074));
        model.setSlice(&slice);
        Ft8PocDialog dialog(&model, &dxcc);
        dialog.setMapBandWithoutSlice(doc.value("band").toString());
        dialog.show();
        settle(200);
        QTableWidget* activity = nullptr;
        QTableWidget* rxpane = nullptr;
        for (QTableWidget* t : dialog.findChildren<QTableWidget*>()) {
            if (t->accessibleName() == QLatin1String("FT8 Band activity")) {
                if (activity) die(3, "two tables are named FT8 Band activity");
                activity = t;
            }
            if (t->accessibleName() == QLatin1String("FT8 RX Frequency")) rxpane = t;
        }
        if (!activity || !rxpane) die(3, "a decode pane was not found");

        struct Sent { int hz; QString message; QString raw; };
        QList<Sent> sent;
        QSet<QString> seen;
        for (const QJsonValue& lv : c.value("lines").toArray()) {
            const QString line = lv.toString();
            Ft8Jt9PocModel::Injection inj;
            inj.snr = line.mid(6, 4).trimmed().toInt();
            inj.dt = line.mid(10, 5).trimmed().toDouble();
            inj.hz = line.mid(15, 5).trimmed().toInt();
            inj.message = line.mid(24).trimmed();
            const QString key = keyOf(inj.hz, inj.message);
            if (seen.contains(key)) die(3, "duplicate line in case " + c.value("name").toString() + ": " + key);
            seen.insert(key);
            QString why;
            if (!model.injectDecode(inj, &why)) die(3, "inject refused: " + why + " for " + line);
            sent.append({inj.hz, inj.message.simplified().toUpper(), line});
        }
        // Read the panes as soon as they stop growing: the window clears Band activity a little later (a slot
        // change or the like), which is not what is being measured.
        int lastRows = -1, stable = 0;
        for (int k = 0; k < 400 && stable < 3; ++k) {
            settle(25);
            const int rows = activity->rowCount() + rxpane->rowCount();
            stable = (rows == lastRows) ? stable + 1 : 0;
            lastRows = rows;
        }

        auto rowKeys = [](QTableWidget* t) {
            QSet<QString> keys;
            for (int r = 0; r < t->rowCount(); ++r) {
                const QTableWidgetItem* m = t->item(r, 4);
                const QTableWidgetItem* h = t->item(r, 3);
                if (!m || m->text().isEmpty() || !h) continue;
                QString text = m->text();
                if (text.startsWith(QLatin1String("[SIM] "))) text = text.mid(6);
                keys.insert(keyOf(h->text().trimmed().toInt(), text));
            }
            return keys;
        };
        const QSet<QString> inBand = rowKeys(activity);
        const QSet<QString> inRx = rowKeys(rxpane);
        std::fprintf(stderr, "driver: case %s: %lld injected, %lld Band activity rows (%lld keyed), %lld Rx rows (%lld keyed)\n",
                     c.value("name").toString().toLocal8Bit().constData(), (long long)sent.size(),
                     (long long)activity->rowCount(), (long long)inBand.size(), (long long)rxpane->rowCount(),
                     (long long)inRx.size());


        // The model calls Ft8PocDialog::sequencerDecode() / filteredForPicks() make.
        Ft8PocConfig::Filters pf = cfg.filters;
        pf.cqOnly = false;
        Ft8FilterContext ctx;
        ctx.band = doc.value("band").toString();
        ctx.mode = cfg.highlight.byMode ? QStringLiteral("FT8") : QString();   // the decode's mode, as the window (2026-12-11)
        ctx.worked = &dxcc.workedStatus();
        ctx.cty = dxcc.ctyParser();
        ctx.also73 = cfg.highlight.also73;
        ctx.today = QDateTime::currentDateTimeUtc().date();
        ctx.bypass = cfg.filters.bypass;
        const bool armed = o.value("armed").toBool();   // Enable Tx or pounce on: IgnoreB4's condition (mainwindow.cpp:2995)
        for (int i = 0; i < sent.size(); ++i) {
            const Sent& s = sent.at(i);
            const QString key = keyOf(s.hz, s.message);
            const bool dropped = fdr.shouldDrop(QStringLiteral("120000%1").arg(s.raw.mid(6)), cfg.decoder.reduceFalseDecodes);
            const bool hiddenForPicks = Ft8DecodeFilter::hidden(s.message, pf, ctx);
            // Ft8PocDialog::listDropped: a list hit with neither Bypass nor "W&P only" stops the sequencer before
            // the picks and the Ignore items (mainwindow.cpp:6522 `return`), so it is neither acted on nor ignored.
            const bool listDropped = !pf.bypass && !pf.forWaitAndPounceOnly && Ft8DecodeFilter::hiddenByLists(s.message, pf, ctx);
            const QSet<QString> keys = Ft8DecodeFilter::highlightKeys(s.message, pf, ctx);
            bool ignored = (pf.ignoreIgnored && keys.contains(QStringLiteral("ignored")))
                || (pf.ignoreWorkedToday && keys.contains(QStringLiteral("workedToday")));
            if (armed && pf.ignoreWorkedBand && !pf.bypass && keys.contains(QStringLiteral("workedBand"))) ignored = true;
            out({{"case", c.value("name").toString()}, {"i", i}, {"line", s.raw},
                 {"band", inBand.contains(key)}, {"rx", inRx.contains(key)},
                 {"act", !dropped && !listDropped && !hiddenForPicks && !ignored},
                 {"ignored", !dropped && !listDropped && ignored}});
        }
    }
    return 0;
}

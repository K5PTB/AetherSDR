// FT8 highlight interoperability driver (E2E-TEST-PLAN row "Highlight rules"). Builds an offscreen Ft8PocDialog, as
// tests/ft8_poc_dialog_test.cpp does, gives it the rules, My Call / Grid, cty.dat, ADIF log and LoTW list of the input,
// injects the decode lines through `ft8 inject` (Ft8Jt9PocModel::injectDecode) and prints each Band activity row's text,
// country cell and colour, with the rule the window chose, as JSON lines for tools/ft8-highlight/compare.py. The same
// input file drives WSJT-X's DisplayText in ~/ft8-jt9-probe/wsjtx-oracle (wsjtx_logbook_oracle highlight).
//   ft8_highlight_driver <input.json>
// Nothing leaves the process: the LoTW list is read from the cache file this tool writes first (so the window does not
// refresh it), its URL is a closed loopback port, and no radio, jt9 or network is started.
#include "TestSettingsProfile.h"
#include "core/DxccColorProvider.h"
#include "gui/Ft8PocDialog.h"
#include "models/Ft8LotwUsers.h"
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

// WSJT-X's highlight type names -> our rule keys.
static QString ruleKey(const QString& type)
{
    static const QMap<QString, QString> m{
        {"CQ", "cq"}, {"MyCall", "myCall"}, {"Tx", "tx"}, {"DXCC", "dxcc"}, {"DXCCBand", "dxccBand"}, {"Grid", "grid"},
        {"GridBand", "gridBand"}, {"Call", "call"}, {"CallBand", "callBand"}, {"Continent", "continent"},
        {"ContinentBand", "continentBand"}, {"CQZone", "cqZone"}, {"CQZoneBand", "cqZoneBand"}, {"ITUZone", "ituZone"},
        {"ITUZoneBand", "ituZoneBand"}, {"LotW", "lotw"}};
    if (!m.contains(type)) die(2, "unknown highlight type " + type);
    return m.value(type);
}

int main(int argc, char** argv)
{
    if (argc < 2) die(2, "usage: ft8_highlight_driver <input.json>");
    TestSettingsProfile profile(QStringLiteral("ft8-highlight"));   // a private HOME and settings: the real ones are never read
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    QFile in(QString::fromLocal8Bit(argv[1]));
    if (!in.open(QIODevice::ReadOnly)) die(2, "cannot read input");
    const QJsonObject doc = QJsonDocument::fromJson(in.readAll()).object();

    // The LoTW list: the window reads its cache at start and downloads only when there is none or it is a week old.
    {
        QFile csv(doc.value("lotw").toString());
        if (!csv.open(QIODevice::ReadOnly)) die(2, "cannot read the LoTW csv");
        const QString cache = Ft8LotwUsers::cachePath();
        QDir().mkpath(QFileInfo(cache).absolutePath());
        QFile::remove(cache);
        if (!QFile::copy(doc.value("lotw").toString(), cache)) die(2, "cannot place the LoTW cache");
    }

    QTemporaryDir dir;
    RadioModel radio;
    DxccColorProvider dxcc;
    if (!dxcc.loadCtyDat(doc.value("ctyFile").toString())) die(2, "cty.dat did not load");
    {
        bool done = false;
        QObject::connect(&dxcc, &DxccColorProvider::importFinished, [&](int, int) { done = true; });
        dxcc.importAdifFile(doc.value("adif").toString());
        QElapsedTimer t;
        t.start();
        while (!done && t.elapsed() < 10000) settle(20);
        if (!done) die(3, "the ADIF log did not import");
    }
    out({{"qsos", dxcc.qsoCount()}, {"entities", dxcc.entityCount()}});

    const QJsonValue rules = doc.value("rules");
    for (const QJsonValue& cv : doc.value("cases").toArray()) {
        const QJsonObject c = cv.toObject();
        const QJsonObject sw = c.value("switches").toObject();
        Ft8PocConfig cfg;
        cfg.station.myCall = c.contains("myCall") ? c.value("myCall").toString() : doc.value("myCall").toString();
        cfg.station.myGrid = doc.value("myGrid").toString();
        cfg.saving.allTxtDir = dir.filePath(QStringLiteral("txt"));
        cfg.saving.wav = Ft8PocConfig::Saving::Wav::None;
        cfg.saving.removeOld = false;
        cfg.highlight.lotwUrl = QStringLiteral("http://127.0.0.1:9/never");   // closed port: a refresh could reach nothing
        cfg.highlight.byMode = sw.value("byMode").toBool();
        cfg.highlight.onlyFields = sw.value("onlyFields").toBool();
        cfg.highlight.also73 = sw.value("highlight73").toBool(true);
        cfg.highlight.includeWae = sw.value("includeWae").toBool();
        cfg.display.showDxcc = sw.value("dxcc").toBool(true);
        cfg.display.dxccAllMessages = sw.value("countryNames").toBool();
        cfg.display.principalPrefix = sw.value("ppfx").toBool();
        if (rules.isArray()) {
            // The rule list: the given rules in the given order, colour = the background (else the foreground), and
            // every other key of ours (the Filters menu's) off.
            QList<Ft8PocConfig::Highlight::Rule> list;
            QStringList used;
            for (const QJsonValue& rv : rules.toArray()) {
                const QJsonObject r = rv.toObject();
                Ft8PocConfig::Highlight::Rule rule;
                rule.key = ruleKey(r.value("type").toString());
                rule.enabled = r.value("enabled").toBool();
                rule.color = r.value("bg").isString() ? r.value("bg").toString() : r.value("fg").toString();
                list.append(rule);
                used.append(rule.key);
            }
            for (const Ft8PocConfig::Highlight::Rule& r : Ft8PocConfig::Highlight::scheme1())
                if (!used.contains(r.key)) {
                    Ft8PocConfig::Highlight::Rule off = r;
                    off.enabled = false;
                    list.append(off);
                }
            cfg.highlight.rules = list;
        } else if (rules.toString() == QLatin1String("scheme2")) {
            cfg.highlight.rules = Ft8PocConfig::Highlight::scheme2();
        } else {
            cfg.highlight.rules = Ft8PocConfig::Highlight::scheme1();
        }
        cfg.normalize();

        Ft8Jt9PocModel model(radio);
        model.setConfig(cfg);
        SliceModel slice(0);                                   // a slice at the band's FT8 frequency: the decodes' band
        slice.setFrequency(c.value("dialMhz").toDouble(14.074));
        model.setSlice(&slice);
        Ft8PocDialog dialog(&model, &dxcc);
        dialog.setMapBandWithoutSlice(c.value("band").toString());
        dialog.show();
        settle(200);
        QTableWidget* activity = nullptr;
        for (QTableWidget* t : dialog.findChildren<QTableWidget*>())
            if (t->accessibleName() == QLatin1String("FT8 Band activity")) activity = t;
        if (!activity) die(3, "Band activity not found");

        QStringList sent;
        for (const QJsonValue& lv : c.value("lines").toArray()) {
            const QString line = lv.toString();
            // jt9's line: "hhmmss snr dt hz ~  message" (message from column 24)
            Ft8Jt9PocModel::Injection inj;
            inj.snr = line.mid(6, 4).trimmed().toInt();
            inj.dt = line.mid(10, 5).trimmed().toDouble();
            inj.hz = line.mid(15, 5).trimmed().toInt();
            inj.message = line.mid(24).trimmed();
            QString why;
            if (!model.injectDecode(inj, &why)) die(3, "inject refused: " + why);
            sent.append(line);
        }
        settle(500);

        const QJsonArray snap = dialog.automationSnapshot(QStringLiteral("decodes"), 100000).value("decodes").toArray();
        // Band activity rows that carry a decode, in arrival order (separator rows have no message cell).
        QList<int> rowsOfDecodes;
        for (int r = 0; r < activity->rowCount(); ++r) {
            const QTableWidgetItem* it = activity->item(r, 4);
            if (it && !it->text().isEmpty()) rowsOfDecodes.append(r);
        }
        if (rowsOfDecodes.size() != sent.size() || snap.size() != sent.size())
            die(3, QString("rows %1, snapshot %2, injected %3").arg(rowsOfDecodes.size()).arg(snap.size()).arg(sent.size()));
        for (int i = 0; i < sent.size(); ++i) {
            const int r = rowsOfDecodes.at(i);
            QString text = activity->item(r, 4)->text();
            if (text.startsWith(QLatin1String("[SIM] "))) text = text.mid(6);
            const QVariant fg = activity->item(r, 4)->data(Qt::ForegroundRole);
            const QJsonObject s = snap.at(i).toObject();
            out({{"case", c.value("name").toString()}, {"i", i}, {"line", sent.at(i)}, {"text", text},
                 {"country", activity->item(r, 5) ? activity->item(r, 5)->text() : QString()},
                 {"fg", fg.isValid() ? (fg.metaType().id() == QMetaType::QBrush ? fg.value<QBrush>().color() : fg.value<QColor>()).name() : QString()},
                 {"bold", activity->item(r, 4)->font().bold()},
                 {"key", s.value("highlight").isString() ? s.value("highlight").toString() : QString()},
                 {"band", s.value("band").toString()}});
        }
    }
    return 0;
}

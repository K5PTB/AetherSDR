// FT8 PoC settings window (Ft8ConfigDialog): OK returns the edits, Cancel
// leaves the input, bad input blocks OK, unbuilt controls are disabled, and the
// radio only suggests an empty call and grid. No modal loop: the buttons are
// clicked programmatically.

#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "gui/CanonWindow.h"
#include "core/CtyDatParser.h"
#include "gui/Ft8ConfigDialog.h"
#include "ft8_fake_services.h"
#include "ft8_wsjtx_fixture.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8LogSecrets.h"

#include <QApplication>
#include <QCryptographicHash>
#include <QEvent>
#include <QTemporaryDir>
#include <QTreeWidgetItemIterator>
#include <QJsonDocument>
#include <QCheckBox>
#include <QStackedWidget>
#include <QDoubleSpinBox>
#include <QComboBox>
#include <QDir>
#include <QFile>
#include <QIcon>
#include <QImage>
#include <QLabel>
#include <QListWidget>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <algorithm>
#include <cstdio>
#include <utility>

using namespace AetherSDR;

namespace {

int g_failures = 0;

void check(bool ok, const char* name)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", name);
    g_failures += !ok;
}

template <class T>
T* find(QWidget& w, const char* name)
{
    return w.findChild<T*>(QLatin1String(name));
}

Ft8PocConfig configured()
{
    Ft8PocConfig c;
    c.station.myCall = QStringLiteral("K5PTB");
    c.station.myGrid = QStringLiteral("EM13");
    return c;
}

void okReturnsTheEdits()
{
    Ft8ConfigDialog d(configured(), QStringLiteral("W1AW"), QStringLiteral("FN31"));
    find<QLineEdit>(d, "ft8CfgMyCall")->setText(QStringLiteral("g0abc"));
    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("io91wm"));
    find<QCheckBox>(d, "ft8CfgAutoGrid")->setChecked(true);
    find<QRadioButton>(d, "ft8CfgDepthFast")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgEnableAp")->setChecked(true);
    find<QLineEdit>(d, "ft8CfgJt9Path")->setText(QStringLiteral("/opt/jt9"));
    find<QSpinBox>(d, "ft8CfgStartHz")->setValue(200);
    find<QSpinBox>(d, "ft8CfgEndHz")->setValue(2900);
    find<QPushButton>(d, "ft8CfgOk")->click();
    const Ft8PocConfig c = d.config();
    check(d.result() == QDialog::Accepted, "OK accepts");
    check(c.station.myCall == QLatin1String("G0ABC") && c.station.myGrid == QLatin1String("IO91WM"),
          "call and grid come back upper case");
    check(c.station.autoGrid && c.decoder.depth == 1 && c.decoder.enableAp
              && c.decoder.jt9Path == QLatin1String("/opt/jt9"),
          "AutoGrid, depth, AP and the jt9 path come back");
    check(c.waterfall.startHz == 200 && c.waterfall.endHz == 2900, "the frequency range comes back");
}

void rxOffsetAndClicksRoundTrip()
{
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* rx = find<QSpinBox>(d, "ft8CfgRxOffset");
        auto* off = find<QCheckBox>(d, "ft8CfgDisableClicks");
        check(rx && rx->isEnabled() && rx->value() == 1500, "Rx offset is enabled, WSJT-X's 1500");
        check(off && off->isEnabled() && !off->isChecked(), "Disable clicks is enabled and off");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == configured(), "the defaults round trip");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QSpinBox>(d, "ft8CfgRxOffset")->setValue(2210);
        find<QCheckBox>(d, "ft8CfgDisableClicks")->setChecked(true);
        check(!find<QCheckBox>(d, "ft8CfgLabelDoubleClick")->isChecked(), "the waterfall label double-click is off by default");
        {   // Paul (2026-12-11): it sits on the Waterfall page, with the Start/End range
            QWidget* box = find<QCheckBox>(d, "ft8CfgLabelDoubleClick");
            QWidget* startHz = find<QSpinBox>(d, "ft8CfgStartHz");
            QWidget* disable = find<QCheckBox>(d, "ft8CfgDisableClicks");
            const auto pageOf = [](QWidget* w) {
                while (w && w->parentWidget() && !qobject_cast<QStackedWidget*>(w->parentWidget())) w = w->parentWidget();
                return w;
            };
            check(pageOf(box) == pageOf(startHz) && pageOf(box) != pageOf(disable),
                  "the double-click option is on the Waterfall page (not the Decoder page)");
        }
        find<QCheckBox>(d, "ft8CfgLabelDoubleClick")->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().decoder.rxOffsetHz == 2210
                  && d.config().decoder.disableWaterfallClicks && d.config().decoder.labelDoubleClick,
              "the Rx offset, Disable clicks and the label double-click come back");
    }
    {   // The mode is the FT8/FT4 window's, not a control here: it passes through OK untouched.
        Ft8PocConfig in = configured();
        in.decoder.mode = QStringLiteral("FT4");
        Ft8ConfigDialog d(in, QString(), QString());
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().decoder.mode == QLatin1String("FT4"),
              "decoder.mode survives the settings window");
    }
    {   // The spin box follows the waterfall range.
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QSpinBox>(d, "ft8CfgStartHz")->setValue(1700);
        auto* rx = find<QSpinBox>(d, "ft8CfgRxOffset");
        check(rx->minimum() == 1700 && rx->value() == 1700, "a higher Start pulls the Rx offset up");
    }
}

void decodeListsAndDisplayRoundTrip()
{
    {   // WSJT-X's defaults are shown, and come back unchanged.
        Ft8ConfigDialog d(configured(), QString(), QString());
        const char* on[] = {"ft8CfgShowDxcc", "ft8CfgInsertBlank", "ft8CfgDetailedBlank", "ft8CfgAlternateErase"};
        const char* off[] = {"ft8CfgFromTop", "ft8CfgPrincipalPrefix", "ft8CfgDxccAll", "ft8CfgMiles",
                             "ft8CfgShowDistance", "ft8CfgShowAzimuth", "ft8CfgEraseOnBand",
                             "ft8CfgReduceFalse", "ft8CfgHideAp"};
        bool defaultsOk = true, enabledOk = true;
        for (const char* n : on) {
            auto* c = find<QCheckBox>(d, n);
            defaultsOk &= c && c->isChecked();
            enabledOk &= c && c->isEnabled();
        }
        for (const char* n : off) {
            auto* c = find<QCheckBox>(d, n);
            defaultsOk &= c && !c->isChecked();
            enabledOk &= c && c->isEnabled();
        }
        check(defaultsOk, "the Decode Lists and Display defaults are WSJT-X's");
        check(enabledOk, "the Decode Lists and Display controls are enabled");
        check(find<QPushButton>(d, "ft8CfgFontButton")->isEnabled(), "the font button is enabled");
        auto* align = find<QCheckBox>(d, "ft8CfgAlign");
        check(align->isChecked() && !align->isEnabled()
                  && align->toolTip() == QLatin1String("Always: AetherSDR shows these in columns"),
              "Align is shown checked and disabled with its own tooltip");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config() == configured(), "untouched defaults round trip");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        for (const char* n : {"ft8CfgFromTop", "ft8CfgPrincipalPrefix", "ft8CfgDxccAll", "ft8CfgMiles",
                              "ft8CfgShowDistance", "ft8CfgShowAzimuth", "ft8CfgEraseOnBand", "ft8CfgReduceFalse",
                              "ft8CfgHideAp"})
            find<QCheckBox>(d, n)->setChecked(true);
        for (const char* n : {"ft8CfgInsertBlank", "ft8CfgDetailedBlank", "ft8CfgAlternateErase"})
            find<QCheckBox>(d, n)->setChecked(false);
        find<QCheckBox>(d, "ft8CfgShowDxcc")->setChecked(false);
        check(!find<QCheckBox>(d, "ft8CfgPrincipalPrefix")->isEnabled()
                  && !find<QCheckBox>(d, "ft8CfgDxccAll")->isEnabled(),
              "the prefix and all-messages options follow Show DXCC");
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig c = d.config();
        check(d.result() == QDialog::Accepted, "OK accepts the display edits");
        check(c.display.decodesFromTop && c.display.principalPrefix && c.display.dxccAllMessages
                  && c.display.miles && c.display.showDistance && c.display.showAzimuth
                  && c.display.eraseOnBandChange && c.decoder.reduceFalseDecodes && c.decoder.hideAp,
              "the checked display options come back");
        check(!c.display.insertBlank && !c.display.detailedBlank && !c.display.alternateErase && !c.display.showDxcc,
              "the unchecked display options come back");
    }
    {   // A stored font is kept through OK.
        Ft8PocConfig in = configured();
        in.display.fontFamily = QStringLiteral("Courier");
        in.display.fontPt = 12;
        Ft8ConfigDialog d(in, QString(), QString());
        check(find<QLabel>(d, "ft8CfgFontLabel")->text().contains(QLatin1String("Courier")),
              "the font label names the stored font");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().display.fontFamily == QLatin1String("Courier") && d.config().display.fontPt == 12,
              "the font comes back through OK");
    }
    {   // Cancel discards display edits.
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QCheckBox>(d, "ft8CfgMiles")->setChecked(true);
        find<QPushButton>(d, "ft8CfgCancel")->click();
        check(!d.config().display.miles, "Cancel discards a display edit");
    }
}

void frequenciesAndRegionRoundTrip()
{
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* region = find<QComboBox>(d, "ft8CfgRegion");
        auto* table = find<QTableWidget>(d, "ft8CfgFreqTable");
        auto* monitor = find<QCheckBox>(d, "ft8CfgMonitorLast");
        check(region && region->isEnabled() && region->currentIndex() == 0 && region->count() == 4,
              "IARU Region is enabled, All by default");
        check(table && table->isEnabled() && table->rowCount() == 168, "the Frequencies table holds WSJT-X's 168 rows");
        int visible = 0;
        for (int r = 0; r < table->rowCount(); ++r) visible += !table->isRowHidden(r);
        check(visible == 25, "filtered to FT8 by default: 25 rows");
        check(monitor && monitor->isEnabled() && !monitor->isChecked(), "Monitor returns to last used frequency is wired, off");
        check(find<QTableWidget>(d, "ft8CfgStationTable")->isEnabled(), "Station Information is enabled");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == configured(), "the untouched defaults round trip, list included");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QComboBox>(d, "ft8CfgRegion")->setCurrentIndex(2);
        find<QCheckBox>(d, "ft8CfgMonitorLast")->setChecked(true);
        auto* table = find<QTableWidget>(d, "ft8CfgFreqTable");
        find<QPushButton>(d, "ft8CfgFreqAdd")->click();
        const int row = table->rowCount() - 1;
        table->item(row, 1)->setText(QStringLiteral("14.080500"));
        table->item(row, 3)->setText(QStringLiteral("local net"));
        table->item(row, 7)->setCheckState(Qt::Checked);
        find<QPushButton>(d, "ft8CfgStationAdd")->click();
        auto* st = find<QTableWidget>(d, "ft8CfgStationTable");
        st->item(0, 1)->setText(QStringLiteral("-116.000000"));
        st->item(0, 2)->setText(QStringLiteral("Vertical"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig c = d.config();
        check(d.result() == QDialog::Accepted && c.station.iaruRegion == 2 && c.transmit.monitorLastUsed,
              "the region and Monitor returns come back");
        check(c.frequencies.list.size() == 169 && c.frequencies.list.last().hz == 14080500
                  && c.frequencies.list.last().mode == QLatin1String("FT8") && c.frequencies.list.last().preferred
                  && c.frequencies.list.last().description == QLatin1String("local net"),
              "an added row comes back with its fields");
        check(c.frequencies.stations.size() == 1 && c.frequencies.stations[0].band == QLatin1String("20m")
                  && c.frequencies.stations[0].offsetHz == -116000000
                  && c.frequencies.stations[0].antenna == QLatin1String("Vertical"),
              "a Station Information row comes back (offset in Hz)");
    }
    {
        Ft8PocConfig edited = configured();
        edited.frequencies.list.removeFirst();
        Ft8ConfigDialog d(edited, QString(), QString());
        check(find<QTableWidget>(d, "ft8CfgFreqTable")->rowCount() == 167, "an edited list is shown as stored");
        find<QPushButton>(d, "ft8CfgFreqReset")->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().frequencies.list == Ft8FrequencyList::defaults(), "Reset to WSJT-X defaults restores the list");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* table = find<QTableWidget>(d, "ft8CfgFreqTable");
        find<QPushButton>(d, "ft8CfgFreqAdd")->click();   // an empty frequency
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgFreqError")->text().isEmpty(),
              "a row without a frequency blocks OK with a reason");
        table->item(table->rowCount() - 1, 1)->setText(QStringLiteral("14.0805"));
        table->item(table->rowCount() - 1, 5)->setText(QStringLiteral("not a date"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted, "a bad date blocks OK");
    }
}

void territoryGuide()
{
    Ft8ConfigDialog d(configured(), QString(), QString());
    auto* count = find<QLabel>(d, "ft8CfgHint");
    Q_UNUSED(count);
    auto* t1 = find<QLineEdit>(d, "ft8CfgTerritory1");
    check(t1 != nullptr, "Territory 1 field exists");
    // With no country list loaded the preview says so; with an empty text it says nothing matches.
    const QList<QLabel*> labels = d.findChildren<QLabel*>(QStringLiteral("ft8CfgHint"));
    bool emptyNote = false;
    for (QLabel* l : labels) emptyNote |= l->text() == QLatin1String("empty: matches nothing");
    check(emptyNote, "an empty territory is marked as matching nothing");
    t1->setText(QStringLiteral("Germany"));
    bool noList = false;
    for (QLabel* l : d.findChildren<QLabel*>(QStringLiteral("ft8CfgHint"))) noList |= l->text() == QLatin1String("no country list loaded");
    check(noList, "without cty.dat the preview says there is no country list");
    check(find<QPushButton>(d, "ft8CfgCountryNames") && find<QPushButton>(d, "ft8CfgCountryNames")->isEnabled(),
          "the Country names button is there");
}

void territoryCountsAndPicker()
{
    const QString path = QDir(QDir::tempPath()).filePath(QStringLiteral("ft8_cfg_test_cty.dat"));
    {
        QFile f(path);
        f.open(QIODevice::WriteOnly);
        f.write("United States:           05:  08:  NA:   37.53:    91.67:     5.0:  K:\n    K,W,N;\n"
                "Fed. Rep. of Germany:    14:  28:  EU:   51.00:   -10.00:    -1.0:  DL:\n    DL,DA;\n"
                "Cook Islands:            32:  62:  OC:  -21.00:   160.00:    10.0:  E5:\n    E5;\n"
                "Easter Island:           12:  14:  SA:  -27.00:   109.00:     6.0:  CE0Y:\n    CE0Y;\n");
    }
    CtyDatParser cty;
    check(cty.loadFromFile(path), "fixture cty.dat loads");
    Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, &cty);
    auto* t1 = find<QLineEdit>(d, "ft8CfgTerritory1");
    auto labelWith = [&](const QString& text) {
        for (QLabel* l : d.findChildren<QLabel*>(QStringLiteral("ft8CfgHint")))
            if (l->text() == text) return true;
        return false;
    };
    t1->setText(QStringLiteral("Is."));
    check(labelWith(QStringLiteral("matches 2 entities")), "\"Is.\" matches the two island entities");
    t1->setText(QStringLiteral("Germany"));
    check(labelWith(QStringLiteral("matches 1 entity")), "\"Germany\" matches one entity");
    t1->setText(QStringLiteral("Narnia"));
    check(labelWith(QStringLiteral("matches no entity")), "a misspelt territory matches no entity");

    find<QPushButton>(d, "ft8CfgCountryNames")->click();
    auto* picker = d.findChild<CanonWindow*>(QStringLiteral("Ft8CountryNamesDialog"));
    check(picker != nullptr, "Country names opens its window");
    if (!picker) return;
    auto* table = picker->findChild<QTableWidget*>(QStringLiteral("ft8CfgCountryTable"));
    check(table && table->rowCount() == 4 && table->item(0, 0)->text() == QLatin1String("Cook Is.")
              && table->item(0, 1)->text() == QLatin1String("E5") && table->item(0, 2)->text() == QLatin1String("OC"),
          "the list shows abbreviated names with prefix and continent, sorted");
    auto* abbrev = picker->findChild<QTableWidget*>(QStringLiteral("ft8CfgAbbrevTable"));
    check(abbrev && abbrev->rowCount() == 19, "the abbreviation table is listed");
    auto* use2 = picker->findChild<QPushButton*>(QStringLiteral("ft8CfgCountryUse2"));
    check(use2 && !use2->isEnabled(), "Use for Territory N waits for a selection");
    picker->findChild<QLineEdit*>(QStringLiteral("ft8CfgCountrySearch"))->setText(QStringLiteral("germ"));
    int shown = 0;
    for (int r = 0; r < table->rowCount(); ++r) shown += !table->isRowHidden(r);
    check(shown == 1, "the search box filters the list");
    for (int r = 0; r < table->rowCount(); ++r)
        if (!table->isRowHidden(r)) table->selectRow(r);
    check(use2->isEnabled(), "selecting a name enables the Use buttons");
    use2->click();
    check(find<QLineEdit>(d, "ft8CfgTerritory2")->text() == QLatin1String("Germany"),
          "Use for Territory 2 fills that field with the matched name");
    picker->close();
    QFile::remove(path);
}

void cancelKeepsTheInput()
{
    const Ft8PocConfig in = configured();
    Ft8ConfigDialog d(in, QString(), QString());
    find<QLineEdit>(d, "ft8CfgMyCall")->setText(QStringLiteral("G0ABC"));
    find<QSpinBox>(d, "ft8CfgStartHz")->setValue(500);
    find<QPushButton>(d, "ft8CfgCancel")->click();
    check(d.result() == QDialog::Rejected, "Cancel rejects");
    check(d.config() == in, "Cancel leaves config() equal to the input");
}

void badInputBlocksOk()
{
    Ft8ConfigDialog d(configured(), QString(), QString());
    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("ZZ99"));
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.result() != QDialog::Accepted, "a bad grid blocks OK");
    check(!find<QLabel>(d, "ft8CfgGridError")->text().isEmpty(), "the grid error is shown");
    check(d.config() == configured(), "a blocked OK changes nothing");

    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("EM1"));
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.result() != QDialog::Accepted, "a 3-character grid blocks OK");

    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("EM13"));
    find<QLineEdit>(d, "ft8CfgMyCall")->setText(QStringLiteral("HELLO"));
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgCallError")->text().isEmpty(),
          "a call with no digit blocks OK");
    check(find<QLabel>(d, "ft8CfgGridError")->text().isEmpty(), "a fixed grid clears its error");

    find<QLineEdit>(d, "ft8CfgMyCall")->setText(QStringLiteral("<K1ABC>"));
    find<QSpinBox>(d, "ft8CfgStartHz")->setValue(2700);
    find<QSpinBox>(d, "ft8CfgEndHz")->setValue(3100);
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgRangeError")->text().isEmpty(),
          "End below Start + 500 blocks OK");

    find<QSpinBox>(d, "ft8CfgStartHz")->setValue(2000);
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.result() == QDialog::Accepted, "a valid form is accepted (a <call> is read through bareCall)");
}

// The multithreaded decoder group (item 9): live, WSJT-X's defaults, sub-controls
// follow the checkbox, and OK returns the edits.
void multithreadRoundTrip()
{
    // The group needs a jt9 from WSJT-X 3.0.2: fixed answers for fake paths, not the real install.
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-302"), {3, 0, 2});
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-300"), {3, 0, 0});
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-unknown"), {});
    Ft8PocConfig cfg = configured();
    cfg.decoder.jt9Path = QStringLiteral("/fake/jt9-302");
    Ft8ConfigDialog d(cfg, QString(), QString());
    auto* on = find<QCheckBox>(d, "ft8CfgMtEnabled");
    check(on && on->isEnabled() && !on->isChecked(), "Use multithreaded FT8 decoder is live and off by default");
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("3.0.2")),
          "the detected WSJT-X version is shown next to the decoder path");
    check(!find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "its parameters are disabled while it is off");
    check(find<QComboBox>(d, "ft8CfgMtStart")->currentIndex() == 3 && find<QComboBox>(d, "ft8CfgMtCycles")->currentIndex() == 2,
          "WSJT-X's defaults: Normal start, 3 cycles");
    on->setChecked(true);
    check(find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "turning it on enables its parameters");
    find<QComboBox>(d, "ft8CfgMtStart")->setCurrentIndex(1);
    find<QComboBox>(d, "ft8CfgMtThreads")->setCurrentIndex(4);
    find<QComboBox>(d, "ft8CfgMtSensitivity")->setCurrentIndex(0);
    find<QCheckBox>(d, "ft8CfgMtHideDupes")->setChecked(false);

    // Version gate: a jt9 below 3.0.2, or of unknown version, disables the group but keeps the stored "on".
    auto* path = find<QLineEdit>(d, "ft8CfgJt9Path");
    path->setText(QStringLiteral("/fake/jt9-300"));
    check(!on->isEnabled() && !find<QComboBox>(d, "ft8CfgMtStart")->isEnabled()
              && on->toolTip() == QLatin1String("Needs WSJT-X 3.0.2 or later; this jt9 is 3.0.0")
              && find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("3.0.0")),
          "jt9 3.0.0: the multithreaded options are disabled, with the 3.0.0 tooltip");
    check(on->isChecked(), "jt9 3.0.0: the stored \"on\" stays checked");
    path->setText(QStringLiteral("/fake/jt9-unknown"));
    check(!on->isEnabled() && !find<QComboBox>(d, "ft8CfgMtCycles")->isEnabled(),
          "jt9 of unknown version: the multithreaded options are disabled");
    // RFC #8044 condition 1: a release outside 3.0.0-3.0.2, or an unknown one, is marked not supported; 3.0.0 is not.
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("not supported (use WSJT-X 3.0.0, 3.0.1 and 3.0.2)")),
          "jt9 of unknown version: the label says it is not supported, and which are");
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-330"), {3, 3, 0});
    path->setText(QStringLiteral("/fake/jt9-330"));
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().startsWith(QLatin1String("WSJT-X 3.3.0: not supported")),
          "jt9 3.3.0: not supported");
    path->setText(QStringLiteral("/fake/jt9-300"));
    check(!find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("not supported")), "jt9 3.0.0: supported");
    path->setText(QStringLiteral("/fake/jt9-unknown"));
    path->setText(QStringLiteral("/fake/jt9-302"));
    check(on->isEnabled() && find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "back on a 3.0.2 jt9: enabled again");
    path->setText(QStringLiteral("/fake/jt9-300"));
    find<QPushButton>(d, "ft8CfgOk")->click();
    const auto& mt = d.config().decoder.multithread;
    check(mt.enabled && mt.decoderStart == 1 && mt.threads == 4 && mt.sensitivity == 1 && !mt.hideDupes && mt.cycles == 3,
          "OK on a gated jt9 still returns the multithreaded settings (stored, not applied)");
}

// CW ID after 73 / ID Interval: disabled for good (WSJT-X sends no CW ID in FT8 or FT4), values stored.
void cwIdControls()
{
    Ft8PocConfig cfg = configured();
    cfg.transmit.cwIdAfter73 = true;
    cfg.transmit.cwIdIntervalMin = 15;
    Ft8ConfigDialog d(cfg, QString(), QString());
    auto* after = find<QCheckBox>(d, "ft8CfgCwIdAfter73");
    auto* interval = find<QSpinBox>(d, "ft8CfgCwIdInterval");
    check(after && interval && !after->isEnabled() && !interval->isEnabled(), "CW ID after 73 and ID Interval are disabled");
    check(after->toolTip() == QLatin1String("WSJT-X sends no CW ID in FT8 or FT4 (mainwindow.cpp:7673): it would run into "
                                            "the next receive slot."),
          "the CW ID tooltip explains why");
    check(after->isChecked() && interval->value() == 15, "the stored CW ID values are shown");
    find<QPushButton>(d, "ft8CfgOk")->click();
    check(d.config().transmit.cwIdAfter73 && d.config().transmit.cwIdIntervalMin == 15, "OK keeps the stored CW ID values");
}

void notYetControlsAreDisabled()
{
    Ft8ConfigDialog d(configured(), QString(), QString());
    check(!find<QComboBox>(d, "ft8CfgConfiguration")->isEnabled(), "the Configuration combo is disabled");
    bool sawDisabledCombo = false, sawDisabledCheck = false;
    for (auto* c : d.findChildren<QComboBox*>())
        sawDisabledCombo |= !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet"));
    for (auto* c : d.findChildren<QCheckBox*>())
        sawDisabledCheck |= !c->isEnabled() && c->text() == QLatin1String("Highlight DX Call in message")
                                 && c->toolTip().contains(QLatin1String("Not yet"));
    check(sawDisabledCombo, "a sample combo (Message generation) is disabled with the not-yet tooltip");
    check(sawDisabledCheck, "a sample check box (Highlight DX Call in message) is disabled with the not-yet tooltip");
    check(find<QCheckBox>(d, "ft8CfgEnableAp")->isEnabled() && find<QLineEdit>(d, "ft8CfgMyCall")->isEnabled(),
          "the wired controls are enabled");
    // Item 14 built the last unbuilt page: it is listed without "(not yet)", and its Q65 Pileup and OTP controls stay
    // disabled with the not-yet tooltip. Item 15 made Fox and Hound live; SuperFox is disabled with its own tooltip.
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Special Operating Activity (not yet)"),
                                                              Qt::MatchRecursive).isEmpty()
              && !d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Special Operating Activity"),
                                                                     Qt::MatchRecursive).isEmpty(),
          "the Special Operating Activity page is built: listed without \"(not yet)\"");
    for (const char* n : {"ft8CfgActQ65"}) {
        auto* r = find<QRadioButton>(d, n);
        check(r && !r->isEnabled() && r->toolTip().contains(QLatin1String("Not yet")), n);
    }
    for (const char* n : {"ft8CfgActFox", "ft8CfgActHound"}) {
        auto* r = find<QRadioButton>(d, n);
        check(r && r->isEnabled(), n);
    }
    {
        auto* sf = find<QCheckBox>(d, "ft8CfgSuperFox");
        check(sf && !sf->isEnabled() && sf->toolTip() == QLatin1String("SuperFox is not supported; use WSJT-X for SuperFox"),
              "SuperFox is disabled with its tooltip");
    }
    bool otpDisabled = false, nccDisabled = false;
    for (auto* c : d.findChildren<QCheckBox*>()) {
        otpDisabled |= c->text() == QLatin1String("OTP") && !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet"));
        nccDisabled |= c->text() == QLatin1String("NCCC Sprint") && !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet"));
    }
    check(otpDisabled && nccDisabled, "OTP and NCCC Sprint stay disabled (not yet)");
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Filters (not yet)"),
                                                              Qt::MatchRecursive).isEmpty()
              && !d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Filters"),
                                                                     Qt::MatchRecursive).isEmpty(),
          "the Filters page is built: listed without \"(not yet)\"");
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Decode Lists (not yet)"),
                                                              Qt::MatchRecursive).isEmpty(),
          "the Decode Lists page is no longer marked not yet");
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Colors (not yet)"),
                                                              Qt::MatchRecursive).isEmpty()
              && !d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Colors"),
                                                                     Qt::MatchRecursive).isEmpty(),
          "the Colors page is built: listed without \"(not yet)\"");
    for (const char* page : {"Frequencies", "Transmit", "Tx Macros"})
        check(d.findChildren<QTreeWidget*>().value(0)->findItems(QString::fromLatin1(page) + QStringLiteral(" (not yet)"),
                                                                  Qt::MatchRecursive).isEmpty()
                  && !d.findChildren<QTreeWidget*>().value(0)->findItems(QString::fromLatin1(page),
                                                                         Qt::MatchRecursive).isEmpty(),
              page);
    int disabledOnDecodeLists = 0;
    for (const char* t : {"Highlight DX Call in message",
                          "Highlight DX Grid in message", "Show U.S. States in messages with grid",
                          "Map Grid locator to U.S. State"})
        for (auto* c : d.findChildren<QCheckBox*>())
            if (c->text() == QLatin1String(t) && !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet")))
                ++disabledOnDecodeLists;
    check(disabledOnDecodeLists == 4, "the highlight and state options stay disabled with the not-yet tooltip");
    {
        auto* tx = find<QCheckBox>(d, "ft8CfgTxToRxPane");
        check(tx && tx->isEnabled() && tx->isChecked(), "Tx messages to Rx frequency window is a live option, on by default (WSJT-X Tx2QSO)");
    }
}

// Item 12e: the Transmit page's live controls at WSJT-X's stored defaults, the four sequencing boxes, the
// Tx delay and the Tx Macros page.
void transmitPageRoundTrip()
{
    auto cb = [](Ft8ConfigDialog& d, const char* name) { return find<QCheckBox>(d, name); };
    {   // the defaults, from Configuration.cpp:2486-2685, and a clean round trip
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(find<QSpinBox>(d, "ft8CfgTxWatchdog")->value() == 6 && find<QSpinBox>(d, "ft8CfgTxWatchdog")->isEnabled(),
              "Tx watchdog is live at 6 minutes");
        check(cb(d, "ft8CfgTuneWatchdog")->isChecked() && find<QSpinBox>(d, "ft8CfgTuneWatchdogS")->value() == 90,
              "Tune watchdog is on at 90 s");
        check(cb(d, "ft8CfgDisableAfter73")->isChecked() && cb(d, "ft8CfgQuickCall")->isChecked()
                  && !cb(d, "ft8CfgForceCall1st")->isChecked(),
              "73 disable on, quick call on, forced Call 1st OFF (the not-yet table said on)");
        check(cb(d, "ft8CfgProgressRed")->isChecked(), "the progress bar is red by default (Configuration.cpp:2506)");
        check(!d.findChild<QWidget*>(QStringLiteral("ft8CfgMonitorOff")), "there is no Monitor off at startup box any more");
        check(!cb(d, "ft8CfgSingleDecode")->isChecked()
                  && !cb(d, "ft8CfgAltBindings")->isChecked() && !cb(d, "ft8CfgAllowTxQsy")->isChecked(),
              "Single decode, alternate bindings and Tx QSY are off");
        check(find<QDoubleSpinBox>(d, "ft8CfgTxDelay")->value() == 0.2, "Tx delay 0.2 s");
        check(!cb(d, "ft8CfgPwrTxMemory")->isChecked() && !cb(d, "ft8CfgPwrTuneMemory")->isChecked(),
              "Remember power settings by band: both off by default (Configuration.cpp:2678-2679)");
        bool allLive = true;
        for (const char* n : {"ft8CfgTxWatchdog", "ft8CfgTuneWatchdog", "ft8CfgDisableAfter73", "ft8CfgQuickCall",
                              "ft8CfgForceCall1st", "ft8CfgAllowTxQsy", "ft8CfgMonitorLast",
                              "ft8CfgRxToTx", "ft8CfgClearDxCall", "ft8CfgClearDxGrid", "ft8CfgSingleDecode",
                              "ft8CfgProgressRed", "ft8CfgAltBindings", "ft8CfgSeqAuto", "ft8CfgSeqRespond",
                              "ft8CfgSeqHold", "ft8CfgSeqTxFirst", "ft8CfgTxDelay", "ft8CfgPwrTxMemory",
                              "ft8CfgPwrTuneMemory", "ft8CfgWaitFeatures"})
            allLive = allLive && d.findChild<QWidget*>(QLatin1String(n)) && d.findChild<QWidget*>(QLatin1String(n))->isEnabled();
        check(allLive, "every wired control on the page is enabled");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config() == configured(), "the Transmit defaults round trip");
    }
    {   // an edit of each comes back
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QSpinBox>(d, "ft8CfgTxWatchdog")->setValue(0);
        cb(d, "ft8CfgTuneWatchdog")->setChecked(false);
        find<QSpinBox>(d, "ft8CfgTuneWatchdogS")->setValue(30);
        for (const char* n : {"ft8CfgForceCall1st", "ft8CfgAllowTxQsy", "ft8CfgRxToTx",
                              "ft8CfgClearDxCall", "ft8CfgClearDxGrid", "ft8CfgSingleDecode", "ft8CfgAltBindings",
                              "ft8CfgSeqAuto", "ft8CfgSeqHold", "ft8CfgSeqTxFirst",
                              "ft8CfgPwrTxMemory", "ft8CfgPwrTuneMemory"})
            cb(d, n)->setChecked(true);
        cb(d, "ft8CfgWaitFeatures")->setChecked(false);
        find<QComboBox>(d, "ft8CfgSeqRespond")->setCurrentIndex(3);
        for (const char* n : {"ft8CfgDisableAfter73", "ft8CfgQuickCall", "ft8CfgProgressRed"}) cb(d, n)->setChecked(false);
        find<QDoubleSpinBox>(d, "ft8CfgTxDelay")->setValue(0.4);
        {
            QComboBox* enc = find<QComboBox>(d, "ft8CfgEncoder");
            check(enc && enc->isEnabled() && enc->currentData().toString() == "ft8code" && enc->count() == 3
                      && !enc->toolTip().isEmpty(),
                  "the encoder combo is live, three entries, ft8code by default, with a tooltip");
            enc->setCurrentIndex(enc->findData("both"));
        }
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::Transmit& t = d.config().transmit;
        check(d.result() == QDialog::Accepted && t.watchdogMinutes == 0 && !t.tuneWatchdog && t.tuneWatchdogS == 30
                  && t.forceCall1st && t.allowTxQsy && t.rxToTxAfterQso && t.clearDxCall && t.clearDxGrid
                  && t.singleDecode && t.alternateBindings && t.autoSeq && t.respondCq == 3 && !t.waitFeatures && t.holdTxFreq && t.txFirst
                  && !t.disableTxAfter73 && !t.quickCall && !t.progressRed && t.txDelayS == 0.4
                  && t.pwrBandTxMemory && t.pwrBandTuneMemory && t.encoder == "both",
              "every edited Transmit control comes back");
    }
    {   // the window's own boxes are the same setting: what the config holds is what the page shows
        Ft8PocConfig in = configured();
        in.transmit.autoSeq = true;
        in.transmit.txFirst = true;
        in.transmit.txOffsetHz = 2000;
        in.transmit.sendRR73 = true;
        Ft8ConfigDialog d(in, QString(), QString());
        check(cb(d, "ft8CfgSeqAuto")->isChecked() && cb(d, "ft8CfgSeqTxFirst")->isChecked() && !cb(d, "ft8CfgSeqHold")->isChecked(),
              "the Sequencing boxes show the window's state");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.txOffsetHz == 2000 && d.config().transmit.sendRR73,
              "the window's Tx offset and RR73 pass through OK untouched");
    }
    {   // Enable Wait features and the respond combo are live (item 12h)
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(cb(d, "ft8CfgWaitFeatures")->isChecked() && cb(d, "ft8CfgWaitFeatures")->isEnabled(),
              "Enable Wait features is live, on by default (Configuration.cpp:2633)");
        auto* respond = find<QComboBox>(d, "ft8CfgSeqRespond");
        check(respond->isEnabled() && respond->count() == 5 && respond->currentIndex() == 0
                  && respond->itemText(0) == QLatin1String("CQ: None") && respond->itemText(1) == QLatin1String("CQ: First")
                  && respond->itemText(2) == QLatin1String("CQ: Max Dist") && respond->itemText(3) == QLatin1String("CQ: Max dB")
                  && respond->itemText(4) == QLatin1String("CQ: Min dB"),
              "the respond combo has WSJT-X's five items, None first (mainwindow.cpp:1059-1063)");
        check(cb(d, "ft8CfgPwrTxMemory")->isEnabled() && cb(d, "ft8CfgPwrTuneMemory")->isEnabled(),
              "the power memory options are enabled");
    }
    {   // an earlier version's Call 1st reads as CQ: First
        Ft8PocConfig in = configured();
        in.transmit.respondCq = 1;
        Ft8ConfigDialog d(in, QString(), QString());
        check(find<QComboBox>(d, "ft8CfgSeqRespond")->currentIndex() == 1, "CQ: First shows");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.respondCq == 1, "and comes back");
    }
}

void txMacrosPage()
{
    const Ft8MacroEncoder stub = [](const QString&, const QString& text) {
        Ft8TxEncoding e;
        if (text.size() > 13) {
            e.ok = true;
            e.message = text.left(13);
            return e;
        }
        e.ok = true;
        e.message = text;
        return e;
    };
    {   // WSJT-X's one default macro; the page is live
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        check(list && list->isEnabled() && list->count() == 1 && list->item(0)->text() == QLatin1String("TNX 73 GL"),
              "the default macro is TNX 73 GL");
        d.setMacroEncoder(stub);
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.macros == QStringList{"TNX 73 GL"}, "the default round trips");
    }
    {   // add, edit, delete, move
        Ft8ConfigDialog d(configured(), QString(), QString());
        d.setMacroEncoder(stub);
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        find<QPushButton>(d, "ft8CfgMacroAdd")->click();
        list->currentItem()->setText(QStringLiteral("73 es gl"));
        find<QPushButton>(d, "ft8CfgMacroAdd")->click();
        list->currentItem()->setText(QStringLiteral("rrr"));
        check(list->count() == 3 && list->item(1)->text() == QLatin1String("73 ES GL"), "added macros are upper case");
        list->setCurrentRow(2);
        find<QPushButton>(d, "ft8CfgMacroUp")->click();
        check(list->item(1)->text() == QLatin1String("RRR") && list->currentRow() == 1, "move up");
        find<QPushButton>(d, "ft8CfgMacroDown")->click();
        find<QPushButton>(d, "ft8CfgMacroDown")->click();   // already last: stays
        check(list->item(2)->text() == QLatin1String("RRR"), "move down, and not past the end");
        list->setCurrentRow(0);
        find<QPushButton>(d, "ft8CfgMacroDelete")->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().transmit.macros == QStringList({"73 ES GL", "RRR"}),
              "delete, and the list comes back in order");
    }
    {   // a macro that would not go out as written is marked and kept; OK is not refused
        Ft8ConfigDialog d(configured(), QString(), QString());
        d.setMacroEncoder(stub);
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        find<QPushButton>(d, "ft8CfgMacroAdd")->click();
        list->currentItem()->setText(QStringLiteral("THANKS FOR THE QSO"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().transmit.macros.size() == 2
                  && d.config().transmit.macros[1] == QLatin1String("THANKS FOR THE QSO"),
              "an over-long macro is kept, not refused");
        const QList<Ft8MacroVerdict> v = d.macroVerdicts();
        check(v.size() == 2 && v[0].ok && !v[1].ok && v[1].reason.contains(QLatin1String("THANKS FOR TH")),
              "OK encode-checked each macro: the long one would go out cut");
        check(list->item(1)->toolTip().contains(QLatin1String("Would not go out as written"))
                  && list->item(0)->toolTip().isEmpty(),
              "...and the long one is marked in the list, the good one is not");
    }
    {   // all deleted stays deleted
        Ft8ConfigDialog d(configured(), QString(), QString());
        d.setMacroEncoder(stub);
        find<QListWidget>(d, "ft8CfgMacros")->setCurrentRow(0);
        find<QPushButton>(d, "ft8CfgMacroDelete")->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.macros.isEmpty(), "a list emptied by the operator stays empty");
    }
}

void alertsPageRoundTrip()
{
    auto navOf = [](Ft8ConfigDialog& d) { return d.findChildren<QTreeWidget*>().value(0); };
    {   // WSJT-X's defaults: alerts off, every category off; the page is built.
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(navOf(d)->findItems(QStringLiteral("Alerts (not yet)"), Qt::MatchRecursive).isEmpty()
                  && !navOf(d)->findItems(QStringLiteral("Alerts"), Qt::MatchRecursive).isEmpty(),
              "the Alerts page is built: listed without \"(not yet)\"");
        bool allOffAndEnabled = true;
        for (const QString& key : Ft8PocConfig::Alerts::categoryKeys()) {
            auto* c = d.findChild<QCheckBox*>(QStringLiteral("ft8CfgAlert_") + key);
            allOffAndEnabled &= c && c->isEnabled() && !c->isChecked();
        }
        check(allOffAndEnabled, "every wired category is an enabled check box, off by default");
        auto* on = find<QCheckBox>(d, "ft8CfgAlertsEnabled");
        auto* test = find<QPushButton>(d, "ft8CfgAlertsTest");
        check(on && on->isEnabled() && !on->isChecked() && test && test->isEnabled()
                  && find<QLineEdit>(d, "ft8CfgAlertWanted")->isEnabled(),
              "Enable Audio Alerts (off), Test and the Wanted list are enabled");
        int notYet = 0;
        for (auto* c : d.findChildren<QCheckBox*>())
            if (!c->isEnabled() && (c->text() == QLatin1String("DX Call or DX Grid in message")
                                    || c->text() == QLatin1String("Message received")))
                ++notYet;
        bool voices = false;
        for (auto* c : d.findChildren<QComboBox*>())
            voices |= !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet")) && c->count() == 1
                      && c->itemText(0) == QLatin1String("Default");
        check(notYet == 2 && voices, "DX Call, Message received and Voices stay disabled (not yet)");
        find<QPushButton>(d, "ft8CfgOk")->click();   // Test is never clicked: no sound in tests
        check(d.config() == configured(), "the Alerts defaults round trip");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QCheckBox>(d, "ft8CfgAlertsEnabled")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgAlert_cq")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgAlert_myCall")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgAlert_dxccBand")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgAlertWanted")->setText(QStringLiteral(" k1abc, vp8;  em13,k1abc"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::Alerts& a = d.config().alerts;
        check(a.enabled && a.categories == QStringList({"myCall", "dxccBand", "cq"})
                  && a.wanted == QStringList({"K1ABC", "VP8;", "EM13"}),
              "OK returns the checked categories in priority order and the Wanted list upper-cased");
        Ft8ConfigDialog again(d.config(), QString(), QString());
        check(find<QCheckBox>(again, "ft8CfgAlertsEnabled")->isChecked() && find<QCheckBox>(again, "ft8CfgAlert_cq")->isChecked()
                  && find<QCheckBox>(again, "ft8CfgAlert_dxccBand")->isChecked()
                  && !find<QCheckBox>(again, "ft8CfgAlert_grid")->isChecked()
                  && find<QLineEdit>(again, "ft8CfgAlertWanted")->text() == QLatin1String("K1ABC, VP8;, EM13"),
              "the controls show the stored alerts");
    }
}

void savingPageRoundTrip()
{
    using Saving = Ft8PocConfig::Saving;
    auto navOf = [](Ft8ConfigDialog& d) { return d.findChildren<QTreeWidget*>().value(0); };
    {   // WSJT-X's defaults are shown, enabled, and come back unchanged.
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(navOf(d)->findItems(QStringLiteral("Saving (not yet)"), Qt::MatchRecursive).isEmpty()
                  && !navOf(d)->findItems(QStringLiteral("Saving"), Qt::MatchRecursive).isEmpty(),
              "the Saving page is built: listed without \"(not yet)\"");
        auto* none = find<QRadioButton>(d, "ft8CfgSaveNone");
        auto* split = find<QRadioButton>(d, "ft8CfgAllTxtNoSplit");
        check(none && none->isChecked() && none->isEnabled() && split && split->isChecked() && split->isEnabled()
                  && !find<QCheckBox>(d, "ft8CfgRemoveOld")->isChecked() && find<QCheckBox>(d, "ft8CfgRemoveOld")->isEnabled(),
              "Save None, don't split and no cleanup, all enabled");
        check(find<QLineEdit>(d, "ft8CfgSaveDir")->text().isEmpty() && !find<QLineEdit>(d, "ft8CfgSaveDir")->placeholderText().isEmpty()
                  && find<QPushButton>(d, "ft8CfgSaveDirSelect")->isEnabled() && find<QPushButton>(d, "ft8CfgSaveDirOpen")->isEnabled()
                  && find<QPushButton>(d, "ft8CfgAllTxtDirSelect")->isEnabled() && find<QPushButton>(d, "ft8CfgAllTxtDirOpen")->isEnabled(),
              "the directories show the default as a placeholder, with Select and Open folder");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == configured(), "the Saving defaults round trip");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QRadioButton>(d, "ft8CfgSaveDecoded")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgRemoveOld")->setChecked(true);
        find<QRadioButton>(d, "ft8CfgAllTxtYearly")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgSaveDir")->setText(QStringLiteral("/tmp/ft8-wav"));
        find<QLineEdit>(d, "ft8CfgAllTxtDir")->setText(QStringLiteral("/tmp/ft8-log"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Saving& s = d.config().saving;
        check(d.result() == QDialog::Accepted && s.wav == Saving::Wav::Decoded && s.removeOld
                  && s.allTxt == Saving::AllTxt::Yearly && s.saveDir == QLatin1String("/tmp/ft8-wav")
                  && s.allTxtDir == QLatin1String("/tmp/ft8-log"),
              "OK returns the Saving edits");
    }
    for (auto [save, split] : {std::pair{"ft8CfgSaveAll", "ft8CfgAllTxtMonthly"}, std::pair{"ft8CfgSaveNone", "ft8CfgAllTxtDisabled"}}) {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QRadioButton>(d, save)->setChecked(true);
        find<QRadioButton>(d, split)->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Saving& s = d.config().saving;
        check(QLatin1String(save) == QLatin1String("ft8CfgSaveAll") ? s.wav == Saving::Wav::All && s.allTxt == Saving::AllTxt::Monthly
                                                                    : s.wav == Saving::Wav::None && s.allTxt == Saving::AllTxt::Disabled,
              "the other Save and ALL.TXT choices come back");
    }
    {   // A directory that is a file blocks OK, with a reason.
        QTemporaryDir tmp;   // a file of our own: /etc/hosts does not exist on Windows
        QFile file(tmp.filePath(QStringLiteral("a-file")));
        const bool made = file.open(QIODevice::WriteOnly) && file.write("x") == 1;
        file.close();
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QLineEdit>(d, "ft8CfgSaveDir")->setText(file.fileName());
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(made && d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgSaveError")->text().isEmpty(),
              "a save directory that is a file blocks OK with a reason");
    }
    {   // A stored Saving section is shown as stored.
        Ft8PocConfig stored = configured();
        stored.saving.wav = Saving::Wav::All;
        stored.saving.allTxt = Saving::AllTxt::Disabled;
        stored.saving.removeOld = true;
        stored.saving.saveDir = QStringLiteral("/tmp/ft8-wav");
        Ft8ConfigDialog d(stored, QString(), QString());
        check(find<QRadioButton>(d, "ft8CfgSaveAll")->isChecked() && find<QRadioButton>(d, "ft8CfgAllTxtDisabled")->isChecked()
                  && find<QCheckBox>(d, "ft8CfgRemoveOld")->isChecked()
                  && find<QLineEdit>(d, "ft8CfgSaveDir")->text() == QLatin1String("/tmp/ft8-wav"),
              "a stored Saving section is shown as stored");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == stored, "and comes back unchanged");
    }
}

void colorsPageRoundTrip()
{
    // Two rules start with a colour of their own; "Default" restores only the selected one.
    Ft8PocConfig start = configured();
    start.highlight.rules[15].color = QStringLiteral("#123456");   // New DXCC
    start.highlight.rules[16].color = QStringLiteral("#654321");   // New DXCC on Band
    Ft8ConfigDialog d(start, QString(), QString());
    auto* table = find<QTableWidget>(d, "ft8CfgRules");
    check(table && table->rowCount() == 24, "the Colors page lists the 16 WSJT-X rules and the 8 Filters menu rules");
    check(table->item(8, 0)->text() == QLatin1String("My Call in message")
              && table->item(23, 0)->text() == QLatin1String("Transmitted message"),
          "WSJT-X's rules follow the Filters menu rules, in its Default 1 order");
    check(find<QCheckBox>(d, "ft8CfgHlByMode")->isEnabled() && find<QCheckBox>(d, "ft8CfgHl73")->isEnabled()
              && find<QPushButton>(d, "ft8CfgReset1")->isEnabled() && find<QLineEdit>(d, "ft8CfgLotwUrl")->isEnabled()
              && find<QSpinBox>(d, "ft8CfgLotwDays")->isEnabled() && table->isEnabled(),
          "the Colors controls are enabled");
    check(!find<QPushButton>(d, "ft8CfgRescan")->isEnabled() && !find<QPushButton>(d, "ft8CfgLotwFetch")->isEnabled(),
          "without the running application's log and LoTW list, Rescan and Fetch Now are disabled");
    check(find<QLineEdit>(d, "ft8CfgAdifPath")->isReadOnly(), "the ADIF path is read-only");
    check(find<QCheckBox>(d, "ft8CfgHl73")->isChecked() && !find<QCheckBox>(d, "ft8CfgHlByMode")->isChecked()
              && find<QSpinBox>(d, "ft8CfgLotwDays")->value() == 365,
          "the options show WSJT-X's defaults");

    // The swatch is the item's icon, so a selected row cannot cover it.
    const auto swatchAt = [&](int row) {
        const QImage img = table->item(row, 1)->data(Qt::DecorationRole).value<QIcon>().pixmap(40, 16).toImage();
        return img.pixelColor(img.width() / 2, img.height() / 2);
    };
    check(table->columnCount() == 2 && swatchAt(15) == QColor(0x12, 0x34, 0x56),
          "each rule row has one colour swatch (its icon)");
    table->selectRow(15);
    check(swatchAt(15) == QColor(0x12, 0x34, 0x56) && table->item(15, 1)->background().style() == Qt::NoBrush,
          "the swatch survives selecting its row");
    table->selectRow(0);
    check(find<QPushButton>(d, "ft8CfgRuleColor")->isEnabled() && find<QPushButton>(d, "ft8CfgRuleDefault")->isEnabled(),
          "the Color and Default buttons are enabled");

    // Disable the first rule, move the third up, restore a colour, set an option.
    table->item(8, 0)->setCheckState(Qt::Unchecked);
    table->selectRow(10);   // "New Continent on Band"
    find<QPushButton>(d, "ft8CfgRuleUp")->click();
    table->selectRow(15);   // "New DXCC"
    find<QPushButton>(d, "ft8CfgRuleDefault")->click();
    find<QCheckBox>(d, "ft8CfgHlByMode")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHlOnlyFields")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHl73")->setChecked(false);
    check(!find<QCheckBox>(d, "ft8CfgHlAllFrom")->isChecked(), "all-from-station is off by default");
    find<QCheckBox>(d, "ft8CfgHlAllFrom")->setChecked(true);
    find<QLineEdit>(d, "ft8CfgLotwUrl")->setText(QStringLiteral("http://example.invalid/lotw.csv"));
    find<QSpinBox>(d, "ft8CfgLotwDays")->setValue(30);
    find<QPushButton>(d, "ft8CfgOk")->click();
    const Ft8PocConfig::Highlight& h = d.config().highlight;
    check(!h.rules[8].enabled && h.rules[8].key == QLatin1String("myCall"), "OK returns a disabled rule");
    check(h.rules[9].key == QLatin1String("continentBand") && h.rules[10].key == QLatin1String("continent"),
          "OK returns the moved rule order");
    check(h.rules[15].key == QLatin1String("dxcc") && h.rules[15].color == QLatin1String("#ff00ff"),
          "OK returns the rule's Default 1 colour after Default");
    check(h.rules[16].key == QLatin1String("dxccBand") && h.rules[16].color == QLatin1String("#654321"),
          "Default leaves the other rules' colours alone");
    check(h.byMode && h.onlyFields && !h.also73 && h.allFromStation && h.lotwUrl == QLatin1String("http://example.invalid/lotw.csv")
              && h.lotwDays == 30,
          "OK returns the options, the LoTW URL and the age");

    // Reset to Default 2.
    Ft8ConfigDialog d2(configured(), QString(), QString());
    find<QPushButton>(d2, "ft8CfgReset2")->click();
    find<QPushButton>(d2, "ft8CfgOk")->click();
    check(d2.config().highlight.rules == Ft8PocConfig::Highlight::scheme2()
              && d2.config().highlight.rules[8].key == QLatin1String("lotw"),
          "Reset Highlighting to Default 2");
    Ft8ConfigDialog d3(d2.config(), QString(), QString());
    find<QPushButton>(d3, "ft8CfgReset1")->click();
    find<QPushButton>(d3, "ft8CfgOk")->click();
    check(d3.config().highlight.rules == Ft8PocConfig::Highlight::scheme1(), "Reset Highlighting to Default 1");
}

// Item 14: the Special Operating Activity page.
void contestPageRoundTrip()
{
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(find<QRadioButton>(d, "ft8CfgActNone")->isChecked(), "the default activity is None");
        for (const char* n : {"ft8CfgActNone", "ft8CfgActNaVhf", "ft8CfgActEuVhf", "ft8CfgActFieldDay", "ft8CfgActRtty",
                              "ft8CfgActWwDigi", "ft8CfgActArrlDigi"})
            check(find<QRadioButton>(d, n)->isEnabled(), n);
        check(!find<QLineEdit>(d, "ft8CfgFdExch")->isEnabled() && !find<QLineEdit>(d, "ft8CfgRttyExch")->isEnabled()
                  && !find<QCheckBox>(d, "ft8CfgContestIndividual")->isEnabled() && !find<QLineEdit>(d, "ft8CfgContestName")->isEnabled(),
              "with no activity the exchange and name boxes are off (check_visibility)");
        find<QRadioButton>(d, "ft8CfgActFieldDay")->setChecked(true);
        check(find<QLineEdit>(d, "ft8CfgFdExch")->isEnabled() && !find<QLineEdit>(d, "ft8CfgRttyExch")->isEnabled()
                  && find<QCheckBox>(d, "ft8CfgContestIndividual")->isEnabled(),
              "Field Day turns its exchange on");
        find<QRadioButton>(d, "ft8CfgActRtty")->setChecked(true);
        check(!find<QLineEdit>(d, "ft8CfgFdExch")->isEnabled() && find<QLineEdit>(d, "ft8CfgRttyExch")->isEnabled(),
              "FT Roundup turns its exchange on and Field Day's off");
        find<QCheckBox>(d, "ft8CfgContestIndividual")->setChecked(true);
        check(find<QLineEdit>(d, "ft8CfgContestName")->isEnabled(), "the contest name follows its check box");
        check(find<QLineEdit>(d, "ft8CfgContestName")->maxLength() == 4, "the contest name takes 4 characters");
        find<QRadioButton>(d, "ft8CfgActEuVhf")->setChecked(true);
        check(!find<QLabel>(d, "ft8CfgContestNote")->text().isEmpty(), "EU VHF with a 4-character grid says it needs 6");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QRadioButton>(d, "ft8CfgActFieldDay")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgFdExch")->setText(QStringLiteral("6a snj"));
        find<QCheckBox>(d, "ft8CfgContestIndividual")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgContestName")->setText(QStringLiteral("sprt"));
        find<QCheckBox>(d, "ft8CfgLogSpecOp")->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig c = d.config();
        check(d.result() == QDialog::Accepted && c.contest.enabled && c.contest.selected == 3
                  && c.contest.fieldDayExchange == QLatin1String("6A SNJ") && c.contest.individualContestName
                  && c.contest.contestName == QLatin1String("SPRT") && c.logging.specOpInComments,
              "Field Day, its exchange (upper case, spaced), the contest name and the comments option come back");
    }
    {
        // A valid exchange is needed only for the activity chosen (Configuration.cpp:3181-3200).
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QRadioButton>(d, "ft8CfgActFieldDay")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgFdExch")->setText(QStringLiteral("99Z"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgContestError")->text().isEmpty(),
              "an invalid Field Day exchange blocks OK and says why");
        find<QLineEdit>(d, "ft8CfgFdExch")->setText(QStringLiteral("6A SNJ"));
        find<QRadioButton>(d, "ft8CfgActRtty")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgRttyExch")->setText(QStringLiteral("ZZ"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted, "an invalid FT Roundup exchange blocks OK");
        find<QLineEdit>(d, "ft8CfgRttyExch")->setText(QStringLiteral("dx"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().contest.selected == 4 && d.config().contest.rttyExchange == QLatin1String("DX"),
              "a valid FT Roundup exchange is accepted");
    }
    {
        // Another activity's exchange is not checked: None with a bad Field Day exchange left in the box is fine.
        Ft8PocConfig in = configured();
        in.contest.enabled = true;
        in.contest.selected = 1;
        in.contest.fieldDayExchange = QStringLiteral("junk");
        Ft8ConfigDialog d(in, QString(), QString());
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().contest.selected == 1 && d.config().contest.enabled,
              "NA VHF keeps its place and does not check Field Day's exchange");
    }
    {
        // Fox is an activity of the tool now: shown and kept.
        Ft8PocConfig in = configured();
        in.contest.enabled = true;
        in.contest.selected = 6;
        Ft8ConfigDialog d(in, QString(), QString());
        check(find<QRadioButton>(d, "ft8CfgActFox")->isChecked(), "a stored Fox selection is shown");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().contest.enabled && d.config().contest.selected == 6, "...and kept through OK");
    }
    {
        // Hound is chosen like any other activity.
        Ft8PocConfig in = configured();
        Ft8ConfigDialog d(in, QString(), QString());
        find<QRadioButton>(d, "ft8CfgActHound")->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().contest.enabled && d.config().contest.selected == 7, "Hound is chosen and saved as id 7");
    }
}

void filtersPageRoundTrip()
{
    {   // WSJT-X's defaults are shown, enabled, and come back unchanged.
        Ft8ConfigDialog d(configured(), QString(), QString());
        bool off = true, enabled = true;
        for (const char* n : {"ft8CfgHideListOn", "ft8CfgShowOnlyOn", "ft8CfgAlwaysPassOn", "ft8CfgCallingOnly",
                              "ft8CfgTwoDays", "ft8CfgCqOnly", "ft8CfgHideWorkedBand", "ft8CfgHideWorkedToday",
                              "ft8CfgHideIgnored", "ft8CfgHideContinentEU", "ft8CfgHideContinentAN",
                              "ft8CfgHideTerritory1", "ft8CfgHideTerritory4", "ft8CfgHl_workedBand",
                              "ft8CfgHl_whitelist", "ft8CfgHl_territory3"}) {
            auto* c = find<QCheckBox>(d, n);
            off &= c && !c->isChecked();
            enabled &= c && c->isEnabled();
        }
        check(off, "the Filters defaults are WSJT-X's (everything off)");
        check(enabled, "the Filters controls are enabled");
        bool wired = true;
        for (const char* n : {"ft8CfgFiltersForWait", "ft8CfgIgnoreWorkedBand", "ft8CfgIgnoreWorkedToday", "ft8CfgIgnoreIgnored"}) {
            auto* c = find<QCheckBox>(d, n);
            wired &= c && c->isEnabled() && !c->isChecked();
        }
        check(wired, "\"Use filters for Wait and Pounce ...\" and the three Ignore items are live, off by default");
        bool stillNotYet = false;
        for (auto* c : d.findChildren<QCheckBox*>())
            stillNotYet |= !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet"))
                           && (c->text().contains(QLatin1String("Wait and Pounce")) || c->text().startsWith(QLatin1String("worked")));
        check(!stillNotYet, "no Wait or Ignore control is left not yet");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == configured(), "the Filters defaults round trip");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QCheckBox>(d, "ft8CfgHideListOn")->setChecked(true);
        find<QPushButton>(d, "ft8CfgHideListAdd")->click();
        find<QListWidget>(d, "ft8CfgHideList")->item(0)->setText(QStringLiteral("k1abc"));   // upper-cased on edit
        find<QPushButton>(d, "ft8CfgHideListAdd")->click();
        find<QListWidget>(d, "ft8CfgHideList")->item(1)->setText(QStringLiteral("test"));
        find<QPushButton>(d, "ft8CfgHideListDelete")->click();   // the new row is selected: "test" goes
        find<QCheckBox>(d, "ft8CfgShowOnlyOn")->setChecked(true);
        find<QPushButton>(d, "ft8CfgShowOnlyListAdd")->click();
        find<QListWidget>(d, "ft8CfgShowOnlyList")->item(0)->setText(QStringLiteral("DL"));
        find<QCheckBox>(d, "ft8CfgAlwaysPassOn")->setChecked(true);
        find<QPushButton>(d, "ft8CfgAlwaysPassListAdd")->click();
        find<QListWidget>(d, "ft8CfgAlwaysPassList")->item(0)->setText(QStringLiteral("VK"));
        find<QCheckBox>(d, "ft8CfgCallingOnly")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgTwoDays")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgTerritory1")->setText(QStringLiteral("Fr."));
        find<QLineEdit>(d, "ft8CfgTerritory4")->setText(QStringLiteral("U.S.A."));
        find<QCheckBox>(d, "ft8CfgHideTerritory1")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideTerritory4")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgCqOnly")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideWorkedBand")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideWorkedToday")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideIgnored")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideContinentEU")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgHideContinentAN")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgFiltersForWait")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgIgnoreWorkedBand")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgIgnoreWorkedToday")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgIgnoreIgnored")->setChecked(true);
        find<QPushButton>(d, "ft8CfgIgnoreListAdd")->click();
        find<QListWidget>(d, "ft8CfgIgnoreList")->item(0)->setText(QStringLiteral("w1aw"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::Filters& f = d.config().filters;
        check(d.result() == QDialog::Accepted && f.hideListOn && f.hideList == QStringList{QStringLiteral("K1ABC")},
              "OK returns the hide list (entries upper case, Delete works)");
        check(f.showOnlyOn && f.showOnly == QStringList{QStringLiteral("DL")} && f.alwaysPassOn
                  && f.alwaysPass == QStringList{QStringLiteral("VK")},
              "OK returns the show-only and always-pass lists");
        check(f.callingOnly && f.twoDays && f.cqOnly && f.hideWorkedBand && f.hideWorkedToday && f.hideIgnored,
              "OK returns the check boxes");
        check(f.territory[0] == QLatin1String("Fr.") && f.territory[3] == QLatin1String("U.S.A.")
                  && f.hideTerritory[0] && !f.hideTerritory[1] && f.hideTerritory[3],
              "OK returns the territories and their Hide boxes");
        check(f.hideContinents == QStringList({QStringLiteral("EU"), QStringLiteral("AN")}), "OK returns the continents");
        check(f.ignoreList == QStringList{QStringLiteral("W1AW")}, "OK returns the Ignore List");
        check(f.forWaitAndPounceOnly && f.ignoreWorkedBand && f.ignoreWorkedToday && f.ignoreIgnored,
              "OK returns \"Use filters for Wait and Pounce only\" and the three Ignore items");
    }
    {   // The highlight items are the Colors rules: one flag, two places.
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* table = find<QTableWidget>(d, "ft8CfgRules");
        find<QCheckBox>(d, "ft8CfgHl_ignored")->setChecked(true);
        check(table->item(2, 0)->text() == QLatin1String("Callsign on the Ignore List")
                  && table->item(2, 0)->checkState() == Qt::Checked,
              "ticking a Filters highlight item ticks its Colors rule");
        table->item(7, 0)->setCheckState(Qt::Checked);
        check(find<QCheckBox>(d, "ft8CfgHl_whitelist")->isChecked(), "ticking the Colors rule ticks the Filters item");
        find<QPushButton>(d, "ft8CfgOk")->click();
        const auto& rules = d.config().highlight.rules;
        check(rules[2].key == QLatin1String("ignored") && rules[2].enabled && rules[7].key == QLatin1String("whitelist")
                  && rules[7].enabled && !rules[1].enabled,
              "OK returns the highlight rules enabled");
    }
}

void prefillRules()
{
    {
        Ft8ConfigDialog d(Ft8PocConfig(), QStringLiteral("w1aw"), QStringLiteral("fn31pr"));
        check(find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("W1AW"), "an empty call takes the radio's");
        check(find<QLineEdit>(d, "ft8CfgMyGrid")->text() == QLatin1String("FN31PR"), "an empty grid takes the GPS grid");
        check(d.config() == Ft8PocConfig(), "the suggestions are not config() before OK");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().station.myCall == QLatin1String("W1AW") && d.config().station.myGrid == QLatin1String("FN31PR"),
              "OK saves the suggestions");
    }
    {
        Ft8ConfigDialog d(configured(), QStringLiteral("W1AW"), QStringLiteral("FN31"));
        check(find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("K5PTB")
                  && find<QLineEdit>(d, "ft8CfgMyGrid")->text() == QLatin1String("EM13"),
              "a set call and grid are never replaced by the radio's");
    }
}

void networkPageRoundTrip()
{
    auto navOf = [](Ft8ConfigDialog& d) { return d.findChildren<QTreeWidget*>().value(0); };
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(navOf(d)->findItems(QStringLiteral("Network Services (not yet)"), Qt::MatchRecursive).isEmpty()
                  && !navOf(d)->findItems(QStringLiteral("Network Services"), Qt::MatchRecursive).isEmpty(),
              "the Network Services page is built: listed without \"(not yet)\"");
        auto* server = find<QLineEdit>(d, "ft8CfgUdpServer");
        auto* port = find<QSpinBox>(d, "ft8CfgUdpPort");
        auto* accept = find<QCheckBox>(d, "ft8CfgUdpAccept");
        check(server && server->text() == QLatin1String("127.0.0.1") && port && port->value() == 2237
                  && find<QSpinBox>(d, "ft8CfgUdpTtl")->value() == 1 && accept && !accept->isChecked()
                  && server->isEnabled() && port->isEnabled() && accept->isEnabled(),
              "WSJT-X's defaults are shown, enabled");
        check(!find<QSpinBox>(d, "ft8CfgUdpTtl")->isEnabled() && !find<QListWidget>(d, "ft8CfgUdpInterfaces")->isEnabled(),
              "the hop count and interfaces follow a multicast address: off for 127.0.0.1");
        check(!find<QCheckBox>(d, "ft8CfgUdpNotify")->isEnabled() && !find<QCheckBox>(d, "ft8CfgUdpRestore")->isEnabled(),
              "the two window options need Accept UDP requests");
        auto* pskOn = find<QCheckBox>(d, "ft8CfgPskEnabled");
        auto* pskTcp = find<QCheckBox>(d, "ft8CfgPskTcp");
        check(pskOn && pskTcp && pskOn->isEnabled() && pskTcp->isEnabled() && !pskOn->isChecked() && !pskTcp->isChecked()
                  && !pskOn->toolTip().contains(QLatin1String("Not yet")),
              "PSK Reporter: both checkboxes work, off at WSJT-X's defaults");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().network == Ft8PocConfig::Network(), "OK without edits returns the defaults");
    }
    {   // The PSK Reporter checkboxes round trip, and the hidden host and port pass through untouched.
        Ft8PocConfig in = configured();
        in.pskReporter.host = QStringLiteral("127.0.0.1");
        in.pskReporter.port = 14739;
        Ft8ConfigDialog d(in, QString(), QString());
        find<QCheckBox>(d, "ft8CfgPskEnabled")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgPskTcp")->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::PskReporter p = d.config().pskReporter;
        check(d.result() == QDialog::Accepted && p.enabled && p.tcp && p.host == QLatin1String("127.0.0.1") && p.port == 14739,
              "PSK Reporter: the edits come back, the hidden host and port are kept");
    }
    {
        Ft8PocConfig in = configured();
        in.network.udpServer = QStringLiteral("224.0.0.1");
        in.network.udpInterfaces = {QStringLiteral("lo0"), QStringLiteral("no-such-if0")};
        Ft8ConfigDialog d(in, QString(), QString());
        check(find<QSpinBox>(d, "ft8CfgUdpTtl")->isEnabled() && find<QListWidget>(d, "ft8CfgUdpInterfaces")->isEnabled(),
              "a multicast address enables the interfaces and the hop count");
        auto* list = find<QListWidget>(d, "ft8CfgUdpInterfaces");
        bool keptMissing = false;
        for (int i = 0; i < list->count(); ++i)
            keptMissing |= list->item(i)->data(Qt::UserRole).toString() == QLatin1String("no-such-if0")
                           && list->item(i)->checkState() == Qt::Checked;
        check(keptMissing, "a chosen interface that is not up now stays listed and checked");
        find<QLineEdit>(d, "ft8CfgUdpServer")->setText(QStringLiteral(" 192.168.1.20 "));
        find<QSpinBox>(d, "ft8CfgUdpPort")->setValue(2238);
        find<QSpinBox>(d, "ft8CfgUdpTtl")->setValue(2);
        find<QCheckBox>(d, "ft8CfgUdpAccept")->setChecked(true);
        check(find<QCheckBox>(d, "ft8CfgUdpNotify")->isEnabled(), "Accept UDP requests enables the window options");
        find<QCheckBox>(d, "ft8CfgUdpNotify")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgUdpRestore")->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::Network n = d.config().network;
        check(d.result() == QDialog::Accepted && n.udpServer == QLatin1String("192.168.1.20") && n.udpPort == 2238
                  && n.udpTtl == 2 && n.acceptRequests && n.notify && n.restoreWindow
                  && n.udpInterfaces.contains(QLatin1String("no-such-if0")),
              "the edits come back, and the unavailable interface is kept");
    }
    {   // An interface that exists can be chosen and unchosen.
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* list = find<QListWidget>(d, "ft8CfgUdpInterfaces");
        if (list->count() > 0) {
            const QString name = list->item(0)->data(Qt::UserRole).toString();
            list->item(0)->setCheckState(Qt::Checked);
            find<QPushButton>(d, "ft8CfgOk")->click();
            check(d.config().network.udpInterfaces == QStringList({name}), "a checked interface comes back by name");
        } else {
            std::printf("[skip] no multicast-capable interface on this machine\n");
        }
    }
    for (const char* bad : {"255.255.255.255", "not a host!", "-bad"}) {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QLineEdit>(d, "ft8CfgUdpServer")->setText(QString::fromLatin1(bad));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgNetworkError")->text().isEmpty(),
              bad);
    }
    {   // An empty server is allowed: the UDP server is off.
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QLineEdit>(d, "ft8CfgUdpServer")->setText(QString());
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().network.udpServer.isEmpty(), "an empty server is allowed (off)");
    }
}

// Item 12f: the Logging page is live, its defaults are WSJT-X's stored ones, and the two secrets go to the
// keychain store and never into config().
void loggingPageRoundTrip()
{
    auto navOf = [](Ft8ConfigDialog& d) { return d.findChildren<QTreeWidget*>().value(0); };
    auto* store = new Ft8Fake::MemoryStore;
    store->values.insert(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey), QStringLiteral("old-key"));
    Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
    secrets.load();
    Ft8Fake::waitFor([&] { return secrets.isLoaded(); });
    {
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        check(navOf(d)->findItems(QStringLiteral("Logging (not yet)"), Qt::MatchRecursive).isEmpty()
                  && !navOf(d)->findItems(QStringLiteral("Logging"), Qt::MatchRecursive).isEmpty(),
              "the Logging page is built: listed without \"(not yet)\"");
        // Configuration.cpp:2608-2612: PromptToLog off, AutoLog on, ContestingOnly on, the rest off.
        check(!find<QCheckBox>(d, "ft8CfgLogPrompt")->isChecked() && find<QCheckBox>(d, "ft8CfgLogAuto")->isChecked()
                  && find<QCheckBox>(d, "ft8CfgLogContestingOnly")->isChecked() && !find<QCheckBox>(d, "ft8CfgLogRtty")->isChecked()
                  && !find<QCheckBox>(d, "ft8CfgLogDbComments")->isChecked() && !find<QCheckBox>(d, "ft8CfgLog4")->isChecked()
                  && !find<QCheckBox>(d, "ft8CfgLogZz00")->isChecked() && find<QLineEdit>(d, "ft8CfgLogOpCall")->text().isEmpty(),
              "the Logging defaults are WSJT-X's stored ones (the old placeholder had Prompt on)");
        check(find<QSpinBox>(d, "ft8CfgN1mmPort")->value() == 2333 && find<QLineEdit>(d, "ft8CfgN1mmServer")->text() == QLatin1String("127.0.0.1")
                  && !find<QCheckBox>(d, "ft8CfgN1mm")->isChecked() && find<QSpinBox>(d, "ft8CfgCloudlogStation")->value() == 1
                  && !find<QCheckBox>(d, "ft8CfgCloudlog")->isChecked() && !find<QCheckBox>(d, "ft8CfgEqsl")->isChecked(),
              "the secondary UDP server is 127.0.0.1:2333 off; Cloudlog station 1; the uploads are off");
        bool allLive = true;
        for (const char* n : {"ft8CfgLogPrompt", "ft8CfgLogAuto", "ft8CfgLogRtty", "ft8CfgLogDbComments", "ft8CfgLog4", "ft8CfgLogZz00",
                              "ft8CfgCloudlog", "ft8CfgEqsl", "ft8CfgN1mm"})
            allLive &= find<QCheckBox>(d, n)->isEnabled();
        for (const char* n : {"ft8CfgLogOpCall", "ft8CfgCloudlogUrl", "ft8CfgCloudlogKey", "ft8CfgEqslUser", "ft8CfgEqslPassword",
                              "ft8CfgEqslNick", "ft8CfgN1mmServer"})
            allLive &= find<QLineEdit>(d, n)->isEnabled();
        allLive &= find<QSpinBox>(d, "ft8CfgN1mmPort")->isEnabled() && find<QPushButton>(d, "ft8CfgCloudlogTest")->isEnabled();
        check(allLive, "every Logging control is enabled");
        check(find<QCheckBox>(d, "ft8CfgLogSpecOp")->isEnabled()
                  && find<QCheckBox>(d, "ft8CfgLogSpecOp")->text() == QLatin1String("Special operating activity to comments"),
              "'Special operating activity to comments' is live");
        check(find<QLineEdit>(d, "ft8CfgCloudlogKey")->text() == QLatin1String("old-key")
                  && find<QLineEdit>(d, "ft8CfgCloudlogKey")->echoMode() == QLineEdit::Password
                  && find<QLineEdit>(d, "ft8CfgEqslPassword")->echoMode() == QLineEdit::Password,
              "the API key shows what the keychain holds, and both secrets are masked");

        // on_prompt_to_log_check_box_clicked / on_cbAutoLog_clicked.
        find<QCheckBox>(d, "ft8CfgLogPrompt")->click();
        check(find<QCheckBox>(d, "ft8CfgLogPrompt")->isChecked() && !find<QCheckBox>(d, "ft8CfgLogAuto")->isChecked()
                  && !find<QCheckBox>(d, "ft8CfgLogContestingOnly")->isEnabled(),
              "Prompt me to log turns Log automatically off and greys Contesting only");
        find<QCheckBox>(d, "ft8CfgLogAuto")->click();
        check(find<QCheckBox>(d, "ft8CfgLogAuto")->isChecked() && !find<QCheckBox>(d, "ft8CfgLogPrompt")->isChecked()
                  && find<QCheckBox>(d, "ft8CfgLogContestingOnly")->isEnabled(),
              "Log automatically turns Prompt off and enables Contesting only");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().logging == Ft8PocConfig::Logging(),
              "OK without edits returns the defaults");
        check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("old-key")
                  && !store->operations.contains(QStringLiteral("write ") + QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)),
              "...and writes nothing to the keychain");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        find<QCheckBox>(d, "ft8CfgLogAuto")->click();   // off
        find<QCheckBox>(d, "ft8CfgLogPrompt")->click();   // on
        find<QLineEdit>(d, "ft8CfgLogOpCall")->setText(QStringLiteral("k5abc"));
        find<QCheckBox>(d, "ft8CfgLogRtty")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgLogDbComments")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgLog4")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgLogZz00")->setChecked(true);
        check(find<QCheckBox>(d, "ft8CfgAddToAppLog")->isChecked(), "Colors > Log: Add QSOs logged here to this ADIF log, on by default");
        find<QCheckBox>(d, "ft8CfgAddToAppLog")->setChecked(false);
        find<QCheckBox>(d, "ft8CfgCloudlog")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgCloudlogUrl")->setText(QStringLiteral(" https://log.example.org "));
        find<QLineEdit>(d, "ft8CfgCloudlogKey")->setText(QStringLiteral("SEKRET-KEY-123"));
        find<QSpinBox>(d, "ft8CfgCloudlogStation")->setValue(4);
        find<QCheckBox>(d, "ft8CfgEqsl")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgEqslUser")->setText(QStringLiteral("K5PTB"));
        find<QLineEdit>(d, "ft8CfgEqslPassword")->setText(QStringLiteral("pa$$w0rd-XYZ"));
        find<QLineEdit>(d, "ft8CfgEqslNick")->setText(QStringLiteral("Home"));
        find<QCheckBox>(d, "ft8CfgN1mm")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgN1mmServer")->setText(QStringLiteral("192.168.1.9"));
        find<QSpinBox>(d, "ft8CfgN1mmPort")->setValue(2334);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8PocConfig::Logging l = d.config().logging;
        check(d.result() == QDialog::Accepted && l.promptToLog && !l.autoLog && l.opCall == QLatin1String("K5ABC") && l.logAsRtty
                  && l.reportInComments && l.log4DigitGrids && l.zz00 && l.cloudlog && l.cloudlogUrl == QLatin1String("https://log.example.org")
                  && l.cloudlogStationId == 4 && l.eqsl && l.eqslUser == QLatin1String("K5PTB") && l.eqslNick == QLatin1String("Home")
                  && l.n1mm && l.n1mmServer == QLatin1String("192.168.1.9") && l.n1mmPort == 2334 && !l.addToAppLog,
              "every Logging edit comes back through OK");
        Ft8Fake::waitFor([&] { return store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("pa$$w0rd-XYZ"); });
        check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("SEKRET-KEY-123")
                  && store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("pa$$w0rd-XYZ"),
              "the two secrets went to the credential store");
        const QByteArray json = QJsonDocument(Ft8PocConfig::toDocument({}, d.config())).toJson(QJsonDocument::Compact);
        check(!json.contains("SEKRET-KEY-123") && !json.contains("pa$$w0rd-XYZ") && json.contains("log.example.org"),
              "...and neither is in the config's JSON");
    }
    {   // Cancel stores nothing.
        auto* store2 = new Ft8Fake::MemoryStore;
        Ft8LogSecrets s2{std::shared_ptr<IKiwiSdrCredentialStore>(store2)};
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &s2);
        find<QLineEdit>(d, "ft8CfgCloudlogKey")->setText(QStringLiteral("typed"));
        find<QPushButton>(d, "ft8CfgCancel")->click();
        Ft8Fake::settle(50);
        check(store2->operations.isEmpty() && s2.cloudlogApiKey().isEmpty(), "Cancel writes no secret");
    }
    {   // No keychain: the secret fields are off.
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(!find<QLineEdit>(d, "ft8CfgCloudlogKey")->isEnabled() && !find<QLineEdit>(d, "ft8CfgEqslPassword")->isEnabled()
                  && !find<QPushButton>(d, "ft8CfgCloudlogTest")->isEnabled(),
              "without a keychain the API key, the eQSL password and the test button are off");
    }
    {   // The Test API Key button, against a local fake only.
        Ft8Fake::HttpServer server;
        server.contentType = "text/xml";
        server.response = "<auth><status>Valid</status><rights>rw</rights></auth>";
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        find<QLineEdit>(d, "ft8CfgCloudlogUrl")->setText(server.url());
        find<QLineEdit>(d, "ft8CfgCloudlogKey")->setText(QStringLiteral("KEY-X"));
        find<QPushButton>(d, "ft8CfgCloudlogTest")->click();
        Ft8Fake::waitFor([&] { return find<QLabel>(d, "ft8CfgCloudlogResult")->text() == QLatin1String("API key OK"); });
        check(find<QLabel>(d, "ft8CfgCloudlogResult")->text() == QLatin1String("API key OK") && server.requests.size() == 1
                  && server.requests.first().target == "/index.php/api/auth/KEY-X",
              "Test API Key asks the typed URL and key (the text in the fields, not the saved ones) and shows the verdict");
        server.response = "<auth><status>Invalid</status></auth>";
        find<QPushButton>(d, "ft8CfgCloudlogTest")->click();
        Ft8Fake::waitFor([&] { return find<QLabel>(d, "ft8CfgCloudlogResult")->text() == QLatin1String("API key invalid"); });
        check(find<QLabel>(d, "ft8CfgCloudlogResult")->text() == QLatin1String("API key invalid"), "an invalid key is reported");
    }
}

// ---- Import from WSJT-X (item 18) -------------------------------------------------------------------------
// The synthetic WSJT-X.ini of tests/data/ft8_wsjtx_import plus the binary values of ft8_wsjtx_fixture.h. The import window is
// window-modal and not exec()'d, so the test drives its widgets.

QTreeWidgetItem* importRow(QTreeWidget* list, const QString& name)
{
    for (QTreeWidgetItemIterator it(list); *it; ++it)
        if ((*it)->text(0) == name && (*it)->data(0, Qt::UserRole).isValid()) return *it;
    return nullptr;
}

CanonWindow* importWindow(Ft8ConfigDialog& d)
{
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return d.findChild<CanonWindow*>(QStringLiteral("Ft8WsjtxImportDialog"));
}

QByteArray hashOf(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? QCryptographicHash::hash(f.readAll(), QCryptographicHash::Sha256) : QByteArray();
}

// Whether the credential store was written to or emptied (reads are fine: the secrets were loaded).
bool changedKeychain(const Ft8Fake::MemoryStore* store)
{
    for (const QString& op : store->operations)
        if (!op.startsWith(QLatin1String("read "))) return true;
    return false;
}

void wsjtxImportThroughTheWindow()
{
    QTemporaryDir dir;
    const QString ini = Ft8WsjtxFixture::writeIni(dir, QStringLiteral(FT8_WSJTX_FIXTURE));
    const QByteArray iniHash = hashOf(ini);
    auto* store = new Ft8Fake::MemoryStore;
    Ft8LogSecrets secrets{std::shared_ptr<IKiwiSdrCredentialStore>(store)};
    secrets.load();
    Ft8Fake::waitFor([&] { return secrets.isLoaded(); });

    {   // The button is there; nothing is read, and no import window exists, until it is pressed.
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        auto* button = find<QPushButton>(d, "ft8CfgImportWsjtx");
        check(button && button->isEnabled() && button->text() == QLatin1String("Import from WSJT-X..."),
              "the settings window has an \"Import from WSJT-X...\" button");
        check(importWindow(d) == nullptr, "no import window, and so nothing read, before the button is pressed");

        // A pending edit that the import does not touch (Display distance in miles: not in the fixture).
        find<QCheckBox>(d, "ft8CfgMiles")->setChecked(true);
        d.openWsjtxImport(ini);
        CanonWindow* imp = importWindow(d);
        check(imp != nullptr, "the import window opens");
        if (!imp) return;
        auto* list = imp->findChild<QTreeWidget*>(QStringLiteral("ft8ImportList"));
        auto* config = imp->findChild<QComboBox*>(QStringLiteral("ft8ImportConfig"));
        check(list && list->topLevelItemCount() > 5 && config && config->count() == 2 && config->itemText(0) == QLatin1String("Default"),
              "it lists the rows by page, and the configurations (the current one first)");
        QTreeWidgetItem* myCall = importRow(list, QStringLiteral("My Call"));
        QTreeWidgetItem* myGrid = importRow(list, QStringLiteral("My Grid"));
        QTreeWidgetItem* cloudKey = importRow(list, QStringLiteral("Cloudlog API Key"));
        QTreeWidgetItem* eqslPass = importRow(list, QStringLiteral("eQSL Password"));
        QTreeWidgetItem* autoLog = importRow(list, QStringLiteral("Log automatically"));
        check(myCall && myCall->text(1) == QLatin1String("K5TST") && myCall->text(2) == QLatin1String("K5PTB")
                  && myCall->checkState(0) == Qt::Checked,
              "a row shows the setting, WSJT-X's value and ours, checked");
        check(autoLog == nullptr, "a setting at WSJT-X's default (Log automatically on) is not listed");
        check(cloudKey && eqslPass && cloudKey->checkState(0) == Qt::Unchecked && eqslPass->checkState(0) == Qt::Unchecked
                  && !cloudKey->text(1).contains(QLatin1String("FAKE")) && !eqslPass->text(1).contains(QLatin1String("FAKE")),
              "the secrets are listed masked and unchecked");
        auto* skippedList = imp->findChild<QTreeWidget*>(QStringLiteral("ft8ImportNotImported"));
        auto* skippedButton = imp->findChild<QPushButton*>(QStringLiteral("ft8ImportShowSkipped"));
        check(skippedList && skippedButton && skippedList->topLevelItemCount() > 5 && !skippedList->isVisibleTo(imp),
              "\"Show what was not imported\" is a disclosure, closed at first, with a reason for each key");
        skippedButton->setChecked(true);
        check(skippedList->isVisibleTo(imp), "...and it opens");
        QTreeWidgetItem* highlights = importRow(list, QStringLiteral("Decode highlighting (the colour rules)"));
        check(highlights && highlights->childCount() == 16, "a list is one row with its entries as children (the details)");

        // Skip My Grid, accept the Cloudlog API key.
        myGrid->setCheckState(0, Qt::Unchecked);
        cloudKey->setCheckState(0, Qt::Checked);
        imp->findChild<QPushButton*>(QStringLiteral("ft8ImportOk"))->click();
        check(importWindow(d) == nullptr, "OK closes the import window");
        check(find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("K5TST") && find<QLineEdit>(d, "ft8CfgMyGrid")->text() == QLatin1String("EM13")
                  && find<QCheckBox>(d, "ft8CfgAutoGrid")->isChecked(),
              "the window's controls now hold the accepted rows (My Call, AutoGrid) and not the skipped one (My Grid)");
        check(find<QCheckBox>(d, "ft8CfgMiles")->isChecked(), "a pending edit the import does not touch is kept");
        check(find<QLineEdit>(d, "ft8CfgCloudlogKey")->text() == QLatin1String("FAKE-API-KEY-0000")
                  && find<QLineEdit>(d, "ft8CfgEqslPassword")->text().isEmpty(),
              "the accepted secret is in its field, the skipped one is not");
        Ft8Fake::settle(50);
        check(!changedKeychain(store) && secrets.cloudlogApiKey().isEmpty(),
              "nothing is stored in the keychain until the settings window's OK");

        // Cancel of the settings window: nothing of it is kept.
        find<QPushButton>(d, "ft8CfgCancel")->click();
        Ft8Fake::settle(50);
        check(d.result() == QDialog::Rejected && d.config() == configured() && !changedKeychain(store),
              "Cancel in the settings window after an import leaves the input and the keychain as they were");
    }
    {   // Cancel in the import window changes nothing.
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        d.openWsjtxImport(ini);
        CanonWindow* imp = importWindow(d);
        check(imp != nullptr, "the import window opens again");
        if (!imp) return;
        imp->findChild<QPushButton*>(QStringLiteral("ft8ImportCancel"))->click();
        check(importWindow(d) == nullptr && find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("K5PTB")
                  && !find<QCheckBox>(d, "ft8CfgAutoGrid")->isChecked(),
              "Cancel in the import window changes nothing");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == [] { Ft8PocConfig c = configured(); c.normalize(); return c; }(), "...and OK returns the input");
    }
    {   // Everything default-checked, then OK in both windows.
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, &secrets);
        d.openWsjtxImport(ini);
        CanonWindow* imp = importWindow(d);
        if (!imp) { check(false, "the import window opens a third time"); return; }
        auto* list = imp->findChild<QTreeWidget*>(QStringLiteral("ft8ImportList"));
        importRow(list, QStringLiteral("Cloudlog API Key"))->setCheckState(0, Qt::Checked);
        importRow(list, QStringLiteral("eQSL Password"))->setCheckState(0, Qt::Checked);
        imp->findChild<QPushButton*>(QStringLiteral("ft8ImportOk"))->click();
        Ft8Fake::settle(50);
        check(!changedKeychain(store), "still nothing in the keychain before OK");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted, "the settings window's OK accepts what was imported");
        const Ft8PocConfig c = d.config();
        Ft8FrequencyItem added1, added2, dropped;
        Ft8WsjtxFixture::editedFrequencies(&added1, &added2, &dropped);
        check(c.station.myCall == QLatin1String("K5TST") && c.decoder.mode == QLatin1String("FT4") && c.decoder.depth == 1
                  && c.transmit.holdTxFreq && c.transmit.respondCq == 2 && c.fox.nSlots == 4 && c.contest.cabrillo.location == QLatin1String("DX")
                  && c.logging.cloudlog && c.logging.opCall == QLatin1String("K5OP") && !c.network.acceptRequests,
              "OK returns the imported values, across the pages (Station, Decoder, Transmit, Fox, Cabrillo, Logging)");
        check(c.frequencies.list.contains(added1) && c.frequencies.list.contains(added2) && !c.frequencies.list.contains(dropped)
                  && c.frequencies.stations.size() == 2 && c.station.iaruRegion == 2,
              "...the frequency list and Station Information");
        check(c.highlight.rules.size() == Ft8PocConfig::Highlight::ruleKeys().size() && c.highlight.rules.value(8).key == QLatin1String("cq"),
              "...and the colour rules in WSJT-X's order");
        Ft8Fake::waitFor([&] { return store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("FAKE-EQSL-PASSWORD"); });
        check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("FAKE-API-KEY-0000")
                  && store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("FAKE-EQSL-PASSWORD"),
              "the secrets went to the credential store, on OK");
        const QByteArray json = QJsonDocument(Ft8PocConfig::toDocument({}, c)).toJson(QJsonDocument::Compact);
        check(!json.contains("FAKE-"), "...and are not in the config's JSON");
    }
    {   // The other configuration, and a row that could not be read.
        Ft8ConfigDialog d(configured(), QString(), QString());
        d.openWsjtxImport(ini);
        CanonWindow* imp = importWindow(d);
        if (!imp) { check(false, "the import window opens a fourth time"); return; }
        auto* list = imp->findChild<QTreeWidget*>(QStringLiteral("ft8ImportList"));
        auto* config = imp->findChild<QComboBox*>(QStringLiteral("ft8ImportConfig"));
        check(importRow(list, QStringLiteral("Cloudlog API Key")) == nullptr && importRow(list, QStringLiteral("eQSL Password")) == nullptr,
              "without a keychain the secrets are not offered");
        config->setCurrentIndex(1);
        QMetaObject::invokeMethod(config, "activated", Q_ARG(int, 1));
        QTreeWidgetItem* myCall = importRow(list, QStringLiteral("My Call"));
        QTreeWidgetItem* bad = importRow(list, QStringLiteral("Decode highlighting (the colour rules)"));
        check(myCall && myCall->text(1) == QLatin1String("K1ABC") && importRow(list, QStringLiteral("AutoGrid")) == nullptr,
              "choosing the second configuration lists its values");
        check(bad && bad->checkState(0) == Qt::Unchecked && !(bad->flags() & Qt::ItemIsUserCheckable) && bad->text(1).contains(QLatin1String("could not be read")),
              "a value that cannot be read is listed as such, unchecked and not tickable");
        imp->findChild<QPushButton*>(QStringLiteral("ft8ImportOk"))->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().station.myCall == QLatin1String("K1ABC") && d.config().station.myGrid == QLatin1String("FN42")
                  && std::any_of(d.config().frequencies.list.cbegin(), d.config().frequencies.list.cend(),
                                 [](const Ft8FrequencyItem& i) { return i.hz == 14080000 && i.mode == QLatin1String("FT8") && i.region == 2; }),
              "the second configuration's values are applied (including its older-format frequency list)");
    }
    {   // No such file: a message, nothing to accept.
        Ft8ConfigDialog d(configured(), QString(), QString());
        d.openWsjtxImport(dir.filePath(QStringLiteral("none/WSJT-X.ini")));
        CanonWindow* imp = importWindow(d);
        if (!imp) { check(false, "the import window opens for a missing file"); return; }
        check(!imp->findChild<QLabel*>(QStringLiteral("ft8ImportStatus"))->text().isEmpty()
                  && imp->findChild<QTreeWidget*>(QStringLiteral("ft8ImportList"))->topLevelItemCount() == 0
                  && !imp->findChild<QPushButton*>(QStringLiteral("ft8ImportOk"))->isEnabled(),
              "a missing file is a message, an empty list and no OK");
        imp->findChild<QPushButton*>(QStringLiteral("ft8ImportCancel"))->click();
    }
    check(hashOf(ini) == iniHash && !iniHash.isEmpty(), "the source file is unchanged after all the imports");
}

} // namespace

int main(int argc, char** argv)
{
    TestSettingsProfile profile("ft8-config-dialog");
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);
    AppSettings::instance().load();

    okReturnsTheEdits();
    decodeListsAndDisplayRoundTrip();
    rxOffsetAndClicksRoundTrip();
    cancelKeepsTheInput();
    badInputBlocksOk();
    multithreadRoundTrip();
    cwIdControls();
    notYetControlsAreDisabled();
    transmitPageRoundTrip();
    txMacrosPage();
    colorsPageRoundTrip();
    savingPageRoundTrip();
    alertsPageRoundTrip();
    networkPageRoundTrip();
    loggingPageRoundTrip();
    contestPageRoundTrip();
    filtersPageRoundTrip();
    frequenciesAndRegionRoundTrip();
    territoryGuide();
    territoryCountsAndPicker();
    prefillRules();
    wsjtxImportThroughTheWindow();

    return g_failures ? 1 : 0;
}

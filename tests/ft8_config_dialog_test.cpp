// FT8/FT4 tool settings window (Ft8ConfigDialog): OK returns the edits, Cancel
// leaves the input, bad input blocks OK, and the
// radio only suggests an empty call and grid. No modal loop: the buttons are
// clicked programmatically.

#include "Ft8FakeServices.h"
#include "models/Ft8Contest.h"
#include "models/Ft8LogSecrets.h"
#include "ft8_wsjtx_fixture.h"
#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "gui/CanonWindow.h"
#include "core/CtyDatParser.h"
#include "gui/Ft8ConfigDialog.h"
#include "gui/Ft8ImportDialog.h"
#include "models/Ft8Jt9Version.h"

#include <QApplication>
#include <QTemporaryDir>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QLabel>
#include <QDir>
#include <QDoubleSpinBox>
#include <QJsonDocument>
#include <QListWidget>
#include <QImage>
#include <QIcon>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QPointer>
#include <algorithm>
#include <cstdio>
#include <utility>

using namespace AetherSDR;

#include <QTest>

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

Ft8ToolConfig configured()
{
    Ft8ToolConfig c;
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
    const Ft8ToolConfig c = d.config();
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
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().decoder.rxOffsetHz == 2210
                  && d.config().decoder.disableWaterfallClicks,
              "the Rx offset and Disable clicks come back");
    }
    {   // The mode is the FT8/FT4 window's, not a control here: it passes through OK untouched.
        Ft8ToolConfig in = configured();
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
        const Ft8ToolConfig c = d.config();
        check(d.result() == QDialog::Accepted, "OK accepts the display edits");
        check(c.display.decodesFromTop && c.display.principalPrefix && c.display.dxccAllMessages
                  && c.display.miles && c.display.showDistance && c.display.showAzimuth
                  && c.display.eraseOnBandChange && c.decoder.reduceFalseDecodes && c.decoder.hideAp,
              "the checked display options come back");
        check(!c.display.insertBlank && !c.display.detailedBlank && !c.display.alternateErase && !c.display.showDxcc,
              "the unchecked display options come back");
    }
    {   // A stored font is kept through OK.
        Ft8ToolConfig in = configured();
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
        check(region && region->isEnabled() && region->currentIndex() == 0 && region->count() == 4,
              "IARU Region is enabled, All by default");
        check(table && table->isEnabled() && table->rowCount() == 168, "the Frequencies table holds WSJT-X's 168 rows");
        int visible = 0;
        for (int r = 0; r < table->rowCount(); ++r) visible += !table->isRowHidden(r);
        check(visible == 25, "filtered to FT8 by default: 25 rows");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config() == configured(), "the untouched defaults round trip, list included");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QComboBox>(d, "ft8CfgRegion")->setCurrentIndex(2);
        auto* table = find<QTableWidget>(d, "ft8CfgFreqTable");
        find<QPushButton>(d, "ft8CfgFreqAdd")->click();
        const int row = table->rowCount() - 1;
        table->item(row, 1)->setText(QStringLiteral("14.080500"));
        table->item(row, 3)->setText(QStringLiteral("local net"));
        table->item(row, 7)->setCheckState(Qt::Checked);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig c = d.config();
        check(d.result() == QDialog::Accepted && c.station.iaruRegion == 2,
              "the region comes back");
        check(c.frequencies.list.size() == 169 && c.frequencies.list.last().hz == 14080500
                  && c.frequencies.list.last().mode == QLatin1String("FT8") && c.frequencies.list.last().preferred
                  && c.frequencies.list.last().description == QLatin1String("local net"),
              "an added row comes back with its fields");
    }
    {
        Ft8ToolConfig edited = configured();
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

void cancelKeepsTheInput()
{
    const Ft8ToolConfig in = configured();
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

// The multithreaded decoder group: live, WSJT-X's defaults, sub-controls
// follow the checkbox, and OK returns the edits.
// A typed path runs nothing until it is finished: its version program would be started for each character.
void typedPathIsReadWhenFinished()
{
    QTemporaryDir dir;
    const QString jt9 = dir.filePath(QStringLiteral("jt9")), ran = dir.filePath(QStringLiteral("ran"));
    for (const auto& [path, body] : {std::pair{jt9, QByteArray("#!/bin/sh\n")},
                                     std::pair{dir.filePath(QStringLiteral("wsjtx_app_version")), QByteArray("#!/bin/sh\ntouch '") + ran.toUtf8() + "'\necho 'WSJT-X 3.0.2'\n"}}) {
        QFile f(path);
        check(f.open(QIODevice::WriteOnly) && f.write(body) == body.size(), "(a stand-in is written)");
        f.close();
        f.setPermissions(f.permissions() | QFileDevice::ExeOwner);
    }
#ifndef Q_OS_WIN
    Ft8ConfigDialog d(Ft8ToolConfig(), {}, {});
    d.show();
    auto* path = find<QLineEdit>(d, "ft8CfgJt9Path");
    path->clear();
    QTest::keyClicks(path, jt9);
    QTest::qWait(300);
    check(!QFile::exists(ran), "a path being typed runs nothing");
    emit path->editingFinished();
    check(QTest::qWaitFor([&] { return find<QLabel>(d, "ft8CfgJt9Version")->text() == QLatin1String("WSJT-X 3.0.2"); }, 3000)
              && QFile::exists(ran), "a finished one is read, in the background");
#endif
}

void multithreadRoundTrip()
{
    // The group needs a jt9 from WSJT-X 3.0.2: fixed answers for stand-in files, not the real install.
    QTemporaryDir dir;
    const auto stand = [&](const char* release) {
        QDir(dir.path()).mkpath(QLatin1String(release));
        const QString exe = dir.filePath(QLatin1String(release) + QStringLiteral("/jt9"));
        QFile f(exe);
        check(f.open(QIODevice::WriteOnly), "(a stand-in jt9)");
        return exe;
    };
    const QString jt9302 = stand("302"), jt9300 = stand("300"), jt9330 = stand("330"), jt9unknown = stand("unknown");
    Ft8Jt9Version::setCachedForTest(jt9302, {3, 0, 2});
    Ft8Jt9Version::setCachedForTest(jt9300, {3, 0, 0});
    Ft8Jt9Version::setCachedForTest(jt9unknown, {});
    Ft8ToolConfig cfg = configured();
    cfg.decoder.jt9Path = jt9302;
    Ft8ConfigDialog d(cfg, QString(), QString());
    auto* on = find<QCheckBox>(d, "ft8CfgMtEnabled");
    QTest::qWait(100);   // the release is read in the background
    check(on && on->isEnabled() && !on->isChecked(), "Use multithreaded FT8 decoder is live and off by default");
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("3.0.2")),
          "the detected WSJT-X version is shown next to the decoder path");
    check(!find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "its parameters are disabled while it is off");
    check(find<QComboBox>(d, "ft8CfgMtStart")->currentIndex() == 3 && find<QComboBox>(d, "ft8CfgMtCycles")->currentIndex() == 2,
          "WSJT-X's defaults: Normal start, 3 cycles");
    on->setChecked(true);
    QTest::qWait(100);
    check(find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "turning it on enables its parameters");
    find<QComboBox>(d, "ft8CfgMtStart")->setCurrentIndex(1);
    find<QComboBox>(d, "ft8CfgMtThreads")->setCurrentIndex(4);
    find<QComboBox>(d, "ft8CfgMtSensitivity")->setCurrentIndex(0);
    find<QCheckBox>(d, "ft8CfgMtHideDupes")->setChecked(false);

    // Version gate: a jt9 below 3.0.2, or of unknown version, disables the group but keeps the stored "on".
    auto* path = find<QLineEdit>(d, "ft8CfgJt9Path");
    const auto choose = [&](const QString& exe) {
        path->setText(exe);
        emit path->editingFinished();
        QTest::qWait(100);   // the release is read in the background
    };
    choose(jt9300);
    check(!on->isEnabled() && !find<QComboBox>(d, "ft8CfgMtStart")->isEnabled()
              && on->toolTip() == QLatin1String("Needs WSJT-X 3.0.2; this jt9 is 3.0.0")
              && find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("3.0.0")),
          "jt9 3.0.0: the multithreaded options are disabled, with the 3.0.0 tooltip");
    check(on->isChecked(), "jt9 3.0.0: the stored \"on\" stays checked");
    choose(jt9unknown);
    check(!on->isEnabled() && !find<QComboBox>(d, "ft8CfgMtCycles")->isEnabled(),
          "jt9 of unknown version: the multithreaded options are disabled");
    // RFC #8044 condition 1: a release outside those checked, or an unknown one, is marked not supported; 3.0.0 is not.
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("not supported (use WSJT-X 3.0.0, 3.0.1 and 3.0.2)")),
          "jt9 of unknown version: the label says it is not supported, and which are");
    Ft8Jt9Version::setCachedForTest(jt9330, {3, 3, 0});
    choose(jt9330);
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().startsWith(QLatin1String("WSJT-X 3.3.0: not supported")),
          "jt9 3.3.0: not supported");
    choose(jt9300);
    check(!find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("not supported")), "jt9 3.0.0: supported");
    choose(QStringLiteral("/fake/wsjt-codec"));
    check(find<QLabel>(d, "ft8CfgJt9Version")->text() == QLatin1String("Not a decoder the FT8 window knows") && !on->isEnabled(),
          "a program that is no decoder: said, and no multithreaded options");
    choose(jt9unknown);
    choose(jt9302);
    check(on->isEnabled() && find<QComboBox>(d, "ft8CfgMtStart")->isEnabled(), "back on a 3.0.2 jt9: enabled again");
    choose(jt9300);
    find<QPushButton>(d, "ft8CfgOk")->click();
    const auto& mt = d.config().decoder.multithread;
    check(mt.enabled && mt.decoderStart == 1 && mt.threads == 4 && mt.sensitivity == 1 && !mt.hideDupes && mt.cycles == 3,
          "OK on a gated jt9 still returns the multithreaded settings (stored, not applied)");
}

void savingPageRoundTrip()
{
    using Saving = Ft8ToolConfig::Saving;
    auto navOf = [](Ft8ConfigDialog& d) { return d.findChildren<QTreeWidget*>().value(0); };
    {   // WSJT-X's defaults are shown, enabled, and come back unchanged.
        Ft8ConfigDialog d(configured(), QString(), QString());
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
        Ft8ToolConfig stored = configured();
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

void prefillRules()
{
    {
        Ft8ConfigDialog d(Ft8ToolConfig(), QStringLiteral("w1aw"), QStringLiteral("fn31pr"));
        check(find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("W1AW"), "an empty call takes the radio's");
        check(find<QLineEdit>(d, "ft8CfgMyGrid")->text() == QLatin1String("FN31PR"), "an empty grid takes the GPS grid");
        check(d.config() == Ft8ToolConfig(), "the suggestions are not config() before OK");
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

void alertsPageRoundTrip()
{
    {   // WSJT-X's defaults: alerts off, every category off; the page is built.
        Ft8ConfigDialog d(configured(), QString(), QString());
        bool allOffAndEnabled = true;
        for (const QString& key : Ft8ToolConfig::Alerts::categoryKeys()) {
            auto* c = d.findChild<QCheckBox*>(QStringLiteral("ft8CfgAlert_") + key);
            allOffAndEnabled &= c && c->isEnabled() && !c->isChecked();
        }
        check(allOffAndEnabled, "every wired category is an enabled check box, off by default");
        auto* on = find<QCheckBox>(d, "ft8CfgAlertsEnabled");
        auto* test = find<QPushButton>(d, "ft8CfgAlertsTest");
        check(on && on->isEnabled() && !on->isChecked() && test && test->isEnabled()
                  && find<QLineEdit>(d, "ft8CfgAlertWanted")->isEnabled(),
              "Enable Audio Alerts (off), Test and the Wanted list are enabled");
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
        const Ft8ToolConfig::Alerts& a = d.config().alerts;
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

void colorsPageRoundTrip()
{
    // Two rules start with a color of their own; "Default" restores only the selected one.
    Ft8ToolConfig start = configured();
    start.highlight.rules[16].color = QStringLiteral("#123456");   // New DXCC
    start.highlight.rules[17].color = QStringLiteral("#654321");   // New DXCC on Band
    Ft8ConfigDialog d(start, QString(), QString());
    auto* table = find<QTableWidget>(d, "ft8CfgRules");
    check(table && table->rowCount() == 25, "the Colors page lists the 16 WSJT-X rules and the 9 Filters menu rules");
    check(table->item(9, 0)->text() == QLatin1String("My Call in message")
              && table->item(24, 0)->text() == QLatin1String("Transmitted message"),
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
    check(table->columnCount() == 2 && swatchAt(16) == QColor(0x12, 0x34, 0x56),
          "each rule row has one color swatch (its icon)");
    table->selectRow(16);
    check(swatchAt(16) == QColor(0x12, 0x34, 0x56) && table->item(16, 1)->background().style() == Qt::NoBrush,
          "the swatch survives selecting its row");
    table->selectRow(0);
    check(find<QPushButton>(d, "ft8CfgRuleColor")->isEnabled() && find<QPushButton>(d, "ft8CfgRuleDefault")->isEnabled(),
          "the Color and Default buttons are enabled");

    // Disable the first rule, move the third up, restore a color, set an option.
    table->item(9, 0)->setCheckState(Qt::Unchecked);
    table->selectRow(11);   // "New Continent on Band"
    find<QPushButton>(d, "ft8CfgRuleUp")->click();
    table->selectRow(16);   // "New DXCC"
    find<QPushButton>(d, "ft8CfgRuleDefault")->click();
    find<QCheckBox>(d, "ft8CfgHlByMode")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHlOnlyFields")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHl73")->setChecked(false);
    check(!find<QCheckBox>(d, "ft8CfgHlAllFrom")->isChecked(), "all-from-station is off by default");
    find<QCheckBox>(d, "ft8CfgHlAllFrom")->setChecked(true);
    find<QLineEdit>(d, "ft8CfgLotwUrl")->setText(QStringLiteral("http://example.invalid/lotw.csv"));
    find<QSpinBox>(d, "ft8CfgLotwDays")->setValue(30);
    find<QPushButton>(d, "ft8CfgOk")->click();
    const Ft8ToolConfig::Highlight& h = d.config().highlight;
    check(!h.rules[9].enabled && h.rules[9].key == QLatin1String("myCall"), "OK returns a disabled rule");
    check(h.rules[10].key == QLatin1String("continentBand") && h.rules[11].key == QLatin1String("continent"),
          "OK returns the moved rule order");
    check(h.rules[16].key == QLatin1String("dxcc") && h.rules[16].color == QLatin1String("#ff00ff"),
          "OK returns the rule's Default 1 color after Default");
    check(h.rules[17].key == QLatin1String("dxccBand") && h.rules[17].color == QLatin1String("#654321"),
          "Default leaves the other rules' colors alone");
    check(h.byMode && h.onlyFields && !h.also73 && h.allFromStation && h.lotwUrl == QLatin1String("http://example.invalid/lotw.csv")
              && h.lotwDays == 30,
          "OK returns the options, the LoTW URL and the age");

    // Reset to Default 2.
    Ft8ConfigDialog d2(configured(), QString(), QString());
    find<QPushButton>(d2, "ft8CfgReset2")->click();
    find<QPushButton>(d2, "ft8CfgOk")->click();
    check(d2.config().highlight.rules == Ft8ToolConfig::Highlight::scheme2()
              && d2.config().highlight.rules[9].key == QLatin1String("lotw"),
          "Reset Highlighting to Default 2");
    Ft8ConfigDialog d3(d2.config(), QString(), QString());
    find<QPushButton>(d3, "ft8CfgReset1")->click();
    find<QPushButton>(d3, "ft8CfgOk")->click();
    check(d3.config().highlight.rules == Ft8ToolConfig::Highlight::scheme1(), "Reset Highlighting to Default 1");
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
        for (const char* n : {"ft8CfgFiltersForWait", "ft8CfgIgnoreWorkedBand", "ft8CfgIgnoreWorkedToday", "ft8CfgIgnoreIgnored"}) {
            check(!find<QCheckBox>(d, n)->isChecked(), "what the picks ignore is off by default");
            find<QCheckBox>(d, n)->setChecked(true);
        }
        find<QPushButton>(d, "ft8CfgIgnoreListAdd")->click();
        find<QListWidget>(d, "ft8CfgIgnoreList")->item(0)->setText(QStringLiteral("w1aw"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig::Filters& f = d.config().filters;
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
        check(table->item(3, 0)->text() == QLatin1String("Callsign on the Ignore List")
                  && table->item(3, 0)->checkState() == Qt::Checked,
              "ticking a Filters highlight item ticks its Colors rule");
        table->item(8, 0)->setCheckState(Qt::Checked);
        check(find<QCheckBox>(d, "ft8CfgHl_whitelist")->isChecked(), "ticking the Colors rule ticks the Filters item");
        find<QPushButton>(d, "ft8CfgOk")->click();
        const auto& rules = d.config().highlight.rules;
        check(rules[3].key == QLatin1String("ignored") && rules[3].enabled && rules[8].key == QLatin1String("whitelist")
                  && rules[8].enabled && !rules[2].enabled,
              "OK returns the highlight rules enabled");
    }
}

void networkPageRoundTrip()
{
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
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
        check(pskOn && pskTcp && pskOn->isEnabled() && pskTcp->isEnabled() && !pskOn->isChecked() && !pskTcp->isChecked(),
              "PSK Reporter: both checkboxes work, off at WSJT-X's defaults");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().network == Ft8ToolConfig::Network(), "OK without edits returns the defaults");
    }
    {   // The PSK Reporter checkboxes round trip, and the hidden host and port pass through untouched.
        Ft8ToolConfig in = configured();
        in.pskReporter.host = QStringLiteral("127.0.0.1");
        in.pskReporter.port = 14739;
        Ft8ConfigDialog d(in, QString(), QString());
        find<QCheckBox>(d, "ft8CfgPskEnabled")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgPskTcp")->setChecked(true);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig::PskReporter p = d.config().pskReporter;
        check(d.result() == QDialog::Accepted && p.enabled && p.tcp && p.host == QLatin1String("127.0.0.1") && p.port == 14739,
              "PSK Reporter: the edits come back, the hidden host and port are kept");
    }
    {
        Ft8ToolConfig in = configured();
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
        const Ft8ToolConfig::Network n = d.config().network;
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
    {   // The antennas for PSK Reporter.
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QPushButton>(d, "ft8CfgStationAdd")->click();
        find<QTableWidget>(d, "ft8CfgStationTable")->item(0, 1)->setText(QStringLiteral("Dipole"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().frequencies.stations == QList<Ft8StationItem>({{QStringLiteral("20m"), QStringLiteral("Dipole")}}),
              "a Station Information row comes back");
    }
}

// The Transmit page at WSJT-X's defaults, the sequencing boxes it shares with the window, the Tx delay.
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
              "73 disable on, quick call on, forced Call 1st OFF");
        check(cb(d, "ft8CfgProgressRed")->isChecked(), "the progress bar is red by default (Configuration.cpp:2506)");
        check(!cb(d, "ft8CfgAltBindings")->isChecked() && !cb(d, "ft8CfgAllowTxQsy")->isChecked(),
              "alternate bindings and Tx QSY are off");
        check(find<QDoubleSpinBox>(d, "ft8CfgTxDelay")->value() == 0.2, "Tx delay 0.2 s");
        check(!cb(d, "ft8CfgPwrTxMemory")->isChecked() && !cb(d, "ft8CfgPwrTuneMemory")->isChecked(),
              "Remember power settings by band: both off by default (Configuration.cpp:2678-2679)");
        bool allLive = true;
        for (const char* n : {"ft8CfgTxWatchdog", "ft8CfgTuneWatchdog", "ft8CfgDisableAfter73", "ft8CfgQuickCall",
                              "ft8CfgForceCall1st", "ft8CfgAllowTxQsy", "ft8CfgMonitorLast",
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
        for (const char* n : {"ft8CfgForceCall1st", "ft8CfgAllowTxQsy", "ft8CfgAltBindings", "ft8CfgMonitorLast",
                              "ft8CfgSeqAuto", "ft8CfgSeqHold", "ft8CfgSeqTxFirst",
                              "ft8CfgPwrTxMemory", "ft8CfgPwrTuneMemory"})
            cb(d, n)->setChecked(true);
        cb(d, "ft8CfgWaitFeatures")->setChecked(false);
        find<QComboBox>(d, "ft8CfgSeqRespond")->setCurrentIndex(3);
        for (const char* n : {"ft8CfgDisableAfter73", "ft8CfgQuickCall", "ft8CfgProgressRed"}) cb(d, n)->setChecked(false);
        find<QDoubleSpinBox>(d, "ft8CfgTxDelay")->setValue(0.4);
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig::Transmit& t = d.config().transmit;
        check(d.result() == QDialog::Accepted && t.watchdogMinutes == 0 && !t.tuneWatchdog && t.tuneWatchdogS == 30
                  && t.forceCall1st && t.allowTxQsy && t.monitorLastUsed
                  && t.alternateBindings && t.autoSeq && t.respondCq == 3 && !t.waitFeatures && t.holdTxFreq && t.txFirst
                  && !t.disableTxAfter73 && !t.quickCall && !t.progressRed && t.txDelayS == 0.4
                  && t.pwrBandTxMemory && t.pwrBandTuneMemory,
              "every edited Transmit control comes back");
    }
    {   // the window's own boxes are the same setting: what the config holds is what the page shows
        Ft8ToolConfig in = configured();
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
    {   // Enable Wait features and the respond combo are live
        Ft8ConfigDialog d(configured(), QString(), QString());
        check(cb(d, "ft8CfgWaitFeatures")->isChecked() && cb(d, "ft8CfgWaitFeatures")->isEnabled(),
              "Enable Wait features is live, on by default (Configuration.cpp:2633)");
        auto* respond = find<QComboBox>(d, "ft8CfgSeqRespond");
        check(respond->isEnabled() && respond->count() == 6 && respond->currentIndex() == 0
                  && respond->itemText(0) == QLatin1String("CQ: None") && respond->itemText(1) == QLatin1String("CQ: First")
                  && respond->itemText(2) == QLatin1String("CQ: Max Dist") && respond->itemText(3) == QLatin1String("CQ: Max dB")
                  && respond->itemText(4) == QLatin1String("CQ: Min dB") && respond->itemText(5) == QLatin1String("CQ: New Ones"),
              "the respond combo has WSJT-X's five items, None first (mainwindow.cpp:1059-1063), then ours");
        check(cb(d, "ft8CfgPwrTxMemory")->isEnabled() && cb(d, "ft8CfgPwrTuneMemory")->isEnabled(),
              "the power memory options are enabled");
    }
}

// WSJT-X's Tx Macros page.
void txMacrosPage()
{
    {   // WSJT-X's one default macro; the page is live
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        check(list && list->isEnabled() && list->count() == 1 && list->item(0)->text() == QLatin1String("TNX 73 GL"),
              "the default macro is TNX 73 GL");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.macros == QStringList{"TNX 73 GL"}, "the default round trips");
    }
    {   // add, edit, delete, move
        Ft8ConfigDialog d(configured(), QString(), QString());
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
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        find<QPushButton>(d, "ft8CfgMacroAdd")->click();
        list->currentItem()->setText(QStringLiteral("THANKS FOR THE QSO"));
        check(list->item(1)->toolTip().contains(QLatin1String("Would not go out as written")) && list->item(0)->toolTip().isEmpty(),
              "an over-long macro is marked as soon as it is typed, the good one is not");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().transmit.macros.size() == 2
                  && d.config().transmit.macros[1] == QLatin1String("THANKS FOR THE QSO"),
              "...and it is kept, not refused");
    }
    {   // all deleted stays deleted
        Ft8ConfigDialog d(configured(), QString(), QString());
        find<QListWidget>(d, "ft8CfgMacros")->setCurrentRow(0);
        find<QPushButton>(d, "ft8CfgMacroDelete")->click();
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.config().transmit.macros.isEmpty(), "a list emptied by the operator stays empty");
    }
    {   // Messages: Tx1, Tx4, Tx5 and what the CQ field offers
        Ft8ToolConfig c = configured();
        c.transmit.macros = {QStringLiteral("TNX 73 GL"), QStringLiteral("QRZ?"), QStringLiteral("73 AND ALL THE BEST")};
        Ft8ConfigDialog d(c, QString(), QString());
        auto* tx5 = find<QComboBox>(d, "ft8CfgTx5");
        check(tx5->count() == 2 && tx5->currentIndex() == 0 && tx5->itemText(1) == QLatin1String("TNX 73 GL"),
              "Tx5 offers 73 and the macros that can end a QSO: 13 characters at most, with the word 73");
        tx5->setCurrentIndex(1);
        find<QCheckBox>(d, "ft8CfgSkipTx1")->setChecked(true);
        find<QComboBox>(d, "ft8CfgTx4")->setCurrentIndex(1);
        find<QLineEdit>(d, "ft8CfgCqWords")->setText(QStringLiteral("dx  TX 12 qrp dx TOOLONG 290"));
        auto* list = find<QListWidget>(d, "ft8CfgMacros");
        list->item(1)->setText(QStringLiteral("gl 73"));
        check(tx5->count() == 3 && tx5->currentText() == QLatin1String("TNX 73 GL"), "a macro edited is offered at once, and the choice stays");
        find<QPushButton>(d, "ft8CfgOk")->click();
        const auto t = d.config().transmit;
        check(t.skipTx1 && t.sendRR73 && t.tx5Text == QLatin1String("TNX 73 GL")
                  && t.cqWords == QStringList({"DX", "TX", "QRP", "290"}), "all four are kept, the words that can't be sent are not");
        Ft8ConfigDialog again(d.config(), QString(), QString());
        check(find<QComboBox>(again, "ft8CfgTx5")->currentIndex() == 1 && find<QComboBox>(again, "ft8CfgTx4")->currentText() == QLatin1String("RR73")
                  && find<QCheckBox>(again, "ft8CfgSkipTx1")->isChecked(), "...and shown again");
        auto* macros = find<QListWidget>(again, "ft8CfgMacros");
        macros->setCurrentRow(0);
        find<QPushButton>(again, "ft8CfgMacroDelete")->click();
        find<QPushButton>(again, "ft8CfgOk")->click();
        check(again.config().transmit.tx5Text.isEmpty(), "the macro chosen for Tx5 deleted: 73 again");
    }
}

void contestPageRoundTrip()
{
    Ft8ToolConfig start = configured();
    start.contest.selected = 6;   // Fox, which isn't here, from another program
    start.contest.enabled = true;
    {
        Ft8ConfigDialog d(start, QString(), QString());
        check(find<QRadioButton>(d, "ft8CfgActivity0")->isChecked(), "an activity that isn't here shows as None");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && !d.config().contest.enabled && d.config().contest.selected == 6, "...and is off, but not forgotten");
    }
    Ft8ConfigDialog d(configured(), QString(), QString());
    auto* fieldDay = find<QLineEdit>(d, "ft8CfgFdExchange");
    auto* rtty = find<QLineEdit>(d, "ft8CfgRttyExchange");
    auto* own = find<QCheckBox>(d, "ft8CfgOwnContestName");
    auto* name = find<QLineEdit>(d, "ft8CfgContestName");
    auto* error = find<QLabel>(d, "ft8CfgContestError");
    auto* note = find<QLabel>(d, "ft8CfgContestNote");
    auto* ok = find<QPushButton>(d, "ft8CfgOk");
    const auto choose = [&d](Ft8SpecOp op) { find<QRadioButton>(d, QStringLiteral("ft8CfgActivity%1").arg(int(op)).toLatin1().constData())->click(); };
    check(!fieldDay->isEnabled() && !rtty->isEnabled() && !own->isEnabled() && !name->isEnabled(), "no contest: no exchange to fill in");
    find<QRadioButton>(d, "ft8CfgActivity7")->click();
    check(!own->isEnabled() && !fieldDay->isEnabled(), "Hound has no exchange either");
    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("EM13"));
    choose(Ft8SpecOp::EuVhf);
    check(note->text().contains(QLatin1String("6-character")) && !fieldDay->isEnabled() && own->isEnabled(), "EU VHF asks for a 6-character grid");
    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("EM13KL"));
    check(note->text().isEmpty(), "...until there is one");
    choose(Ft8SpecOp::FieldDay);
    check(fieldDay->isEnabled() && !rtty->isEnabled(), "Field Day has its exchange");
    fieldDay->setText(QStringLiteral("6A"));
    ok->click();
    check(d.result() != QDialog::Accepted && !error->text().isEmpty(), "...which must be a whole one");
    fieldDay->setText(QStringLiteral("6asnj"));
    choose(Ft8SpecOp::Rtty);
    check(!fieldDay->isEnabled() && rtty->isEnabled(), "FT Roundup has its own");
    rtty->setText(QStringLiteral("ZZ"));
    ok->click();
    check(d.result() != QDialog::Accepted && !error->text().isEmpty(), "...a state, a province or DX");
    rtty->setText(QStringLiteral("dx"));
    own->click();
    check(name->isEnabled(), "a contest's own name can be typed");
    name->setText(QStringLiteral("sprt"));
    ok->click();
    const Ft8ToolConfig::Contest& c = d.config().contest;
    check(d.result() == QDialog::Accepted && c.enabled && c.selected == int(Ft8SpecOp::Rtty) && c.fieldDayExchange == QLatin1String("6A SNJ")
              && c.rttyExchange == QLatin1String("DX") && c.individualContestName && c.contestName == QLatin1String("SPRT"),
          "every edited contest setting comes back");
}

void loggingPageRoundTrip()
{
    {
        Ft8ConfigDialog d(configured(), QString(), QString());
        auto* prompt = find<QCheckBox>(d, "ft8CfgLogPrompt");
        auto* automatic = find<QCheckBox>(d, "ft8CfgLogAuto");
        auto* contests = find<QCheckBox>(d, "ft8CfgLogContestingOnly");
        check(!prompt->isChecked() && automatic->isChecked() && contests->isChecked() && contests->isEnabled(), "the Logging defaults show");
        prompt->click();
        check(!automatic->isChecked() && !contests->isEnabled(), "Prompt and Log automatically exclude each other");
        automatic->click();
        check(!prompt->isChecked() && contests->isEnabled(), "...both ways");
        prompt->click();
        find<QLineEdit>(d, "ft8CfgLogOpCall")->setText(QStringLiteral("k5abc"));
        for (const char* n : {"ft8CfgLogContestComments", "ft8CfgLogDbComments", "ft8CfgLog4", "ft8CfgLogZz00", "ft8CfgN1mm", "ft8CfgRxToTx", "ft8CfgClearDxCall",
                              "ft8CfgClearDxGrid"})
            find<QCheckBox>(d, n)->setChecked(true);
        find<QCheckBox>(d, "ft8CfgAddToAppLog")->setChecked(false);
        find<QSpinBox>(d, "ft8CfgN1mmPort")->setValue(2444);
        find<QLineEdit>(d, "ft8CfgN1mmServer")->setText(QStringLiteral("logger.example.org"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgLoggingError")->text().isEmpty(), "the secondary server is an IP address");
        find<QLineEdit>(d, "ft8CfgN1mmServer")->setText(QStringLiteral("192.168.1.5"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig::Logging& l = d.config().logging;
        const Ft8ToolConfig::Transmit& t = d.config().transmit;
        check(d.result() == QDialog::Accepted && l.promptToLog && !l.autoLog && l.contestingOnly && l.opCall == QLatin1String("K5ABC")
                  && l.contestInComments && l.reportInComments && l.log4DigitGrids && l.zz00 && !l.addToAppLog && l.n1mm && l.n1mmPort == 2444
                  && l.n1mmServer == QLatin1String("192.168.1.5") && t.rxToTxAfterQso && t.clearDxCall && t.clearDxGrid,
              "every edited logging setting comes back");
    }
}

void openPage(Ft8ConfigDialog& d, const char* name)
{
    auto* nav = find<QTreeWidget>(d, "ft8CfgNav");
    nav->setCurrentItem(nav->findItems(QLatin1String(name), Qt::MatchExactly | Qt::MatchRecursive).value(0));
    Ft8Fake::settle(50);
}

void uploadSettings()
{
    auto store = std::make_shared<Ft8Fake::MemoryStore>();
    store->values = {{QString::fromLatin1(Ft8LogSecrets::kCloudlogKey), QStringLiteral("old-key")}};
    Ft8LogSecrets secrets{store};
    {
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, nullptr, &secrets);
        Ft8Fake::settle(50);
        check(store->operations.isEmpty() && !find<QLineEdit>(d, "ft8CfgCloudlogKey")->isEnabled(), "the keychain is not read before the Logging page is opened");
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && store->values.size() == 1 && store->operations.isEmpty(), "...and OK without it changes no secret");
    }
    {
        Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, nullptr, &secrets);
        openPage(d, "Logging");
        auto* key = find<QLineEdit>(d, "ft8CfgCloudlogKey");
        auto* password = find<QLineEdit>(d, "ft8CfgEqslPassword");
        check(key->isEnabled() && key->text() == QLatin1String("old-key") && key->echoMode() == QLineEdit::Password
                  && password->echoMode() == QLineEdit::Password,
              "the page shows them, hidden");
        store->operations.clear();
        password->setText(QStringLiteral("pa$$w0rd-XYZ"));
        find<QCheckBox>(d, "ft8CfgCloudlog")->setChecked(true);
        find<QCheckBox>(d, "ft8CfgEqsl")->setChecked(true);
        find<QLineEdit>(d, "ft8CfgCloudlogUrl")->setText(QStringLiteral("log.example.org"));
        find<QSpinBox>(d, "ft8CfgCloudlogStation")->setValue(7);
        find<QLineEdit>(d, "ft8CfgEqslUser")->setText(QStringLiteral("W5XYZ"));
        find<QLineEdit>(d, "ft8CfgEqslNick")->setText(QStringLiteral("Home"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() != QDialog::Accepted && !find<QLabel>(d, "ft8CfgLoggingError")->text().isEmpty(), "Cloudlog's address needs https:// or http://");
        find<QLineEdit>(d, "ft8CfgCloudlogUrl")->setText(QStringLiteral("https://log.example.org"));
        find<QPushButton>(d, "ft8CfgOk")->click();
        const Ft8ToolConfig::Logging& l = d.config().logging;
        check(d.result() == QDialog::Accepted && l.cloudlog && l.cloudlogUrl == QLatin1String("https://log.example.org") && l.cloudlogStationId == 7
                  && l.eqsl && l.eqslUser == QLatin1String("W5XYZ") && l.eqslNick == QLatin1String("Home"),
              "the upload settings come back");
        check(store->operations == QStringList{QStringLiteral("write ") + QLatin1String(Ft8LogSecrets::kEqslKey)}
                  && !QJsonDocument(Ft8ToolConfig::toDocument({}, d.config())).toJson().contains("pa$$w0rd"),
              "only the changed secret is written, to the keychain and not to the settings");
    }
}

// Leaving the Logging page and coming back.
void typedSecretsStay()
{
    auto store = std::make_shared<Ft8Fake::MemoryStore>();
    Ft8LogSecrets secrets{store};
    Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, nullptr, &secrets);
    openPage(d, "Logging");
    find<QLineEdit>(d, "ft8CfgCloudlogKey")->setText(QStringLiteral("typed"));
    openPage(d, "Station");
    openPage(d, "Logging");
    check(find<QLineEdit>(d, "ft8CfgCloudlogKey")->text() == QLatin1String("typed"), "a key that was typed is still there after a look at another page");
}

QTreeWidgetItem* importRow(QWidget& w, const char* key)
{
    for (QTreeWidgetItemIterator it(find<QTreeWidget>(w, "ft8ImportList")); *it; ++it)
        if ((*it)->toolTip(0) == QLatin1String(key)) return *it;
    return nullptr;
}

void importFromWsjtx()
{
    QTemporaryDir dir;
    const QString path = Ft8WsjtxFixture::write(dir.filePath(QStringLiteral("WSJT-X.ini")), Ft8WsjtxFixture::contents());
    auto store = std::make_shared<Ft8Fake::MemoryStore>();
    store->values = {{QString::fromLatin1(Ft8LogSecrets::kCloudlogKey), QStringLiteral("old-key")},
                     {QString::fromLatin1(Ft8LogSecrets::kEqslKey), QStringLiteral("old-password")}};
    Ft8LogSecrets secrets{store};

    Ft8ConfigDialog d(configured(), QString(), QString(), nullptr, nullptr, nullptr, nullptr, nullptr, &secrets);
    openPage(d, "Transmit");
    find<QCheckBox>(d, "ft8CfgEnableAp")->setChecked(true);
    find<QLineEdit>(d, "ft8CfgMyGrid")->setText(QStringLiteral("fn42"));
    check(find<QPushButton>(d, "ft8CfgImport") != nullptr, "the button is there");
    d.openImport(path);
    QPointer<Ft8ImportDialog> import = d.findChild<Ft8ImportDialog*>();
    check(import && import->isVisible() && import->windowModality() == Qt::WindowModal, "the import opens over the settings");
    if (!import) return;
    auto* call = importRow(*import, "Configuration/MyCall");
    auto* watchdog = importRow(*import, "Configuration/TxWatchdog");
    auto* key = importRow(*import, "Configuration/CloudLogApiKey");
    auto* offset = importRow(*import, "Common/RxFreq");
    check(call && call->parent() && call->parent()->text(0) == QLatin1String("Station") && call->text(1) == QLatin1String("K5TST")
              && call->text(2) == QLatin1String("K5PTB") && call->checkState(0) == Qt::Checked
              && importRow(*import, "Configuration/MyGrid")->text(2) == QLatin1String("FN42"),
          "a setting under its page, with both values, checked; ours is what the pages hold now");
    check(key && key->checkState(0) == Qt::Unchecked && offset && !(offset->flags() & Qt::ItemIsUserCheckable), "a secret is not checked; one that could not be read has no box");
    auto* left = find<QTreeWidget>(*import, "ft8ImportLeft");
    check(left->isHidden() && !left->findItems(QStringLiteral("Configuration/AcceptUDPRequests"), Qt::MatchExactly).isEmpty(), "what is not imported, hidden at first");
    find<QPushButton>(*import, "ft8ImportShowLeft")->click();
    check(!left->isHidden(), "...and shown");
    auto* configurations = find<QComboBox>(*import, "ft8ImportConfiguration");
    configurations->setCurrentText(QStringLiteral("Field"));
    emit configurations->activated(configurations->currentIndex());
    check(importRow(*import, "Configuration/MyCall")->text(1) == QLatin1String("K1ABC") && configurations->currentText() == QLatin1String("Field"), "another configuration");
    configurations->setCurrentText(QStringLiteral("Home"));
    emit configurations->activated(configurations->currentIndex());
    find<QPushButton>(*import, "ft8ImportCancel")->click();
    Ft8Fake::settle(50);
    check(!import && find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("K5PTB"), "Cancel changes nothing");
    openPage(d, "Logging");
    find<QLineEdit>(d, "ft8CfgEqslPassword")->setText(QStringLiteral("typed-password"));
    openPage(d, "Transmit");

    d.openImport(path);
    import = d.findChild<Ft8ImportDialog*>();
    watchdog = importRow(*import, "Configuration/TxWatchdog");
    watchdog->setCheckState(0, Qt::Unchecked);
    importRow(*import, "Configuration/CloudLogApiKey")->setCheckState(0, Qt::Checked);
    find<QPushButton>(*import, "ft8ImportOk")->click();
    Ft8Fake::settle(50);
    check(find<QLineEdit>(d, "ft8CfgMyCall")->text() == QLatin1String("K5TST") && find<QLineEdit>(d, "ft8CfgMyGrid")->text() == QLatin1String("EM13AA")
              && find<QRadioButton>(d, "ft8CfgActivity7")->isChecked() && find<QRadioButton>(d, "ft8CfgDepthFast")->isChecked(),
          "the chosen settings are in the pages");
    check(find<QSpinBox>(d, "ft8CfgTxWatchdog")->value() == 6 && find<QCheckBox>(d, "ft8CfgEnableAp")->isChecked(), "one that was not chosen stays, and so do the edits before");
    check(find<QLabel>(d, "ft8CfgTitle")->text() == QLatin1String("Transmit"), "on the page that was open");
    check(d.findChildren<QLineEdit*>(QStringLiteral("ft8CfgMyCall")).size() == 1 && find<QTreeWidget>(d, "ft8CfgNav")->topLevelItemCount() == 4,
          "the pages are there once");
    check(find<QLineEdit>(d, "ft8CfgCloudlogKey")->text() == QLatin1String("FAKE-KEY-0000") && find<QLineEdit>(d, "ft8CfgEqslPassword")->text() == QLatin1String("typed-password")
              && store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("old-key"),
          "the chosen secret is on its page and not kept yet, and one that was typed stays");
    openPage(d, "Logging");
    check(find<QLineEdit>(d, "ft8CfgCloudlogKey")->text() == QLatin1String("FAKE-KEY-0000"), "...also after that page is opened");
    find<QLineEdit>(d, "ft8CfgLogOpCall")->setText(QStringLiteral("W5OP"));
    find<QPushButton>(d, "ft8CfgOk")->click();
    const Ft8ToolConfig c = d.config();
    check(d.result() == QDialog::Accepted && c.station.myCall == QLatin1String("K5TST") && c.decoder.mode == QLatin1String("FT4") && c.logging.opCall == QLatin1String("W5OP")
              && c.transmit.watchdogMinutes == 6 && !c.network.acceptRequests && c.frequencies.stations.size() == 2,
          "OK keeps them, those without a control too");
    check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("FAKE-KEY-0000")
              && store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("typed-password"),
          "and the secrets go to the keychain");

    {
        Ft8ConfigDialog cancelled(configured(), QString(), QString());
        cancelled.openImport(path);
        import = cancelled.findChild<Ft8ImportDialog*>();
        check(importRow(*import, "Configuration/CloudLogApiKey") == nullptr, "without a keychain there are no secrets");
        find<QPushButton>(*import, "ft8ImportOk")->click();
        find<QPushButton>(cancelled, "ft8CfgCancel")->click();
        check(cancelled.config() == configured(), "Cancel in the settings leaves everything as it was");
    }
    Ft8ConfigDialog e(configured(), QString(), QString());
    e.openImport(dir.filePath(QStringLiteral("none.ini")));
    import = e.findChild<Ft8ImportDialog*>();
    check(!find<QPushButton>(*import, "ft8ImportOk")->isEnabled() && find<QLabel>(*import, "ft8CfgError")->text().contains(QLatin1String("none.ini")),
          "a file that is not there is said, and there is nothing to import");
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
    typedPathIsReadWhenFinished();
    multithreadRoundTrip();
    savingPageRoundTrip();
    frequenciesAndRegionRoundTrip();
    prefillRules();
    territoryGuide();
    territoryCountsAndPicker();
    alertsPageRoundTrip();
    colorsPageRoundTrip();
    filtersPageRoundTrip();
    networkPageRoundTrip();
    transmitPageRoundTrip();
    txMacrosPage();
    loggingPageRoundTrip();
    contestPageRoundTrip();
    uploadSettings();
    typedSecretsStay();
    importFromWsjtx();

    return g_failures ? 1 : 0;
}

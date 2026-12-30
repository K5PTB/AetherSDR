// FT8/FT4 tool settings window (Ft8ConfigDialog): OK returns the edits, Cancel
// leaves the input, bad input blocks OK, and the
// radio only suggests an empty call and grid. No modal loop: the buttons are
// clicked programmatically.

#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "gui/CanonWindow.h"
#include "gui/Ft8ConfigDialog.h"
#include "models/Ft8Jt9Version.h"

#include <QApplication>
#include <QTemporaryDir>
#include <QCheckBox>
#include <QComboBox>
#include <QFile>
#include <QLabel>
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
                             "ft8CfgHideAp"};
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
                              "ft8CfgShowDistance", "ft8CfgShowAzimuth", "ft8CfgEraseOnBand",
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
                  && c.display.eraseOnBandChange && c.decoder.hideAp,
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
    // The group needs a jt9 from WSJT-X 3.0.2: fixed answers for fake paths, not the real install.
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-302"), {3, 0, 2});
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-300"), {3, 0, 0});
    Ft8Jt9Version::setCachedForTest(QStringLiteral("/fake/jt9-unknown"), {});
    Ft8ToolConfig cfg = configured();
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
    // RFC #8044 condition 1: a release outside those checked, or an unknown one, is marked not supported; 3.0.0 is not.
    check(find<QLabel>(d, "ft8CfgJt9Version")->text().contains(QLatin1String("not supported (use WSJT-X 3.0.0, 3.0.1, 3.0.2 and 3.2.0)")),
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

    return g_failures ? 1 : 0;
}

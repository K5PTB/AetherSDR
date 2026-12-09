// FT8 PoC settings window (Ft8ConfigDialog): OK returns the edits, Cancel
// leaves the input, bad input blocks OK, unbuilt controls are disabled, and the
// radio only suggests an empty call and grid. No modal loop: the buttons are
// clicked programmatically.

#include "TestSettingsProfile.h"
#include "core/AppSettings.h"
#include "gui/Ft8ConfigDialog.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSpinBox>
#include <QTableWidget>
#include <QTreeWidget>
#include <cstdio>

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
        find<QPushButton>(d, "ft8CfgOk")->click();
        check(d.result() == QDialog::Accepted && d.config().decoder.rxOffsetHz == 2210
                  && d.config().decoder.disableWaterfallClicks,
              "the Rx offset and Disable clicks come back");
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

void notYetControlsAreDisabled()
{
    Ft8ConfigDialog d(configured(), QString(), QString());
    check(!find<QComboBox>(d, "ft8CfgConfiguration")->isEnabled(), "the Configuration combo is disabled");
    bool sawDisabledCombo = false, sawDisabledCheck = false;
    for (auto* c : d.findChildren<QComboBox*>())
        sawDisabledCombo |= !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet"));
    for (auto* c : d.findChildren<QCheckBox*>())
        sawDisabledCheck |= !c->isEnabled() && c->text() == QLatin1String("Use multithreaded FT8 decoder");
    check(sawDisabledCombo, "a sample combo (IARU Region) is disabled with the not-yet tooltip");
    check(sawDisabledCheck, "a sample check box (Use multithreaded FT8 decoder) is disabled");
    check(find<QCheckBox>(d, "ft8CfgEnableAp")->isEnabled() && find<QLineEdit>(d, "ft8CfgMyCall")->isEnabled(),
          "the wired controls are enabled");
    bool pageMarked = false;
    for (auto* it : d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Filters (not yet)"),
                                                                       Qt::MatchRecursive))
        pageMarked |= it != nullptr;
    check(pageMarked, "an unbuilt page is listed as \"(not yet)\"");
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Decode Lists (not yet)"),
                                                              Qt::MatchRecursive).isEmpty(),
          "the Decode Lists page is no longer marked not yet");
    check(d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Colors (not yet)"),
                                                              Qt::MatchRecursive).isEmpty()
              && !d.findChildren<QTreeWidget*>().value(0)->findItems(QStringLiteral("Colors"),
                                                                     Qt::MatchRecursive).isEmpty(),
          "the Colors page is built: listed without \"(not yet)\"");
    int disabledOnDecodeLists = 0;
    for (const char* t : {"Tx messages to Rx frequency window", "Highlight DX Call in message",
                          "Highlight DX Grid in message", "Show U.S. States in messages with grid",
                          "Map Grid locator to U.S. State"})
        for (auto* c : d.findChildren<QCheckBox*>())
            if (c->text() == QLatin1String(t) && !c->isEnabled() && c->toolTip().contains(QLatin1String("Not yet")))
                ++disabledOnDecodeLists;
    check(disabledOnDecodeLists == 5, "the transmit and state options stay disabled with the not-yet tooltip");
}

void colorsPageRoundTrip()
{
    // Two rules start with a colour of their own; "Default" restores only the selected one.
    Ft8PocConfig start = configured();
    start.highlight.rules[7].color = QStringLiteral("#123456");   // New DXCC
    start.highlight.rules[8].color = QStringLiteral("#654321");   // New DXCC on Band
    Ft8ConfigDialog d(start, QString(), QString());
    auto* table = find<QTableWidget>(d, "ft8CfgRules");
    check(table && table->rowCount() == 16, "the Colors page lists the 16 rules");
    check(table->item(0, 0)->text() == QLatin1String("My Call in message")
              && table->item(15, 0)->text() == QLatin1String("Transmitted message"),
          "the rules are in WSJT-X's Default 1 order");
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

    check(table->columnCount() == 2 && table->item(7, 1)->background().color() == QColor(0x12, 0x34, 0x56),
          "each rule row has one colour swatch");
    check(find<QPushButton>(d, "ft8CfgRuleColor")->isEnabled() && find<QPushButton>(d, "ft8CfgRuleDefault")->isEnabled(),
          "the Color and Default buttons are enabled");

    // Disable the first rule, move the third up, restore a colour, set an option.
    table->item(0, 0)->setCheckState(Qt::Unchecked);
    table->selectRow(2);   // "New Continent on Band"
    find<QPushButton>(d, "ft8CfgRuleUp")->click();
    table->selectRow(7);   // "New DXCC"
    find<QPushButton>(d, "ft8CfgRuleDefault")->click();
    find<QCheckBox>(d, "ft8CfgHlByMode")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHlOnlyFields")->setChecked(true);
    find<QCheckBox>(d, "ft8CfgHl73")->setChecked(false);
    find<QLineEdit>(d, "ft8CfgLotwUrl")->setText(QStringLiteral("http://example.invalid/lotw.csv"));
    find<QSpinBox>(d, "ft8CfgLotwDays")->setValue(30);
    find<QPushButton>(d, "ft8CfgOk")->click();
    const Ft8PocConfig::Highlight& h = d.config().highlight;
    check(!h.rules[0].enabled && h.rules[0].key == QLatin1String("myCall"), "OK returns a disabled rule");
    check(h.rules[1].key == QLatin1String("continentBand") && h.rules[2].key == QLatin1String("continent"),
          "OK returns the moved rule order");
    check(h.rules[7].key == QLatin1String("dxcc") && h.rules[7].color == QLatin1String("#ff00ff"),
          "OK returns the rule's Default 1 colour after Default");
    check(h.rules[8].key == QLatin1String("dxccBand") && h.rules[8].color == QLatin1String("#654321"),
          "Default leaves the other rules' colours alone");
    check(h.byMode && h.onlyFields && !h.also73 && h.lotwUrl == QLatin1String("http://example.invalid/lotw.csv")
              && h.lotwDays == 30,
          "OK returns the options, the LoTW URL and the age");

    // Reset to Default 2.
    Ft8ConfigDialog d2(configured(), QString(), QString());
    find<QPushButton>(d2, "ft8CfgReset2")->click();
    find<QPushButton>(d2, "ft8CfgOk")->click();
    check(d2.config().highlight.rules == Ft8PocConfig::Highlight::scheme2()
              && d2.config().highlight.rules[0].key == QLatin1String("lotw"),
          "Reset Highlighting to Default 2");
    Ft8ConfigDialog d3(d2.config(), QString(), QString());
    find<QPushButton>(d3, "ft8CfgReset1")->click();
    find<QPushButton>(d3, "ft8CfgOk")->click();
    check(d3.config().highlight.rules == Ft8PocConfig::Highlight::scheme1(), "Reset Highlighting to Default 1");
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
    notYetControlsAreDisabled();
    colorsPageRoundTrip();
    prefillRules();

    return g_failures ? 1 : 0;
}

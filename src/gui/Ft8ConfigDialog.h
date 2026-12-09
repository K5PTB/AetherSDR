#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool's settings window, laid out
// like WSJT-X's (same pages, same labels) on the style guide's CanonWindow,
// with Radio Setup's search + navigation + page chrome. What works is enabled;
// the rest is shown at WSJT-X's defaults, disabled and marked "not yet".
// Edits a copy: config() is the input until OK, then the validated result.

#include "CanonWindow.h"
#include "models/Ft8PocConfig.h"

#include <QFont>
#include <QHash>

#include <array>

class QButtonGroup;
class QCheckBox;
class QListWidget;
class QTableWidget;
class QLabel;
class QPushButton;
class QLineEdit;
class QSpinBox;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace AetherSDR {

class DxccColorProvider;
class Ft8LotwUsers;

class Ft8ConfigDialog : public CanonWindow {
    Q_OBJECT
public:
    // An empty call or grid in `current` is prefilled from the radio (radioCall,
    // gpsGrid) and saved only if the operator presses OK.
    // `dxcc` and `lotw` (both optional) give the Colors page its Rescan ADIF Log
    // and Fetch Now buttons; without them those two stay disabled.
    Ft8ConfigDialog(const Ft8PocConfig& current, const QString& radioCall,
                    const QString& gpsGrid, QWidget* parent = nullptr,
                    DxccColorProvider* dxcc = nullptr, Ft8LotwUsers* lotw = nullptr);

    // The input until OK has been accepted, then the edited, normalized result.
    Ft8PocConfig config() const { return m_result; }

private:
    void onOk();
    bool fail(QTreeWidgetItem* page, QLabel* error, const QString& text, QWidget* field);
    QWidget* buildStationPage(const QString& radioCall, const QString& gpsGrid);
    QWidget* buildDecoderPage();
    QWidget* buildDecodeListsPage();
    QWidget* buildWaterfallPage();
    QWidget* buildColorsPage();
    QWidget* buildFiltersPage();
    void syncFilterHighlights();
    void refreshRuleTable(int select);
    void chooseRuleColor();
    void defaultRuleColor();
    void moveRule(int delta);
    QTreeWidgetItem* addPage(QTreeWidgetItem* category, const QString& name,
                             const QString& keywords, QWidget* content, bool notYet);

    Ft8PocConfig m_result;
    QTreeWidget* m_nav{nullptr};
    QLabel* m_pageTitle{nullptr};
    QStackedWidget* m_pages{nullptr};
    QTreeWidgetItem* m_firstMatch{nullptr};
    QTreeWidgetItem* m_stationPage{nullptr};
    QTreeWidgetItem* m_decoderPage{nullptr};
    QTreeWidgetItem* m_decodeListsPage{nullptr};
    QTreeWidgetItem* m_waterfallPage{nullptr};
    QTreeWidgetItem* m_colorsPage{nullptr};
    QTreeWidgetItem* m_filtersPage{nullptr};

    QLineEdit* m_myCall{nullptr};
    QLineEdit* m_myGrid{nullptr};
    QCheckBox* m_autoGrid{nullptr};
    QLabel* m_callError{nullptr};
    QLabel* m_gridError{nullptr};
    QButtonGroup* m_depth{nullptr};
    QCheckBox* m_enableAp{nullptr};
    QSpinBox* m_rxOffset{nullptr};
    QCheckBox* m_disableClicks{nullptr};
    QLineEdit* m_jt9Path{nullptr};
    QSpinBox* m_startHz{nullptr};
    QSpinBox* m_endHz{nullptr};
    QLabel* m_rangeError{nullptr};
    QCheckBox* m_reduceFalse{nullptr};
    QCheckBox* m_hideAp{nullptr};
    // Decode Lists
    QCheckBox* m_showDxcc{nullptr};
    QCheckBox* m_insertBlank{nullptr};
    QCheckBox* m_detailedBlank{nullptr};
    QCheckBox* m_fromTop{nullptr};
    QCheckBox* m_principalPrefix{nullptr};
    QCheckBox* m_dxccAll{nullptr};
    QCheckBox* m_miles{nullptr};
    QCheckBox* m_showDistance{nullptr};
    QCheckBox* m_showAzimuth{nullptr};
    QCheckBox* m_eraseOnBand{nullptr};
    QCheckBox* m_alternateErase{nullptr};
    QPushButton* m_fontButton{nullptr};
    QLabel* m_fontLabel{nullptr};
    // Colors
    DxccColorProvider* m_dxcc{nullptr};
    Ft8LotwUsers* m_lotw{nullptr};
    QList<Ft8PocConfig::Highlight::Rule> m_rules;   // the list being edited
    QTableWidget* m_ruleTable{nullptr};
    QCheckBox* m_hlByMode{nullptr};
    QCheckBox* m_hlWae{nullptr};
    QCheckBox* m_hlOnlyFields{nullptr};
    QCheckBox* m_hl73{nullptr};
    QLineEdit* m_lotwUrl{nullptr};
    QSpinBox* m_lotwDays{nullptr};
    // Filters
    QCheckBox* m_hideListOn{nullptr};
    QCheckBox* m_showOnlyOn{nullptr};
    QCheckBox* m_alwaysPassOn{nullptr};
    QListWidget* m_hideList{nullptr};
    QListWidget* m_showOnly{nullptr};
    QListWidget* m_alwaysPass{nullptr};
    QListWidget* m_ignoreList{nullptr};
    QCheckBox* m_callingOnly{nullptr};
    QCheckBox* m_twoDays{nullptr};
    QCheckBox* m_cqOnly{nullptr};
    QCheckBox* m_hideWorkedBand{nullptr};
    QCheckBox* m_hideWorkedToday{nullptr};
    QCheckBox* m_hideIgnored{nullptr};
    std::array<QLineEdit*, 4> m_territory{};
    std::array<QCheckBox*, 4> m_hideTerritory{};
    QHash<QString, QCheckBox*> m_hideContinents;   // by continent code
    QHash<QString, QCheckBox*> m_filterHl;         // the highlight items, by rule key
    QFont m_font;
    QString m_fontFamily;
    int m_fontPt = 0;
};

} // namespace AetherSDR

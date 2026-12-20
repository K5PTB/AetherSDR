// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool's settings window, laid out
// like WSJT-X's (same pages, same labels) on the style guide's CanonWindow,
// with Radio Setup's search + navigation + page chrome. What works is enabled;
// the rest is shown at WSJT-X's defaults, disabled and marked "not yet".
// Edits a copy: config() is the input until OK, then the validated result.

#include "CanonWindow.h"
#include "models/Ft8MacroCheck.h"
#include "models/Ft8PocConfig.h"

#include <QFont>
#include <QHash>

#include <array>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QTimer;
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

class CtyDatParser;
class DxccColorProvider;
class Ft8AlertPlayer;
class Ft8LotwUsers;
class Ft8LogSecrets;
class Ft8Cloudlog;

class Ft8ConfigDialog : public CanonWindow {
    Q_OBJECT
public:
    // An empty call or grid in `current` is prefilled from the radio (radioCall,
    // gpsGrid) and saved only if the operator presses OK.
    // `dxcc` and `lotw` (both optional) give the Colors page its Rescan ADIF Log
    // and Fetch Now buttons; without them those two stay disabled.
    // `cty` (optional; else the one of `dxcc`) is the country list behind the
    // Filters page's "Country names..." and its "matches N entities".
    // `secrets` (optional) holds the Cloudlog / Wavelog API key and the eQSL password, which are in the
    // keychain and not in the config: their fields show them and OK stores a change. Without it those
    // two fields are off.
    Ft8ConfigDialog(const Ft8PocConfig& current, const QString& radioCall,
                    const QString& gpsGrid, QWidget* parent = nullptr,
                    DxccColorProvider* dxcc = nullptr, Ft8LotwUsers* lotw = nullptr,
                    const CtyDatParser* cty = nullptr, Ft8LogSecrets* secrets = nullptr);

    // The input until OK has been accepted, then the edited, normalized result.
    Ft8PocConfig config() const { return m_result; }

    // The overt "Import from WSJT-X..." step (item 18): opens the import window on `path` (empty: WSJT-X's own
    // file for this platform). Its OK brings the accepted rows into THIS window's pending values (every page is
    // rebuilt from them) and, for the two secrets, into the API key and password fields; nothing is stored
    // until OK here. The window is a child named "Ft8WsjtxImportDialog", window-modal and not exec()'d.
    void openWsjtxImport(const QString& path = QString());

    // Cancel (and Escape) leave config() at the input.
    void reject() override;

    // The encoder the Tx Macros page checks a macro with. The default runs WSJT-X's ft8code
    // from the folder of the jt9 in use; a test supplies its own.
    void setMacroEncoder(Ft8MacroEncoder encoder);
    // The last check of the Tx Macros list (OK runs it): one verdict per macro, in list order.
    QList<Ft8MacroVerdict> macroVerdicts() const { return m_macroVerdicts; }

private:
    void onOk();
    // Every control's value on top of m_result; false (and the reason) when a Frequencies cell cannot be read.
    bool gather(Ft8PocConfig* out, QString* tableError) const;
    void buildPages();
    void forgetPageControls();
    bool fail(QTreeWidgetItem* page, QLabel* error, const QString& text, QWidget* field);
    QWidget* buildStationPage(const QString& radioCall, const QString& gpsGrid);
    QWidget* buildDecoderPage();
    QWidget* buildDecodeListsPage();
    QWidget* buildWaterfallPage();
    QWidget* buildColorsPage();
    QWidget* buildFiltersPage();
    QWidget* buildAlertsPage();
    QWidget* buildFrequenciesPage();
    QWidget* buildTransmitPage();
    QWidget* buildMacrosPage();
    void checkMacros();
    QStringList macroTexts() const;
    QWidget* buildSavingPage();
    QWidget* buildNetworkPage();
    QWidget* buildLoggingPage();
    QWidget* buildContestPage();
    void syncContestControls();
    void syncNetworkControls();
    void addFrequencyRow(const Ft8FrequencyItem& item);
    void applyFrequencyFilter();
    void addStationRow(const Ft8StationItem& item);
    // The tables as lists; false (and the reason) when a cell cannot be read.
    bool readFrequencies(QList<Ft8FrequencyItem>* out, QString* error) const;
    bool readStations(QList<Ft8StationItem>* out, QString* error) const;
    void updateTerritoryCounts();
    void showCountryNames();
    void syncFilterHighlights();
    void refreshRuleTable(int select);
    void chooseRuleColor();
    void defaultRuleColor();
    void moveRule(int delta);
    QTreeWidgetItem* addPage(QTreeWidgetItem* category, const QString& name,
                             const QString& keywords, QWidget* content, bool notYet);

    Ft8PocConfig m_result;
    Ft8PocConfig m_original;           // the input: what Cancel returns
    QString m_radioCall;
    QString m_gpsGrid;
    QLineEdit* m_search{nullptr};
    QPushButton* m_importButton{nullptr};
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
    QTreeWidgetItem* m_alertsPage{nullptr};
    QTreeWidgetItem* m_frequenciesPage{nullptr};
    QTreeWidgetItem* m_savingPage{nullptr};
    QTreeWidgetItem* m_networkPage{nullptr};
    QTreeWidgetItem* m_loggingPage{nullptr};
    QTreeWidgetItem* m_contestPage{nullptr};

    // Special Operating Activity (item 14)
    QButtonGroup* m_activityGroup{nullptr};
    QLineEdit* m_fdExch{nullptr};
    QLineEdit* m_rttyExch{nullptr};
    QCheckBox* m_contestIndividual{nullptr};
    QLineEdit* m_contestName{nullptr};
    QLabel* m_contestError{nullptr};
    QLabel* m_contestNote{nullptr};
    QCheckBox* m_superFox{nullptr};      // disabled: SuperFox is out of this tool
    QCheckBox* m_logSpecOp{nullptr};

    QLineEdit* m_myCall{nullptr};
    QLineEdit* m_myGrid{nullptr};
    QCheckBox* m_autoGrid{nullptr};
    QComboBox* m_region{nullptr};
    QLabel* m_callError{nullptr};
    QLabel* m_gridError{nullptr};
    QButtonGroup* m_depth{nullptr};
    QCheckBox* m_enableAp{nullptr};
    QSpinBox* m_rxOffset{nullptr};
    QCheckBox* m_disableClicks{nullptr};
    QCheckBox* m_labelDoubleClick{nullptr};
    QLineEdit* m_jt9Path{nullptr};
    QLabel* m_jt9Version{nullptr};     // the WSJT-X release behind that jt9, read-only
    QSpinBox* m_startHz{nullptr};
    QSpinBox* m_endHz{nullptr};
    QLabel* m_rangeError{nullptr};
    QCheckBox* m_reduceFalse{nullptr};
    QCheckBox* m_hideAp{nullptr};
    QCheckBox* m_mtEnabled{nullptr};
    QComboBox* m_mtThreads{nullptr};
    QComboBox* m_mtCycles{nullptr};
    QComboBox* m_mtSensitivity{nullptr};
    QComboBox* m_mtStart{nullptr};
    QComboBox* m_mtRxSens{nullptr};
    QCheckBox* m_mtWideDx{nullptr};
    QCheckBox* m_mtHideDupes{nullptr};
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
    QCheckBox* m_txToRxPane{nullptr};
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
    QCheckBox* m_hlAllFrom{nullptr};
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
    QCheckBox* m_forWaitAndPounce{nullptr};
    QCheckBox* m_ignoreWorkedBand{nullptr};
    QCheckBox* m_ignoreWorkedToday{nullptr};
    QCheckBox* m_ignoreIgnored{nullptr};
    QCheckBox* m_hideWorkedBand{nullptr};
    QCheckBox* m_hideWorkedToday{nullptr};
    QCheckBox* m_hideIgnored{nullptr};
    std::array<QLineEdit*, 4> m_territory{};
    std::array<QLabel*, 4> m_territoryCount{};
    const CtyDatParser* m_cty{nullptr};
    std::array<QCheckBox*, 4> m_hideTerritory{};
    QHash<QString, QCheckBox*> m_hideContinents;   // by continent code
    QHash<QString, QCheckBox*> m_filterHl;         // the highlight items, by rule key
    // Alerts
    QCheckBox* m_alertsEnabled{nullptr};
    QHash<QString, QCheckBox*> m_alertCategories;   // by category key
    QLineEdit* m_alertWanted{nullptr};
    QPushButton* m_alertsTest{nullptr};
    QLabel* m_alertsError{nullptr};
    Ft8AlertPlayer* m_alertPlayer{nullptr};         // made by the first Test
    // Frequencies and Transmit
    QComboBox* m_freqFilter{nullptr};
    QTableWidget* m_freqTable{nullptr};
    QTableWidget* m_stationTable{nullptr};
    QLabel* m_freqError{nullptr};
    QCheckBox* m_monitorLast{nullptr};
    QSpinBox* m_txWatchdog{nullptr};
    QCheckBox* m_tuneWatchdog{nullptr};
    QSpinBox* m_tuneWatchdogS{nullptr};
    QCheckBox* m_disableAfter73{nullptr};
    QCheckBox* m_cwIdAfter73{nullptr};     // disabled: WSJT-X sends no CW ID in FT8 or FT4
    QSpinBox* m_cwIdInterval{nullptr};
    QCheckBox* m_quickCall{nullptr};
    QCheckBox* m_forceCall1st{nullptr};
    QCheckBox* m_allowTxQsy{nullptr};
    QCheckBox* m_pwrTxMemory{nullptr};
    QCheckBox* m_pwrTuneMemory{nullptr};
    QCheckBox* m_rxToTx{nullptr};
    QCheckBox* m_clearDxCall{nullptr};
    QCheckBox* m_clearDxGrid{nullptr};
    QCheckBox* m_singleDecode{nullptr};
    QCheckBox* m_progressRed{nullptr};
    QCheckBox* m_altBindings{nullptr};
    QCheckBox* m_seqAuto{nullptr};
    QComboBox* m_seqRespond{nullptr};
    QCheckBox* m_waitFeatures{nullptr};
    QCheckBox* m_seqHold{nullptr};
    QCheckBox* m_seqTxFirst{nullptr};
    QDoubleSpinBox* m_txDelay{nullptr};
    QComboBox* m_encoder{nullptr};
    // Tx Macros
    QListWidget* m_macros{nullptr};
    QLabel* m_macrosNote{nullptr};
    QTimer* m_macroTimer{nullptr};
    Ft8MacroEncoder m_macroEncoder;
    QList<Ft8MacroVerdict> m_macroVerdicts;
    QTreeWidgetItem* m_macrosPage{nullptr};
    // Saving
    QButtonGroup* m_saveWav{nullptr};      // ids are Saving::Wav
    QButtonGroup* m_allTxt{nullptr};       // ids are Saving::AllTxt
    QCheckBox* m_removeOld{nullptr};
    QLineEdit* m_saveDir{nullptr};
    QLineEdit* m_allTxtDir{nullptr};
    QLabel* m_saveError{nullptr};
    // Network Services
    QLineEdit* m_udpServer{nullptr};
    QSpinBox* m_udpPort{nullptr};
    QListWidget* m_udpInterfaces{nullptr};
    QSpinBox* m_udpTtl{nullptr};
    QCheckBox* m_acceptUdp{nullptr};
    QCheckBox* m_notifyUdp{nullptr};
    QCheckBox* m_restoreUdp{nullptr};
    QCheckBox* m_pskEnabled{nullptr};
    QCheckBox* m_pskTcp{nullptr};
    QString m_pskHost;    // the hidden PSK Reporter host and port, passed through
    int m_pskPort = 0;
    QLabel* m_networkError{nullptr};
    // Logging
    Ft8LogSecrets* m_secrets{nullptr};
    Ft8Cloudlog* m_cloudlog{nullptr};
    QCheckBox* m_promptLog{nullptr};
    QCheckBox* m_autoLog{nullptr};
    QCheckBox* m_contestingOnly{nullptr};
    QLineEdit* m_opCall{nullptr};
    QCheckBox* m_logRtty{nullptr};
    QCheckBox* m_dbComments{nullptr};
    QCheckBox* m_log4{nullptr};
    QCheckBox* m_addToAppLog{nullptr};
    QCheckBox* m_zz00{nullptr};
    QCheckBox* m_cloudEnabled{nullptr};
    QLineEdit* m_cloudUrl{nullptr};
    QLineEdit* m_cloudKey{nullptr};
    QSpinBox* m_cloudStation{nullptr};
    QPushButton* m_cloudTest{nullptr};
    QLabel* m_cloudResult{nullptr};
    QCheckBox* m_eqslEnabled{nullptr};
    QLineEdit* m_eqslUser{nullptr};
    QLineEdit* m_eqslPass{nullptr};
    QLineEdit* m_eqslNick{nullptr};
    QCheckBox* m_n1mmEnabled{nullptr};
    QLineEdit* m_n1mmServer{nullptr};
    QSpinBox* m_n1mmPort{nullptr};
    QLabel* m_loggingError{nullptr};
    QFont m_font;
    QString m_fontFamily;
    int m_fontPt = 0;
};

} // namespace AetherSDR

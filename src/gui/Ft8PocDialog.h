// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): Tools -> FT8/FT4, a workspace window on
// the style guide's CanonWindow. Four panes in resizable splitters (the audio
// waterfall with decoded callsigns on their signals, a map of the stations
// heard, band activity grouped by slot, and the QSO pane: messages to or from
// the operator). The header carries Start/Stop, the mode, the slot clock, File, Settings and a warning chip
// beside the title. Below the panes, the QSO controls (Ft8QsoPanel: controls, Tx1-Tx6, the QRZ card) drive the
// transmit engine (Ft8TxController).

#include "CanonWindow.h"
#include "core/PskReporterClient.h"
#include "models/Ft8Alerts.h"
#include "models/Ft8DecodeFilter.h"
#include "models/Ft8FalseDecodeFilter.h"
#include "models/Ft8Highlighter.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8Log.h"
#include "models/Ft8UdpMessages.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8TxController.h"

#include <QHash>
#include <QJsonObject>
#include <QPointer>
#include <QSet>
#include <QVector>

#include <limits>
#include <memory>

class QAction;
class QCheckBox;
class QComboBox;
class QEvent;
class QHideEvent;
class QKeyEvent;
class QLabel;
class QDoubleSpinBox;
class QFrame;
class QPushButton;
class QShowEvent;
class QSlider;
class QSpinBox;
class QSplitter;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QToolButton;

namespace AetherSDR {

class CtyDatParser;
class DxccColorProvider;
class Ft8LotwUsers;
class Ft8AlertPlayer;
class Ft8PskReporterSpotter;
class Ft8SlotClock;
class Ft8UdpServer;
class Ft8CabrilloLog;
class Ft8CabrilloLogWindow;
class Ft8FoxCallersTable;
class Ft8FoxLogWindow;
class Ft8InputMeter;
class Ft8QsoLogger;
class Ft8LogSecrets;
class Ft8LogQsoDialog;
class Ft8QsoPanel;
class Ft8TxControllerPort;
class Ft8WaterfallWidget;
class WarningChip;
class MapDisplayWidget;
struct Ft8Highlight;
struct Ft8Message;
struct Ft8PocConfig;

class Ft8PocDialog : public CanonWindow {
    Q_OBJECT
public:
    Ft8PocDialog(Ft8Jt9PocModel* model, DxccColorProvider* dxcc, QWidget* parent = nullptr);
    ~Ft8PocDialog() override;

    // A map marker's and path's colour: the rule's, made readable on the dark basemap; with no rule, the decode
    // tables' text colour (color.canon.ink), as on the waterfall. It was the theme's blue, which read as the default
    // New Call colour for a station already worked (Paul, 2026-12-19).
    static QColor mapMarkerColor(const QColor& ruleColor);

    void refreshSlice();
    // The header chip's whole text (empty: nothing to warn of).
    QString warningText() const;
    // The transmit engine (not owned; it must outlive this window's use of it). Null: receive only.
    void setTxController(Ft8TxController* controller);
    // Decoding starts when the window opens, unless it is running already.
    void startMonitoringAtOpen();
    // The PSK Reporter subscription behind the map's "Sent" view (not owned; null: that view is empty, and
    // nothing ever contacts the service). The window starts it with My Call when it opens, stops it when it
    // closes, and restarts it when My Call changes.
    void setHeardByClient(PskReporterClient* client);

    // ---- automation support (sprint item 17) ----
    // The read-only state snapshot behind `get ft8`: selector "" (a summary), decodes, qso, tx, config or
    // slots; `limit` bounds the decodes and slots listed. Changes nothing.
    QJsonObject automationSnapshot(const QString& selector, int limit) const;
    // WSJT-X's File > Open / "Decode remaining files in directory": a file, a folder, or a file and the
    // ones after it. False with `error` when refused (not running, transmitting, a bad name).
    bool replayFiles(const QString& path, bool all, QString* error);
    // `ft8 inject`: a simulated decode through the receive path. It reaches no file, spot, UDP client, map
    // or real log (Ft8PocDecode::simulated).
    bool injectDecode(const Ft8Jt9PocModel::Injection& injection, QString* error);
    // The map's "Sent" view: the reports of My Call's signal (the client's spots, as `spotsUpdated` hands them).
    void onHeardBySpots(const QVector<PskReporterSpot>& spots);
    // The slot (epoch ms) of my latest over: "Live" in Sent shows the reports of that transmission.
    void noteMyOver(qint64 slotStartMs);
    PskReporterClient* heardByClientForTest() const { return m_heardByClient; }
    // The band the map shows: the slice's. With no slice (tests), the band set here; empty: none.
    void setMapBandWithoutSlice(const QString& band);

signals:
    // The band selector (or "Monitor returns to last used frequency") wants the
    // FT8 tool's slice on this dial frequency (MHz) and mode. MainWindow tunes it
    // through its usual tune path; the dialog never touches the slice itself.
    void tuneRequested(double mhz, const QString& mode);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    QWidget* buildHeaderBar();
    void buildStationControls();
    QWidget* buildBottomStrip();
    // A problem for the header's chip (and the log); an empty text clears it.
    void showWarning(const QString& text);
    QWidget* makeCard(const QString& title, QLabel** subtitle, QWidget* content,
                      const QList<QWidget*>& headerRight = {});
    // The two main splitters' positions, kept as the first pane's share of the whole (so a window of
    // another size does not collapse a pane), in AppSettings next to the geometry key.
    void restoreSplitters();
    void saveSplitters();
    void onRunningChanged(bool running);
    void onSlotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding);
    void onDecoded(const Ft8PocDecode& decode);
    void onStageFinished(int slotUtc, int stage, int decodes, double startS, double doneS);
    void tick();
    void applyMyGrid();
    void openSettings();
    // The band selector: the preferred FT8 rows for the IARU region, then the others.
    void rebuildBandCombo();
    void syncBandCombo(SliceModel* slice);
    void onBandActivated(int index);
    void onModeActivated(int index);
    // The mode change of the Mode combo and of a UDP Configure request. False when it is refused
    // (transmitting).
    bool switchMode(const QString& name);
    void applyMode();
    void startMonitoring();
    // Every retune the window makes itself goes through here: tuneRequested, then what it means for
    // an armed transmit session (WSJT-X band_changed, mainwindow.cpp:12090-12100).
    void requestRetune(double mhz);
    bool txBusy() const;
    void pushTxSettings();
    void onPanelSequencingChanged();
    void onPanelTxOffset(int hz);
    void onPanelRxOffset(int hz);
    void onDecodeDoubleClicked(QTableWidget* table, int row);
    void onLabelDoubleClicked(qint64 slotStartMs, const QString& call, int hz);
    // The bridge's doubleClickRow: the same with the controller the bridge captured (null: no TX permission).
    void onDecodeDoubleClicked(QTableWidget* table, int row, const std::shared_ptr<TxController>& controller);
    void onReplayChanged(bool on, const QString& text);
    void openReplayFile(bool all);
    void openReplayFolder();
    void rememberDial();
    // The waterfall's live look controls: the Display panel and the Calls chip.
    QFrame* buildDisplayPanel();
    void showDisplayPanel();
    void syncDisplayControls();
    void onRxGainMoved(int db);
    void noteTransmitted(const QString& message);
    QToolButton* m_qsoClearChip{nullptr};   // the RX Frequency card's own Clear
    void showRxGain();
    void syncFilterChips();
    void updateBandOffList();
    void onDisplayChanged();
    void applyWaterfallConfig(const Ft8PocConfig& cfg);
    void flushSave();
    // The map's Display panel: age-out, which stations, callsign labels.
    QFrame* buildMapPanel();
    void showMapPanel();
    void syncMapControls();
    void onMapDisplayChanged();
    void refreshMap();
    void setMapNear(bool near);

    // The WSJT-X UDP server (Network Services page): Status from the tool's state, requests back.
    void updatePskStation(const QString& band);
    void sendUdpStatus();
    void onUdpClear(int window);
    void onUdpHighlight(const QString& call, const QColor& background, const QColor& foreground, bool lastOnly);
    void onUdpLocation(const QString& grid);
    // Reply, HaltTx, FreeText and Configure: acted on as the clicks they stand for.
    void onUdpReply(const AetherSDR::Ft8Udp::Request& reply);
    void onUdpHaltTx(bool autoOnly);
    void onUdpFreeText(const QString& text, bool send);
    void onUdpConfigure(const AetherSDR::Ft8Udp::Request& configure);
    // "Notify on accepted UDP request" and "Accepted UDP request restores window" (mainwindow.cpp:13303-13311).
    void bringForward();
    // Logging: a QSO to log (the dialog, or straight to the log), what OK does, and the settings.
    void onLogQsoRequested(const AetherSDR::Ft8QsoComplete& qso, bool automatic);
    void startLogging(const AetherSDR::Ft8QsoComplete& qso, bool automatic);
    void onQsoAccepted(const AetherSDR::Ft8LogQso& qso, const Ft8PocConfig::Logging::Remember& remember,
                       bool storeRemember, bool simulated = false);
    void applyLoggingConfig();
    // The special operating activity (item 14): the header's indicator, and the contest log (File menu).
    void updateActivityIndicator();
    void showCabrilloLog();
    void exportCabrillo();
    void resetCabrillo();
    // Fox (item 15)
    void showFoxLog();
    void exportFoxLog();
    void resetFoxLog();
    void refreshFox();
    void feedFox(const Ft8PocDecode& d);

    // Decode Lists settings: the tables' columns, font, rows and separators.
    void applyDisplayConfig();
    // The decode tables' column widths: measured from the font (never from the contents), the operator's own
    // when he has dragged one, and the Message column filling what the others leave.
    int tableIndex(const QTableWidget* t) const;
    QVector<int> defaultColumnWidths(const QTableWidget* t) const;
    QString columnSignature() const;
    void applyColumnWidths(QTableWidget* t);
    void fitMessageColumn(QTableWidget* t);
    void saveColumnWidths();
    void presentHeader(int slotUtc);
    void onEraseClicked(bool rightClick);
    void eraseActivityTable();
    void eraseActivity();
    void eraseQso();
    void onRxOffsetClicked(int hz);
    void updateRxSubtitle();
    void addQsoHeader(const Ft8PocDecode& d);
    void presentQsoHeaders();
    void keepTopSlotInView();

    // Band activity: a header row per slot, decodes under their own slot.
    int endOfSlot(int slotUtc) const;
    int addRow(QTableWidget* table, int row, const QStringList& cells, const QColor& color, bool header,
               bool follow = true);
    QStringList decodeCells(const Ft8PocDecode& d, const Ft8Message& msg) const;
    // The Colors page: one classifier for the tables, the map and the waterfall labels.
    Ft8HighlightContext highlightContext(const Ft8PocDecode& d) const;
    Ft8Highlight highlightFor(const Ft8PocDecode& d) const;
    // The alert a decode earns is held until its stage ends (Ft8AlertGate), then played.
    void playAlert(const QString& category);
    void applyHighlight(QTableWidget* table, int row, const Ft8Highlight& hl);
    void recolorCall(const QString& call, bool lastOnly, qint64 slotStartMs);
    void trimActivity();
    // The Filters page: a hidden decode stays out of Band activity, the map and
    // the waterfall labels (not the Rx Frequency pane). As in WSJT-X, filters, colours and the log apply to
    // decodes as they arrive: a row already shown is never drawn again for a change of them.
    bool filteredOut(const Ft8PocDecode& d) const;
    bool listDropped(const Ft8PocDecode& d) const;
    bool filteredForPicks(const Ft8PocDecode& d) const;
    Ft8FilterContext filterContext(const Ft8PocDecode& d) const;
    Ft8SeqDecode sequencerDecode(const Ft8PocDecode& d) const;
    void noteDecode(const Ft8PocDecode& d, const Ft8Message& msg, const Ft8Highlight& hl, bool toMe);

    Ft8Jt9PocModel* m_model{nullptr};
    DxccColorProvider* m_dxcc{nullptr};   // the cty.dat parser and the worked-before indexes
    const CtyDatParser* m_cty{nullptr};
    Ft8LotwUsers* m_lotw{nullptr};
    QVector<QPair<QString, QColor>> m_legend;   // what the map's legend shows now

    QComboBox* m_band{nullptr};       // the band selector
    QList<Ft8FrequencyItem> m_bandEntries;   // what the selector offers, in its order
    double m_bandPendingMhz = 0;      // a selection the slice has not echoed yet
    qint64 m_bandPendingMs = 0;
    Ft8WaterfallWidget* m_waterfall{nullptr};
    Ft8QsoPanel* m_qsoPanel{nullptr};
    QPointer<Ft8TxController> m_txCtl;
    std::unique_ptr<Ft8TxControllerPort> m_txPort;
    QLabel* m_waterfallSub{nullptr};
    QToolButton* m_callsChip{nullptr};
    QToolButton* m_displayBtn{nullptr};
    QFrame* m_displayPanel{nullptr};
    QTimer* m_saveTimer{nullptr};     // debounces saving the look controls
    QSplitter* m_topSplit{nullptr};   // waterfall | map
    QSplitter* m_paneSplit{nullptr};  // that row over everything below it
    QTimer* m_colTimer{nullptr};      // debounces saving the column widths
    QVector<int> m_colDefault[2];     // each table's computed default widths (Band activity, Rx Frequency)
    int m_columnsBusy = 0;            // the window is setting column widths itself, not the operator
    QTimer* m_splitTimer{nullptr};    // debounces saving the splitter positions
    bool m_splitRestored = false;     // positions applied once, after the first layout; nothing saved before
    // What the pending save writes: a copy, so a save at destruction never
    // touches the model, which MainWindow may already have destroyed.
    Ft8PocConfig m_pendingSave;
    bool m_syncing = false;           // the panel is being filled from the config
    QComboBox* m_palette{nullptr};
    QComboBox* m_levelMode{nullptr};
    QSpinBox* m_autoOffset{nullptr};
    QSpinBox* m_autoRange{nullptr};
    QDoubleSpinBox* m_floorTrack{nullptr};
    QSpinBox* m_manualBottom{nullptr};
    QSpinBox* m_manualRange{nullptr};
    QSpinBox* m_timeSpan{nullptr};
    QComboBox* m_labelKinds{nullptr};
    QSpinBox* m_labelFont{nullptr};
    MapDisplayWidget* m_map{nullptr};
    QLabel* m_mapSub{nullptr};
    QToolButton* m_spanBtn{nullptr};   // the map's span: Near or World, one chip that alternates
    bool m_mapNear = true;
    QToolButton* m_mapDisplayBtn{nullptr};
    QFrame* m_mapPanel{nullptr};
    QSpinBox* m_mapAge{nullptr};
    QComboBox* m_mapShow{nullptr};
    QCheckBox* m_mapLabels{nullptr};
    QTableWidget* m_activity{nullptr};
    QLabel* m_activitySub{nullptr};
    QTableWidget* m_qso{nullptr};
    QLabel* m_qsoSub{nullptr};        // the Rx Frequency pane's subtitle
    int m_qsoHeaderSlot = -1;         // the slot of the pane's newest separator row
    QString m_qsoLastFrom;            // the last station to call me, for the subtitle
    QToolButton* m_clearChip{nullptr};
    QToolButton* m_cqChip{nullptr};   // "CQ only" / "CQ/73" (WSJT-X's cbCQonly)
    QToolButton* m_bpChip{nullptr};   // "BP": bypass the filters (WSJT-X's cbBypass)
    Ft8AlertGate m_alertGate;
    Ft8AlertPlayer* m_alertPlayer{nullptr};   // audio alerts, on the default output
    Ft8PskReporterSpotter* m_psk{nullptr};   // PSK Reporter spotting; runs while decoding
    Ft8UdpServer* m_udp{nullptr};     // lives and dies with the dialog; runs while decoding
    bool m_blockUdpStatus = false;    // m_block_udp_status_updates: a Configure request is changing the Rx offset
    Ft8QsoLogger* m_logger{nullptr};  // the log file, worked-before, UDP and uploads of an accepted QSO
    Ft8LogSecrets* m_secrets{nullptr};   // the API key and the eQSL password, in the keychain
    QPointer<Ft8LogQsoDialog> m_logDialog;
    Ft8CabrilloLog* m_cabrillo{nullptr};                 // the contest log, in the FT8 data folder
    QPointer<Ft8CabrilloLogWindow> m_cabrilloWindow;
    QPointer<Ft8FoxLogWindow> m_foxLogWindow;
    Ft8FoxCallersTable* m_foxCallers{nullptr};   // the callers list: Band activity's table in Fox mode
    QStackedWidget* m_activityStack{nullptr};
    QLabel* m_activityTitle{nullptr};
    qint64 m_foxPeriodMs = 0;                    // the slot the Fox's decodes are in
    Ft8SpecOp activityNow() const;
    Ft8FalseDecodeFilter::Context fdrContext(const Ft8PocDecode& d) const;   // what the false decode rules depend on
    QLabel* m_specOpChip{nullptr};     // the header's activity indicator, shown while one is selected
    QList<Ft8ExternalHighlight> m_external;   // HighlightCallsign requests, the top-priority rule
    QVector<Ft8PocDecode> m_kept;     // every shown-or-hidden decode of the last ~30 min, in arrival order
    int m_subSlot = -1;               // the slot the Band activity subtitle counts
    Ft8FalseDecodeFilter m_fdr;       // "Reduce false decodes"
    QString m_lastBand;               // for "Erase decodes after band change"
    qint64 m_msErase = 0;             // the last Clear click, for the double-click
    int m_topSlot = -1;               // the newest slot with a header, for "decodes at top"
    QPushButton* m_fileBtn{nullptr};   // File: Open / Decode remaining files / Open folder
    QSet<QString> m_simCalls;          // base calls heard in a simulated decode: a QSO with one goes to the test log
    QString m_lastReplayNote;          // what the last replay did, for `get ft8`
    QComboBox* m_mode{nullptr};
    Ft8InputMeter* m_meter{nullptr};   // the bottom strip's input level
    QSlider* m_rxGain{nullptr};        // the bottom strip's Rx gain (config decoder.rxGainDb), left of the meter
    QLabel* m_rxGainValue{nullptr};
    Ft8SlotClock* m_clock{nullptr};
    WarningChip* m_warning{nullptr};   // the header's warning chip
    QPushButton* m_settingsBtn{nullptr};
    QAction* m_outputAction{nullptr};  // File > Show output folder
    QTimer* m_timer{nullptr};

    QString m_myCall;                 // base call, for "to me" / "from me"
    double m_homeLat = 0, m_homeLon = 0;
    bool m_haveHome = false;

    struct SlotHeader {
        int row = -1;
        QString base;       // "23:24:00 · FT8 · 20m"
        QString stages;     // "41: 35 @ 13.0 s · 50: 5 @ 15.7 s"
        int decodes = 0;
    };
    QHash<int, SlotHeader> m_headers;   // by slot hhmmss

    struct Station {
        double lat = 0, lon = 0;
        qint64 heardMs = 0;    // slot start of the last decode
        static constexpr int kNoRule = std::numeric_limits<int>::max();
        int priority = kNoRule;   // the best highlight rule's index in the list; kNoRule: none applies
        QString rule;          // its key
        QColor color;          // its marker colour (invalid: the plain marker)
        QString lastMessage;
        bool cq = false;       // its last message was a CQ
        int snr = 0;
        QString band;          // the band of its last decode: the map shows the slice's band only
    };
    QHash<QString, Station> m_stations;   // by sender call
    // The last grid each station sent (a CQ or a reply that carries one), kept while the window is open: a station
    // heard later without a grid is placed by it (Paul, 2026-12-11). Live decodes only, never simulated ones.
    QHash<QString, QPair<double, double>> m_gridCache;
    qint64 m_liveSlotMs = -1;
    QStringList m_mapShown;     // the calls the map shows now (the snapshot's mapShown)   // Live: the slot whose decodes the map shows (the last one decoded to the end)
    // A map double-click (Paul, 2026-12-11): the station whose marker the first press landed on, and when.
    QString m_mapPressCall;
    qint64 m_mapPressMs = 0;
    void onMapStationDoubleClicked(const QString& call);
    QString mapStationAt(QWidget* where, const QPoint& pos) const;
    QString currentMapBand() const;
    QString m_mapBand;          // the band the map was last drawn for
    QString m_bandNoSlice;

    // The map's two views (Ft8PocConfig::Map::view): "Heard" (decoded here) and "Sent" (PSK Reporter reports of my signal).
    bool heardByView() const;
    void setMapView(bool heardBy);
    void refreshHeardByMap();
    void setMapSubtitle(int stations, bool live, int ageMinutes);
    void applyMapLook();   // Globe, Paths, Day/night, Dark map and Brightness, from the config
    void startHeardBy();
    void stopHeardBy();
    QToolButton* m_viewBtn{nullptr};
    QCheckBox* m_mapGlobe{nullptr};
    QCheckBox* m_mapPaths{nullptr};
    QCheckBox* m_mapDayNight{nullptr};
    QCheckBox* m_mapDark{nullptr};
    QSlider* m_mapBrightness{nullptr};
    QLabel* m_mapBrightnessValue{nullptr};
    QPointer<PskReporterClient> m_heardByClient;
    struct HeardByReport {
        QString call;          // the receiver
        double lat = 0, lon = 0;   // its locator's centre
        QString mode;
        qint64 freqHz = 0;
        int snr = -999;
        qint64 flowStartS = 0;
    };
    QVector<HeardByReport> m_heardBy;   // reports of my signal with a locator
    qint64 m_myOverSlotMs = -1;         // the slot of my latest over
};

} // namespace AetherSDR

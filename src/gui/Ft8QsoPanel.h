// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: the QSO controls of the FT8 window. WSJT-X's main
// window boxes (DX Call, DX Grid, Report, Tx1..Tx6 with Next / Now, Enable Tx, Halt Tx, Tune, Auto
// Seq, the respond box, Pounce, Wait & Call, Best S+P, Hold Tx Freq, Tx even/1st, the Tx and Rx offsets), laid out for our window in three panels: the controls, the Tx1..Tx6
// column, the QRZ card.
//
// This is the join: widgets in, Ft8SeqUpdate out. Every input goes to the pure Ft8QsoSequencer, and
// every field of what it returns is applied to the widgets and to the transmit engine. The engine is
// reached only through Ft8QsoPort, so a test drives the panel with a fake and never a radio. The
// panel never keys anything itself: Enable Tx, Tune, Halt and the "disable after 73" go to the port.

#include "core/CallsignInfo.h"
#include "models/Ft8FoxLog.h"
#include "models/Ft8FoxSequencer.h"
#include "models/Ft8Mode.h"
#include "models/Ft8PowerMemory.h"
#include "models/Ft8PocConfig.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8TxController.h"

#include <QFontMetrics>
#include <QFrame>
#include <QJsonObject>
#include <QPointer>
#include <QString>

#include <functional>
#include <initializer_list>
#include <memory>
#include <utility>

class QButtonGroup;
class QCheckBox;
class QComboBox;
class QGridLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSlider;
class QSpacerItem;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTimer;
class QVBoxLayout;

namespace AetherSDR {

class Ft8QrzCard;
class Ft8FoxPage;

// What the panel asks of the transmit engine.
class Ft8QsoPort {
public:
    virtual ~Ft8QsoPort() = default;
    virtual bool enableTx() = 0;                  // false: refused (the engine says why in its status)
    virtual void disableTx() = 0;                 // Enable Tx off, the over in progress is sent to its end
    virtual void halt() = 0;                      // stop at once, mid-over, and disable
    virtual void haltBecause(const QString& reason) { (void)reason; halt(); }   // the same, saying why
    virtual bool tune(bool on) = 0;
    // The same with the TxController the automation bridge captured the input identity on.
    virtual bool enableTx(const std::shared_ptr<TxController>& controller) = 0;
    virtual bool tune(bool on, const std::shared_ptr<TxController>& controller) = 0;
    virtual void noteOperatorAction() = 0;        // resets the Tx watchdog
    virtual bool isEnabled() const = 0;
    virtual bool isTransmitting() const = 0;
    virtual bool isTuning() const = 0;
    virtual int watchdogMinutesLeft() const = 0;  // < 0: no watchdog
    // The message changed during an over: send the new one from here on, on the same key (WSJT-X's m_restart).
    virtual void restartOver() {}
};

// The production port: Ft8TxController as it is.
class Ft8TxControllerPort : public Ft8QsoPort {
public:
    explicit Ft8TxControllerPort(Ft8TxController* controller) : m_c(controller) {}
    bool enableTx() override;
    void disableTx() override;
    void halt() override;
    void haltBecause(const QString& reason) override;
    bool tune(bool on) override;
    bool enableTx(const std::shared_ptr<TxController>& controller) override;
    bool tune(bool on, const std::shared_ptr<TxController>& controller) override;
    void noteOperatorAction() override;
    bool isEnabled() const override;
    bool isTransmitting() const override;
    bool isTuning() const override;
    int watchdogMinutesLeft() const override;
    void restartOver() override;

private:
    QPointer<Ft8TxController> m_c;   // the window can outlive the engine at shutdown
};

class Ft8QsoPanel : public QFrame {
    Q_OBJECT
public:
    explicit Ft8QsoPanel(QWidget* parent = nullptr);

    // The engine (null: none, every transmit control is off). Not owned.
    void setPort(Ft8QsoPort* port);
    // The tool's settings: the Transmit page, the mode, My Call, the waterfall range. Applied to the
    // sequencer and the boxes. The window's own checkboxes and offsets are taken from `cfg` too.
    void setConfig(const Ft8PocConfig& cfg, const QString& myCall, const QString& myGrid);
    // Whether the transmit controls may be used at all (My Call set, an engine, a TX slice).
    void setTxAvailable(bool available, const QString& whyNot);
    // Clears the Reply button's arm (Wait & Reply): the window closing does, as a disconnect does (RFC #8044 cond. 2).
    void dropReplyArm();

    // The sequencer's next message: the engine asks for it when an over is planned and at the key. In Fox mode it is
    // the plan of the next over, "m1|m2|...", which stays what it was once it is frozen (a moment before the slot).
    QString nextMessage();
    int txOffset() const;
    bool txOffsetEditable() const;
    int rxOffset() const;
    bool txFirst() const;
    // The Pwr slider (item 12g), tenths of a dB below the beacon policy's level. The engine reads it with
    // the other settings at its next over or Tune. setBand() is the dial moving into a band (the power memory
    // by band, when it is on).
    int outAttenuation() const { return m_power.value(); }
    // WSJT-X's gain text for the Pwr value: "Transmit digital gain -12.3dB" ("Tune digital gain" while tuning
    // with the Tune memory on). The read-out's tooltip, and what pops up while the slider is dragged.
    QString pwrGainText() const;
    const Ft8PowerMemory& powerMemory() const { return m_power; }
    void setBand(const QString& band);
    // The window's band and mode selectors: row 0 of the left grid (the window creates them).
    void setStationControls(QWidget* band, QWidget* mode);
    // The Pwr label, slider and value, and the Tx watchdog label: owned here, but the window puts them in its
    // bottom strip (reparenting them). Hidden in a standalone panel, which has no room for them.
    QWidget* powerControl() const;
    QLabel* watchdogLabel() const;
    // The window's own persisted state, written into `t` (the other fields of `t` are left alone).
    void collect(Ft8PocConfig::Transmit& t) const;
    // The FT8 DXpedition options kept in the window (item 15): "Rx All Freqs" (a Hound's) / "Show Already Worked"
    // (a Fox's).
    void collect(Ft8PocConfig::Fox& f) const;
    bool rxAll() const;
    // The special operating activity in force (item 14) and the serial number box, which WSJT-X shows only for
    // EU VHF and for FT Roundup with a "DX" or "#" exchange.
    Ft8SpecOp specOp() const { return m_specOp; }
    int serialNumber() const;
    void setSerialNumber(int n);
    bool serialVisible() const;
    Ft8QsoSequencer& sequencer() { return m_seq; }
    const Ft8QsoSequencer& sequencer() const { return m_seq; }

    // Fox (item 15). The decodes go to the Fox's queues, not to the sequencer; the callers list and the queues are
    // read from here. `clock` is the wall clock in ms (the engine's own; a test drives one of its own).
    Ft8FoxSequencer& foxSequencer() { return m_foxSeq; }
    const Ft8FoxLog& foxLog() const { return m_foxLog; }
    Ft8FoxLog& foxLog() { return m_foxLog; }
    Ft8FoxPage* foxPage() const { return m_foxPage; }
    bool foxMode() const { return m_specOp == Ft8SpecOp::Fox; }
    void setFoxClock(std::function<qint64()> clock) { m_foxClock = std::move(clock); }
    void setFoxContinent(Ft8FoxSequencer::Continent continent) { m_foxSeq.setContinent(std::move(continent)); }
    void onFoxDecode(const QString& message, int snr, int hz, qint64 slotStartMs);
    void foxEndPeriod(qint64 slotStartMs);
    QList<Ft8HoundCaller> foxCallers() const;
    bool foxSelectHound(const QString& call, bool top);
    void foxReset();
    // The 250 ms tick of the Fox: the In Progress rows of Hounds logged 13 s ago go, a lapsed plan is dropped.
    void foxTick();
    static constexpr qint64 kFoxFreezeLeadMs = 1500;     // the plan is made this long before the slot, and kept
    static constexpr qint64 kFoxPlanHoldMs = 13000;      // ... until this long after its start: a plan whose over never began lapses

    // Engine events: the window connects the controller's signals to these.
    void onEnabledChanged(bool on);
    void onTuningChanged(bool on);
    void onOverStarted(const QString& message);
    void onOverFinished();
    void onStopped();
    void onEngineStatus(const QString& text);
    // Every decode, in jt9's order; a double-click on a decode line, with the keyboard modifiers.
    void onDecode(const Ft8SeqDecode& decode);
    void onDecodeDoubleClicked(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers);
    // The same for the automation bridge's scoped action. `controller` is the input identity the bridge
    // captured (null: the bridge has no TX permission). With it the double-click arms Tx through it, as
    // QuickCall does; without it nothing can arm, whatever the sequencer asks for.
    void onDecodeDoubleClicked(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers,
                               const std::shared_ptr<TxController>& controller);
    // The QRZ card (bottom right) follows DX Call: a lookup is made when it becomes a new valid call (typing waits
    // for 800 ms of quiet or the end of the edit), never one per decode, and none for a call heard only in a
    // simulated decode. The lookup is a function so a test supplies a fake; without one nothing is looked up.
    // useLookupService() wires AetherSDR's CallsignLookupService (Radio Setup's QRZ login, its cache);
    // the answers come back through the three on... slots below, which a test may also call.
    using LookupFunction = std::function<void(const QString& call)>;
    using SimulatedCheck = std::function<bool(const QString& call)>;
    void setLookupFunction(LookupFunction lookup) { m_lookup = std::move(lookup); }
    void setSimulatedCheck(SimulatedCheck check) { m_isSimulated = std::move(check); }
    void useLookupService();
    void onLookupInfo(const AetherSDR::CallsignInfo& info, bool fromCache);
    void onLookupFailed(const QString& call, const QString& message);
    Ft8QrzCard* qrzCard() const { return m_qrz; }
    // The country and continent of a call from cty.dat ("United States", "NA"; empty name: unknown), for the card's
    // second line. The window supplies it (its DXCC data); without one the line is blank.
    using CountryLookup = std::function<std::pair<QString, QString>(const QString& call)>;
    void setCountryLookup(CountryLookup lookup) { m_country = std::move(lookup); refreshCard(); }
    // The card's content for `get ft8 qso` (call, name, location, grid; no e-mail).
    QJsonObject qrzSnapshot() const;
    static constexpr int kLookupDebounceMs = 800;
    static constexpr int kTxRowSpacing = 1;  // between Tx rows, and between the group's lines beside them
    // The visible width of a Tx text box, in characters (layout v2): longer messages scroll.
    static constexpr int kTxBoxChars = 22;   // longer messages scroll in the box (Paul, 2026-12-11: rare)
    // Saved files are being decoded: Enable Tx and Tune are refused ("Replaying files"); Halt works.
    void setReplaying(bool on);
    bool isReplaying() const { return m_replaying; }
    // A click on the waterfall or Shift/Ctrl+F11/F12 set the offsets.
    void setTxOffset(int hz);
    void setRxOffset(int hz);
    // WSJT-X's keyPressEvent (Ft8KeyMap.h). True when the key was a command of ours.
    bool handleKey(QKeyEvent* event);
    // The 250 ms tick: the transmit state and the watchdog label.
    void refreshState();
    // The clock of the Wait features (the Wait & Reply and Wait & Call time-outs, the pounce window, Best S+P's
    // 120 s): run before refreshState() at each tick.
    void onClockTick();
    // What the logger calls once a QSO is logged (acceptQSO, mainwindow.cpp:10666-10699): the "after
    // QSO" settings (clear DX Call / DX Grid, Rx to Tx offset).
    void finishQso();
    // The Log QSO button (and Alt+Q): on_logQSOButton_clicked, mainwindow.cpp:10530.
    void onLogQsoClicked();
    // The UDP requests, acted on as a click would. Reply is replyToCQ's part after the decode was found
    // (mainwindow.cpp:13317-13333); the rest are the lambdas of mainwindow.cpp:682-710 and remote_configure.
    void onUdpReply(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers);
    void onUdpHaltTx(bool autoOnly);
    void onUdpFreeText(const QString& text, bool send);
    void onUdpConfigure(const QString& dxCall, const QString& dxGrid, bool generateMessages);
    // The automation bridge's gate for a decode table: a double-click on a decode arms Tx when "Double-click
    // on call sets Tx enable" is on, so the table is a TX-keying control for the bridge. Its pointer verbs are
    // refused (blocked without TX permission while that setting is on; no scoped pointer action otherwise).
    // Its invoke actions are selectRow, which selects a row, and doubleClickRow <n>, which runs `doubleClick`
    // with the bridge's controller. selectRow needs no permission; doubleClickRow needs it exactly while
    // QuickCall is on, because only then can it arm.
    using DoubleClickHandler = std::function<void(QTableWidget*, int row, const std::shared_ptr<TxController>&)>;
    static void gateDecodeTable(QTableWidget* table, std::function<bool()> quickCallOn,
                                DoubleClickHandler doubleClick = {});

signals:
    // What refreshState() found: the state text ("Receiving", "Tx enabled · next: ...", the engine's status) and
    // whether the radio is keyed. The window shows it as the slot clock's tooltip.
    void stateChanged(const QString& text, bool keyed);
    // The persisted window state changed: Auto Seq, the respond box, Hold Tx Freq, Tx even/1st, RR73, offsets.
    void sequencingChanged();
    // The Hound's "Rx All Freqs" (decode the whole waterfall span, not only below 1000 Hz) changed.
    void rxAllChanged(bool on);
    // The Fox's queues, callers or log changed: the callers table, the Fox log window follow.
    void foxChanged();
    void txOffsetChanged(int hz);
    void rxOffsetChanged(int hz);
    // Settings the engine reads at its next over changed (the Tx offset, Tx even/1st).
    void engineSettingsChanged();
    // The sequencer says the QSO is complete (every time, whatever the logging settings say).
    void qsoComplete(const AetherSDR::Ft8QsoComplete& qso);
    // A QSO is to be logged: the Log QSO dialog opens, or with `automatic` the QSO is logged without it
    // (Ft8Log::decide). The owner calls finishQso() when it is logged.
    void logQsoRequested(const AetherSDR::Ft8QsoComplete& qso, bool automatic);
    void settingsRequested();
    void status(const QString& text);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void changeEvent(QEvent* event) override;

private:
    void build();
    void applyUpdate(const Ft8SeqUpdate& update);
    void applySeqSettings();
    void refreshTxBoxes();
    void setNext(int n);
    void selectNext(int n, bool now);
    void onEnableClicked(bool on);
    void setEnabledTx(bool on, const std::shared_ptr<TxController>& controller);
    void startEnable(const std::shared_ptr<TxController>& controller = nullptr);
    void doHalt();
    void onTuneClicked(bool on);
    void setTuning(bool on, const std::shared_ptr<TxController>& controller);
    void enterTunePower();
    void leaveTunePower();
    void onPwrMoved(int value);
    void showPower();
    void markKeyingControls();
    void onTxEdited(int n, const QString& text);
    void onDxCallEdited(const QString& text);
    void updateLookup(bool now);
    void refreshCard();
    void onDxGridEdited(const QString& text);
    void onReportChanged(int db);
    void onGenerate();
    void onRr73DoubleClick();
    void onTx1DoubleClick();
    void onSequencingToggled();
    void onRespondChanged();
    void onPounceClicked(bool on);
    void onReplyClicked(bool on);
    void onWaitCallClicked(bool on);
    void onBestSpClicked(bool on);
    void setPounce(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void setReply(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void refreshReplyButton(const Ft8SeqUpdate& u);
    void fitWaitRow();
    void setWaitCall(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void setBestSp(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void setProgramController(const std::shared_ptr<TxController>& controller, bool receiveOnly);
    void syncWaitButtons(const Ft8SeqUpdate& u);
    void onToggleTx1(bool enabled);
    void bumpOffsets(int rxDelta, int txDelta);
    bool txUsable() const;
    void applyUsable();
    void applyFoxSettings();
    void foxCommit();
    void refreshFoxPage();
    qint64 foxNowMs() const;
    QString foxMessage();
    void setEnableChecked(bool on);
    QString stateText() const;
    int compactHeightCap() const;
    void fitToContent(QWidget* w);
    void refitToFonts();
    void alignToTxRows();
    bool m_refitting = false;
    QList<QWidget*> m_bigCombos;   // the band and mode selectors, as tall as the big buttons
    void addLeftRow(int row, std::initializer_list<QWidget*> widgets, int columns = 1);

    Ft8QsoSequencer m_seq;
    Ft8QsoGen m_gen;
    Ft8QsoPort* m_port = nullptr;
    Ft8PocConfig::Transmit m_tx;       // the Transmit page's options in force
    Ft8PocConfig::Logging m_log;       // the Logging page's options in force
    Ft8Mode m_mode = Ft8Mode::Ft8;
    Ft8PocConfig::Contest m_contest;   // the Special Operating Activity page's options in force
    Ft8PocConfig::Fox m_fox;           // the DXpedition options in force
    Ft8FoxSequencer m_foxSeq;
    Ft8FoxLog m_foxLog;
    Ft8FoxPage* m_foxPage{nullptr};
    QStackedWidget* m_middleStack{nullptr};
    std::function<qint64()> m_foxClock;
    qint64 m_foxPlanSlotMs = 0;
    QString m_band;
    bool m_houndExpired = false;       // the Hound watchdog turned Enable Tx off (the label stays red until it is on again)
    Ft8SpecOp m_specOp = Ft8SpecOp::None;
    QString m_myCall;
    QString m_myGrid;
    bool m_replaying = false;
    bool m_decodeDriven = false;       // applyUpdate() is acting on a decode: an arming then follows the program's source
    // A bridge double-click in progress: the controller Enable Tx arms through, and whether arming is barred.
    std::shared_ptr<TxController> m_scopedController;
    bool m_scopedNoArm = false;
    // The automation bridge set pounce / Wait & Call / Best S+P (the receive controls that start an automatic
    // response): a picked CQ arms through the controller it captured, and with none it cannot arm at all.
    std::shared_ptr<TxController> m_programController;
    bool m_programReceiveOnly = false;
    bool m_txAvailable = true;
    QString m_whyNot;
    bool m_hasStation = false;
    int m_syncing = 0;
    bool m_overActive = false;
    QString m_overMessage;
    QString m_engineStatus;

    LookupFunction m_lookup;
    SimulatedCheck m_isSimulated;
    CountryLookup m_country;
    bool m_miles = false;              // Settings, Miles: the card's distance
    Ft8PowerMemory m_power;
    QTimer* m_lookupTimer{nullptr};
    QString m_lookupCall;              // the DX Call the card was last settled for
    QString m_lookupKey;               // the call a lookup is out for (empty: none)
    QString m_typedCall;               // the call being typed, until its lookup is made
    Ft8QrzCard* m_qrz{nullptr};

    QLineEdit* m_dxCall{nullptr};
    QLineEdit* m_dxGrid{nullptr};
    QSpinBox* m_report{nullptr};
    QSpinBox* m_serial{nullptr};         // sbSerialNumber: hidden unless the activity uses it
    QPushButton* m_genStd{nullptr};
    QPushButton* m_logQso{nullptr};
    QLineEdit* m_txEdit[6]{};          // Tx5 is the combo's line edit
    QComboBox* m_tx5{nullptr};
    QRadioButton* m_next[6]{};
    QPushButton* m_now[6]{};
    QButtonGroup* m_nextGroup{nullptr};
    QPushButton* m_enable{nullptr};
    QPushButton* m_halt{nullptr};
    QPushButton* m_tune{nullptr};
    QCheckBox* m_autoSeq{nullptr};
    QComboBox* m_respond{nullptr};       // the respond box: CQ: None, First, Max Dist, Max dB, Min dB
    QPushButton* m_reply{nullptr};       // Wait & Reply, armed only by this button (RFC #8044 condition 2)
    QPushButton* m_pounce{nullptr};      // WSJT-X's right-click on Enable Tx, as a button (and the right-click too)
    QPushButton* m_waitCall{nullptr};    // WSJT-X's DX Call button: Wait & Call
    QPushButton* m_bestSp{nullptr};      // FT4 only
    QCheckBox* m_hold{nullptr};
    QCheckBox* m_txFirst{nullptr};
    QCheckBox* m_rxAll{nullptr};         // Hound: "Rx All Freqs" (decode above 1000 Hz too); Fox: "Show Already Worked"
    QSpinBox* m_txOffset{nullptr};
    QSpinBox* m_rxOffset{nullptr};
    QGridLayout* m_leftGrid{nullptr};
    QVBoxLayout* m_groupBox{nullptr};    // Auto Seq .. Report, level with Generate Std Msgs and the Tx rows
    QWidget* m_groupGap{nullptr};        // the Tx3 line, empty: TX, RX and Report end with Tx6
    QList<QSpacerItem*> m_groupSpacers;  // between the group's lines: each the Tx column's own gap there
    QGridLayout* m_txGrid{nullptr};      // Generate Std Msgs and Tx1..Tx6
    int m_columnWidth = 0;               // the left column's rows all end here (refitToFonts)
    QWidget* m_pwrBox{nullptr};          // Pwr label + slider + value
    QSlider* m_pwr{nullptr};
    QLabel* m_pwrValue{nullptr};
    QLabel* m_watchdog{nullptr};
};

} // namespace AetherSDR

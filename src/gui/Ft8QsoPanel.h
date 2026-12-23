// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: the QSO controls of the FT8 window, WSJT-X's main window boxes in three panels: the
// controls, the Tx1 to Tx6 column and the QRZ card.
//
// It joins the widgets, the sequencer and the transmit engine. Every input goes to Ft8QsoSequencer, and what comes
// back (Ft8SeqUpdate) is applied to the widgets and the engine. The engine is reached only through Ft8QsoPort, so a
// test drives the panel with a fake. The panel never keys anything itself.

#include "core/CallsignInfo.h"
#include "models/Ft8Mode.h"
#include "models/Ft8FoxLog.h"
#include "models/Ft8FoxSequencer.h"
#include "models/Ft8PowerMemory.h"
#include "models/Ft8ToolConfig.h"
#include "models/Ft8QsoGen.h"
#include "models/Ft8QsoSequencer.h"
#include "models/Ft8TxController.h"

#include <QFontMetrics>
#include <QFrame>
#include <QPointer>
#include <QString>

#include <functional>
#include <initializer_list>
#include <memory>
#include <utility>

class QButtonGroup;
class QComboBox;
class QGridLayout;
class QKeyEvent;
class QLabel;
class QLineEdit;
class QPushButton;
class QRadioButton;
class QSlider;
class QSpinBox;
class QStackedWidget;
class QTableWidget;
class QTimer;

namespace AetherSDR {

class Ft8FoxPage;
class Ft8QrzCard;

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
    void setConfig(const Ft8ToolConfig& cfg, const QString& myCall, const QString& myGrid);
    // Whether the transmit controls may be used at all (My Call set, an engine, a TX slice).
    void setTxAvailable(bool available, const QString& whyNot);
    // Clears Reply, Wait & Call and pounce: the window closing does, as a disconnect does (RFC #8044,
    // condition 2).
    void dropArms();
    void clearCqWord();   // the CQ field empty again, and a plain CQ in Tx6
    // The QSO with `call` was logged: the "after QSO" settings (acceptQSO, mainwindow.cpp:10666-10699). Nothing changes
    // when another station is in DX Call by now.
    void finishQso(const QString& call);

    // The sequencer's next message: the engine asks for it when an over is planned and at the key.
    QString nextMessage() const;
    int txOffset() const;
    bool txOffsetEditable() const;
    int rxOffset() const;
    bool txFirst() const;
    // The Pwr slider, tenths of a dB below full scale. The engine reads it with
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
    void collect(Ft8ToolConfig::Transmit& t) const;
    // Fox and Hound. A Fox's decodes go to its queues and not to the sequencer; the window shows its callers, and gives it
    // the log, a call's continent, and each caller the operator chose.
    Ft8FoxHound foxHound() const { return m_foxHound; }
    const Ft8FoxSequencer& fox() const { return m_fox; }
    void setFoxLog(Ft8FoxLog* log) { m_foxLog = log; }
    void setContinentLookup(std::function<QString(const QString& call)> f) { m_fox.setContinent(std::move(f)); }
    void onFoxDecode(const QString& message, int snr, int hz, qint64 slotStartMs);
    void onFoxSlotDone(qint64 slotStartMs);
    void enqueueHound(const QString& call, bool first);
    void collect(Ft8ToolConfig::Fox& fox) const;
    // The next serial number a contest sends. The box shows only in a contest that uses one.
    void setSerialNumber(int n);
    Ft8QsoSequencer& sequencer() { return m_seq; }
    const Ft8QsoSequencer& sequencer() const { return m_seq; }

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
    // for 800 ms of quiet or the end of the edit), never one per decode. The lookup is a function so a test supplies a fake; without one nothing is looked up.
    // useLookupService() wires AetherSDR's CallsignLookupService (Radio Setup's QRZ login, its cache);
    // the answers come back through the three on... slots below, which a test may also call.
    using LookupFunction = std::function<void(const QString& call)>;
    void setLookupFunction(LookupFunction lookup) { m_lookup = std::move(lookup); }
    void useLookupService();
    void onLookupInfo(const AetherSDR::CallsignInfo& info, bool fromCache);
    void onLookupFailed(const QString& call, const QString& message);
    Ft8QrzCard* qrzCard() const { return m_qrz; }
    // The country and continent of a call from cty.dat ("United States", "NA"; empty name: unknown), for the card's
    // second line. The window supplies it (its DXCC data); without one the line is blank.
    using CountryLookup = std::function<std::pair<QString, QString>(const QString& call)>;
    void setCountryLookup(CountryLookup lookup) { m_country = std::move(lookup); refreshCard(); }
    static constexpr int kLookupDebounceMs = 800;
    static constexpr int kTxRowSpacing = 1;  // between Tx rows
    // The visible width of a Tx text box, in characters (layout v2): longer messages scroll.
    static constexpr int kTxBoxChars = 22;   // longer messages scroll in the box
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
    // The clock of the Wait features (the Wait & Reply and Wait & Call time-outs, the pounce
    // window): run before refreshState() at each tick.
    void onClockTick();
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
    void txOffsetChanged(int hz);
    void rxOffsetChanged(int hz);
    // Settings the engine reads at its next over changed (the Tx offset, Tx even/1st).
    void engineSettingsChanged();
    // Log this QSO: `automatic` without the Log QSO window. Once per completed QSO, as the Logging page says, and for
    // the Log QSO button (never automatic).
    void logQsoRequested(const AetherSDR::Ft8QsoComplete& qso, bool automatic);
    // The Fox's callers, queue or log changed; its options did (to be kept).
    void foxChanged();
    void foxOptionsChanged();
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
    void onLogQsoClicked();
    void setPounce(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void setReply(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void refreshReplyButton(const Ft8SeqUpdate& u);
    void fitCqRow();
    static QString cqFieldTip();
    void fillCqField();
    void refreshCqRow(bool usable, const QString& why);
    void applyCqField();
    void callCq(const std::shared_ptr<TxController>& controller);
    void setWaitCall(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge);
    void setProgramController(const std::shared_ptr<TxController>& controller, bool receiveOnly);
    void syncWaitButtons(const Ft8SeqUpdate& u);
    void onToggleTx1(bool enabled);
    void bumpOffsets(int rxDelta, int txDelta);
    bool txUsable() const;
    void applyUsable();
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
    Ft8ToolConfig::Transmit m_tx;       // the Transmit page's options in force
    Ft8ToolConfig::Logging m_log;       // the Logging page's
    Ft8ToolConfig::Contest m_contest;   // the Special Operating Activity page's
    Ft8FoxHound m_foxHound = Ft8FoxHound::None;
    Ft8FoxSequencer m_fox;
    Ft8FoxLog* m_foxLog = nullptr;
    void applyFoxSettings();
    void foxOverStarted(const QString& message);
    Ft8FoxPage* m_foxPage{nullptr};
    QStackedWidget* m_middle{nullptr};  // the Tx1 to Tx6 column, or the Fox's page
    Ft8Mode m_mode = Ft8Mode::Ft8;
    QString m_myCall;
    QString m_myGrid;
    bool m_replaying = false;
    bool m_decodeDriven = false;       // applyUpdate() is acting on a decode: an arming then follows the program's source
    // A bridge double-click in progress: the controller Enable Tx arms through, and whether arming is barred.
    std::shared_ptr<TxController> m_scopedController;
    bool m_scopedNoArm = false;
    // The automation bridge set pounce / Wait & Call / Reply (the receive controls that start an automatic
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
    QSpinBox* m_serial{nullptr};
    QPushButton* m_genStd{nullptr};
    QLineEdit* m_txEdit[6]{};          // Tx5 is the combo's line edit
    QComboBox* m_tx5{nullptr};
    QRadioButton* m_next[6]{};
    QPushButton* m_now[6]{};
    QButtonGroup* m_nextGroup{nullptr};
    QPushButton* m_enable{nullptr};
    QPushButton* m_halt{nullptr};
    QPushButton* m_tune{nullptr};
    QPushButton* m_logQso{nullptr};
    QPushButton* m_autoSeq{nullptr};
    QComboBox* m_respond{nullptr};       // the respond box: CQ: None, First, Max Dist, Max dB, Min dB, New Ones
    QPushButton* m_reply{nullptr};       // Wait & Reply, armed only by this button (RFC #8044 condition 2)
    QPushButton* m_pounce{nullptr};      // WSJT-X's right-click on Enable Tx, as a button (and the right-click too)
    QPushButton* m_waitCall{nullptr};    // WSJT-X's DX Call button: Wait & Call
    QPushButton* m_callCq{nullptr};      // Tx6 and Enable Tx
    QComboBox* m_cqField{nullptr};       // who the CQ is for
    QPushButton* m_hold{nullptr};
    QPushButton* m_txFirst{nullptr};     // checked: the even slots
    QSpinBox* m_txOffset{nullptr};
    QSpinBox* m_rxOffset{nullptr};
    QGridLayout* m_leftGrid{nullptr};
    QGridLayout* m_txGrid{nullptr};      // Generate Std Msgs and Tx1..Tx6
    int m_columnWidth = 0;               // the left column's rows all end here (refitToFonts)
    QWidget* m_pwrBox{nullptr};          // Pwr label + slider + value
    QSlider* m_pwr{nullptr};
    QLabel* m_pwrValue{nullptr};
    QLabel* m_watchdog{nullptr};
};

} // namespace AetherSDR

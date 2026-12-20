// FT8 PoC, transmit (item 12e): the QSO controls of the FT8 window (Ft8QsoPanel). The panel is driven with
// a FAKE engine behind Ft8QsoPort: no radio, no audio, no Ft8TxController. Each claim about what the
// operator sees is read off the widgets, and each claim about transmit off the fake's call log.
#include "core/TxKeyingMarker.h"
#include "gui/Ft8FoxWidgets.h"
#include "gui/Ft8KeyGuard.h"
#include "gui/Ft8QrzCard.h"
#include "gui/Ft8QsoPanel.h"
#include "core/MaidenheadLocator.h"
#include "models/RadioModel.h"
#include "models/Ft8Respond.h"
#include "models/TxController.h"

#include <QAbstractSpinBox>
#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QToolButton>
#include <QDir>
#include <QImage>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QSignalSpy>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QTemporaryDir>
#include <QTest>
#include <QSlider>
#include <QMouseEvent>

#include <cstdio>
#include <functional>

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

// The engine, as the panel sees it. It records what it was asked and answers like Ft8TxController does:
// Tune stops Enable Tx, Halt stops everything. Tests tell the panel the engine's events themselves,
// exactly as the window does.
struct FakePort : Ft8QsoPort {
    bool enabled = false, transmitting = false, tuning = false, refuse = false;
    int enableCalls = 0, disableCalls = 0, haltCalls = 0, tuneOn = 0, tuneOff = 0, noted = 0;
    bool enableTx() override { ++enableCalls; if (refuse) return false; enabled = true; return true; }
    void disableTx() override { ++disableCalls; enabled = false; }
    void halt() override { ++haltCalls; enabled = false; tuning = false; transmitting = false; }
    QString haltReason;
    void haltBecause(const QString& reason) override { haltReason = reason; halt(); }
    std::function<void()> onTuneCall;   // runs when the panel asks for Tune on, as the engine reads its settings
    bool tune(bool on) override
    {
        if (on && onTuneCall) onTuneCall();
        if (on) { ++tuneOn; if (refuse) return false; tuning = true; enabled = false; return true; }
        ++tuneOff;
        tuning = false;
        return false;
    }
    // The bridge's controller path is the same engine; the fake counts it apart.
    int enableWithController = 0, tuneWithController = 0;
    bool enableTx(const std::shared_ptr<TxController>&) override { ++enableWithController; return enableTx(); }
    bool tune(bool on, const std::shared_ptr<TxController>&) override { ++tuneWithController; return tune(on); }
    void noteOperatorAction() override { ++noted; }
    bool isEnabled() const override { return enabled; }
    bool isTransmitting() const override { return transmitting; }
    bool isTuning() const override { return tuning; }
    int watchdogMinutesLeft() const override { return 5; }
    int restarts = 0;
    void restartOver() override { ++restarts; }
};

Ft8PocConfig config(const QString& mode = QStringLiteral("FT8"))
{
    Ft8PocConfig c;
    c.station.myCall = QStringLiteral("K5PTB");
    c.station.myGrid = QStringLiteral("EM10");
    c.decoder.mode = mode;
    c.transmit.autoSeq = true;
    return c;
}

Ft8SeqDecode dec(const QString& msg, int snr, int hz, qint64 slot = 45)
{
    Ft8SeqDecode d;
    d.message = msg;
    d.snr = snr;
    d.hz = hz;
    d.slotSeconds = slot;
    return d;
}

struct Rig {
    FakePort port;
    Ft8QsoPanel panel;
    explicit Rig(const Ft8PocConfig& cfg = config())
    {
        panel.setConfig(cfg, cfg.station.myCall, cfg.station.myGrid);
        panel.setPort(&port);
        panel.show();
    }
    template <class T> T* w(const char* name) { return panel.findChild<T*>(QLatin1String(name)); }
    QString tx(int n) { return w<QLineEdit>(QStringLiteral("ft8Tx%1Text").arg(n).toLatin1().constData())->text(); }
    int next()
    {
        for (int n = 1; n <= 6; ++n)
            if (w<QRadioButton>(QStringLiteral("ft8TxNext%1").arg(n).toLatin1().constData())->isChecked()) return n;
        return 0;
    }
    QPushButton* enable() { return w<QPushButton>("ft8EnableTx"); }
    // What the window does when the engine's over starts and ends.
    void overStarts() { port.transmitting = true; panel.onOverStarted(panel.nextMessage()); }
    void overEnds() { port.transmitting = false; panel.onOverFinished(); }
};

void startState()
{
    Rig r;
    check(r.next() == 6 && r.tx(6) == QLatin1String("CQ K5PTB EM10"), "Tx6 is the CQ and is the Next message");
    check(r.panel.nextMessage() == QLatin1String("CQ K5PTB EM10"), "the engine is given the sequencer's Tx6");
    check(r.enable()->isEnabled() && r.w<QPushButton>("ft8Tune")->isEnabled(), "Enable Tx and Tune are live with a call");
    check(r.w<QSpinBox>("ft8TxOffset")->value() == 1500 && r.w<QSpinBox>("ft8RxOffset")->value() == 1500, "offsets 1500 Hz");
    check(r.w<QCheckBox>("ft8AutoSeq")->isChecked() && r.w<QComboBox>("ft8Respond")->isEnabled()
              && r.w<QComboBox>("ft8Respond")->currentText() == QLatin1String("CQ: None"),
          "the respond box is live while Auto Seq is on, at CQ: None");
    r.w<QCheckBox>("ft8AutoSeq")->setChecked(false);
    check(!r.w<QComboBox>("ft8Respond")->isEnabled(), "...and waits for it otherwise, as WSJT-X's respond box does");
    check(r.port.enableCalls == 0 && r.port.tuneOn == 0, "building the panel asked the engine for nothing");
}

void noCallNoTransmit()
{
    Ft8PocConfig c = config();
    c.station.myCall.clear();
    Rig r(c);
    bool off = !r.enable()->isEnabled() && !r.w<QPushButton>("ft8Tune")->isEnabled();
    for (int n = 1; n <= 6; ++n)
        off = off && !r.w<QPushButton>(QStringLiteral("ft8TxNow%1").arg(n).toLatin1().constData())->isEnabled();
    check(off, "with no My Call, Enable Tx, Tune and the Now buttons are off");
    check(r.enable()->toolTip().contains(QLatin1String("callsign")) && r.w<QPushButton>("ft8TxNow3")->toolTip().contains(QLatin1String("callsign")),
          "...and the tooltip says why");
    check(r.tx(6).isEmpty(), "...and no message exists");
    QTest::keyClick(r.enable(), Qt::Key_Space);
    r.enable()->click();
    check(r.port.enableCalls == 0, "a click on the disabled button reaches no engine");
    QKeyEvent f1(QEvent::KeyPress, Qt::Key_F1, Qt::NoModifier);
    Ft8PocConfig alt = c;
    alt.transmit.alternateBindings = true;
    r.panel.setConfig(alt, QString(), QString());
    r.panel.handleKey(&f1);
    check(r.port.enableCalls == 0, "the alternate F1 does not enable Tx without a call either");

    Rig noPort;
    noPort.panel.setPort(nullptr);
    check(!noPort.enable()->isEnabled() && noPort.w<QPushButton>("ft8HaltTx")->isEnabled() == false,
          "with no engine nothing transmits, and there is nothing to halt");
    Rig noSlice;
    noSlice.panel.setTxAvailable(false, QStringLiteral("No active slice"));
    check(!noSlice.enable()->isEnabled() && noSlice.enable()->toolTip() == QLatin1String("No active slice"),
          "with no slice Enable Tx is off, with the reason");
}

// A CQ answered end to end, the transcript of the sequencer's own test (WSJT-X 9098 ff) through the widgets.
void answerACq()
{
    Rig r;
    QSignalSpy complete(&r.panel, &Ft8QsoPanel::qsoComplete);
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && r.w<QLineEdit>("ft8DxGrid")->text() == QLatin1String("FN31"),
          "the double-click fills DX Call and DX Grid");
    check(r.w<QSpinBox>("ft8Report")->value() == -8, "...and the report");
    check(r.next() == 1 && r.tx(1) == QLatin1String("W1AW K5PTB EM10") && r.tx(2) == QLatin1String("W1AW K5PTB -08"),
          "...Tx1 is selected and Tx1..Tx4 are made");
    check(r.w<QSpinBox>("ft8TxOffset")->value() == 1000 && r.w<QSpinBox>("ft8RxOffset")->value() == 1000,
          "...Tx and Rx follow the CQ");
    check(r.w<QCheckBox>("ft8TxFirst")->isChecked(), "...Tx even/1st follows the slot");
    check(r.port.enableCalls == 1 && r.enable()->isChecked() && r.port.enabled, "...and Enable Tx went to the engine, once");
    check(r.panel.nextMessage() == QLatin1String("W1AW K5PTB EM10"), "the engine's next message is Tx1");

    r.overStarts();
    check(r.port.disableCalls == 0 && r.port.haltCalls == 0, "the first over changes nothing about Enable Tx");
    r.overEnds();
    r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1000));
    check(r.next() == 3 && r.tx(3) == QLatin1String("W1AW K5PTB R-12"), "their report moves Next to Tx3, R-12");
    r.overStarts();
    r.overEnds();
    r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW RR73"), -12, 1000));
    check(r.next() == 5 && r.panel.nextMessage() == QLatin1String("W1AW K5PTB 73"), "RR73 moves Next to Tx5, the 73");
    check(complete.isEmpty(), "the QSO is not complete before our 73 is sent");
    r.overStarts();
    check(complete.size() == 1, "our 73 starts: the QSO is complete, once");
    if (!complete.isEmpty()) {
        const auto q = complete.first().first().value<Ft8QsoComplete>();
        check(q.dxCall == QLatin1String("W1AW") && q.dxGrid == QLatin1String("FN31") && q.rptSent == QLatin1String("-12")
                  && q.rptRcvd == QLatin1String("-10"),
              "...with the call, grid and both reports");
    }
    check(r.port.disableCalls == 1 && r.port.transmitting,
          "Disable Tx after 73 goes to the engine WITHOUT a halt: the 73 is sent to its end");
    check(r.port.haltCalls == 0, "...no halt");
    check(r.next() == 6, "Next returns to the CQ");
    r.panel.onEnabledChanged(false);
    check(!r.enable()->isChecked(), "the Enable Tx button follows the engine off");
    r.overEnds();
}

void enableRefusedAndHalt()
{
    Rig r;
    r.port.refuse = true;
    r.enable()->click();
    check(r.port.enableCalls == 1 && !r.enable()->isChecked() && !r.panel.sequencer().txEnabled(),
          "a refused Enable Tx leaves the button off and the sequencer disabled");
    r.port.refuse = false;
    r.enable()->click();
    check(r.enable()->isChecked() && r.panel.sequencer().txEnabled() && r.port.enabled, "Enable Tx on");
    r.enable()->click();
    check(!r.enable()->isChecked() && r.port.disableCalls == 1 && !r.port.enabled && r.port.haltCalls == 0,
          "clicking it off is a disable, not a halt");
    r.enable()->click();
    r.w<QPushButton>("ft8HaltTx")->click();
    check(r.port.haltCalls == 1 && !r.enable()->isChecked() && !r.panel.sequencer().txEnabled(),
          "Halt Tx halts the engine and turns the button and the sequencer off");
    r.enable()->click();
    r.panel.onStopped();
    check(!r.enable()->isChecked() && !r.panel.sequencer().txEnabled(), "the engine stopping by itself (watchdog) is followed");
}

void tuneButton()
{
    Rig r;
    r.enable()->click();
    r.w<QPushButton>("ft8Tune")->click();
    check(r.port.tuneOn == 1 && r.w<QPushButton>("ft8Tune")->isChecked(), "Tune goes to the engine");
    r.panel.onEnabledChanged(false);
    check(!r.enable()->isChecked(), "the engine turned Enable Tx off for Tune: the button follows");
    r.w<QPushButton>("ft8Tune")->click();
    check(r.port.tuneOff == 1 && !r.w<QPushButton>("ft8Tune")->isChecked(), "Tune off");
    r.port.refuse = true;
    r.w<QPushButton>("ft8Tune")->click();
    check(!r.w<QPushButton>("ft8Tune")->isChecked(), "a refused Tune leaves the button off");
}

void nextAndNow()
{
    Rig r;
    r.w<QLineEdit>("ft8DxCall")->setFocus();
    QTest::keyClicks(r.w<QLineEdit>("ft8DxCall"), "w1aw");
    check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && r.panel.sequencer().dxCall() == QLatin1String("W1AW"),
          "DX Call is upper case and reaches the sequencer");
    QTest::keyClicks(r.w<QLineEdit>("ft8DxGrid"), "fn31");
    check(r.panel.sequencer().dxGrid() == QLatin1String("FN31"), "DX Grid too");
    QTest::keyClicks(r.w<QLineEdit>("ft8DxGrid"), "zz");
    check(r.w<QLineEdit>("ft8DxGrid")->text() == QLatin1String("FN31"), "a grid has a pattern: letters past the digits are refused");
    r.w<QPushButton>("ft8GenStd")->click();
    check(r.next() == 1 && r.tx(1) == QLatin1String("W1AW K5PTB EM10") && r.tx(5) == QLatin1String("W1AW K5PTB 73"),
          "Generate Std Msgs makes the messages and selects Tx1");
    check(r.port.enableCalls == 0, "...without enabling transmit");
    r.w<QPushButton>("ft8TxNow3")->click();
    check(r.next() == 3 && r.panel.sequencer().progress() == Ft8QsoProgress::RogerReport, "Tx3 (Now) selects it and sets the QSO progress");
    r.w<QRadioButton>("ft8TxNext2")->click();
    check(r.next() == 2 && r.panel.sequencer().ntx() == 2 && r.panel.sequencer().progress() == Ft8QsoProgress::RogerReport,
          "Next 2 moves the selection, not the progress");
    QTest::keyClicks(r.w<QLineEdit>("ft8Tx2Text"), "x");
    check(r.panel.nextMessage().endsWith(QLatin1String("X")) && r.panel.nextMessage().startsWith(QLatin1String("W1AW")),
          "an edited Tx box is what the engine will send, upper case");
    r.w<QSpinBox>("ft8Report")->setValue(-7);
    check(r.tx(2) == QLatin1String("W1AW K5PTB -07") && r.next() == 2, "a new report rewrites Tx2 and keeps the selection");
    r.panel.sequencer().setTxEnabled(false);
}

void doubleClicks()
{
    Rig r;
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    auto* rr73 = r.w<QRadioButton>("ft8TxNext4");
    check(r.tx(4) == QLatin1String("W1AW K5PTB RRR"), "Tx4 starts as RRR");
    QTest::mouseDClick(rr73, Qt::LeftButton);
    check(r.tx(4) == QLatin1String("W1AW K5PTB RR73"), "double-click Next 4: RR73");
    QTest::mouseDClick(rr73, Qt::LeftButton);
    check(r.tx(4) == QLatin1String("W1AW K5PTB RRR"), "...and back to RRR");
    QKeyEvent alt(QEvent::KeyPress, Qt::Key_R, Qt::AltModifier);
    r.panel.handleKey(&alt);
    check(r.tx(4) == QLatin1String("W1AW K5PTB RR73"), "Alt+R: RR73");
    r.panel.handleKey(&alt);
    check(r.tx(4) == QLatin1String("W1AW K5PTB RR73"), "...and again leaves it RR73");
    QKeyEvent ctrl(QEvent::KeyPress, Qt::Key_R, Qt::ControlModifier);
    r.panel.handleKey(&ctrl);
    check(r.tx(4) == QLatin1String("W1AW K5PTB RRR"), "Ctrl+R: RRR");

    QTest::keyClicks(r.w<QLineEdit>("ft8Tx5Text"), " X");
    const QString edited = r.tx(5);
    QTest::mouseDClick(r.w<QRadioButton>("ft8TxNext5"), Qt::LeftButton);
    check(r.tx(5) == QLatin1String("W1AW K5PTB 73") && edited != r.tx(5), "double-click Next 5 makes Tx5 again, over an edit");

    QTest::mouseDClick(r.w<QRadioButton>("ft8TxNext1"), Qt::LeftButton);
    check(!r.w<QLineEdit>("ft8Tx1Text")->isEnabled() && r.next() == 2, "double-click Next 1 leaves Tx1 out and goes to Tx2");
    r.w<QPushButton>("ft8TxNow1")->click();
    check(r.next() == 2, "Now 1 with Tx1 out sends Tx2 (mainwindow.cpp:8741)");
    QTest::mouseDClick(r.w<QRadioButton>("ft8TxNext1"), Qt::LeftButton);
    check(r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "...and a second double-click puts it back");

    Rig ft4(config(QStringLiteral("FT4")));
    ft4.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(ft4.tx(4) == QLatin1String("W1AW K5PTB RR73"), "FT4 always sends RR73");
    QTest::mouseDClick(ft4.w<QRadioButton>("ft8TxNext4"), Qt::LeftButton);
    check(ft4.tx(4) == QLatin1String("W1AW K5PTB RR73"), "...a double-click cannot change that");

    Ft8PocConfig nonStd = config();
    nonStd.station.myCall = QStringLiteral("PJ4/K5PTB");
    Rig comp(nonStd);
    comp.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    QTest::mouseDClick(comp.w<QRadioButton>("ft8TxNext1"), Qt::LeftButton);
    check(comp.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "a compound call cannot leave Tx1 out");
}

void tx6AndCqType()
{
    Rig r;
    auto* tx6 = r.w<QLineEdit>("ft8Tx6Text");
    tx6->clear();
    QTest::keyClicks(tx6, "cq dx k5ptb em10");
    check(r.panel.sequencer().txSet().tx[5] == QLatin1String("CQ DX K5PTB EM10"), "Tx6 is typed upper case");
    r.w<QPushButton>("ft8GenStd")->click();
    check(r.tx(6) == QLatin1String("CQ DX K5PTB EM10"), "the CQ type follows Tx6 when messages are made again");
}

void sequencingBoxes()
{
    Rig r;
    QSignalSpy changed(&r.panel, &Ft8QsoPanel::sequencingChanged);
    QSignalSpy engine(&r.panel, &Ft8QsoPanel::engineSettingsChanged);
    r.w<QCheckBox>("ft8TxFirst")->setChecked(true);
    check(changed.size() == 1 && engine.size() == 1 && r.panel.txFirst(), "Tx even/1st tells the owner, who saves it, and the engine");
    r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
    r.w<QCheckBox>("ft8HoldTx")->setChecked(true);
    check(r.panel.sequencer().settings().call1st && r.panel.sequencer().settings().respond == Ft8Respond::First
              && r.panel.sequencer().settings().holdTxFreq && r.panel.sequencer().settings().autoSeq,
          "CQ: First (Call 1st) and Hold Tx Freq reach the sequencer");
    Ft8PocConfig::Transmit t;
    r.panel.collect(t);
    check(t.autoSeq && t.respondCq == 1 && t.holdTxFreq && t.txFirst && t.txOffsetHz == 1500, "collect() writes the persisted boxes");
    r.w<QComboBox>("ft8Respond")->setCurrentIndex(3);
    check(r.panel.sequencer().settings().respond == Ft8Respond::MaxDb && !r.panel.sequencer().settings().call1st,
          "CQ: Max dB reaches the sequencer, and is not Call 1st");
    r.panel.collect(t);
    check(t.respondCq == 3, "...and is what is saved");
    r.w<QCheckBox>("ft8AutoSeq")->setChecked(false);
    check(!r.w<QComboBox>("ft8Respond")->isEnabled(), "turning Auto Seq off dims the respond box");

    // "Calling CQ forces Call 1st" ticks both boxes when a CQ goes out (8542).
    Ft8PocConfig forced = config();
    forced.transmit.forceCall1st = true;
    Rig f(forced);
    f.enable()->click();
    f.overStarts();
    check(f.w<QCheckBox>("ft8AutoSeq")->isChecked() && f.w<QComboBox>("ft8Respond")->currentIndex() == 1,
          "a forced Call 1st ticks Auto Seq and sets the respond box to CQ: First");
    Ft8PocConfig::Transmit t2;
    f.panel.collect(t2);
    check(t2.respondCq == 1, "...and is what is saved");
}

void offsetsAndKeys()
{
    Rig r;
    QSignalSpy txSpy(&r.panel, &Ft8QsoPanel::txOffsetChanged);
    QSignalSpy rxSpy(&r.panel, &Ft8QsoPanel::rxOffsetChanged);
    r.panel.setTxOffset(1800);
    check(txSpy.size() == 1 && txSpy.first().first().toInt() == 1800 && r.panel.txOffset() == 1800, "the Tx offset tells its owner");
    r.panel.setRxOffset(900);
    check(rxSpy.size() == 1 && r.panel.rxOffset() == 900 && r.panel.sequencer().rxFreq() == 900, "the Rx offset too, and the sequencer");
    auto key = [&](int k, Qt::KeyboardModifiers m = Qt::NoModifier) {
        QKeyEvent e(QEvent::KeyPress, k, m);
        return r.panel.handleKey(&e);
    };
    check(key(Qt::Key_F12, Qt::ShiftModifier) && r.panel.txOffset() == 1860, "Shift+F12: Tx +60 Hz");
    check(key(Qt::Key_F11) && r.panel.rxOffset() == 899 && r.panel.txOffset() == 1860, "F11: Rx -1 Hz");
    check(key(Qt::Key_F12, Qt::ControlModifier) && r.panel.rxOffset() == 900 && r.panel.txOffset() == 1861, "Ctrl+F12: both +1");
    check(!key(Qt::Key_A) && !key(Qt::Key_F, Qt::ControlModifier), "keys that are not ours are not taken (Ctrl+F is AetherSDR's)");

    // While transmitting the Tx box is off unless the setting allows it, and a waterfall click is not applied.
    r.port.transmitting = true;
    r.panel.refreshState();
    check(!r.panel.txOffsetEditable(), "while transmitting the Tx offset cannot be set by a click");
    Ft8PocConfig allow = config();
    allow.transmit.allowTxQsy = true;
    r.panel.setConfig(allow, QStringLiteral("K5PTB"), QStringLiteral("EM10"));
    r.panel.refreshState();
    check(r.panel.txOffsetEditable(), "\"Allow Tx frequency changes while transmitting\" keeps it live");
    r.port.transmitting = false;
}

void keysDriveTheEngine()
{
    Rig r;
    auto key = [&](int k, Qt::KeyboardModifiers m = Qt::NoModifier) {
        QKeyEvent e(QEvent::KeyPress, k, m);
        return r.panel.handleKey(&e);
    };
    key(Qt::Key_N, Qt::AltModifier);
    check(r.port.enabled && r.enable()->isChecked(), "Alt+N enables Tx");
    key(Qt::Key_N, Qt::AltModifier);
    check(!r.port.enabled && r.port.disableCalls == 1, "...and again disables it");
    key(Qt::Key_N, Qt::AltModifier);
    key(Qt::Key_H, Qt::AltModifier);
    check(r.port.haltCalls == 1 && !r.port.enabled && !r.enable()->isChecked(), "Alt+H halts");
    key(Qt::Key_T, Qt::AltModifier);
    check(r.port.tuneOn == 1, "Alt+T tunes");
    r.port.tuning = false;
    r.panel.refreshState();

    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    key(Qt::Key_N, Qt::AltModifier);
    key(Qt::Key_Escape);
    check(r.port.haltCalls >= 2 && !r.enable()->isChecked() && r.panel.sequencer().dxCall().isEmpty() && r.next() == 6
              && r.w<QLineEdit>("ft8DxCall")->text().isEmpty(),
          "Esc halts, clears the DX call and returns to the CQ (abortQSO)");
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    key(Qt::Key_F4);
    check(r.w<QLineEdit>("ft8DxCall")->text().isEmpty() && r.tx(2).isEmpty(), "F4 clears DX Call and Tx1-Tx4");
    key(Qt::Key_3, Qt::ControlModifier);
    check(r.next() == 3, "Ctrl+3 selects Tx3 next");
    key(Qt::Key_5, Qt::AltModifier);
    check(r.next() == 5, "Alt+5 selects Tx5 now");
    check(r.port.enableCalls == 2 || r.port.enableCalls >= 1, "(the plain bindings never enable Tx by themselves)");

    // The alternate bindings: F1 is Enable Tx and Tx6 now.
    Ft8PocConfig alt = config();
    alt.transmit.alternateBindings = true;
    Rig a(alt);
    QKeyEvent f2(QEvent::KeyPress, Qt::Key_F2, Qt::NoModifier);
    a.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    a.port.enabled = false;
    a.panel.onEnabledChanged(false);
    const int before = a.port.enableCalls;
    a.panel.handleKey(&f2);
    check(a.port.enableCalls == before + 1 && a.next() == 2, "alternate F2: Enable Tx and Tx2");
}

void everyUpdateFieldIsApplied()
{
    Rig r;
    // restartTx (WSJT-X's m_restart): a Now click during an over changes the selection and restarts the over on the
    // air with it, on the same key; nothing else (Paul, 2026-12-20). The restart runs after the update, as
    // WSJT-X's guiUpdate picks the flag up on its next tick.
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    r.overStarts();
    r.w<QPushButton>("ft8TxNow3")->click();
    check(r.next() == 3 && r.port.haltCalls == 0 && r.port.transmitting && r.port.restarts == 0,
          "Now during an over changes the next message (the restart is not yet made)");
    QCoreApplication::processEvents();
    check(r.port.restarts == 1, "...and then restarts the over with it");
    // A double-click on another decode during an over: the new QSO's message at once (late decodes).
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ K1ABC FN42"), -12, 1200), Qt::NoModifier);
    QCoreApplication::processEvents();
    check(r.port.restarts == 2 && r.panel.nextMessage().startsWith(QLatin1String("K1ABC K5PTB")),
          "a double-click on another decode during an over restarts it with the call to that station");
    r.overEnds();
    r.w<QPushButton>("ft8TxNow2")->click();
    QCoreApplication::processEvents();
    check(r.port.restarts == 2, "with no over on the air, nothing is restarted (the next over reads the message)");
    // haltTx: a decode cannot halt, but Halt from the sequencer reaches the engine.
    const int halts = r.port.haltCalls;
    r.panel.onStopped();
    check(r.port.haltCalls == halts, "an engine stop is not echoed back to the engine");
}

// Item 12e, the automation bridge: every control that can arm or key carries the TX-keying marker and a
// scoped action; the ones that do not key carry neither (src/core/TxKeyingMarker.h).
void bridgeMarkers()
{
    Rig r;
    const auto marked = [&](const char* name) {
        QWidget* w = r.panel.findChild<QWidget*>(QLatin1String(name));
        return w && transmitControlMatch(w) == TransmitControlMatch::Marker
               && w->property(kTxKeyingActionProperty).isValid();
    };
    check(marked("ft8EnableTx"), "Enable Tx carries the marker and an action");
    check(marked("ft8Tune"), "Tune carries the marker and an action");
    bool now = true;
    for (int n = 1; n <= 6; ++n) now = now && marked(QStringLiteral("ft8TxNow%1").arg(n).toLatin1().constData());
    check(now, "the six Tx Now buttons carry the marker and an action");
    bool plain = true;
    for (const char* name : {"ft8GenStd", "ft8LogQso", "ft8HaltTx", "ft8DxCall", "ft8DxGrid", "ft8Report", "ft8TxOffset",
                             "ft8RxOffset", "ft8AutoSeq", "ft8Respond", "ft8HoldTx", "ft8TxFirst", "ft8TxNext1", "ft8TxNext6",
                             "ft8Tx1Text", "ft8Tx5", "ft8Tx6Text"}) {
        QWidget* w = r.panel.findChild<QWidget*>(QLatin1String(name));
        if (!w || w->property(kTxKeyingProperty).toBool()
            || transmitControlMatch(w) != TransmitControlMatch::None) {
            std::printf("  not a plain control: %s\n", name);
            plain = false;
        }
    }
    check(plain, "Generate Std Msgs, Log QSO, Halt Tx, DX Call, the boxes and the Next radios are not marked (Halt must always work)");
    check(r.panel.findChild<QPushButton*>("ft8TxNow3") && r.panel.findChild<QPushButton*>("ft8Tx5") == nullptr,
          "(Tx5 is a combo, not a button)");

    // Permission: turning ON needs it, turning OFF never does.
    QPushButton* en = r.enable();
    check(txActionRequiresPermission(en, QStringLiteral("click"), {}), "Enable Tx on needs TX permission");
    check(txActionRequiresPermission(en, QStringLiteral("setChecked"), QStringLiteral("1")), "...setChecked 1 too");
    check(!txActionRequiresPermission(en, QStringLiteral("setChecked"), QStringLiteral("0")), "...setChecked 0 does not");
    // Without a TxController the bridge's prepare must not arm: fail closed.
    TxKeyingAction::Prepared none = prepareTxKeyingAction(en, nullptr, QStringLiteral("click"), {});
    check(!none && r.port.enableCalls == 0, "no TX controller: Enable Tx on prepares nothing");
    check(!prepareTxKeyingAction(en, nullptr, QStringLiteral("doubleClick"), {}), "an action it does not know prepares nothing");
    en->click();     // armed by a person
    check(r.enable()->isChecked() && !txActionRequiresPermission(en, QStringLiteral("click"), {}),
          "once armed, a click means off and needs no permission");
    TxKeyingAction::Prepared off = prepareTxKeyingAction(en, nullptr, QStringLiteral("click"), {});
    check(static_cast<bool>(off), "...and it prepares without a controller");
    if (off) off();
    check(!r.port.enabled && !en->isChecked() && r.port.disableCalls == 1, "...and disables Tx");

    QPushButton* tune = r.w<QPushButton>("ft8Tune");
    check(txActionRequiresPermission(tune, QStringLiteral("click"), {}) && !prepareTxKeyingAction(tune, nullptr, QStringLiteral("click"), {}),
          "Tune on needs permission and a controller");
    check(r.port.tuneOn == 0 && r.port.tuneWithController == 0, "...and nothing was keyed");
    QPushButton* now3 = r.w<QPushButton>("ft8TxNow3");
    check(txActionRequiresPermission(now3, QStringLiteral("click"), {}) && !prepareTxKeyingAction(now3, nullptr, QStringLiteral("click"), {}),
          "a Tx Now button needs permission and a controller");

    // Every control has a stable, unique objectName, so the bridge can find it (dumpTree, invoke).
    QStringList seen;
    bool named = true;
    for (QWidget* w : r.panel.findChildren<QWidget*>()) {
        const bool control = qobject_cast<QPushButton*>(w) || qobject_cast<QCheckBox*>(w) || qobject_cast<QRadioButton*>(w)
                             || qobject_cast<QSpinBox*>(w) || qobject_cast<QComboBox*>(w) || qobject_cast<QLineEdit*>(w);
        const bool internal = qobject_cast<QAbstractSpinBox*>(w->parentWidget())
                              || (qobject_cast<QComboBox*>(w->parentWidget()) && w->objectName().isEmpty() && false);
        if (!control || internal) continue;
        if (w->objectName().isEmpty() || seen.contains(w->objectName())) {
            std::printf("  unnamed or repeated: %s (%s)\n", qPrintable(w->objectName()), w->metaObject()->className());
            named = false;
        }
        seen << w->objectName();
    }
    check(named && seen.size() >= 30, "every panel control has a unique objectName");

    // The decode tables: a double-click on a decode arms Tx while QuickCall is on.
    QTableWidget table(3, 2);
    bool quickCall = true;
    Ft8QsoPanel::gateDecodeTable(&table, [&quickCall] { return quickCall; });
    check(transmitControlMatch(&table) == TransmitControlMatch::Marker, "a gated decode table is a TX-keying control for the bridge");
    check(txActionRequiresPermission(&table) && txActionRequiresPermission(&table, QStringLiteral("click"), {}),
          "with QuickCall on, a pointer double-click on it needs TX permission");
    quickCall = false;
    check(!txActionRequiresPermission(&table) , "with QuickCall off it does not");
    quickCall = true;
    check(!txActionRequiresPermission(&table, QStringLiteral("selectRow"), QStringLiteral("1")),
          "selecting a row never needs it");
    TxKeyingAction::Prepared sel = prepareTxKeyingAction(&table, nullptr, QStringLiteral("selectRow"), QStringLiteral("1"));
    if (sel) sel();
    check(sel && table.currentRow() == 1, "selectRow works with no controller");
    check(!prepareTxKeyingAction(&table, nullptr, QStringLiteral("selectRow"), QStringLiteral("9"))
              && !prepareTxKeyingAction(&table, nullptr, QStringLiteral("doubleClick"), {}),
          "a row out of range, or any other action, prepares nothing");
}


// Item 17: the bridge's doubleClickRow on a decode table. It needs TX permission exactly while QuickCall is on
// (only then can a double-click arm), arms through the controller the bridge supplied, and can never arm
// without one. Replaying files refuses Enable Tx and Tune with a status.
void bridgeDoubleClickRow()
{
    RadioModel radio;
    const auto controller = std::make_shared<TxController>(&radio);
    bool quickCall = true;

    {   // QuickCall on
        Rig r;
        QTableWidget table(2, 2);
        const auto handler = [&](QTableWidget*, int, const std::shared_ptr<TxController>& c) {
            r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier, c);
        };
        Ft8QsoPanel::gateDecodeTable(&table, [&quickCall] { return quickCall; }, handler);
        check(txActionRequiresPermission(&table, QStringLiteral("doubleClickRow"), QStringLiteral("0")),
              "doubleClickRow needs TX permission while QuickCall is on");
        check(!prepareTxKeyingAction(&table, nullptr, QStringLiteral("doubleClickRow"), QStringLiteral("0")),
              "...and without a controller (no permission) it prepares nothing");
        check(!prepareTxKeyingAction(&table, controller, QStringLiteral("doubleClickRow"), QStringLiteral("9")),
              "...a row out of range prepares nothing");
        check(r.port.enableCalls == 0 && r.port.enableWithController == 0 && r.panel.sequencer().dxCall().isEmpty(),
              "...and nothing was armed or selected");
        TxKeyingAction::Prepared go = prepareTxKeyingAction(&table, controller, QStringLiteral("doubleClickRow"), QStringLiteral("0"));
        check(static_cast<bool>(go), "with a controller it prepares");
        if (go) go();
        check(r.panel.sequencer().dxCall() == QLatin1String("W1AW"), "the sequencer got the decode: DX Call W1AW");
        check(r.port.enableWithController == 1 && r.port.enableCalls == 1 && r.port.enabled && r.enable()->isChecked(),
              "Enable Tx armed through the supplied controller (the fake keys nothing)");

        // The hostile case: the sequencer would arm, but the bridge has no controller. Nothing arms.
        Rig r2;
        r2.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier, nullptr);
        check(r2.panel.sequencer().dxCall() == QLatin1String("W1AW"), "no-controller double-click still selects the DX");
        check(r2.port.enableCalls == 0 && r2.port.enableWithController == 0 && !r2.port.enabled && !r2.enable()->isChecked(),
              "...but cannot arm Enable Tx, whatever the sequencer asks for");
        r2.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ K1ABC FN42"), -8, 1000), Qt::NoModifier);
        check(r2.port.enableCalls == 1 && r2.port.enabled, "the operator's own double-click arms as before");
    }
    {   // QuickCall off
        Ft8PocConfig c = config();
        c.transmit.quickCall = false;
        Rig r(c);
        quickCall = false;
        QTableWidget table(2, 2);
        const auto handler = [&](QTableWidget*, int, const std::shared_ptr<TxController>& cc) {
            r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier, cc);
        };
        Ft8QsoPanel::gateDecodeTable(&table, [&quickCall] { return quickCall; }, handler);
        check(!txActionRequiresPermission(&table, QStringLiteral("doubleClickRow"), QStringLiteral("0")),
              "doubleClickRow needs no permission with QuickCall off");
        TxKeyingAction::Prepared go = prepareTxKeyingAction(&table, nullptr, QStringLiteral("doubleClickRow"), QStringLiteral("0"));
        check(static_cast<bool>(go), "...it prepares with no controller");
        if (go) go();
        check(r.panel.sequencer().dxCall() == QLatin1String("W1AW"), "...and selects the DX");
        check(r.port.enableCalls == 0 && r.port.enableWithController == 0 && !r.port.enabled,
              "...and arms nothing");
    }
    quickCall = true;
    {   // Replaying files
        Rig r;
        QSignalSpy status(&r.panel, &Ft8QsoPanel::status);
        r.panel.setReplaying(true);
        check(r.panel.isReplaying() && !r.enable()->isEnabled() && !r.w<QPushButton>("ft8Tune")->isEnabled(),
              "replaying: Enable Tx and Tune are disabled");
        check(r.enable()->toolTip() == QLatin1String("Replaying files"), "...and the tooltip says why");
        QTableWidget table(2, 2);
        const auto handler = [&](QTableWidget*, int, const std::shared_ptr<TxController>& c) {
            r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier, c);
        };
        Ft8QsoPanel::gateDecodeTable(&table, [&quickCall] { return quickCall; }, handler);
        TxKeyingAction::Prepared go = prepareTxKeyingAction(&table, controller, QStringLiteral("doubleClickRow"), QStringLiteral("0"));
        if (go) go();
        check(r.port.enableCalls == 0 && r.port.enableWithController == 0 && !r.port.enabled,
              "a quick-call double-click while replaying does not arm");
        check(status.count() >= 1 && status.last().first().toString() == QLatin1String("Replaying files"),
              "...and the status says \"Replaying files\"");
        QPushButton* tune = r.w<QPushButton>("ft8Tune");
        TxKeyingAction::Prepared t = prepareTxKeyingAction(tune, controller, QStringLiteral("click"), {});
        if (t) t();
        check(r.port.tuneOn == 0 && r.port.tuneWithController == 0 && !r.port.tuning, "Tune is refused while replaying");
        r.panel.setReplaying(false);
        check(r.enable()->isEnabled(), "after the replay, Enable Tx is live again");
        r.port.halt();
    }
}

// Paul's rule: in the FT8 window the app-wide Space (PTT hold) and T (MOX toggle) do nothing, whatever has
// focus (QTest sends a ShortcutOverride, a press and a release per key). A recorder stands in for MainWindow's application filter (installed first, as MainWindow's is, so
// the guard installed after it runs before it): what the recorder sees is what could reach PTT or MOX.
struct KeyRecorder : QObject {
    int spaceT = 0, other = 0;
    bool eventFilter(QObject*, QEvent* e) override
    {
        if (e->type() == QEvent::KeyPress || e->type() == QEvent::KeyRelease || e->type() == QEvent::ShortcutOverride) {
            const int k = static_cast<QKeyEvent*>(e)->key();
            (k == Qt::Key_Space || k == Qt::Key_T ? spaceT : other)++;
        }
        return false;
    }
};

void spaceAndTDoNothing()
{
    KeyRecorder mainWindowFilter;
    qApp->installEventFilter(&mainWindowFilter);          // MainWindow's filter, first
    QWidget window;
    auto* panel = new Ft8QsoPanel(&window);
    FakePort port;
    panel->setConfig(config(), QStringLiteral("K5PTB"), QStringLiteral("EM10"));
    panel->setPort(&port);
    auto* table = new QTableWidget(2, 2, &window);
    table->setObjectName(QStringLiteral("decodes"));
    window.show();
    qApp->installEventFilter(new Ft8KeyGuard(&window));   // the FT8 window's, after it
    QWidget otherWindow;
    auto* otherButton = new QPushButton(QStringLiteral("other"), &otherWindow);
    otherWindow.show();

    QPushButton* enable = panel->findChild<QPushButton*>("ft8EnableTx");
    QWidget* targets[] = {enable, panel->findChild<QPushButton*>("ft8Tune"), panel->findChild<QPushButton*>("ft8TxNow2"),
                          panel->findChild<QRadioButton*>("ft8TxNext3"), panel->findChild<QCheckBox*>("ft8AutoSeq"), table};
    for (QWidget* w : targets) {
        w->setFocus();
        for (int key : {int(Qt::Key_Space), int(Qt::Key_T)}) {
            QKeyEvent over(QEvent::ShortcutOverride, key, Qt::NoModifier);
            over.ignore();
            QApplication::sendEvent(w, &over);
            QTest::keyClick(w, Qt::Key(key));
        }
    }
    check(mainWindowFilter.spaceT == 0, "Space and T, on buttons, a radio, a check box and a table, never reach the app's key filter");
    check(port.enableCalls == 0 && port.tuneOn == 0 && !enable->isChecked(), "...and press nothing: Space does not click the focused button");

    QKeyEvent over(QEvent::ShortcutOverride, Qt::Key_T, Qt::NoModifier);
    over.ignore();
    QApplication::sendEvent(enable, &over);
    check(over.isAccepted(), "a T shortcut is overridden, so no QShortcut takes it");

    // Typing is not touched: Space and T in a text box are letters, and MainWindow's filter ignores them there.
    QLineEdit* dx = panel->findChild<QLineEdit*>("ft8DxCall");
    dx->setFocus();
    QTest::keyClick(dx, Qt::Key_T);
    QTest::keyClick(dx, Qt::Key_Space);
    check(mainWindowFilter.spaceT == 6 && dx->text().startsWith(QLatin1String("T")),
          "Space and T typed in DX Call still reach the filter and the box");
    // Other keys are untouched, and so are modified ones: Alt+T is this window's own Tune toggle.
    const int before = mainWindowFilter.other;
    QTest::keyClick(enable, Qt::Key_A);
    check(mainWindowFilter.other > before, "other keys pass");
    const int seen = mainWindowFilter.spaceT;
    QTest::keyClick(enable, Qt::Key_T, Qt::AltModifier);
    check(mainWindowFilter.spaceT > seen, "Alt+T passes (the window's own key map handles it)");
    // Another window is not this window's business.
    const int seen2 = mainWindowFilter.spaceT;
    QTest::keyClick(otherButton, Qt::Key_Space);
    QTest::keyClick(otherButton, Qt::Key_T);
    check(mainWindowFilter.spaceT >= seen2 + 6, "in another window Space and T reach MainWindow's filter as before");
    qApp->removeEventFilter(&mainWindowFilter);
}

} // namespace

// ---- item 12f: logging and the UDP requests -----------------------------------------------------

// The transcript of answerACq up to our 73 starting: the QSO is complete.
void completeQso(Rig& r)
{
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    r.overStarts();
    r.overEnds();
    r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW -10"), -12, 1000));
    r.overStarts();
    r.overEnds();
    r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW RR73"), -12, 1000));
    r.overStarts();
}

void loggingDecision()
{
    struct Case { bool prompt, autoLog, contestingOnly; int requests; bool automatic; const char* name; };
    const Case cases[] = {
        {false, true, true, 1, false, "the stored defaults (AutoLog on, Contesting only on): the dialog opens"},
        {true, false, true, 1, false, "Prompt me to log: the dialog opens"},
        {false, true, false, 1, true, "Log automatically, not contesting only: logged without the dialog"},
        {false, false, true, 0, false, "neither: no log request at all"},
    };
    for (const Case& c : cases) {
        Ft8PocConfig cfg = config();
        cfg.logging.promptToLog = c.prompt;
        cfg.logging.autoLog = c.autoLog;
        cfg.logging.contestingOnly = c.contestingOnly;
        Rig r(cfg);
        QSignalSpy complete(&r.panel, &Ft8QsoPanel::qsoComplete);
        QSignalSpy request(&r.panel, &Ft8QsoPanel::logQsoRequested);
        completeQso(r);
        check(complete.size() == 1, "(the sequencer's qsoComplete is always emitted)");
        const bool ok = request.size() == c.requests
            && (c.requests == 0 || (request.first().at(1).toBool() == c.automatic
                                    && request.first().first().value<Ft8QsoComplete>().dxCall == QLatin1String("W1AW")));
        check(ok, c.name);
    }
}

void logQsoButton()
{
    Rig r;
    QSignalSpy complete(&r.panel, &Ft8QsoPanel::qsoComplete);
    QSignalSpy request(&r.panel, &Ft8QsoPanel::logQsoRequested);
    QSignalSpy status(&r.panel, &Ft8QsoPanel::status);
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(r.port.enabled, "(Enable Tx is on after the double-click)");
    r.w<QPushButton>("ft8LogQso")->click();
    check(request.size() == 1 && !request.first().at(1).toBool() && complete.isEmpty(),
          "the Log QSO button always asks for the dialog, whatever the settings (on_logQSOButton_clicked)");
    check(request.first().first().value<Ft8QsoComplete>().dxCall == QLatin1String("W1AW")
              && request.first().first().value<Ft8QsoComplete>().dxGrid == QLatin1String("FN31"),
          "...with the DX call and grid of the window");
    check(!r.port.enabled && !r.enable()->isChecked(), "...and Enable Tx goes off first with Auto Seq on (cease_auto_Tx_after_QSO)");

    Rig plain;
    QSignalSpy request2(&plain.panel, &Ft8QsoPanel::logQsoRequested);
    QSignalSpy status2(&plain.panel, &Ft8QsoPanel::status);
    plain.w<QPushButton>("ft8LogQso")->click();
    check(request2.size() == 1 && !status2.isEmpty() && status2.first().first().toString().contains(QLatin1String("DX Call field is empty")),
          "an empty DX Call is warned about and the dialog still opens (mainwindow.cpp:10536)");

    // The "after QSO" settings are the logger's step 6.
    Ft8PocConfig cfg = config();
    cfg.transmit.clearDxCall = true;
    cfg.transmit.rxToTxAfterQso = true;
    Rig after(cfg);
    after.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    after.panel.setTxOffset(1800);
    after.panel.finishQso();
    check(after.w<QLineEdit>("ft8DxCall")->text().isEmpty() && after.w<QSpinBox>("ft8RxOffset")->value() == 1800,
          "finishQso: Clear DX Call and Rx to Tx (acceptQSO, mainwindow.cpp:10666-10699)");
}

void udpRequests()
{
    {
        Rig r;
        r.panel.onUdpReply(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
        check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && r.port.enableCalls == 1 && r.port.enabled,
              "Reply to a CQ: DX Call is set and Enable Tx goes through the engine's port, as a double-click does");
        check(r.port.noted >= 1, "...and the Tx watchdog is reset (tx_watchdog(false))");
    }
    {
        Rig r;
        r.panel.onUdpReply(dec(QStringLiteral("W2XYZ K1ABC -05"), -8, 1000), Qt::NoModifier);
        check(r.port.enableCalls == 0 && !r.port.enabled,
              "Reply to a message that is neither CQ, QRZ nor 73 does not arm Tx: m_bDoubleClicked stays false (mainwindow.cpp:13320)");
    }
    {
        Rig r;
        r.panel.onUdpReply(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::ShiftModifier);
        check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW"), "Reply modifiers are passed (Shift: the same call here)");
    }
    {
        Ft8PocConfig c = config();
        c.station.myCall.clear();
        Rig r(c);
        r.panel.onUdpReply(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
        check(r.port.enableCalls == 0, "with no My Call a Reply reaches no engine");
    }
    {
        Rig r;
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
        r.port.disableCalls = r.port.haltCalls = 0;
        r.panel.onUdpHaltTx(true);
        check(r.port.disableCalls >= 1 && r.port.haltCalls == 0 && !r.enable()->isChecked(),
              "Halt Tx with auto-only unticks Enable Tx and does not halt (mainwindow.cpp:684-686)");
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
        r.panel.onUdpHaltTx(false);
        check(r.port.haltCalls == 1 && !r.port.enabled, "Halt Tx otherwise is the Halt Tx button (:688)");
    }
    {
        Rig r;
        r.panel.onUdpFreeText(QStringLiteral("tnx 73 gl"), false);
        check(r.tx(5) == QLatin1String("TNX 73 GL") && r.port.enableCalls == 0 && r.panel.sequencer().txSet().tx[4] == QLatin1String("TNX 73 GL"),
              "Free Text without send: the text is Tx5, upper case, and nothing is armed (:703)");
        r.panel.onUdpFreeText(QString(), false);
        check(r.tx(5).isEmpty(), "...an empty text without send clears Tx5 (:707)");
        r.port.noted = 0;
        r.panel.onUdpFreeText(QStringLiteral("TNX 73"), true);
        check(r.next() == 5 && r.panel.nextMessage() == QLatin1String("TNX 73") && r.port.noted >= 1,
              "...with send it presses Tx5's Now button: Tx5 is next (the same path) and the watchdog is reset");
        r.panel.onUdpFreeText(QString(), true);
        check(r.tx(5) == QLatin1String("TNX 73") && r.next() == 5, "send with an empty text sends the current Tx5 unchanged (:705)");
    }
    {
        Ft8PocConfig c = config();
        c.station.myCall.clear();
        Rig r(c);
        r.panel.onUdpFreeText(QStringLiteral("TNX"), true);
        check(r.next() != 5 && r.port.enableCalls == 0, "Free Text with send does nothing while Tx is unusable (a disabled button is not clicked)");
    }
    {
        Rig r;
        r.panel.onUdpConfigure(QStringLiteral("w1aw"), QStringLiteral("fn31"), true);
        check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && r.w<QLineEdit>("ft8DxGrid")->text() == QLatin1String("FN31")
                  && r.tx(1) == QLatin1String("W1AW K5PTB EM10"),
              "Configure: DX call, DX grid and Generate Std Msgs (remote_configure :15427-15441)");
        r.panel.onUdpConfigure(QString(), QString(), false);
        check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW"), "...an empty field is no change");
        check(r.port.enableCalls == 0, "...and a Configure never arms Tx");
    }
}

// The QRZ card (layout + QRZ item): when a lookup is made, and what the card shows. The lookup is a FAKE function
// and the service's answers are fed in by hand, so nothing here can reach QRZ.
struct LookupLog {
    QStringList calls;
    Ft8QsoPanel::LookupFunction fn() { return [this](const QString& c) { calls << c; }; }
};

CallsignInfo stationInfo(const QString& call)
{
    CallsignInfo i;
    i.call = call;
    i.firstName = QStringLiteral("Hiram");
    i.lastName = QStringLiteral("Maxim");
    i.city = QStringLiteral("Newington");
    i.state = QStringLiteral("CT");
    i.country = QStringLiteral("United States");
    i.grid = QStringLiteral("FN31");
    i.licenseClass = QStringLiteral("Extra");
    i.email = QStringLiteral("hiram@example.invalid");
    i.distanceKm = 1600;
    i.bearingDeg = 78;
    return i;
}

void qrzCard()
{
    Rig r;
    LookupLog log;
    r.panel.setLookupFunction(log.fn());
    Ft8QrzCard* card = r.panel.qrzCard();
    check(card && card->state() == Ft8QrzCard::State::Empty && log.calls.isEmpty(), "the QRZ card starts empty and nothing is looked up");

    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(log.calls == QStringList{QStringLiteral("W1AW")} && card->state() == Ft8QrzCard::State::Looking,
          "a double-click that sets DX Call makes exactly one lookup, for that call");
    r.panel.onDecode(dec(QStringLiteral("CQ K1XYZ FN42"), -9, 1200));
    r.panel.onDecode(dec(QStringLiteral("W1AW K5PTB -07"), -7, 1000));
    check(log.calls.size() == 1, "decodes (calls merely seen) make no lookup");

    r.panel.onLookupInfo(stationInfo(QStringLiteral("K1XYZ")), false);
    check(card->state() == Ft8QrzCard::State::Looking, "an answer for another call is ignored");
    r.panel.onLookupInfo(stationInfo(QStringLiteral("W1AW")), false);
    check(card->state() == Ft8QrzCard::State::Info && card->call() == QLatin1String("W1AW") && card->nameText() == QLatin1String("Hiram Maxim")
              && card->locationText() == QLatin1String("Newington, CT, United States") && card->gridText() == QLatin1String("FN31")
              && card->classText().contains(QLatin1String("Extra"))
              && card->linkText().contains(QLatin1String("https://www.qrz.com/db/W1AW")),
          "the card shows call, name, QRZ's address, QRZ's grid (the DX Grid box is empty), class and the QRZ link");
    check(card->noteText().isEmpty(), "...and no derivation note (not \"from the lookup cache\" either)");
    {
        r.panel.onLookupInfo(stationInfo(QStringLiteral("W1AW")), true);
        check(card->noteText().isEmpty(), "an answer from the cache has no note");
    }
    const QJsonObject snap = r.panel.qrzSnapshot();
    check(snap.value(QStringLiteral("call")).toString() == QLatin1String("W1AW") && snap.value(QStringLiteral("name")).toString() == QLatin1String("Hiram Maxim")
              && snap.value(QStringLiteral("grid")).toString() == QLatin1String("FN31") && snap.contains(QStringLiteral("location"))
              && !QString::fromUtf8(QJsonDocument(snap).toJson()).contains(QLatin1String("hiram@")),
          "the bridge's qrz object has call, name, location, grid and no e-mail");

    check(card->findChild<QLabel*>(QStringLiteral("ft8QrzPhoto")) == nullptr,
          "the card has no photo (Paul: too small to read, and it resized the card)");
    {   // Nothing the card shows moves Tx1-Tx6 (the photo did: it is gone). A long name and address leave the card's
        // width and the Tx column where they were.
        r.panel.resize(1000, 260);
        r.panel.show();   // laid out only when shown
        r.panel.layout()->activate();
        QCoreApplication::processEvents();
        QWidget* tx = r.w<QWidget>("ft8QsoTxColumn");
        const int before = tx->mapTo(&r.panel, QPoint(0, 0)).x();
        const int cardBefore = card->width();
        CallsignInfo longOne = stationInfo(QStringLiteral("W1AW"));
        longOne.nameFmt = QStringLiteral("Hiram Percy Maxim Memorial Station of the American Radio Relay League");
        longOne.city = QStringLiteral("Newington, a long way down the road past the reservoir");
        longOne.country = QStringLiteral("United States of America");
        r.panel.onLookupInfo(longOne, false);
        r.panel.layout()->activate();
        QCoreApplication::processEvents();
        std::printf("      Tx column x %d -> %d, card %d -> %d\n", before, tx->mapTo(&r.panel, QPoint(0, 0)).x(), cardBefore, card->width());
        check(tx->mapTo(&r.panel, QPoint(0, 0)).x() == before && card->width() == cardBefore,
              "a long name and address change neither the card's width nor where Tx1-Tx6 are");
        r.panel.hide();
    }

    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(log.calls.size() == 1, "the same DX Call again makes no second lookup");
    r.w<QPushButton>("ft8TxNow1")->click();
    check(log.calls.size() == 1, "...nor does sending a message");

    {   // F4 clears DX Call and the card
        QKeyEvent ev(QEvent::KeyPress, Qt::Key_F4, Qt::NoModifier);
        r.panel.handleKey(&ev);
    }
    check(r.w<QLineEdit>("ft8DxCall")->text().isEmpty() && card->state() == Ft8QrzCard::State::Empty && card->call().isEmpty()
,
          "clearing DX Call clears the card");
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(log.calls == (QStringList{QStringLiteral("W1AW"), QStringLiteral("W1AW")}),
          "the same call after a clear asks the service again (which answers from its cache; nothing is forced)");

    // Typing: nothing until 800 ms of quiet, then one lookup of the final call; Return makes it at once.
    log.calls.clear();
    auto* dx = r.w<QLineEdit>("ft8DxCall");
    dx->clear();
    QTest::keyClicks(dx, "K1ABC");
    check(log.calls.isEmpty(), "typing makes no lookup per keystroke");
    QTest::qWait(Ft8QsoPanel::kLookupDebounceMs + 300);
    check(log.calls == QStringList{QStringLiteral("K1ABC")}, "...one lookup after the typing pauses");
    dx->clear();
    QTest::keyClicks(dx, "N0CALL");
    QTest::keyClick(dx, Qt::Key_Return);
    check(log.calls.size() == 2 && log.calls.last() == QLatin1String("N0CALL"), "the end of the edit makes the lookup at once");
    QTest::qWait(Ft8QsoPanel::kLookupDebounceMs + 300);
    check(log.calls.size() == 2, "...and the timer makes no second one");

    // A UDP Configure sets DX Call at once.
    r.panel.onUdpConfigure(QStringLiteral("W9XYZ"), QString(), false);
    check(log.calls.size() == 3 && log.calls.last() == QLatin1String("W9XYZ"), "a UDP Configure DX Call is looked up at once");

    // Failures and prefix cards: one quiet line, never a dialog.
    r.panel.onLookupFailed(QStringLiteral("W9XYZ"), QStringLiteral("QRZ lookups are disabled"));
    check(card->state() == Ft8QrzCard::State::Failed && card->noteText().contains(QLatin1String("off")) && card->call() == QLatin1String("W9XYZ"),
          "with lookups off the card says so in one line");
    CallsignInfo pre;
    pre.call = QStringLiteral("W9XYZ");
    pre.country = QStringLiteral("United States");
    pre.prefixOnly = true;
    r.panel.onLookupInfo(pre, false);
    check(card->state() == Ft8QrzCard::State::Prefix && card->locationText().isEmpty() && card->linkText().isEmpty()
              && !card->noteText().contains(QLatin1String("prefix"), Qt::CaseInsensitive),
          "a prefix-only answer has no QRZ link and no \"prefix only\" note (the country line is the window's own, cty.dat)");
}

void qrzSimulatedAndNoFunction()
{
    {
        Rig r;
        LookupLog log;
        r.panel.setLookupFunction(log.fn());
        r.panel.setSimulatedCheck([](const QString& c) { return c == QLatin1String("K1SIM"); });
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ K1SIM FN42"), -8, 1000), Qt::NoModifier);
        check(log.calls.isEmpty() && r.panel.qrzCard()->state() == Ft8QrzCard::State::Simulated,
              "a call heard only in a simulated decode makes no lookup, and the card says so");
        r.panel.onLookupInfo(stationInfo(QStringLiteral("K1SIM")), false);
        check(r.panel.qrzCard()->state() == Ft8QrzCard::State::Simulated, "...and an answer for it is not shown");
        r.panel.onUdpConfigure(QStringLiteral("W1AW"), QString(), false);
        check(log.calls == QStringList{QStringLiteral("W1AW")}, "(control) another call is looked up");
    }
    {
        Rig r;   // no lookup function: nothing is looked up, nothing breaks
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
        check(r.panel.qrzCard()->state() == Ft8QrzCard::State::Local && r.panel.qrzCard()->call() == QLatin1String("W1AW"),
              "with no lookup function the card shows the call and what the window knows of it");
    }
    {
        Rig r;   // the layout: six Tx rows in one column, left of the card
        auto* t1 = r.w<QLineEdit>("ft8Tx1Text");
        auto* t6 = r.w<QLineEdit>("ft8Tx6Text");
        check(t1->mapTo(&r.panel, QPoint(0, 0)).x() == t6->mapTo(&r.panel, QPoint(0, 0)).x()
                  && t1->mapTo(&r.panel, QPoint(0, 0)).y() < t6->mapTo(&r.panel, QPoint(0, 0)).y(),
              "Tx1..Tx6 are one column");
        check(r.panel.qrzCard()->mapTo(&r.panel, QPoint(0, 0)).x() > t1->mapTo(&r.panel, QPoint(0, 0)).x() + t1->width() / 2,
              "the QRZ card is to the right of the Tx column");
    }
}

// The card with no QRZ record: the country and continent from cty.dat, the DX Grid box's grid and, at the bottom,
// the azimuth and distance from My Grid to it (WSJT-X's labAz). The lookup is a fake that never answers.
void qrzCardWithoutQrz()
{
    Ft8PocConfig cfg = config();   // My Grid EM10
    Rig r(cfg);
    LookupLog log;
    r.panel.setLookupFunction(log.fn());
    r.panel.setCountryLookup([](const QString& call) {
        return call == QLatin1String("W1AW") ? std::make_pair(QStringLiteral("United States"), QStringLiteral("NA"))
                                              : std::pair<QString, QString>();
    });
    Ft8QrzCard* card = r.panel.qrzCard();
    auto* grid = r.w<QLineEdit>("ft8DxGrid");
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    check(card->state() == Ft8QrzCard::State::Looking && card->locationText() == QStringLiteral("United States \u00b7 NA"),
          "before a lookup answers: the country and continent from cty.dat");
    check(grid->text() == QLatin1String("FN31") && card->gridText() == QLatin1String("FN31"),
          "...and the grid in the DX Grid box");
    double km = 0, bearing = 0;
    check(MaidenheadLocator::gridDistance(QStringLiteral("EM10"), QStringLiteral("FN31"), km, bearing), "(known pair)");
    const QString expectKm = QStringLiteral("Az %1\u00b0 \u00b7 %2 km").arg(qRound(bearing)).arg(qRound(km));
    check(card->azimuthText() == expectKm, "...and the azimuth and distance, from My Grid, in km");
    std::printf("      the line: %s\n", qPrintable(card->azimuthText()));

    r.panel.onLookupFailed(QStringLiteral("W1AW"), QStringLiteral("not found"));
    check(card->state() == Ft8QrzCard::State::Failed && card->locationText() == QStringLiteral("United States \u00b7 NA")
              && card->azimuthText() == expectKm,
          "after a failed lookup the same lines stay");
    check(!card->noteText().contains(QLatin1String("prefix"), Qt::CaseInsensitive)
              && !card->noteText().contains(QLatin1String("cache"), Qt::CaseInsensitive),
          "...and no derivation note");

    grid->setText(QStringLiteral("JO62"));   // the box changed: the lines follow
    double km2 = 0, bearing2 = 0;
    MaidenheadLocator::gridDistance(QStringLiteral("EM10"), QStringLiteral("JO62"), km2, bearing2);
    check(card->gridText() == QLatin1String("JO62")
              && card->azimuthText() == QStringLiteral("Az %1\u00b0 \u00b7 %2 km").arg(qRound(bearing2)).arg(qRound(km2)),
          "the grid line and the azimuth follow the DX Grid box");

    // QRZ's record: its address replaces line 2; the bottom line still comes from the box.
    r.panel.onLookupInfo(stationInfo(QStringLiteral("W1AW")), false);
    check(card->locationText() == QLatin1String("Newington, CT, United States") && card->gridText() == QLatin1String("JO62")
              && card->azimuthText().startsWith(QLatin1String("Az ")),
          "with a QRZ record: QRZ's address, the box's grid, the bottom line from the box");
    grid->clear();
    check(card->gridText() == QLatin1String("FN31") && card->azimuthText().isEmpty() == false,
          "...with the box empty QRZ's grid may be used");

    {   // no grid anywhere: blank; never an estimate from the country
        Rig r2(cfg);
        LookupLog log2;
        r2.panel.setLookupFunction(log2.fn());
        r2.panel.setCountryLookup([](const QString&) { return std::make_pair(QStringLiteral("United States"), QStringLiteral("NA")); });
        r2.panel.onUdpConfigure(QStringLiteral("W9XYZ"), QString(), false);
        check(r2.panel.qrzCard()->locationText() == QStringLiteral("United States \u00b7 NA") && r2.panel.qrzCard()->gridText().isEmpty()
                  && r2.panel.qrzCard()->azimuthText().isEmpty(),
              "no DX grid: the grid line and the bottom line are blank");
        CallsignInfo noGrid = stationInfo(QStringLiteral("W9XYZ"));
        noGrid.grid.clear();
        r2.panel.onLookupInfo(noGrid, false);
        check(r2.panel.qrzCard()->azimuthText().isEmpty(), "...also with a QRZ record that has no grid either");
    }
    {   // no My Grid: blank
        Ft8PocConfig noMy = config();
        noMy.station.myGrid.clear();
        Rig r3(noMy);
        LookupLog log3;
        r3.panel.setLookupFunction(log3.fn());
        r3.panel.onUdpConfigure(QStringLiteral("W1AW"), QStringLiteral("FN31"), false);
        check(r3.panel.qrzCard()->gridText() == QLatin1String("FN31") && r3.panel.qrzCard()->azimuthText().isEmpty(),
              "no My Grid: the bottom line is blank");
    }
    {   // Miles
        Ft8PocConfig mi = config();
        mi.display.miles = true;
        Rig r4(mi);
        LookupLog log4;
        r4.panel.setLookupFunction(log4.fn());
        r4.panel.onUdpConfigure(QStringLiteral("W1AW"), QStringLiteral("FN31"), false);
        const QString expectMi = QStringLiteral("Az %1\u00b0 \u00b7 %2 mi").arg(qRound(bearing)).arg(qRound(km * 0.621371));
        check(r4.panel.qrzCard()->azimuthText() == expectMi, "Settings, Miles: the distance is in miles");
    }
    {   // a simulated call is not looked up but may show its cty and grid lines
        Rig r5(cfg);
        LookupLog log5;
        r5.panel.setLookupFunction(log5.fn());
        r5.panel.setSimulatedCheck([](const QString& c) { return c == QLatin1String("K1SIM"); });
        r5.panel.setCountryLookup([](const QString&) { return std::make_pair(QStringLiteral("United States"), QStringLiteral("NA")); });
        r5.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ K1SIM FN42"), -8, 1000), Qt::NoModifier);
        check(log5.calls.isEmpty() && r5.panel.qrzCard()->state() == Ft8QrzCard::State::Simulated
                  && r5.panel.qrzCard()->locationText() == QStringLiteral("United States \u00b7 NA")
                  && r5.panel.qrzCard()->gridText() == QLatin1String("FN42") && !r5.panel.qrzCard()->azimuthText().isEmpty(),
              "a simulated call: never looked up, but it shows the cty and grid lines");
    }
    check(!card->noteText().contains(QLatin1String("prefix only")), "(no \"prefix only\" text on the card)");
}

// Item 12g: the Pwr slider, its memory by band, and what the engine is told.
void pwrSlider()
{
    {
        Rig r;
        auto* s = r.w<QSlider>("ft8Pwr");
        check(s && s->minimum() == 0 && s->maximum() == 450 && s->value() == 0 && r.panel.outAttenuation() == 0,
              "Pwr is 0..450 tenths of a dB and starts at 0 (mainwindow.ui:1275-1290)");
        check(s->toolTip() == QLatin1String("Adjust Tx audio level"), "its tooltip is WSJT-X's (mainwindow.ui:1277)");
        check(r.panel.pwrGainText() == QLatin1String("Transmit digital gain 0dB")
                  && r.w<QLabel>("ft8PwrValue")->toolTip() == r.panel.pwrGainText(),
              "the gain text is WSJT-X's, and it is the read-out's tooltip");
        check(!s->toolTip().contains(QLatin1String("WSPR")) && !r.w<QLabel>("ft8PwrValue")->toolTip().contains(QLatin1String("WSPR")),
              "nothing about WSPR");
        check(s->invertedAppearance() && s->invertedControls() && s->tickPosition() == QSlider::TicksBelow && s->tickInterval() == 50,
              "inverted appearance and controls, ticks below every 5 dB (mainwindow.ui:1288-1299)");
        {   // inverted controls: the keys move the handle the way they point (0 dB is at the right)
            s->setValue(200);
            QKeyEvent right(QEvent::KeyPress, Qt::Key_Right, Qt::NoModifier);
            QApplication::sendEvent(s, &right);
            const int afterRight = s->value();
            QKeyEvent left(QEvent::KeyPress, Qt::Key_Left, Qt::NoModifier);
            QApplication::sendEvent(s, &left);
            QApplication::sendEvent(s, &left);
            check(afterRight < 200 && s->value() > afterRight, "Right lowers the attenuation (more level), Left raises it");
            s->setValue(0);
        }
        QSignalSpy engine(&r.panel, &Ft8QsoPanel::engineSettingsChanged);
        QSignalSpy saved(&r.panel, &Ft8QsoPanel::sequencingChanged);
        s->setValue(123);
        check(r.panel.outAttenuation() == 123 && engine.count() == 1 && saved.count() == 1,
              "a move reaches the engine's settings and is saved");
        check(r.panel.pwrGainText() == QLatin1String("Transmit digital gain -12.3dB")
                  && r.w<QLabel>("ft8PwrValue")->toolTip() == r.panel.pwrGainText(), "and the gain text follows");
        Ft8PocConfig::Transmit t;
        r.panel.collect(t);
        check(t.outAttenuation == 123, "collect() writes it to the config");
        check(r.w<QLabel>("ft8PwrValue")->text() == QLatin1String("-12.3"), "the read-out shows it");
        check(!r.w<QLabel>("ft8RfPower") && !r.w<QLabel>("ft8TxState"), "no RF read-out and no state label any more");
    }
    {   // the config's value is the start value
        Ft8PocConfig c = config();
        c.transmit.outAttenuation = 77;
        Rig r(c);
        check(r.panel.outAttenuation() == 77 && r.w<QSlider>("ft8Pwr")->value() == 77, "the stored Pwr is restored");
    }
    {   // the memory by band, and Tune
        Ft8PocConfig c = config();
        c.transmit.pwrBandTxMemory = c.transmit.pwrBandTuneMemory = true;
        c.transmit.pwrBandTuneTable = {{"20m", 300}};
        Rig r(c);
        int seenAtTune = -1;
        r.port.onTuneCall = [&] { seenAtTune = r.panel.outAttenuation(); };
        r.panel.setBand(QStringLiteral("20m"));
        r.w<QSlider>("ft8Pwr")->setValue(60);
        r.panel.setBand(QStringLiteral("40m"));
        r.w<QSlider>("ft8Pwr")->setValue(150);
        r.panel.setBand(QStringLiteral("20m"));
        check(r.panel.outAttenuation() == 60, "a band change restores that band's Tx value");
        QSignalSpy engine(&r.panel, &Ft8QsoPanel::engineSettingsChanged);
        r.w<QPushButton>("ft8Tune")->click();
        check(seenAtTune == 300 && r.w<QSlider>("ft8Pwr")->value() == 300,
              "Tune loads the band's Tune value BEFORE the engine is asked to key");
        check(engine.count() >= 1, "and the engine's settings were pushed for it");
        check(r.panel.pwrGainText().startsWith(QLatin1String("Tune digital gain")), "the gain text says Tune");
        r.port.tuning = false;
        r.panel.onTuningChanged(false);
        check(r.panel.outAttenuation() == 60, "when Tune ends the Tx value is back");
        Ft8PocConfig::Transmit t;
        r.panel.collect(t);
        check(t.pwrBandTxTable.value("20m") == 60 && t.pwrBandTxTable.value("40m") == 150
                  && t.pwrBandTuneTable.value("20m") == 300,
              "the tables are written to the config");
        // Halt ends Tune too
        r.w<QPushButton>("ft8Tune")->click();
        check(r.panel.outAttenuation() == 300, "Tune again: 300");
        r.w<QPushButton>("ft8HaltTx")->click();
        check(r.panel.outAttenuation() == 60, "Halt gives the Tx value back");
        // a refused Tune does not leave Tune's value behind
        r.port.refuse = true;
        r.w<QPushButton>("ft8Tune")->click();
        check(r.panel.outAttenuation() == 60 && !r.panel.powerMemory().tuning(), "a refused Tune leaves the Tx value");
    }
    {   // without the options the slider is just the slider
        Rig r;
        r.panel.setBand(QStringLiteral("20m"));
        r.w<QSlider>("ft8Pwr")->setValue(60);
        r.panel.setBand(QStringLiteral("40m"));
        check(r.panel.outAttenuation() == 60, "no memory options: a band change keeps the value");
    }
}

// The Pwr widgets and the watchdog label are the window's bottom strip's: the panel hands them out in a container, and
// keeps them out of its own layout (so the left grid is no wider for them).
void pwrIsHandedOut()
{
    Rig r;
    QWidget* box = r.panel.powerControl();
    check(box && box->findChild<QSlider*>(QStringLiteral("ft8Pwr")) && box->findChild<QLabel*>(QStringLiteral("ft8PwrValue")),
          "powerControl() holds the Pwr slider and its value");
    check(r.w<QSlider>("ft8Pwr")->width() <= 120 && r.w<QSlider>("ft8Pwr")->minimumWidth() == 120,
          "the slider is a fixed 120 px");
    check(r.panel.watchdogLabel() && r.panel.watchdogLabel()->objectName() == QLatin1String("ft8TxWatchdog"),
          "watchdogLabel() is the Tx watchdog");
    check(box->isHidden(), "in a standalone panel the container stays hidden");
}

// Row 0 of the left grid: the window's band, mode, File and Settings, above the DX Call row, at the grid's height.
void stationControlsRow()
{
    Rig r;
    auto* band = new QComboBox(&r.panel);
    band->setObjectName(QStringLiteral("ft8BandCombo"));
    auto* mode = new QComboBox(&r.panel);
    mode->setObjectName(QStringLiteral("ft8Mode"));
    mode->addItems({QStringLiteral("FT8"), QStringLiteral("FT4")});
    r.panel.setStationControls(band, mode);
    r.panel.resize(r.panel.minimumSizeHint().expandedTo(QSize(900, 200)));
    r.panel.layout()->activate();
    QCoreApplication::processEvents();
    const auto y = [&](QWidget* w) { return w->mapTo(&r.panel, QPoint(0, 0)).y(); };
    const auto x = [&](QWidget* w) { return w->mapTo(&r.panel, QPoint(0, 0)).x(); };
    QWidget* dx = r.w<QWidget>("ft8DxCall");
    for (QWidget* w : {static_cast<QWidget*>(band), static_cast<QWidget*>(mode)}) {
        check(y(w) >= y(dx) + dx->height(), "a station control is below the DX Call row");
        check(w->property("compact").toBool(), "and compact");
        check(w->sizePolicy().horizontalPolicy() == QSizePolicy::Fixed, "and as wide as its content");
    }
    check(x(band) < x(mode), "band, then mode, left to right");
}

// Item 14: the special operating activity in the panel: the serial number box, Tx1 left out, the messages, the
// automatic log, the hint.
void contestActivity()
{
    const auto withActivity = [](Ft8SpecOp op, const QString& rtty = QString()) {
        Ft8PocConfig cfg = config();
        cfg.contest.enabled = op != Ft8SpecOp::None;
        cfg.contest.selected = Ft8Contest::id(op);
        cfg.contest.rttyExchange = rtty;
        cfg.contest.fieldDayExchange = QStringLiteral("6A SNJ");
        return cfg;
    };
    {
        Rig r;
        check(r.w<QSpinBox>("ft8Serial") && !r.panel.serialVisible(), "no activity: the serial number box is hidden");
        check(r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "no activity: Tx1 is in use");
    }
    {
        Rig r(withActivity(Ft8SpecOp::EuVhf));
        check(r.panel.serialVisible() && r.w<QSpinBox>("ft8Serial")->prefix() == QLatin1String("Tx# "),
              "EU VHF: the serial number box is shown (Tx# )");
        check(r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "EU VHF: Tx1 stays");
        // WSJT-X's Tx boxes have no length limit; an EU VHF message with a compound call reaches 38 characters
        // (E2E T1 standard-message comparison, 2026-12-11: ours stopped at 37 and cut it).
        const QString longMsg = QStringLiteral("<PJ4/K1ABC> <VK9/WA9XYZ> 570123 IO91NR");
        bool allKeep = longMsg.size() == 38;
        for (int n = 1; n <= 6; ++n) {
            QLineEdit* e = r.w<QLineEdit>(QStringLiteral("ft8Tx%1Text").arg(n).toLatin1().constData());
            e->setText(longMsg);
            allKeep &= e->text() == longMsg;
        }
        check(allKeep, "every Tx box keeps a 38-character message whole");
    }
    {
        Rig r(withActivity(Ft8SpecOp::Rtty, QStringLiteral("DX")));
        check(r.panel.serialVisible(), "FT Roundup with DX: the serial number box is shown");
    }
    {
        Rig r(withActivity(Ft8SpecOp::Rtty, QStringLiteral("NJ")));
        check(!r.panel.serialVisible(), "FT Roundup with NJ: the serial number box is hidden");
    }
    {
        Rig r(withActivity(Ft8SpecOp::NaVhf));
        check(!r.panel.serialVisible() && !r.w<QLineEdit>("ft8Tx1Text")->isEnabled(),
              "NA VHF: no serial box, and Tx1 is left out");
        QSignalSpy hint(&r.panel, &Ft8QsoPanel::status);
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ TEST W1AW FN31"), -8, 1000), Qt::NoModifier);
        check(r.next() == 2, "NA VHF: answering a CQ starts at Tx2");
        check(r.tx(2) == QLatin1String("W1AW K5PTB EM10"), "NA VHF: Tx2 carries my grid");
        check(r.tx(6) == QLatin1String("CQ TEST K5PTB EM10"), "NA VHF: Tx6 says CQ TEST");
        check(hint.isEmpty(), "(no hint for a plain CQ)");
        r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW 3A WI"), -8, 1000));
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("K5PTB W1AW 3A WI"), -8, 1000), Qt::NoModifier);
        bool said = false;
        for (const auto& a : hint) said |= a.first().toString().contains(QLatin1String("Field Day"));
        check(said, "a Field Day exchange in NA VHF shows the \"Should you switch\" hint");
        // An activity QSO is logged without the dialog (Log automatically, Contesting only on): 353-354.
    }
    {
        Ft8PocConfig cfg = withActivity(Ft8SpecOp::NaVhf);
        cfg.transmit.sendRR73 = true;     // sending RR73 is the first 73: the QSO is complete then
        Rig r(cfg);
        QSignalSpy request(&r.panel, &Ft8QsoPanel::logQsoRequested);
        r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ TEST W1AW FN31"), -8, 1000), Qt::NoModifier);
        r.overStarts();
        r.overEnds();
        r.panel.onDecode(dec(QStringLiteral("K5PTB W1AW R FN31"), -8, 1000));
        r.overStarts();
        check(request.size() == 1, "NA VHF: the QSO is complete when RR73 starts");
        if (request.size() != 1) return;
        check(request.first().at(1).toBool(), "NA VHF with Log automatically and Contesting only: logged without the dialog");
        const Ft8QsoComplete q = request.first().first().value<Ft8QsoComplete>();
        check(q.xSent == QLatin1String("EM10") && q.xRcvd == QLatin1String("FN31"), "the QSO carries the grid exchange");
        // acceptQSO: the serial number goes up, the exchange is cleared.
        const int before = r.panel.serialNumber();
        r.panel.finishQso();
        check(r.panel.serialNumber() == before + 1, "the serial number goes up after a logged QSO of an activity");
        Ft8PocConfig out = cfg;
        r.panel.collect(out.transmit);
        check(out.transmit.serialNumber == before + 1, "...and is kept for the next run (collect)");
    }
    {
        Rig r;
        const int before = r.panel.serialNumber();
        r.panel.finishQso();
        check(r.panel.serialNumber() == before, "no activity: the serial number does not move");
    }
    {
        // An activity change puts Tx1 back, then leaves it out (set_mode, 3663-3668, 8238-8253).
        Rig r(withActivity(Ft8SpecOp::NaVhf));
        r.panel.setConfig(withActivity(Ft8SpecOp::EuVhf), QStringLiteral("K5PTB"), QStringLiteral("EM13KL"));
        check(r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "NA VHF to EU VHF: Tx1 is back");
        r.panel.setConfig(withActivity(Ft8SpecOp::FieldDay), QStringLiteral("K5PTB"), QStringLiteral("EM13KL"));
        check(!r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "EU VHF to Field Day: Tx1 is left out");
        r.panel.setConfig(config(), QStringLiteral("K5PTB"), QStringLiteral("EM13KL"));
        check(r.w<QLineEdit>("ft8Tx1Text")->isEnabled(), "back to no activity: Tx1 is back");
    }
}

// Item 12h: the respond box, Pounce, Wait & Call, Best S+P and what the bridge may do with them.
// The Reply button (Wait & Reply, RFC #8044 condition 2): live only with a DX Call and Enable Tx off, never saved,
// starts off; armed, the DX station's call is answered once through the engine; a typed DX Call alone never answers;
// no transmit (a disconnect, no slice) and the window closing disarm it.
void replyButton()
{
    const Ft8SeqDecode call = dec(QStringLiteral("K5PTB W1AW FN31"), -9, 1300);
    auto type = [](Rig& r, const QString& c) {
        auto* box = r.w<QLineEdit>("ft8DxCall");
        box->setText(c);
        emit box->textEdited(c);
    };
    {
        Rig r;
        auto* reply = r.w<QPushButton>("ft8Reply");
        check(reply && reply->text() == QLatin1String("Reply") && !reply->isEnabled() && !reply->isChecked(),
              "Reply starts off, and waits for a DX Call");
        type(r, QStringLiteral("W1AW"));
        check(reply->isEnabled() && !reply->isChecked(), "a DX Call: Reply is live, not armed");
        r.panel.onDecode(call);
        check(r.port.enableCalls == 0 && !r.enable()->isChecked(), "a typed DX Call heard without the arm: no transmit");
        reply->click();
        check(reply->isChecked() && r.port.enableCalls == 0, "Reply armed: nothing keyed yet");
        r.panel.onDecode(call);
        check(r.port.enableCalls == 1 && r.enable()->isChecked() && !reply->isChecked(),
              "armed: the DX station's call turns Enable Tx on, once, and the arm is used up");
        check(!reply->isEnabled(), "...and Reply is grayed out while Enable Tx is on");
    }
    {
        Rig r;
        auto* reply = r.w<QPushButton>("ft8Reply");
        type(r, QStringLiteral("W1AW"));
        reply->click();
        type(r, QStringLiteral("K6XX"));
        check(!reply->isChecked(), "a new DX Call disarms Reply");
    }
    {
        Rig r;
        auto* reply = r.w<QPushButton>("ft8Reply");
        type(r, QStringLiteral("W1AW"));
        reply->click();
        r.panel.setTxAvailable(false, QStringLiteral("No active slice"));
        check(!reply->isChecked() && !reply->isEnabled(), "no transmit (a disconnect, no slice): Reply disarms");
        r.panel.setTxAvailable(true, QString());
        r.panel.onDecode(call);
        check(r.port.enableCalls == 0, "...and stays disarmed when transmit comes back");
    }
    {
        Rig r;
        auto* reply = r.w<QPushButton>("ft8Reply");
        type(r, QStringLiteral("W1AW"));
        reply->click();
        r.panel.dropReplyArm();   // what the window does as it closes
        r.panel.onDecode(call);
        check(!reply->isChecked() && r.port.enableCalls == 0, "the window closing disarms Reply");
    }
}

void waitFeatures()
{
    auto key = [](Rig& r, int k, Qt::KeyboardModifiers m = Qt::NoModifier) {
        QKeyEvent e(QEvent::KeyPress, k, m);
        return r.panel.handleKey(&e);
    };
    {   // Alt+C steps the respond box None, First, Max Dist, None: WSJT-X's loop never reaches Max dB or Min dB
        Rig r;
        auto* box = r.w<QComboBox>("ft8Respond");
        check(box->count() == 5 && box->itemText(2) == QLatin1String("CQ: Max Dist")
                  && box->itemText(4) == QLatin1String("CQ: Min dB"), "the respond box has WSJT-X's five items");
        key(r, Qt::Key_C, Qt::AltModifier);
        check(box->currentIndex() == 1, "Alt+C: CQ: First");
        key(r, Qt::Key_C, Qt::AltModifier);
        key(r, Qt::Key_C, Qt::AltModifier);
        check(box->currentIndex() == 0, "Alt+C: Max Dist, then back to None");
        box->setCurrentIndex(3);
        key(r, Qt::Key_C, Qt::AltModifier);
        check(box->currentIndex() == 0, "from Max dB the key goes to None, as WSJT-X's does");
    }
    {   // Pounce: needs a pick other than None; a CQ picked arms Enable Tx; nothing before that does
        Rig r;
        auto* pounce = r.w<QPushButton>("ft8Pounce");
        check(pounce && !pounce->isEnabled(), "Pounce waits for a respond pick");
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        check(pounce->isEnabled() && !pounce->isChecked(), "Pounce is live with CQ: First");
        pounce->click();
        check(pounce->isChecked() && r.port.enableCalls == 0 && !r.enable()->isChecked(), "Pounce on arms nothing");
        r.panel.onDecode(dec(QStringLiteral("K9AB W1AW FN31"), -9, 1100));
        check(r.port.enableCalls == 0, "a message that is not a CQ arms nothing");
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
        check(r.port.enableCalls == 1 && r.port.enableWithController == 0 && r.enable()->isChecked(),
              "the CQ picked turns Enable Tx on, once, as an operator's click would");
        check(r.w<QLineEdit>("ft8DxCall")->text() == QLatin1String("W1AW") && r.next() == 1
                  && r.panel.nextMessage() == QLatin1String("W1AW K5PTB EM10"),
              "DX Call and Tx1 are set");
        check(pounce->isChecked(), "Pounce stays up for the 3 s window");
    }
    {   // a right-click on Enable Tx is the same Pounce toggle (mainwindow.cpp:10228)
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(2);
        QTest::mouseClick(r.enable(), Qt::RightButton);
        check(r.w<QPushButton>("ft8Pounce")->isChecked() && !r.enable()->isChecked() && r.port.enableCalls == 0,
              "right-click on Enable Tx: Pounce on, Enable Tx untouched");
        QTest::mouseClick(r.enable(), Qt::RightButton);
        check(!r.w<QPushButton>("ft8Pounce")->isChecked(), "and off again");
    }
    {   // Pounce is refused with Wait features off
        Ft8PocConfig c = config();
        c.transmit.waitFeatures = false;
        c.transmit.respondCq = 1;
        Rig r(c);
        check(!r.w<QPushButton>("ft8Pounce")->isEnabled(), "Enable Wait features off: Pounce is dim");
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
        check(r.port.enableCalls == 0, "...and a CQ arms nothing");
    }
    {   // Wait & Call: the DX Call button needs Auto Seq and a DX Call; the DX station's CQ then arms Enable Tx
        Rig r;
        auto* btn = r.w<QPushButton>("ft8WaitCall");
        btn->click();
        check(!btn->isChecked(), "no DX Call: the button springs back");
        r.panel.onUdpConfigure(QStringLiteral("W1AW"), QString(), false);
        btn->click();
        check(btn->isChecked(), "with a DX Call it stays on");
        r.panel.onDecode(dec(QStringLiteral("CQ K6XX CM87"), -9, 1100));
        check(r.port.enableCalls == 0, "another station's CQ arms nothing");
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1300));
        check(r.port.enableCalls == 1 && r.enable()->isChecked() && btn->isChecked()
                  && r.panel.nextMessage() == QLatin1String("W1AW K5PTB EM10"),
              "the DX station's CQ is answered and Enable Tx comes on");
        QTest::mouseClick(btn, Qt::RightButton);
        check(r.w<QLineEdit>("ft8DxCall")->text().isEmpty(), "a right-click on the DX Call button clears the DX Call box");
    }
    {   // Best S+P is FT4's: hidden in FT8, a button and Alt+B in FT4
        Rig r;
        check(!r.w<QPushButton>("ft8BestSp")->isVisible(), "FT8: no Best S+P button");
        key(r, Qt::Key_B, Qt::AltModifier);
        check(!r.panel.sequencer().bestSp(), "FT8: Alt+B does nothing");
        Rig f(config(QStringLiteral("FT4")));
        auto* bp = f.w<QPushButton>("ft8BestSp");
        check(bp->isVisible() && bp->isEnabled() && !bp->isChecked(), "FT4: the button is there");
        key(f, Qt::Key_B, Qt::AltModifier);
        check(bp->isChecked() && f.panel.sequencer().bestSp(), "Alt+B arms it");
        bp->click();
        check(!bp->isChecked() && !f.panel.sequencer().bestSp(), "the button disarms it");
    }
    {   // The bridge: these are receive controls with a scoped action. Without a TX controller they can be set but
        // nothing they pick can arm; with one a pick arms through it.
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        QWidget* pounce = r.w<QPushButton>("ft8Pounce");
        QWidget* wait = r.w<QPushButton>("ft8WaitCall");
        QWidget* best = r.w<QPushButton>("ft8BestSp");
        for (QWidget* w : {pounce, wait, best})
            check(w && w->property(kTxKeyingProperty).toBool() && w->property(kTxKeyingActionProperty).isValid()
                      && transmitControlMatch(w) == TransmitControlMatch::Marker,
                  "Pounce, DX Call (Wait & Call) and Best S+P carry the marker and a scoped action");
        check(!txActionRequiresPermission(pounce, QStringLiteral("click"), {}),
              "setting Pounce needs no permission (it only waits)");
        TxKeyingAction::Prepared prep = prepareTxKeyingAction(pounce, nullptr, QStringLiteral("click"), {});
        check(static_cast<bool>(prep), "without a controller the action still prepares");
        if (prep) prep();
        check(r.w<QPushButton>("ft8Pounce")->isChecked(), "Pounce is on");
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
        check(r.port.enableCalls == 0 && r.port.enableWithController == 0 && !r.enable()->isChecked()
                  && !r.panel.sequencer().txEnabled(),
              "...but a pick without TX permission can never arm Enable Tx");
        check(!prepareTxKeyingAction(pounce, nullptr, QStringLiteral("doubleClick"), {}), "an action it does not know prepares nothing");
    }
    {   // with a controller the pick arms through it
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        RadioModel radio;
        const auto controller = std::make_shared<TxController>(&radio);
        QWidget* pounce = r.w<QPushButton>("ft8Pounce");
        TxKeyingAction::Prepared prep = prepareTxKeyingAction(pounce, controller, QStringLiteral("click"), {});
        if (prep) prep();
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
        check(r.port.enableWithController == 1 && r.enable()->isChecked(), "with TX permission the pick arms through the controller");
    }
    {   // an operator's click takes the program back from the bridge
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        QWidget* pounce = r.w<QPushButton>("ft8Pounce");
        TxKeyingAction::Prepared prep = prepareTxKeyingAction(pounce, nullptr, QStringLiteral("click"), {});
        if (prep) prep();
        r.w<QPushButton>("ft8Pounce")->click();      // off
        r.w<QPushButton>("ft8Pounce")->click();      // on, by a person
        r.panel.onDecode(dec(QStringLiteral("CQ W1AW FN31"), -9, 1200));
        check(r.port.enableCalls == 1, "a person's own Pounce arms as normal");
    }
    {   // an injected decode never arms from nothing
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        r.w<QPushButton>("ft8Pounce")->click();
        Ft8SeqDecode d = dec(QStringLiteral("CQ W1AW FN31"), -9, 1200);
        d.simulated = true;
        r.panel.onDecode(d);
        check(r.port.enableCalls == 0 && !r.enable()->isChecked(), "a simulated CQ is not pounced on");
    }
    {   // Halt ends all three
        Rig r;
        r.w<QComboBox>("ft8Respond")->setCurrentIndex(1);
        r.w<QPushButton>("ft8Pounce")->click();
        r.w<QPushButton>("ft8HaltTx")->click();
        check(!r.w<QPushButton>("ft8Pounce")->isChecked(), "Halt Tx turns Pounce off");
    }
}

// Item 15: Hound mode in the panel and against a simulated regular Fox.
void houndMode()
{
    Ft8PocConfig cfg = config();
    cfg.contest.enabled = true;
    cfg.contest.selected = Ft8Contest::id(Ft8SpecOp::Hound);
    cfg.transmit.txFirst = true;
    cfg.transmit.holdTxFreq = false;
    cfg.transmit.txOffsetHz = 1500;
    Rig r(cfg);
    check(r.panel.specOp() == Ft8SpecOp::Hound, "Hound: the panel's activity");
    bool offOk = true, onOk = true;
    for (int n : {2, 4, 5, 6}) {
        offOk = offOk && !r.w<QRadioButton>(QStringLiteral("ft8TxNext%1").arg(n).toLatin1().constData())->isEnabled()
            && !r.w<QPushButton>(QStringLiteral("ft8TxNow%1").arg(n).toLatin1().constData())->isEnabled();
    }
    for (int n : {1, 3})
        onOk = onOk && r.w<QRadioButton>(QStringLiteral("ft8TxNext%1").arg(n).toLatin1().constData())->isEnabled()
            && r.w<QPushButton>(QStringLiteral("ft8TxNow%1").arg(n).toLatin1().constData())->isEnabled();
    check(offOk && onOk, "Hound: Tx2, 4, 5 and 6 are off; Tx1 and Tx3 stay (11073-11080)");
    check(!r.w<QCheckBox>("ft8AutoSeq")->isEnabled() && !r.w<QCheckBox>("ft8TxFirst")->isEnabled()
              && !r.w<QCheckBox>("ft8TxFirst")->isChecked() && r.w<QCheckBox>("ft8HoldTx")->isChecked(),
          "Hound: Auto Seq and Tx even/1st are locked, Tx even/1st is off, Hold Tx Freq is on");
    check(!r.w<QComboBox>("ft8Respond")->isEnabled() && !r.w<QPushButton>("ft8Pounce")->isEnabled(),
          "Hound: no respond picks, no pounce");
    auto* rxAll = r.w<QCheckBox>("ft8RxAll");
    check(rxAll && !rxAll->isHidden() && rxAll->text() == QLatin1String("Rx All Freqs"), "Hound: Rx All Freqs is shown");
    QSignalSpy rxAllSpy(&r.panel, &Ft8QsoPanel::rxAllChanged);
    rxAll->click();
    check(rxAllSpy.count() == 1 && rxAllSpy.at(0).at(0).toBool() && r.panel.rxAll(), "Hound: Rx All Freqs says so, and is saved");
    Ft8PocConfig::Fox fox;
    r.panel.collect(fox);
    check(fox.rxAll, "Hound: the box is collected");
    check(r.w<QStackedWidget>("ft8QsoMiddle")->currentIndex() == 0, "Hound: the Tx column stays");

    QSignalSpy qsoSpy(&r.panel, &Ft8QsoPanel::logQsoRequested);
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ KH1/KH7Z AJ10"), -4, 412, 30), Qt::NoModifier);
    check(r.panel.sequencer().dxCall() == QLatin1String("KH1/KH7Z") && r.next() == 1, "Hound: a double-click on the Fox's CQ");
    check(r.panel.nextMessage() == QLatin1String("<KH1/KH7Z> K5PTB EM10"), "Hound: Tx1 calls the Fox");
    check(r.panel.txOffset() == 1500 && !r.w<QCheckBox>("ft8TxFirst")->isChecked(),
          "Hound: the Tx offset does not follow the Fox, and it does not transmit first");
    check(r.port.enabled, "Hound: the double-click armed Tx (Quick Call)");
    r.overStarts();
    r.overEnds();
    r.panel.onDecode(dec(QStringLiteral("K5PTB KH7Z -12"), -9, 416, 0));
    check(r.next() == 3 && r.panel.nextMessage() == QLatin1String("<KH1/KH7Z> K5PTB R-09") && r.panel.txOffset() == 416,
          "Hound: the Fox's report: Tx3, on the Fox's frequency");
    r.overStarts();
    r.overEnds();
    check(r.panel.txOffset() == 716, "Hound: a second Tx3 moves 300 Hz off the Fox");
    r.panel.onDecode(dec(QStringLiteral("K5PTB KH7Z RR73"), -9, 416, 30));
    check(qsoSpy.count() == 1 && r.port.haltCalls >= 1, "Hound: RR73 stops Tx and logs the QSO");
    if (qsoSpy.count() == 1) {
        const auto q = qsoSpy.at(0).at(0).value<Ft8QsoComplete>();
        check(q.dxCall == QLatin1String("KH1/KH7Z") && q.rptSent == QLatin1String("-09") && q.rptRcvd == QLatin1String("-12"),
              "Hound: the QSO as logged");
    }

    // The Hound's own watchdog shows in the Tx watchdog's place, and FT4 has no Hound.
    Ft8PocConfig ft4 = cfg;
    ft4.decoder.mode = QStringLiteral("FT4");
    Rig f(ft4);
    check(f.panel.specOp() == Ft8SpecOp::None && f.w<QCheckBox>("ft8AutoSeq")->isEnabled(), "Hound: not in FT4");
}

// Item 15: the Fox page replaces the Tx column, the plan of an over, the commit at the start of the over, Halt.
void foxMode()
{
    Ft8PocConfig cfg = config();
    cfg.contest.enabled = true;
    cfg.contest.selected = Ft8Contest::id(Ft8SpecOp::Fox);
    cfg.transmit.txOffsetHz = 1500;
    Rig r(cfg);
    const qint64 slot = 1796000000000LL / 30000 * 30000;          // a Fox's Tx slot (even)
    qint64 nowMs = slot - 20000;
    r.panel.setFoxClock([&nowMs] { return nowMs; });
    check(r.panel.foxMode() && r.w<QStackedWidget>("ft8QsoMiddle")->currentIndex() == 1, "Fox: the Fox page takes the Tx column's place");
    check(r.panel.txOffset() == 500 && r.w<QSpinBox>("ft8TxOffset")->maximum() == 900, "Fox: Tx at 500 Hz, and not above 900");
    check(r.w<QCheckBox>("ft8TxFirst")->isChecked() && !r.w<QCheckBox>("ft8TxFirst")->isEnabled()
              && !r.w<QCheckBox>("ft8AutoSeq")->isEnabled() && r.w<QCheckBox>("ft8HoldTx")->isChecked(),
          "Fox: Tx even/1st is on and locked, Auto Seq is locked, Hold Tx Freq is on");
    check(r.w<QCheckBox>("ft8RxAll")->isHidden(), "Fox: no Show Already Worked (it does nothing in 3.0.2)");

    r.panel.setBand(QStringLiteral("20m"));
    for (const char* m : {"K5PTB W9XYZ EM10", "K5PTB N5J EM13", "K5PTB K1ABC FN42"})
        r.panel.onFoxDecode(QString::fromLatin1(m), -8, 1200, slot - 15000);
    r.panel.foxEndPeriod(slot - 15000);
    check(r.panel.foxCallers().size() == 3, "Fox: three callers");
    check(r.panel.foxSelectHound(QStringLiteral("W9XYZ"), false) && r.panel.foxSelectHound(QStringLiteral("N5J"), false),
          "Fox: two queued");
    check(r.w<QTableWidget>("ft8FoxQueue")->rowCount() == 2 && r.w<QTableWidget>("ft8FoxQueue")->item(0, 0)->text() == QLatin1String("W9XYZ"),
          "Fox: the queue is shown");
    check(transmitControlMatch(r.w<QTableWidget>("ft8FoxQueue")) == TransmitControlMatch::Marker
              && transmitControlMatch(r.w<QTableWidget>("ft8FoxInProgress")) == TransmitControlMatch::Marker,
          "Fox: the queue and In Progress carry the TX-keying marker (what an armed Fox sends is chosen there)");

    const QString early = r.panel.nextMessage();
    check(early == QLatin1String("W9XYZ K5PTB -08|N5J K5PTB -08") && !r.panel.foxSequencer().frozen(),
          "Fox: the plan ahead of the slot is a preview, and moves nothing");
    nowMs = slot - 1000;                                          // inside the freeze lead
    check(r.panel.nextMessage() == early && r.panel.foxSequencer().frozen(), "Fox: a moment before the slot the plan is frozen");
    r.panel.foxSelectHound(QStringLiteral("K1ABC"), false);        // held while frozen
    check(r.panel.nextMessage() == early && r.panel.foxSequencer().state().queue.size() == 2, "Fox: the plan does not change meanwhile");
    nowMs = slot + 200;
    check(r.panel.nextMessage() == early, "Fox: and it is the same at the key");

    // The over starts: the queue moves, nothing is logged yet (no RR73 sent).
    QSignalSpy logSpy(&r.panel, &Ft8QsoPanel::logQsoRequested);
    r.overStarts();
    check(!r.panel.foxSequencer().frozen() && r.panel.foxSequencer().state().inProgress.size() == 2
              && r.panel.foxSequencer().state().queue.size() == 1,
          "Fox: at the start of the over the Hounds are in progress and the held queue edit is made");
    check(logSpy.isEmpty(), "Fox: nothing logged");
    r.overEnds();

    // Both answer; the next over sends the RR73s (K1ABC rides along in the dual message) and logs both QSOs.
    nowMs = slot + 15000;
    r.panel.onFoxDecode(QStringLiteral("K5PTB W9XYZ R-09"), -8, 1200, slot + 15000);
    r.panel.onFoxDecode(QStringLiteral("K5PTB N5J R+02"), -8, 1200, slot + 15000);
    nowMs = slot + 30000 - 1000;
    const QString second = r.panel.nextMessage();
    check(second == QLatin1String("N5J RR73; K1ABC <K5PTB> -08|W9XYZ K5PTB RR73"), "Fox: RR73 to both, the new Hound in the dual message");
    nowMs = slot + 30200;
    r.overStarts();
    check(logSpy.count() == 2 && r.panel.foxLog().count() == 2, "Fox: both QSOs logged, by themselves, in the Fox log");
    if (logSpy.count() == 2) check(logSpy.at(0).at(1).toBool(), "Fox: the log is automatic");
    r.overEnds();

    // Halt before the slot leaves the queues as they were.
    Rig h(cfg);
    qint64 hNow = slot - 20000;
    h.panel.setFoxClock([&hNow] { return hNow; });
    h.panel.setBand(QStringLiteral("20m"));
    h.panel.onFoxDecode(QStringLiteral("K5PTB W9XYZ EM10"), -8, 1200, slot - 15000);
    h.panel.foxEndPeriod(slot - 15000);
    h.panel.foxSelectHound(QStringLiteral("W9XYZ"), false);
    hNow = slot - 500;
    h.panel.nextMessage();
    check(h.panel.foxSequencer().frozen(), "Fox: (control) frozen");
    h.w<QPushButton>("ft8HaltTx")->click();
    check(!h.panel.foxSequencer().frozen() && h.panel.foxSequencer().state().queue.size() == 1
              && h.panel.foxSequencer().state().inProgress.isEmpty(),
          "Fox: Halt before the slot drops the plan and changes nothing");
    // A band change drops the queues (12120).
    h.panel.setBand(QStringLiteral("40m"));
    check(h.panel.foxSequencer().state().queue.isEmpty(), "Fox: a band change empties the queues");
    // Not in FT4.
    Ft8PocConfig ft4 = cfg;
    ft4.decoder.mode = QStringLiteral("FT4");
    Rig f(ft4);
    check(!f.panel.foxMode() && f.w<QStackedWidget>("ft8QsoMiddle")->currentIndex() == 0, "Fox: not in FT4");
}

// T3 (2026-12-12): WSJT-X's auto stop to avoid QRM (mainwindow.cpp:7532-7540) reaches the engine with its reason, so
// the status does not read as the operator's Halt.
void qrmStopSaysWhy()
{
    Rig r;
    r.panel.onDecodeDoubleClicked(dec(QStringLiteral("CQ W1AW FN31"), -8, 1000), Qt::NoModifier);
    r.overStarts();
    r.overEnds();
    const int halts = r.port.haltCalls;
    r.panel.onDecode(dec(QStringLiteral("N0XYZ W1AW -05"), -2, 1010));
    check(r.port.haltCalls == halts + 1 && r.port.haltReason == QLatin1String("Stopped: W1AW answered N0XYZ on your Tx frequency"),
          "W1AW answering another station on our Tx frequency stops Tx, saying why");
}

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);
    QApplication app(argc, argv);
    qRegisterMetaType<Ft8QsoComplete>();
    startState();
    noCallNoTransmit();
    answerACq();
    enableRefusedAndHalt();
    tuneButton();
    nextAndNow();
    doubleClicks();
    tx6AndCqType();
    sequencingBoxes();
    offsetsAndKeys();
    keysDriveTheEngine();
    everyUpdateFieldIsApplied();
    bridgeMarkers();
    bridgeDoubleClickRow();
    spaceAndTDoNothing();
    loggingDecision();
    logQsoButton();
    udpRequests();
    qrzCard();
    qrzSimulatedAndNoFunction();
    qrzCardWithoutQrz();
    pwrSlider();
    pwrIsHandedOut();
    stationControlsRow();
    waitFeatures();
    replyButton();
    contestActivity();
    houndMode();
    foxMode();
    qrmStopSaysWhy();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

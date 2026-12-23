// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8QsoPanel.h"

#include "Ft8FoxWidgets.h"
#include "Ft8QrzCard.h"
#include "core/CallsignLookupService.h"
#include "core/MaidenheadLocator.h"
#include "core/TxKeyingMarker.h"
#include "models/Ft8KeyMap.h"
#include "models/Ft8Log.h"
#include "models/Ft8Message.h"
#include "models/Ft8Respond.h"
#include "models/Ft8StdMessages.h"
#include "models/Ft8TxLevel.h"
#include "models/Ft8TxTiming.h"
#include "models/Ft8TxController.h"

#include <QButtonGroup>
#include <QComboBox>
#include <QDateTime>
#include <QEvent>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QLabel>
#include <QLineEdit>
#include <QLoggingCategory>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QSlider>
#include <QToolTip>
#include <QCursor>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QStyle>
#include <QTimer>

#include <algorithm>

namespace AetherSDR {

namespace {

Q_LOGGING_CATEGORY(lcFt8Qso, "aether.ft8ft4", QtInfoMsg)

// A syncing guard: widget changes made by the panel itself are not operator input.
struct SyncGuard {
    int& n;
    explicit SyncGuard(int& counter) : n(counter) { ++n; }
    ~SyncGuard() { --n; }
};

// What WSJT-X's dxGridEntry accepts (widgets/mainwindow.ui): 4, 6 or 8 characters.
const QRegularExpression& gridPattern()
{
    static const QRegularExpression re(QStringLiteral("^[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2}([0-9]{2})?)?$"));
    return re;
}

QPushButton* plainButton(const QString& text, const char* object, QWidget* parent)
{
    auto* b = new QPushButton(text, parent);
    b->setObjectName(QLatin1String(object));
    // Return in a text box must never press a button (Enable Tx, Tune).
    b->setAutoDefault(false);
    b->setDefault(false);
    return b;
}

// The width of a Tx text box (and of the Tx5 combo): about kTxBoxChars characters at the font, plus the
// sheet's padding, the frame and, for the combo, its arrow, so that one width serves both.
int txBoxWidthFor(const QFontMetrics& fm)
{
    return fm.horizontalAdvance(QString(Ft8QsoPanel::kTxBoxChars, QLatin1Char('0'))) + 34;
}

// Upper case in place, keeping the cursor where the operator typed.
void upperInPlace(QLineEdit* edit, const QString& text)
{
    const QString up = text.toUpper();
    if (up != text) {
        const int pos = edit->cursorPosition();
        edit->setText(up);
        edit->setCursorPosition(pos);
    }
}

} // namespace

// ---- the production port ------------------------------------------------------------------

bool Ft8TxControllerPort::enableTx() { return m_c && m_c->enableTx(); }
void Ft8TxControllerPort::disableTx() { if (m_c) { m_c->disableTx(); } }
void Ft8TxControllerPort::restartOver() { if (m_c) { m_c->restartOver(); } }
void Ft8TxControllerPort::halt() { if (m_c) { m_c->halt(); } }
void Ft8TxControllerPort::haltBecause(const QString& reason) { if (m_c) { m_c->halt(reason); } }
bool Ft8TxControllerPort::tune(bool on) { return m_c && m_c->tune(on); }
bool Ft8TxControllerPort::enableTx(const std::shared_ptr<TxController>& controller)
{
    return m_c && m_c->enableTx(controller);
}
bool Ft8TxControllerPort::tune(bool on, const std::shared_ptr<TxController>& controller)
{
    return m_c && m_c->tune(on, controller);
}
void Ft8TxControllerPort::noteOperatorAction() { if (m_c) { m_c->noteOperatorAction(); } }
bool Ft8TxControllerPort::isEnabled() const { return m_c && m_c->isEnabled(); }
bool Ft8TxControllerPort::isTransmitting() const { return m_c && m_c->isTransmitting(); }
bool Ft8TxControllerPort::isTuning() const { return m_c && m_c->isTuning(); }
int Ft8TxControllerPort::watchdogMinutesLeft() const { return m_c ? m_c->watchdogMinutesLeft() : 0; }

// ---- construction ---------------------------------------------------------------------------

Ft8QsoPanel::Ft8QsoPanel(QWidget* parent)
    : QFrame(parent)
{
    setObjectName(QStringLiteral("ft8Card"));
    build();
    markKeyingControls();
    m_seq.setGenerator([this](const Ft8QsoGenInput& in) { return m_gen.generate(in); });
    applyUsable();
}

namespace {
// The Tx column's grid, which says when it has placed its rows: the group beside it and the QRZ card follow them.
class TxColumnGrid : public QGridLayout {
public:
    TxColumnGrid(QWidget* parent, std::function<void()> laidOut) : QGridLayout(parent), m_laidOut(std::move(laidOut)) {}
    void setGeometry(const QRect& rect) override
    {
        QGridLayout::setGeometry(rect);
        if (m_laidOut) m_laidOut();
    }

private:
    std::function<void()> m_laidOut;
};
} // namespace

void Ft8QsoPanel::build()
{
    m_lookupTimer = new QTimer(this);
    m_lookupTimer->setSingleShot(true);
    m_lookupTimer->setInterval(kLookupDebounceMs);
    connect(m_lookupTimer, &QTimer::timeout, this, [this] { updateLookup(true); });

    // Three panels across: every control above the Tx column on the left, Tx1..Tx6 in the middle, the QRZ
    // card on the right. The left panel is a grid of short rows.
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);
    auto* left = new QWidget(this);
    left->setObjectName(QStringLiteral("ft8QsoLeft"));
    auto* lg = new QGridLayout(left);
    m_leftGrid = lg;
    lg->setContentsMargins(0, 0, 0, 0);
    lg->setVerticalSpacing(3);
    // Every control is as wide as its own text, longest item or longest expected entry needs.
    // Each row packs its controls to the left (a shared column grid made every column as wide as its widest
    // control, and the panel wider than before); the space the window gives beyond that is right of them.
    lg->setColumnStretch(1, 1);

    // Row 0 is the window's band and mode (setStationControls). Below: the
    // station worked, the report, the offsets.
    m_dxCall = new QLineEdit(this);
    m_dxCall->setObjectName(QStringLiteral("ft8DxCall"));
    m_dxCall->setMaxLength(20);
    // WSJT-X's "DX Call" button (DX_Call_Button): Wait & Call. A right-click clears the DX Call box.
    m_waitCall = plainButton(tr("DX Call"), "ft8WaitCall", this);
    m_waitCall->setCheckable(true);
    m_waitCall->setProperty("compact", true);
    m_waitCall->setToolTip(tr("Wait & Call: with a DX Call and Auto on, call that station when it sends CQ or signs "
                              "off, and turn Enable Tx off again after 6 periods without an answer. Right-click "
                              "clears the DX Call box."));
    m_waitCall->installEventFilter(this);
    m_dxGrid = new QLineEdit(this);
    m_dxGrid->setObjectName(QStringLiteral("ft8DxGrid"));
    m_dxGrid->setMaxLength(8);
    m_dxGrid->setPlaceholderText(tr("DX Grid"));
    m_dxGrid->setValidator(new QRegularExpressionValidator(gridPattern(), m_dxGrid));
    m_report = new QSpinBox(this);
    m_report->setObjectName(QStringLiteral("ft8Report"));
    m_report->setRange(-50, 49);
    m_report->setPrefix(tr("Report "));
    m_report->setToolTip(tr("The report you send, in dB (WSJT-X's Report box). Changing it rewrites Tx2 and Tx3."));
    // sbSerialNumber (mainwindow.ui:2033).
    m_serial = new QSpinBox(this);
    m_serial->setObjectName(QStringLiteral("ft8Serial"));
    m_serial->setRange(1, 4095);
    m_serial->setPrefix(tr("Tx# "));
    m_serial->setToolTip(tr("The serial number you send. It goes up by one after each logged contest QSO."));
    m_serial->hide();
    m_genStd = plainButton(tr("Generate Std Msgs"), "ft8GenStd", this);
    m_genStd->setToolTip(tr("Make Tx1 to Tx6 from the DX Call, DX Grid and report (Alt+G)"));
    m_txOffset = new QSpinBox(this);
    m_txOffset->setObjectName(QStringLiteral("ft8TxOffset"));
    m_txOffset->setRange(100, 3100);
    m_txOffset->setPrefix(tr("TX "));
    m_txOffset->setSuffix(tr(" Hz"));
    m_txOffset->setKeyboardTracking(false);
    m_txOffset->setToolTip(tr("Tx audio offset: tone 0 of your transmission. Shift-click or right-click on the "
                              "waterfall sets it (Ctrl sets Rx and Tx both; on a Mac that is the Command key)."));
    m_rxOffset = new QSpinBox(this);
    m_rxOffset->setObjectName(QStringLiteral("ft8RxOffset"));
    m_rxOffset->setRange(100, 3100);
    m_rxOffset->setPrefix(tr("RX "));
    m_rxOffset->setSuffix(tr(" Hz"));
    m_rxOffset->setKeyboardTracking(false);
    m_rxOffset->setToolTip(tr("Rx audio offset: the RX/QSO pane's center. A plain click on the waterfall sets it."));
    // The DX Grid box has no place on screen. It is kept, hidden: a decode fills it, and the card and the sequencer
    // read it.
    m_dxGrid->hide();
    // Rows 3-5: transmit controls and the sequencing boxes. (Pwr, the watchdog and the state live in the
    // window's bottom strip.)
    m_enable = plainButton(tr("Enable TX"), "ft8EnableTx", this);
    m_enable->setCheckable(true);
    m_enable->setToolTip(tr("Arm transmit: the next Tx message goes out in your Tx slot (Alt+N). Red while armed. "
                            "It turns itself off after 73, on Halt, and when the Tx watchdog runs out."));
    m_halt = plainButton(tr("Halt TX"), "ft8HaltTx", this);
    m_halt->setToolTip(tr("Stop transmitting now and turn Enable Tx off (Alt+H, Esc)"));
    m_logQso = plainButton(tr("Log QSO"), "ft8LogQso", this);
    m_logQso->setToolTip(tr("Log this QSO (Alt+Q)"));
    m_tune = plainButton(tr("Tune"), "ft8Tune", this);
    m_tune->setCheckable(true);
    m_tune->setToolTip(tr("A steady carrier at the Tx offset, for the tuner (Alt+T). It stops by itself "
                          "when the Tune watchdog runs out."));
    // Three buttons for WSJT-X's boxes Auto Seq, Hold Tx Freq and Tx even/1st. The first two light up while on; the third
    // names the slots you send in, and a click changes them.
    m_autoSeq = plainButton(tr("Auto"), "ft8AutoSeq", this);
    m_autoSeq->setToolTip(tr("Pick the next message from what the other station sends"));
    m_respond = new QComboBox(this);
    m_respond->setObjectName(QStringLiteral("ft8Respond"));
    for (int i = 0; i < kFt8RespondCount; ++i) {
        m_respond->addItem(ft8RespondText(ft8RespondFromIndex(i)));
    }
    m_respond->setToolTip(tr("What to do with CQs and callers, with Auto on (Alt+C steps it). While you call CQ: "
                             "First answers the first caller, Max Dist the farthest, Max dB the strongest, Min dB "
                             "the weakest, and New Ones the first. With Pounce on, the same picks choose among the CQs you "
                             "hear; New Ones answers a new DXCC or a new call on this band (WSJT-X's Best S+P, Alt+B)."));
    // Wait & Reply (WSJT-X answers a DX Call that calls us while Enable Tx is off, 6438-6447): here only while this
    // button is armed (RFC #8044 condition 2). Never saved; it starts off.
    m_reply = plainButton(tr("Reply"), "ft8Reply", this);
    m_reply->setCheckable(true);
    m_reply->setEnabled(false);
    m_pounce = plainButton(tr("Pounce"), "ft8Pounce", this);
    m_pounce->setCheckable(true);
    m_pounce->setToolTip(tr("Wait & Pounce: answer a CQ chosen by the respond box. Turns Enable Tx on when it picks one. "
                            "Needs a respond pick other than CQ: None and Enable Wait features. WSJT-X's "
                            "right-click on Enable Tx does the same."));
    m_pounce->setEnabled(false);
    // Call CQ: Tx6 with what the field says ("CQ POTA K5PTB EM13"), and Enable Tx.
    m_callCq = plainButton(tr("Call CQ"), "ft8CallCq", this);
    m_callCq->setToolTip(tr("Call CQ: sends Tx6 in your next Tx slot and turns Enable TX on."));
    m_cqField = new QComboBox(this);
    m_cqField->setObjectName(QStringLiteral("ft8CqField"));
    m_cqField->setEditable(true);
    m_cqField->setInsertPolicy(QComboBox::NoInsert);
    m_cqField->lineEdit()->setObjectName(QStringLiteral("ft8CqFieldText"));
    m_cqField->lineEdit()->setPlaceholderText(tr("anyone"));
    m_cqField->lineEdit()->setMaxLength(4);
    m_cqField->lineEdit()->setProperty("compact", true);
    m_cqField->setToolTip(cqFieldTip());
    m_hold = plainButton(tr("Hold TX"), "ft8HoldTx", this);
    m_hold->setToolTip(tr("Keep the Tx offset when a station is picked"));
    m_txFirst = plainButton(tr("TX even"), "ft8TxFirst", this);
    m_txFirst->setToolTip(tr("The slots you transmit in. TX even: FT8 seconds 0 and 30, FT4 the even 7.5 s slots; TX odd: the "
                             "others. A click changes it (Ctrl+E even, Shift+E odd)."));
    for (QPushButton* b : {m_autoSeq, m_hold, m_txFirst}) b->setCheckable(true);
    m_txFirst->setChecked(true);   // as its label
    connect(m_txFirst, &QPushButton::toggled, this, [this](bool even) { m_txFirst->setText(even ? tr("TX even") : tr("TX odd")); });
    m_watchdog = new QLabel(this);
    m_watchdog->setObjectName(QStringLiteral("ft8TxWatchdog"));
    m_watchdog->setToolTip(tr("Minutes until the Tx watchdog turns Enable Tx off. Any key or click in this window resets it."));
    for (QWidget* w : std::initializer_list<QWidget*>{m_waitCall, m_genStd, m_enable, m_reply, m_pounce, m_halt,
                                                       m_tune, m_logQso, m_callCq, m_autoSeq, m_hold, m_txFirst}) {
        w->setProperty("compact", true);
    }
    // One height for every control of the left grid: the window's sheet trims their padding, and a combo or
    // spin box keeps a tall hint under it, so those are capped (the Tx5 combo is capped the same way, at +10).
    for (QWidget* w : std::initializer_list<QWidget*>{m_dxCall, m_dxGrid, m_report, m_serial, m_txOffset,
                                                       m_rxOffset, m_respond, m_cqField}) {
        w->setProperty("compact", true);
        if (qobject_cast<QLineEdit*>(w) == nullptr) {
            w->setMaximumHeight(compactHeightCap());
        }
    }
    // One width each: what its content needs. A text box is sized for its longest expected entry (a compound call;
    // an 8-character locator), plus the compact padding; the rest take their own hint (a spin box's range and
    // affixes, a combo's longest item, a button's or box's label).
    m_respond->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_respond->setProperty("tight", true);   // narrow side padding (the window's sheet): the DX Call row's width
    refitToFonts();   // again on show and on a style or font change: the window's sheet may come later
    // The Pwr slider (WSJT-X's outAttenuation, a vertical slider there; horizontal here to fit the row). Right
    // is full level, so the inverted appearance puts 0 (no attenuation) at the right.
    // The three live in a container the window puts in its bottom strip; a standalone panel keeps it hidden.
    m_pwrBox = new QWidget(this);
    m_pwrBox->setObjectName(QStringLiteral("ft8PwrBox"));
    m_pwrBox->hide();
    auto* pwrLabel = new QLabel(tr("Pwr"), m_pwrBox);
    m_pwr = new QSlider(Qt::Horizontal, m_pwrBox);
    m_pwr->setFixedWidth(120);
    m_pwr->setObjectName(QStringLiteral("ft8Pwr"));
    m_pwr->setRange(Ft8TxLevel::kMinAttenuation, Ft8TxLevel::kMaxAttenuation);
    // As WSJT-X's outAttenuation (mainwindow.ui:1275-1299): inverted appearance AND inverted controls, so a key or
    // the wheel moves the handle the way it points (Right/Up: less attenuation, more level); ticks every 5 dB.
    m_pwr->setInvertedAppearance(true);
    m_pwr->setInvertedControls(true);
    m_pwr->setTickPosition(QSlider::TicksBelow);
    m_pwr->setTickInterval(50);
    m_pwr->setToolTip(tr("Adjust Tx audio level"));
    m_pwrValue = new QLabel(m_pwrBox);
    m_pwrValue->setObjectName(QStringLiteral("ft8PwrValue"));
    m_pwrValue->setMinimumWidth(m_pwrValue->fontMetrics().horizontalAdvance(QStringLiteral("-45.0")));
    auto* pwrRow = new QHBoxLayout(m_pwrBox);
    pwrRow->setContentsMargins(0, 0, 0, 0);
    pwrRow->setSpacing(4);
    pwrRow->addWidget(pwrLabel);
    pwrRow->addWidget(m_pwr);
    pwrRow->addWidget(m_pwrValue);
    m_watchdog->setParent(m_pwrBox);     // out of the way in a standalone panel; the window moves it
    // A column whose rows all end at one right edge: the band and mode (row 0, setStationControls); the buttons used most,
    // larger; how you transmit; then the three ways to a QSO, each a button with what it works from beside it: Call CQ
    // and who it is for, Wait & Call and the station (with Reply), Pounce and how to choose among the CQs.
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) {
        b->setProperty("big", true);
        b->setAttribute(Qt::WA_LayoutUsesWidgetRect);   // fixed: their width at the window's smallest (refitToFonts)
    }
    addLeftRow(1, {m_enable, m_halt});
    addLeftRow(2, {m_tune, m_logQso});
    addLeftRow(3, {m_autoSeq, m_hold, m_txFirst});
    addLeftRow(4, {m_callCq, m_cqField, m_serial});
    addLeftRow(5, {m_waitCall, m_dxCall, m_reply});
    addLeftRow(6, {m_pounce, m_respond});
    lg->setRowStretch(7, 1);
    // The TX and RX offsets and the report have no box on screen: the waterfall's markers show and set the offsets, and
    // the report is the decoder's. The boxes are kept, hidden, as the DX Grid's is: they hold the values.
    for (QSpinBox* box : {m_txOffset, m_rxOffset, m_report}) box->hide();
    for (QWidget* w : std::initializer_list<QWidget*>{m_waitCall, m_dxCall, m_dxGrid, m_report, m_serial,
                                                       m_txOffset, m_rxOffset, m_reply, m_pounce,
                                                       m_autoSeq, m_respond, m_hold, m_txFirst, m_callCq, m_cqField}) {
        fitToContent(w);
    }
    root->addWidget(left, 1, Qt::AlignTop);

    // Tx1..Tx6 in one compact column. A row is the Next radio, the text and a small Now button. The text boxes
    // are sized for a standard message (22 characters, kTxBoxChars) and do not stretch: a free text is 13
    // characters; a rare compound-call message such as "<PJ4/VK2ABC> ZL1XYZ RR73" (24)
    // scrolls in the box, with the whole text in its tooltip.
    auto* middle = new QWidget(this);
    middle->setObjectName(QStringLiteral("ft8QsoTxColumn"));
    auto* grid = new TxColumnGrid(middle, [this] { alignToTxRows(); });
    m_txGrid = grid;
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(kTxRowSpacing);
    ensurePolished();
    const int txBoxWidth = txBoxWidthFor(fontMetrics());
    m_nextGroup = new QButtonGroup(this);
    for (int i = 0; i < 6; ++i) {
        const int n = i + 1;
        m_next[i] = new QRadioButton(tr("Tx%1").arg(n), this);
        m_next[i]->setObjectName(QStringLiteral("ft8TxNext%1").arg(n));
        m_next[i]->setToolTip(tr("Send Tx%1 in the next slot (Ctrl+%1)").arg(n));
        m_nextGroup->addButton(m_next[i], n);
        m_now[i] = plainButton(QStringLiteral("\u25B6"), "", this);
        m_now[i]->setObjectName(QStringLiteral("ft8TxNow%1").arg(n));
        m_now[i]->setFixedWidth(30);
        m_now[i]->setToolTip(tr("Send Tx%1 now, restarting an over in progress (Alt+%1)").arg(n));
        if (n == 5) {
            m_tx5 = new QComboBox(this);
            m_tx5->setObjectName(QStringLiteral("ft8Tx5"));
            m_tx5->setEditable(true);
            m_tx5->setInsertPolicy(QComboBox::NoInsert);
            m_txEdit[i] = m_tx5->lineEdit();
        } else {
            m_txEdit[i] = new QLineEdit(this);
        }
        m_txEdit[i]->setObjectName(QStringLiteral("ft8Tx%1Text").arg(n));
        // No length limit, as WSJT-X's tx1..tx6 (mainwindow.ui): a generated EU VHF message with a compound call
        // reaches 38 characters, and a limit would cut it.
        QWidget* box = n == 5 ? static_cast<QWidget*>(m_tx5) : static_cast<QWidget*>(m_txEdit[i]);
        box->setFixedWidth(txBoxWidth);
        // Compact rows: the window's sheet trims their padding (QLineEdit/QComboBox/QPushButton[compact]).
        for (QWidget* w : {box, static_cast<QWidget*>(m_txEdit[i]), static_cast<QWidget*>(m_now[i])}) {
            w->setProperty("compact", true);
        }
        // The combo keeps its tall hint under the sheet: a row is as high as its text field.
        box->setMaximumHeight(m_txEdit[i]->fontMetrics().height() + 10);
        grid->addWidget(m_next[i], i + 1, 0);
        grid->addWidget(box, i + 1, 1);
        grid->addWidget(m_now[i], i + 1, 2);
        connect(m_next[i], &QRadioButton::toggled, this, [this, n](bool on) {
            if (on && m_syncing == 0) {
                selectNext(n, false);
            }
        });
        connect(m_now[i], &QPushButton::clicked, this, [this, n] { selectNext(n, true); });
        connect(m_txEdit[i], &QLineEdit::textEdited, this, [this, n](const QString& t) { onTxEdited(n, t); });
        // A message longer than the box scrolls in it: the tooltip is the whole text.
        connect(m_txEdit[i], &QLineEdit::textChanged, m_txEdit[i],
                [edit = m_txEdit[i]](const QString& t) { edit->setToolTip(t); });
        m_next[i]->installEventFilter(this);
        m_now[i]->installEventFilter(this);
    }
    // Generate Std Msgs above Tx1, as in WSJT-X, left-aligned with the text boxes.
    fitToContent(m_genStd);
    grid->addWidget(m_genStd, 0, 1, 1, 2, Qt::AlignLeft);
    grid->setRowStretch(7, 1);
    m_foxPage = new Ft8FoxPage(this);
    m_foxPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);   // it takes the column's place, and its size
    m_middle = new QStackedWidget(this);
    m_middle->addWidget(middle);
    m_middle->addWidget(m_foxPage);
    root->addWidget(m_middle, 0);
    connect(m_foxPage, &Ft8FoxPage::optionsChanged, this, [this] {
        applyFoxSettings();
        emit foxOptionsChanged();
    });
    connect(m_foxPage, &Ft8FoxPage::resetRequested, this, [this] {
        m_fox.reset();
        emit foxChanged();
    });
    connect(m_foxPage, &Ft8FoxPage::queueActivated, this, [this](const QString& call, bool toFront) {
        if (toFront) m_fox.moveToFront(call);
        else m_fox.remove(call);
        emit foxChanged();
    });
    connect(m_foxPage, &Ft8FoxPage::inProgressActivated, this, [this](const QString& call) {
        m_fox.giveUp(call);
        emit foxChanged();
    });
    connect(this, &Ft8QsoPanel::foxChanged, m_foxPage, [this] { m_foxPage->show(m_fox); });
    m_fox.setWorked([this](const QString& call) { return m_foxLog && m_foxLog->worked(call, m_power.band()); });
    // These lists choose what an armed Fox sends: for the automation bridge they key.
    gateDecodeTable(m_foxPage->queue(), [] { return true; });
    gateDecodeTable(m_foxPage->inProgress(), [] { return true; });
    m_qrz = new Ft8QrzCard(this);
    root->addWidget(m_qrz, 0, Qt::AlignTop);   // down to the foot of Tx6 (alignToTxRows)
    m_next[5]->setChecked(true);
    m_tx5->setToolTip(tr("Tx5: 73 or a macro (Settings, Tx Macros). Double-click Next or Tx5 to remake it."));
    m_next[0]->setToolTip(tr("Send Tx1 next (Ctrl+1). Double-click to leave Tx1 out and start at Tx2."));
    m_next[3]->setToolTip(tr("Send Tx4 next (Ctrl+4). Double-click to switch Tx4 between RR73 and RRR (Alt+R, Ctrl+R)."));

    connect(m_dxCall, &QLineEdit::textEdited, this, &Ft8QsoPanel::onDxCallEdited);
    connect(m_dxCall, &QLineEdit::editingFinished, this, [this] { updateLookup(true); });
    connect(m_dxGrid, &QLineEdit::textEdited, this, &Ft8QsoPanel::onDxGridEdited);
    connect(m_dxGrid, &QLineEdit::textChanged, this, [this] { refreshCard(); });   // typed, or set by a decode
    connect(m_report, &QSpinBox::valueChanged, this, &Ft8QsoPanel::onReportChanged);
    connect(m_serial, &QSpinBox::valueChanged, this, [this](int n) {
        m_gen.setSerial(n, m_syncing == 0);
        if (m_syncing != 0) return;
        applyUpdate(m_seq.regenerate());
        emit sequencingChanged();
    });
    connect(m_genStd, &QPushButton::clicked, this, &Ft8QsoPanel::onGenerate);
    connect(m_enable, &QPushButton::clicked, this, &Ft8QsoPanel::onEnableClicked);
    connect(m_halt, &QPushButton::clicked, this, [this] { doHalt(); });
    connect(m_tune, &QPushButton::clicked, this, &Ft8QsoPanel::onTuneClicked);
    connect(m_logQso, &QPushButton::clicked, this, &Ft8QsoPanel::onLogQsoClicked);
    for (QPushButton* c : {m_autoSeq, m_hold, m_txFirst}) {
        connect(c, &QPushButton::toggled, this, [this] { onSequencingToggled(); });
    }
    connect(m_respond, &QComboBox::currentIndexChanged, this, [this] { onRespondChanged(); });
    connect(m_pounce, &QPushButton::clicked, this, &Ft8QsoPanel::onPounceClicked);
    connect(m_waitCall, &QPushButton::clicked, this, &Ft8QsoPanel::onWaitCallClicked);
    connect(m_reply, &QPushButton::clicked, this, &Ft8QsoPanel::onReplyClicked);
    connect(m_callCq, &QPushButton::clicked, this, [this] { callCq(nullptr); });
    connect(m_cqField, &QComboBox::textActivated, this, [this] { applyCqField(); });
    connect(m_cqField->lineEdit(), &QLineEdit::editingFinished, this, [this] { applyCqField(); });
    connect(m_cqField->lineEdit(), &QLineEdit::textEdited, this, [this](const QString& t) {
        upperInPlace(m_cqField->lineEdit(), t);
        applyUsable();
    });
    m_enable->installEventFilter(this);
    connect(m_pwr, &QSlider::valueChanged, this, &Ft8QsoPanel::onPwrMoved);
    showPower();
    connect(m_txOffset, &QSpinBox::valueChanged, this, [this](int hz) {
        m_seq.setTxFreq(hz);
        emit txOffsetChanged(hz);
        emit engineSettingsChanged();
    });
    connect(m_rxOffset, &QSpinBox::valueChanged, this, [this](int hz) {
        m_seq.setRxFreq(hz);
        emit rxOffsetChanged(hz);
    });
    connect(m_tx5, &QComboBox::textActivated, this, [this](const QString& t) { onTxEdited(5, t); });
}

// ---- the automation bridge's TX gate -------------------------------------------------------------

namespace {

bool wantsOn(bool currentlyOn, const QString& action, const QString& value)
{
    if (action == QLatin1String("setChecked")) {
        const QString v = value.trimmed().toLower();
        return v == QLatin1String("1") || v == QLatin1String("true") || v == QLatin1String("on")
            || v == QLatin1String("yes") || v == QLatin1String("checked");
    }
    return !currentlyOn;   // click, toggle
}

bool isToggleAction(const QString& action)
{
    return action == QLatin1String("click") || action == QLatin1String("toggle")
        || action == QLatin1String("setChecked");
}

} // namespace

// Every control that can arm or key carries the marker and a scoped action (core/TxKeyingMarker.h), so the
// bridge refuses it without TX permission and runs it on the input identity it captured. Enable Tx and Tune
// need permission to turn ON only; turning off, and Halt Tx (never marked), always work. The Tx Now buttons
// select the message an armed session sends, so they are marked as well. Generate Std Msgs never keys and is not
// marked.
void Ft8QsoPanel::markKeyingControls()
{
    registerTxKeyingAction(m_enable,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_enable->isChecked(), action, value);
            if (!on) {
                return [this] { setEnabledTx(false, nullptr); };
            }
            if (!controller) {
                return {};
            }
            return [this, controller] { setEnabledTx(true, controller); };
        },
        [this](const QString& action, const QString& value) {
            return wantsOn(m_enable->isChecked(), action, value);
        });
    registerTxKeyingAction(m_tune,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_tune->isChecked(), action, value);
            if (!on) {
                return [this] { setTuning(false, nullptr); };
            }
            if (!controller) {
                return {};
            }
            return [this, controller] { setTuning(true, controller); };
        },
        [this](const QString& action, const QString& value) {
            return wantsOn(m_tune->isChecked(), action, value);
        });
    // Pounce, Reply and Wait & Call are the receive controls that start an automatic response (the CQ they
    // pick turns Enable Tx on). The bridge may set them without TX permission, but then nothing they pick can
    // arm; with permission a pick arms through the controller it captured.
    registerReceiveControlAction(m_pounce,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_pounce->isChecked(), action, value);
            return [this, controller, on] { setPounce(on, controller, true); };
        });
    registerReceiveControlAction(m_reply,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_reply->isChecked(), action, value);
            return [this, controller, on] { setReply(on, controller, true); };
        });
    registerReceiveControlAction(m_waitCall,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_waitCall->isChecked(), action, value);
            return [this, controller, on] { setWaitCall(on, controller, true); };
        });
    registerTxKeyingAction(m_callCq,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString&) -> TxKeyingAction::Prepared {
            if (action != QLatin1String("click") || !controller) {
                return {};
            }
            return [this, controller] { callCq(controller); };
        });
    for (int i = 0; i < 6; ++i) {
        const int n = i + 1;
        registerTxKeyingAction(m_now[i],
            [this, n](const std::shared_ptr<TxController>&, const QString& action,
                      const QString&) -> TxKeyingAction::Prepared {
                if (action != QLatin1String("click")) {
                    return {};
                }
                return [this, n] { selectNext(n, true); };
            });
    }
}

void Ft8QsoPanel::gateDecodeTable(QTableWidget* table, std::function<bool()> quickCallOn,
                                  DoubleClickHandler doubleClick)
{
    const QPointer<QTableWidget> guard(table);
    registerTxKeyingAction(table,
        [guard, doubleClick](const std::shared_ptr<TxController>& controller, const QString& action,
                             const QString& value) -> TxKeyingAction::Prepared {
            bool ok = false;
            const int row = value.toInt(&ok);
            if (!guard || !ok || row < 0 || row >= guard->rowCount()) {
                return {};
            }
            if (action == QLatin1String("selectRow")) {
                return [guard, row] { guard->selectRow(row); };
            }
            if (action == QLatin1String("doubleClickRow") && doubleClick) {
                return [guard, row, controller, doubleClick] { doubleClick(guard, row, controller); };
            }
            return {};
        },
        [quickCallOn](const QString& action, const QString&) {
            return action != QLatin1String("selectRow") && quickCallOn();
        });
}

// ---- configuration --------------------------------------------------------------------------

void Ft8QsoPanel::setPort(Ft8QsoPort* port)
{
    m_port = port;
    applyUsable();
}

void Ft8QsoPanel::setConfig(const Ft8ToolConfig& cfg, const QString& myCall, const QString& myGrid)
{
    SyncGuard guard(m_syncing);
    m_tx = cfg.transmit;
    m_log = cfg.logging;
    const Ft8Mode mode = Ft8ModeInfo::fromName(cfg.decoder.mode);
    const QString call = myCall.trimmed().toUpper();
    // Another mode or another call of mine is not what the operator armed for (RFC #8044, condition 2).
    if (mode != m_mode || call != m_myCall) dropArms();
    m_mode = mode;
    m_myCall = call;
    m_hasStation = !m_myCall.isEmpty();
    m_myGrid = myGrid.trimmed().toUpper();
    m_miles = cfg.display.miles;
    refreshCard();
    m_gen.setStation(m_myCall, myGrid);
    m_contest = cfg.contest;
    const Ft8SpecOp contest = Ft8Contest::activity(m_contest);
    m_gen.setContest(m_contest);
    m_serial->setMaximum(Ft8Contest::maxSerial(contest));
    m_serial->setValue(m_tx.serialNumber);
    m_serial->setVisible(Ft8Contest::usesSerial(contest, m_contest.rttyExchange));
    fitCqRow();                       // the CQ field makes room for the serial number

    const Ft8FoxHound foxHoundBefore = m_foxHound;
    m_foxHound = ft8FoxHound(m_contest, m_mode);
    const bool fox = m_foxHound == Ft8FoxHound::Fox, hound = m_foxHound == Ft8FoxHound::Hound;
    // A Fox starts at 500 Hz and stays at or below 900 (7811-7819, 11041).
    const int txOffset = !fox ? m_tx.txOffsetHz : foxHoundBefore == m_foxHound ? m_txOffset->value() : 500;
    m_txOffset->setRange(cfg.waterfall.startHz, fox ? 900 : cfg.waterfall.endHz);
    m_rxOffset->setRange(cfg.waterfall.startHz, cfg.waterfall.endHz);
    m_txOffset->setValue(txOffset);
    m_rxOffset->setValue(cfg.decoder.rxOffsetHz);
    m_seq.setTxFreq(m_txOffset->value());
    m_seq.setRxFreq(m_rxOffset->value());
    m_power.setFlags(m_tx.pwrBandTxMemory, m_tx.pwrBandTuneMemory);
    m_power.setTables(m_tx.pwrBandTxTable, m_tx.pwrBandTuneTable);
    if (!m_power.tuning()) {
        m_power.load(m_tx.outAttenuation, m_power.band());
    }
    showPower();
    m_autoSeq->setChecked(m_tx.autoSeq);
    m_respond->setCurrentIndex(qBound(0, m_tx.respondCq, kFt8RespondCount - 1));
    m_hold->setChecked(m_tx.holdTxFreq);
    m_txFirst->setChecked(m_tx.txFirst);
    if (fox || hound) {   // set_mode (11020-11047, 11064-11070): the Fox has the first slot, the Hounds the second
        m_hold->setChecked(true);
        m_txFirst->setChecked(fox);
    }
    m_middle->setCurrentIndex(fox ? 1 : 0);
    m_foxPage->setOptions(cfg.fox);
    applyFoxSettings();
    if (!fox) m_fox.reset();
    emit foxChanged();
    // Tx5's list is the Tx Macros page; the text in the box stays.
    const QString tx5 = m_tx5->lineEdit()->text();
    m_tx5->clear();
    m_tx5->addItems(m_tx.macros);
    m_tx5->setEditText(tx5);
    m_gen.setSignOff(m_tx.tx5Text);
    fillCqField();
    m_gen.setCqWord(m_cqField->currentText().trimmed().toUpper());   // none where this call or contest allows none

    applySeqSettings();
    // Tx1 is back when the contest changes (3663); then every contest but EU VHF does without it (8238-8253).
    // Whether an ordinary QSO starts with it is a setting (ours: WSJT-X forgets it).
    m_gen.setTx1Enabled(!Ft8Contest::startsWithTx2(contest)
                        && (hound || !m_tx.skipTx1 || !m_gen.elideTx1Allowed()));
    // Tx1..Tx6 made again for this call and grid (Tx5 is kept unless the DX call changed).
    m_seq.regenerate();
    refreshTxBoxes();
    if (!m_gen.tx1Enabled() && m_seq.ntx() == 1) selectNext(2, false);
    applyUsable();
}

void Ft8QsoPanel::applySeqSettings()
{
    Ft8SeqSettings s;
    s.myCall = m_myCall;
    s.ft4 = m_mode == Ft8Mode::Ft4;
    s.autoSeq = m_autoSeq->isChecked();
    s.respond = m_foxHound == Ft8FoxHound::None ? ft8RespondFromIndex(m_respond->currentIndex()) : Ft8Respond::None;
    s.hound = m_foxHound == Ft8FoxHound::Hound;
    s.waitFeatures = m_tx.waitFeatures;
    s.replyWaitMinutes = m_tx.watchdogMinutes > 0 ? m_tx.watchdogMinutes : 6;
    s.myGrid = m_myGrid;
    s.forceCall1st = m_tx.forceCall1st;
    s.holdTxFreq = m_hold->isChecked();
    s.disableTxOn73 = m_tx.disableTxAfter73;
    s.quickCall = m_tx.quickCall;
    s.sendRR73 = m_tx.sendRR73 || s.ft4;
    s.contest = Ft8Contest::activity(m_contest);
    s.zz00 = m_log.zz00;
    m_seq.setSettings(s);
    refreshReplyButton(m_seq.state());   // a change of mode, My Call or Wait features clears a Reply arm
}

void Ft8QsoPanel::setTxAvailable(bool available, const QString& whyNot)
{
    m_txAvailable = available;
    m_whyNot = whyNot;
    applyUsable();
}

// The transmit controls need an operator call and an engine. Disabled, with the reason, never hidden.
bool Ft8QsoPanel::txUsable() const
{
    return m_port != nullptr && m_hasStation && m_txAvailable && !m_replaying;
}

void Ft8QsoPanel::setReplaying(bool on)
{
    if (on == m_replaying) {
        return;
    }
    m_replaying = on;
    if (on) {
        emit status(tr("Replaying files"));
    }
    applyUsable();
    refreshState();
}

void Ft8QsoPanel::applyUsable()
{
    const bool usable = txUsable();
    QString why;
    if (m_replaying) {
        why = tr("Replaying files");
    } else if (!m_hasStation) {
        why = tr("Enter your callsign in Settings before transmitting");
    } else if (m_port == nullptr) {
        why = tr("Transmit is not available");
    } else if (!m_txAvailable) {
        why = m_whyNot;
    }
    const bool keyed = m_port && (m_port->isTransmitting() || m_port->isTuning());
    // While on the air only Halt and the offsets stay live; the rest wait for the over to end.
    m_enable->setEnabled(usable);
    m_tune->setEnabled(usable);
    const bool fox = m_foxHound == Ft8FoxHound::Fox, hound = m_foxHound == Ft8FoxHound::Hound;
    for (int i = 0; i < 6; ++i) {
        const bool sent = !hound || i == 0 || i == 2;   // a Hound sends Tx1 and Tx3 only (11073-11080)
        m_now[i]->setEnabled(usable && sent);
        m_next[i]->setEnabled(sent);
    }
    m_autoSeq->setEnabled(!fox && !hound);
    m_txFirst->setEnabled(!fox && !hound);
    m_genStd->setEnabled(true);
    m_halt->setEnabled(m_port != nullptr);
    const QString enableTip = tr("Arm transmit: the next Tx message goes out in your Tx slot (Alt+N). Red while armed. "
                                 "It turns itself off after 73, on Halt, and when the Tx watchdog runs out.");
    const QString tuneTip = tr("A steady carrier at the Tx offset, for the tuner (Alt+T). It stops by itself "
                               "when the Tune watchdog runs out.");
    m_enable->setToolTip(usable ? enableTip : why);
    m_tune->setToolTip(usable ? tuneTip : why);
    for (int i = 0; i < 6; ++i) {
        m_now[i]->setToolTip(usable ? tr("Send Tx%1 now, restarting an over in progress (Alt+%1)").arg(i + 1) : why);
    }
    // The Tx offset follows "Allow Tx frequency changes while transmitting" (transmitDisplay,
    // mainwindow.cpp:12992-13003).
    const bool offsetFree = !keyed || m_tx.allowTxQsy;
    m_txOffset->setEnabled(offsetFree);
    m_hold->setEnabled(offsetFree && !fox && !hound);
    // The respond box is WSJT-X's, shown with Auto Seq (on_cbAutoSeq_toggled, mainwindow.cpp:14092).
    m_respond->setEnabled(m_autoSeq->isChecked() && !fox && !hound);
    const bool pounceable = usable && !fox && !hound && m_autoSeq->isChecked() && m_tx.waitFeatures
        && ft8RespondFromIndex(m_respond->currentIndex()) != Ft8Respond::None;
    // A pounce that is on can always be turned off.
    m_pounce->setEnabled(pounceable || m_pounce->isChecked());
    m_pounce->setToolTip(pounceable ? tr("Wait & Pounce: answer a CQ chosen by the respond box. Turns Enable Tx on "
                                        "when it picks one. WSJT-X's right-click on Enable Tx does the same.")
                                    : usable ? tr("Needs Auto, Enable Wait features and a respond pick other than "
                                                  "CQ: None")
                                             : why);
    m_waitCall->setEnabled((usable && !fox) || m_waitCall->isChecked());
    refreshCqRow(usable, why);
    // No transmit (a disconnect, no slice, no My Call, a replay): every arm goes (RFC #8044, condition 2).
    if (!usable && m_seq.anyArmed()) {
        applyUpdate(m_seq.onTransmitUnavailable());
    } else {
        refreshReplyButton(m_seq.state());
    }
}

// The Reply button: pressable only while Enable Tx is off with a DX Call (the arm would be cleared the moment Enable
// Tx changed), and while transmit is usable; an armed one can always be turned off.
void Ft8QsoPanel::refreshReplyButton(const Ft8SeqUpdate& u)
{
    {
        SyncGuard guard(m_syncing);
        m_reply->setChecked(u.reply);
    }
    const bool can = txUsable() && u.replyArmable;
    m_reply->setEnabled(can || u.reply);
    if (u.reply) {
        m_reply->setToolTip(tr("Armed: if %1 calls you, answer and turn Enable Tx on, once. Lapses after %2 minutes, and "
                               "on Halt, Enable Tx, a new DX Call or a mode change. Click to disarm.")
                                .arg(m_seq.dxCall().isEmpty() ? tr("the station") : m_seq.dxCall())
                                .arg(m_seq.settings().replyWaitMinutes));
    } else if (can) {
        m_reply->setToolTip(tr("Wait & Reply: if the DX Call station calls you while Enable Tx is off, answer and turn "
                               "Enable Tx on, once. Lapses after %1 minutes.").arg(m_seq.settings().replyWaitMinutes));
    } else {
        m_reply->setToolTip(tr("Wait & Reply: needs Enable Tx off, a DX Call and Enable Wait features (Settings)"));
    }
}

void Ft8QsoPanel::finishQso(const QString& call)
{
    if (Ft8Contest::activity(m_contest) != Ft8SpecOp::None) {   // 10670
        m_gen.serialLogged(call);
        {
            SyncGuard guard(m_syncing);
            m_serial->setValue(m_serial->value() + 1);
        }
        emit sequencingChanged();
    }
    if (Ft8Message::baseCall(call) != Ft8Message::baseCall(m_seq.dxCall())) return;
    m_seq.clearQsoStart();
    if (m_tx.clearDxCall) {
        applyUpdate(m_seq.onClearDx());
    } else if (m_tx.clearDxGrid) {
        SyncGuard guard(m_syncing);
        m_dxGrid->clear();
        m_seq.setDxGrid(QString());
        refreshCard();
    }
    if (m_tx.rxToTxAfterQso) setRxOffset(m_txOffset->value());
}

// on_logQSOButton_clicked (mainwindow.cpp:10530-10600). With Auto Seq, Enable Tx goes off first
// (cease_auto_Tx_after_QSO). An empty DX Call is said, and the window opens anyway.
void Ft8QsoPanel::onLogQsoClicked()
{
    if (m_autoSeq->isChecked()) setEnabledTx(false, nullptr);
    if (m_seq.dxCall().isEmpty()) emit status(tr("DX Call is empty: fill it in to log a QSO"));
    m_seq.onLogQsoOpened();
    emit logQsoRequested(m_seq.currentQso(), false);
}

void Ft8QsoPanel::dropArms()
{
    if (m_seq.anyArmed()) applyUpdate(m_seq.onTransmitUnavailable());
}

// ---- state shown ------------------------------------------------------------------------------

void Ft8QsoPanel::setEnableChecked(bool on)
{
    SyncGuard guard(m_syncing);
    m_enable->setChecked(on);
}

QString Ft8QsoPanel::stateText() const
{
    if (m_port == nullptr) {
        return tr("Receiving");
    }
    if (m_port->isTuning()) {
        return tr("Tuning");
    }
    if (m_port->isTransmitting()) {
        return tr("Transmitting · %1").arg(m_overMessage);
    }
    if (m_port->isEnabled()) {
        return tr("Tx enabled · next: %1").arg(m_seq.txMessage());
    }
    return tr("Receiving");
}

void Ft8QsoPanel::refreshState()
{
    applyUsable();
    const bool keyed = m_port && (m_port->isTransmitting() || m_port->isTuning());
    // The engine's own status says why it stopped or refused; it stays until the state changes.
    const QString state = keyed || m_engineStatus.isEmpty() || (m_port && m_port->isEnabled()) ? stateText() : m_engineStatus;
    emit stateChanged(state, keyed);
    const bool wd = m_port && m_tx.watchdogMinutes > 0 && (m_port->isEnabled() || m_port->isTuning());
    const int left = wd ? m_port->watchdogMinutesLeft() : 0;
    // A Hound's own five minutes, when they are nearly over (8321-8336).
    const int houndLeft = m_seq.houndMinutesLeft();
    m_watchdog->setText(!wd ? QString() : houndLeft > 0 ? tr(" HWD:%1m ").arg(houndLeft) : tr(" WD:%1m ").arg(left));
    m_watchdog->setVisible(wd);
    m_watchdog->setProperty("warn", wd && (left <= 1 || houndLeft == 1));
    m_watchdog->style()->unpolish(m_watchdog);
    m_watchdog->style()->polish(m_watchdog);
    if (m_port) {
        SyncGuard guard(m_syncing);
        m_enable->setChecked(m_port->isEnabled());
        m_tune->setChecked(m_port->isTuning());
    }
}

void Ft8QsoPanel::onEngineStatus(const QString& text)
{
    // The state label shows it; the window's header warns only of what is wrong (it takes the engine's own
    // warnings from the controller, with their level).
    m_engineStatus = text;
    refreshState();
}

// ---- engine events ----------------------------------------------------------------------------

void Ft8QsoPanel::onEnabledChanged(bool on)
{
    m_seq.setTxEnabled(on);
    setEnableChecked(on);
    refreshState();
}

void Ft8QsoPanel::onTuningChanged(bool on)
{
    if (!on) {
        leaveTunePower();
    }
    SyncGuard guard(m_syncing);
    m_tune->setChecked(on);
    refreshState();
}

void Ft8QsoPanel::onOverStarted(const QString& message)
{
    m_overActive = true;
    m_overMessage = message;
    if (m_foxHound == Ft8FoxHound::Fox) {
        foxOverStarted(message);
        return;
    }
    m_seq.setTransmitting(true);
    applyUpdate(m_seq.onTxStarted());
}

void Ft8QsoPanel::onOverFinished()
{
    m_overActive = false;
    applyUpdate(m_seq.onTxFinished());
}

// Transmit went off by itself or by Halt: the sequencer forgets the QSO's Enable Tx, as Halt Tx does.
void Ft8QsoPanel::onStopped()
{
    Ft8SeqUpdate u = m_seq.onHalt();
    u.haltTx = u.disableTx = false;
    applyUpdate(u);
    setEnableChecked(false);
    leaveTunePower();
    SyncGuard guard(m_syncing);
    m_tune->setChecked(false);
}

// ---- the sequencer's output ----------------------------------------------------------------------

void Ft8QsoPanel::applyUpdate(const Ft8SeqUpdate& u)
{
    {
        SyncGuard guard(m_syncing);
        if (u.messagesChanged) {
            refreshTxBoxes();
        }
        setNext(u.ntx);
        // Compared as typed text is normalized, so a half-typed call is not rewritten by a decode.
        if (m_dxCall->text().trimmed().toUpper() != u.dxCall) {
            m_dxCall->setText(u.dxCall);
        }
        if (m_dxGrid->text().trimmed().toUpper() != u.dxGrid) {
            m_dxGrid->setText(u.dxGrid);
        }
        if (m_report->value() != u.report) {
            m_report->setValue(u.report);
        }
        if (u.txFirst) {
            m_txFirst->setChecked(*u.txFirst);
        }
        if (u.autoSeqForcedOn) {
            m_autoSeq->setChecked(true);
            m_respond->setCurrentIndex(int(Ft8Respond::First));
        }
        m_respond->setEnabled(m_autoSeq->isChecked() && m_foxHound == Ft8FoxHound::None);
        syncWaitButtons(u);
    }
    // Offsets and the checkboxes tell the panel's owner, so these are outside the guard.
    if (u.txFreq) {
        setTxOffset(*u.txFreq);
    }
    if (u.rxFreq) {
        setRxOffset(*u.rxFreq);
    }
    if (u.txFirst || u.autoSeqForcedOn) {
        m_tx.autoSeq = m_autoSeq->isChecked();
        m_tx.respondCq = m_respond->currentIndex();
        m_tx.txFirst = m_txFirst->isChecked();
        applySeqSettings();
        emit sequencingChanged();
        emit engineSettingsChanged();
    }
    // The engine: stop first, then disable, then enable (the order of on_stopTxButton_clicked,
    // auto_tx_mode and the quick-call enable); then a restart of the over on the air with the message as
    // it now stands (restartTx, WSJT-X's m_restart: a double-click, a Tx button or an auto-sequence step
    // during an over sends the new message at once, on the same key).
    if (m_port) {
        if (u.haltTx) {
            if (u.haltReason.isEmpty()) m_port->halt();
            else m_port->haltBecause(u.haltReason);
        }
        if (u.disableTx) {
            m_port->disableTx();
        }
        if (u.haltTx || u.disableTx) {
            setEnableChecked(m_port->isEnabled());
        }
    }
    if (u.enableTx) {
        startEnable();
    }
    if (u.restartTx && !u.haltTx && m_port && m_port->isTransmitting()) {
        // After this update has run to its end, as WSJT-X's guiUpdate picks m_restart up on its next tick: the
        // restart reports a new over, which the sequencer takes as one (onOverStarted).
        QMetaObject::invokeMethod(this, [this] {
            if (m_port && m_port->isTransmitting()) m_port->restartOver();
        }, Qt::QueuedConnection);
    }
    if (u.qsoComplete) {
        qCInfo(lcFt8Qso) << "QSO complete:" << u.qsoComplete->dxCall << u.qsoComplete->dxGrid
                         << "sent" << u.qsoComplete->rptSent << "rcvd" << u.qsoComplete->rptRcvd;
        const Ft8Log::Action action = Ft8Log::decide(m_log, Ft8Contest::activity(m_contest));
        if (action != Ft8Log::Action::None) {
            m_seq.onLogQsoOpened();
            emit logQsoRequested(*u.qsoComplete, action == Ft8Log::Action::Auto);
        }
    }
    if (!u.hint.isEmpty()) emit status(u.hint);
    if (u.houndExpired) emit status(tr("A Hound calls for five minutes: click Enable TX to go on"));
    // A call the sequencer set (a pick, a clear) is looked up at once; one still being typed waits for its timer.
    updateLookup(m_seq.dxCall() != m_typedCall);
    refreshState();
}

void Ft8QsoPanel::refreshTxBoxes()
{
    SyncGuard guard(m_syncing);
    const Ft8QsoTxSet& set = m_seq.txSet();
    for (int i = 0; i < 6; ++i) {
        if (m_txEdit[i]->text() != set.tx[i]) {
            m_txEdit[i]->setText(set.tx[i]);
        }
    }
    m_txEdit[0]->setEnabled(m_gen.tx1Enabled());
}

void Ft8QsoPanel::setNext(int n)
{
    if (n < 1 || n > 6) {
        return;
    }
    SyncGuard guard(m_syncing);
    m_next[n - 1]->setChecked(true);
}

// Next (a radio button) or Now (a Tx button): txrbN / txbN, mainwindow.cpp:8654-8812.
void Ft8QsoPanel::selectNext(int n, bool now)
{
    if (n == 1 && !m_gen.tx1Enabled()) {
        n = 2;
    }
    applyUpdate(m_seq.onSelectTx(n, now));
}

void Ft8QsoPanel::startEnable(const std::shared_ptr<TxController>& explicitController)
{
    // A bridge double-click without TX permission cannot arm, whatever the sequencer asked for. Nor can a
    // decode arm for a Wait feature the bridge switched on without TX permission.
    if (m_scopedNoArm || (m_decodeDriven && m_programReceiveOnly)) {
        m_seq.setTxEnabled(false);
        setEnableChecked(false);
        return;
    }
    std::shared_ptr<TxController> controller = explicitController ? explicitController : m_scopedController;
    if (!controller && m_decodeDriven) {
        controller = m_programController;      // set by the bridge with TX permission; null for an operator's click
    }
    if (!txUsable()) {
        if (m_replaying) {
            emit status(tr("Replaying files"));
        }
        m_seq.setTxEnabled(false);
        setEnableChecked(false);
        return;
    }
    if (!(controller ? m_port->enableTx(controller) : m_port->enableTx())) {
        m_seq.setTxEnabled(false);
        setEnableChecked(false);
        return;
    }
    m_seq.setTxEnabled(true);
    setEnableChecked(true);
}

void Ft8QsoPanel::onEnableClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setEnabledTx(on, nullptr);
}

// Enable Tx on or off, by the button or by the automation bridge (which supplies `controller`).
void Ft8QsoPanel::setEnabledTx(bool on, const std::shared_ptr<TxController>& controller)
{
    Ft8SeqUpdate u = m_seq.onEnableTx(on);
    u.enableTx = u.disableTx = false;     // the engine's part is done here
    if (on) {
        startEnable(controller);
    } else if (m_port) {
        m_port->disableTx();
        setEnableChecked(false);
    }
    applyUpdate(u);
}

void Ft8QsoPanel::doHalt()
{
    if (m_port) {
        m_port->halt();
    }
    Ft8SeqUpdate u = m_seq.onHalt();
    u.haltTx = u.disableTx = false;
    applyUpdate(u);
    setEnableChecked(false);
    leaveTunePower();
    SyncGuard guard(m_syncing);
    m_tune->setChecked(false);
}

void Ft8QsoPanel::onTuneClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setTuning(on, nullptr);
}

void Ft8QsoPanel::setTuning(bool on, const std::shared_ptr<TxController>& controller)
{
    if (!m_port) {
        return;
    }
    if (on && !txUsable()) {
        if (m_replaying) {
            emit status(tr("Replaying files"));
        }
        SyncGuard guard(m_syncing);
        m_tune->setChecked(false);
        return;
    }
    // The Tune power is loaded before the engine reads its settings to key (on_tuneButton_clicked,
    // mainwindow.cpp:12237-12243), and given back if Tune was refused or when it ends.
    if (on) {
        enterTunePower();
    }
    const bool ok = on && controller ? m_port->tune(true, controller) : m_port->tune(on);
    if (!(on && ok)) {
        leaveTunePower();
    }
    SyncGuard guard(m_syncing);
    m_tune->setChecked(on && ok);
    if (on) {
        m_enable->setChecked(m_port->isEnabled());
    }
    refreshState();
}

// ---- the Pwr slider and its memory by band -------------------------------------------------

void Ft8QsoPanel::showPower()
{
    {
        SyncGuard guard(m_syncing);
        const QSignalBlocker blocker(m_pwr);
        m_pwr->setValue(m_power.value());
    }
    const int a = m_power.value();
    const bool tuneGain = m_power.tuning() && m_power.tuneMemory();
    m_pwrValue->setText(a != 0 ? QString::number(-a / 10.0, 'f', 1) : QStringLiteral("0"));
    // The slider's own tooltip is WSJT-X's fixed "Adjust Tx audio level"; the read-out's is the gain.
    m_pwrValue->setToolTip(Ft8TxLevel::tooltip(a, tuneGain));
}

QString Ft8QsoPanel::pwrGainText() const
{
    return Ft8TxLevel::tooltip(m_power.value(), m_power.tuning() && m_power.tuneMemory());
}

void Ft8QsoPanel::onPwrMoved(int value)
{
    m_power.setValue(value);
    showPower();
    // WSJT-X (on_outAttenuation_valueChanged, 12888-12891): while the slider has focus, the gain pops up at the
    // pointer as it moves ("Transmit digital gain -12.3dB", or "Tune digital gain" with the Tune memory).
    if (m_pwr->hasFocus()) {
        QToolTip::showText(QCursor::pos(), pwrGainText(), m_pwr);
    }
    emit sequencingChanged();      // saved with the debounce
    emit engineSettingsChanged();
}

void Ft8QsoPanel::setBand(const QString& band)
{
    if (band.isEmpty() || band == m_power.band()) {
        return;
    }
    const int before = m_power.value();
    m_power.bandChanged(band);
    m_fox.reset();                 // 12120: the Hounds were on the other band
    emit foxChanged();
    showPower();
    if (m_power.value() != before) {
        emit engineSettingsChanged();
    }
    emit sequencingChanged();      // the tables may have grown
}

void Ft8QsoPanel::enterTunePower()
{
    if (m_power.tuning()) {
        return;
    }
    m_power.tuneEntered();
    showPower();
    emit engineSettingsChanged();  // the engine reads the level when it keys Tune
}

void Ft8QsoPanel::leaveTunePower()
{
    if (!m_power.tuning()) {
        return;
    }
    m_power.tuneLeft();
    showPower();
    emit engineSettingsChanged();
    emit sequencingChanged();
}

// The tallest a control of the left grid may be: the compact buttons' height and 2 px (a combo or spin box keeps a
// tall hint under the sheet, so it is capped to it).
int Ft8QsoPanel::compactHeightCap() const
{
    m_waitCall->ensurePolished();   // an ordinary compact button (Enable TX is one of the large ones)
    return m_waitCall->sizeHint().height() + 2;
}

void Ft8QsoPanel::setStationControls(QWidget* band, QWidget* mode)
{
    // As large as the four big buttons, after a gap: they set what everything else is on.
    for (QWidget* w : {band, mode}) {
        w->setProperty("compact", true);
        w->setProperty("big", true);
        if (auto* c = qobject_cast<QComboBox*>(w)) c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        fitToContent(w);
        m_bigCombos.append(w);
    }
    addLeftRow(0, {band, mode});
    refitToFonts();
}

// One row of the left grid: its controls packed to the left, the rest of the width empty.
void Ft8QsoPanel::addLeftRow(int row, std::initializer_list<QWidget*> widgets, int columns)
{
    auto* box = new QHBoxLayout;
    box->setContentsMargins(0, 0, 0, 0);
    box->setSpacing(4);
    for (QWidget* w : widgets) box->addWidget(w);
    box->addStretch(1);
    m_leftGrid->addLayout(box, row, 0, 1, columns);
}

// A control of the left grid keeps its own width (its hint).
void Ft8QsoPanel::fitToContent(QWidget* w)
{
    w->setAttribute(Qt::WA_LayoutUsesWidgetRect);   // (the Mac style would lay a control out by a smaller visual rect)
    QSizePolicy p = w->sizePolicy();
    p.setHorizontalPolicy(QSizePolicy::Fixed);
    w->setSizePolicy(p);
}

// The widths that come from the font the window's sheet sets: DX Call and DX Grid, for their longest entry.
void Ft8QsoPanel::refitToFonts()
{
    if (m_refitting) return;
    m_refitting = true;
    const QFontMetrics fm(m_dxCall->font());
    // Ten characters: a rare longer compound call scrolls in the box.
    const int dxCallWidth = fm.horizontalAdvance(QStringLiteral("VK9/WW9WWW")) + 18;
    m_dxGrid->setFixedWidth(fm.horizontalAdvance(QStringLiteral("WW00WW00")) + 18);
    // The large buttons: half as tall again as the compact ones.
    m_waitCall->ensurePolished();
    const int bigHeight = qRound(m_waitCall->sizeHint().height() * 1.5);
    // One right edge for the column's rows: the column is as wide as its widest row at each
    // control's own width (the big pair, DX Call/the call/Reply, the respond box/Pounce, the band and mode),
    // and the others stretch to it: the big buttons two to a row, the CQ field, the call
    // box, the respond box, the band box. Fixed at that width, so a wider window leaves them as they are. A control's own width is its hint,
    // never a width set here (or each refit would ratchet it wider); the call box's is its fixed, font-made width.
    const auto ownWidth = [this, dxCallWidth](QWidget* w) {
        w->ensurePolished();
        if (w == m_dxCall) return dxCallWidth;
        return std::max(w->sizeHint().width(), w->minimumSizeHint().width());
    };
    constexpr int gap = 4;
    const auto rowWidth = [&](const QList<QWidget*>& row) {
        int w = gap * std::max(int(row.size()) - 1, 0);
        for (QWidget* c : row) w += ownWidth(c);
        return w;
    };
    // TX even and TX odd: as wide as the wider, so that a click does not move the row.
    const int evenOddWidth = ownWidth(m_txFirst) - m_txFirst->fontMetrics().horizontalAdvance(m_txFirst->text())
        + std::max(m_txFirst->fontMetrics().horizontalAdvance(tr("TX even")), m_txFirst->fontMetrics().horizontalAdvance(tr("TX odd")));
    int bigOwn = 0;
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) bigOwn = std::max(bigOwn, ownWidth(b));
    m_columnWidth = std::max({2 * bigOwn + gap, rowWidth({m_waitCall, m_dxCall, m_reply}), rowWidth({m_pounce, m_respond}),
                              rowWidth(m_bigCombos), 3 * ownWidth(m_autoSeq) + 2 * gap, 3 * ownWidth(m_hold) + 2 * gap,
                              3 * evenOddWidth + 2 * gap});
    const int leftBig = (m_columnWidth - gap) / 2;
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) {
        b->setFixedHeight(bigHeight);
        b->setFixedWidth(b == m_enable || b == m_tune ? leftBig : m_columnWidth - gap - leftBig);
    }
    // Three of one width, the last taking the odd pixels.
    const int third = (m_columnWidth - 2 * gap) / 3;
    m_autoSeq->setFixedWidth(third);
    m_hold->setFixedWidth(third);
    m_txFirst->setFixedWidth(m_columnWidth - 2 * (third + gap));
    // The three ways to a QSO: their buttons are one width, one under the other, and what each works from takes the rest.
    const int leftSide = std::max({ownWidth(m_callCq), ownWidth(m_waitCall), ownWidth(m_pounce)});
    const int rightSide = ownWidth(m_reply);
    m_callCq->setFixedWidth(leftSide);
    m_waitCall->setFixedWidth(leftSide);
    m_reply->setFixedWidth(rightSide);
    m_pounce->setFixedWidth(leftSide);
    m_dxCall->setFixedWidth(m_columnWidth - leftSide - rightSide - 2 * gap);
    m_respond->setFixedWidth(m_columnWidth - leftSide - gap);
    if (m_bigCombos.size() == 2) {                       // the band box takes what the mode leaves
        m_bigCombos[1]->setFixedWidth(ownWidth(m_bigCombos[1]));
        m_bigCombos[0]->setFixedWidth(m_columnWidth - gap - ownWidth(m_bigCombos[1]));
    }
    fitCqRow();
    for (QWidget* w : std::as_const(m_bigCombos)) w->setFixedHeight(bigHeight);
    m_leftGrid->invalidate();   // the hints above are the new ones
    m_refitting = false;
}

// The CQ field takes what Call CQ leaves of the column's width, less the serial number a contest shows beside it.
void Ft8QsoPanel::fitCqRow()
{
    if (m_columnWidth <= 0) return;
    constexpr int gap = 4;
    int room = m_columnWidth - m_callCq->minimumWidth() - gap;
    if (!m_serial->isHidden()) room -= m_serial->sizeHint().width() + gap;
    m_cqField->setFixedWidth(std::max(room, 40));
}

// The QRZ card reaches down to the foot of Tx6. Read from where the Tx column's grid has put its rows, each time it does:
// the rows' height comes from the style (the Mac's adds layout margins), so it is measured, never assumed.
void Ft8QsoPanel::alignToTxRows()
{
    if (!m_txGrid || !m_qrz || !m_txGrid->cellRect(6, 1).isValid()) return;   // not built, or not laid out, yet
    const int cardHeight = m_txEdit[5]->geometry().bottom() + 1;
    if (m_qrz->minimumHeight() != cardHeight || m_qrz->maximumHeight() != cardHeight) m_qrz->setFixedHeight(cardHeight);
}

void Ft8QsoPanel::showEvent(QShowEvent* event)
{
    refitToFonts();
    QFrame::showEvent(event);
}

void Ft8QsoPanel::changeEvent(QEvent* event)
{
    if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange) refitToFonts();
    QFrame::changeEvent(event);
}

QWidget* Ft8QsoPanel::powerControl() const
{
    return m_pwrBox;
}

QLabel* Ft8QsoPanel::watchdogLabel() const
{
    return m_watchdog;
}

// ---- the boxes ----------------------------------------------------------------------------------

void Ft8QsoPanel::onTxEdited(int n, const QString& text)
{
    if (m_syncing != 0) {
        return;
    }
    QLineEdit* edit = m_txEdit[n - 1];
    upperInPlace(edit, text);
    m_seq.setTxText(n, text.toUpper());
    if (n == 6) {
        // on_tx6_editingFinished (mainwindow.cpp:10075): the CQ type follows the text, from the next
        // generation on.
        m_gen.setCqTypeFromTx6(text);
        SyncGuard guard(m_syncing);
        m_cqField->setEditText(m_gen.cqType().mid(3));   // "CQ POTA": the field says the same
    }
    refreshState();
}

void Ft8QsoPanel::onDxCallEdited(const QString& text)
{
    if (m_syncing != 0) {
        return;
    }
    upperInPlace(m_dxCall, text);
    m_seq.setDxCall(text);
    refreshReplyButton(m_seq.state());   // a new DX Call clears a Reply arm
    // on_dxCallEntry_textChanged (mainwindow.cpp:10438): a new call clears the grid.
    SyncGuard guard(m_syncing);
    m_dxGrid->clear();
    m_seq.setDxGrid(QString());
    m_typedCall = m_seq.dxCall();
    updateLookup(text.trimmed().isEmpty());
}

// The QRZ card follows the sequencer's DX Call. `now` is false while the call is being typed: the timer then
// makes the lookup after kLookupDebounceMs of quiet, and editingFinished makes it at once. A lookup is made
// once per new call; the service answers a repeat from its cache, so nothing is forced.
void Ft8QsoPanel::updateLookup(bool now)
{
    const QString call = m_seq.dxCall().trimmed().toUpper();
    if (call.isEmpty()) {
        m_lookupTimer->stop();
        m_lookupCall.clear();
        m_lookupKey.clear();
        m_typedCall.clear();
        m_qrz->clear();
        refreshCard();
        return;
    }
    if (call == m_lookupCall) {
        m_lookupTimer->stop();
        m_typedCall.clear();
        return;
    }
    if (!now) {
        m_lookupTimer->start();
        return;
    }
    m_lookupTimer->stop();
    m_typedCall.clear();
    m_lookupCall = call;
    m_lookupKey.clear();
    const QString key = Ft8Message::baseCall(call);
    if (!Ft8Message::looksLikeCall(key)) {
        m_qrz->clear();
        refreshCard();
        return;
    }
    if (!m_lookup) {
        m_qrz->showLocal(key);
        refreshCard();
        return;
    }
    m_lookupKey = key;
    m_qrz->showLooking(key);
    refreshCard();
    m_lookup(key);
}

void Ft8QsoPanel::useLookupService()
{
    auto& svc = CallsignLookupService::instance();
    m_lookup = [](const QString& call) { CallsignLookupService::instance().lookup(call); };
    connect(&svc, &CallsignLookupService::infoReady, this, &Ft8QsoPanel::onLookupInfo);
    connect(&svc, &CallsignLookupService::lookupFailed, this, &Ft8QsoPanel::onLookupFailed);
}

// The service answers every window's lookups: only the call this card asked for is shown.
void Ft8QsoPanel::onLookupInfo(const CallsignInfo& info, bool fromCache)
{
    if (m_lookupKey.isEmpty() || info.call.toUpper() != m_lookupKey) {
        return;
    }
    m_qrz->showInfo(info, fromCache);
    refreshCard();
}

void Ft8QsoPanel::onLookupFailed(const QString& call, const QString& message)
{
    if (m_lookupKey.isEmpty() || call.toUpper() != m_lookupKey) {
        return;
    }
    // One quiet line. With lookups off the service says only that; the prefix card needs the QRZ login too.
    const bool off = message.contains(QLatin1String("disabled"), Qt::CaseInsensitive);
    m_qrz->showFailed(m_lookupKey, off ? tr("QRZ lookups are off (Radio Setup).") : message);
    refreshCard();
}

// What the window knows of the station worked, for the QRZ card: the country and continent from cty.dat, the DX Grid
// box's grid (QRZ's when the box is empty), and WSJT-X's labAz line (mainwindow.cpp:10468-10492): azimuth and
// distance from My Grid, in km or miles by Settings, Miles. No grid on either side: no line, never an estimate.
void Ft8QsoPanel::refreshCard()
{
    QString country;
    if (m_country && !m_qrz->call().isEmpty()) {
        const auto [name, continent] = m_country(m_qrz->call());
        country = name.isEmpty() ? QString() : continent.isEmpty() ? name : tr("%1 · %2").arg(name, continent);
    }
    const bool shown = m_qrz->state() != Ft8QrzCard::State::Empty;
    const QString boxGrid = m_dxGrid->text().trimmed().toUpper();
    const QString grid = boxGrid.isEmpty() ? m_qrz->qrzGrid() : boxGrid;
    QString az;
    double km = 0.0;
    double bearing = 0.0;
    if (shown && MaidenheadLocator::gridDistance(m_myGrid, grid, km, bearing)) {
        const double d = m_miles ? km * 0.621371 : km;
        az = tr("Az %1° · %2 %3").arg(qRound(bearing) % 360).arg(qRound(d)).arg(m_miles ? tr("mi") : tr("km"));
    }
    m_qrz->setLocal(country, boxGrid, az);
}

void Ft8QsoPanel::onDxGridEdited(const QString& text)
{
    if (m_syncing != 0) {
        return;
    }
    upperInPlace(m_dxGrid, text);
    m_seq.setDxGrid(text);
}

// on_rptSpinBox_valueChanged (mainwindow.cpp:12188): rewrite the messages, keep the Next selection.
void Ft8QsoPanel::onReportChanged(int db)
{
    if (m_syncing != 0) {
        return;
    }
    m_seq.setReport(db);
    applyUpdate(m_seq.regenerate());     // the Next selection is not touched by it
}

void Ft8QsoPanel::onGenerate()
{
    applyUpdate(m_seq.onGenerateStdMsgs());
}

// on_txrb4_doubleClicked / on_txb4_doubleClicked (mainwindow.cpp:8696, 8780): RR73 and RRR trade
// places, always RR73 in FT4; then the messages are made again.
void Ft8QsoPanel::onRr73DoubleClick()
{
    Ft8SeqSettings s = m_seq.settings();
    s.sendRR73 = s.ft4 ? true : !s.sendRR73;
    m_tx.sendRR73 = s.sendRR73 && !s.ft4;
    m_seq.setSettings(s);
    applyUpdate(m_seq.regenerate());
    emit sequencingChanged();
}

// on_txrb1_doubleClicked (mainwindow.cpp:8677): Tx1 is left out, or put back. A call that does not
// pack as a standard one must keep it.
void Ft8QsoPanel::onTx1DoubleClick()
{
    if (Ft8Contest::startsWithTx2(Ft8Contest::activity(m_contest))) return;
    onToggleTx1(m_gen.elideTx1Allowed() ? !m_gen.tx1Enabled() : true);
    m_tx.skipTx1 = !m_gen.tx1Enabled();
    emit sequencingChanged();
}

void Ft8QsoPanel::onToggleTx1(bool enabled)
{
    m_gen.setTx1Enabled(enabled);
    {
        SyncGuard guard(m_syncing);
        m_txEdit[0]->setEnabled(enabled);
    }
    if (!enabled) {
        selectNext(2, false);
    }
}

bool Ft8QsoPanel::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::MouseButtonPress && static_cast<QMouseEvent*>(event)->button() == Qt::RightButton) {
        if (watched == m_enable && m_enable->isEnabled()) {
            // WSJT-X's pounce: a right-click on Enable Tx (mainwindow.cpp:10228).
            if (m_pounce->isEnabled()) {
                m_pounce->click();
            }
            return true;
        }
        if (watched == m_waitCall) {
            // A right-click on the DX Call button clears the DX Call box (10161).
            applyUpdate(m_seq.onDxCallButtonRightClick());
            return true;
        }
    }
    if (event->type() == QEvent::MouseButtonDblClick) {
        for (int i = 0; i < 6; ++i) {
            if (watched != m_next[i] && watched != m_now[i]) {
                continue;
            }
            const int n = i + 1;
            if (n == 1) {
                onTx1DoubleClick();
            } else if (n == 4) {
                onRr73DoubleClick();
            } else if (n == 5) {
                applyUpdate(m_seq.regenerate(true));      // genStdMsgs (rpt, true)
            }
            return false;
        }
    }
    return QFrame::eventFilter(watched, event);
}

// The four choices WSJT-X persists. Auto Seq, Call 1st and Hold Tx Freq change what the sequencer does;
// Tx even/1st is read by the engine.
void Ft8QsoPanel::onSequencingToggled()
{
    if (m_syncing != 0) {
        return;
    }
    m_tx.autoSeq = m_autoSeq->isChecked();
    m_tx.respondCq = m_respond->currentIndex();
    m_tx.holdTxFreq = m_hold->isChecked();
    m_tx.txFirst = m_txFirst->isChecked();
    applySeqSettings();
    applyUsable();
    emit sequencingChanged();
    emit engineSettingsChanged();
}

void Ft8QsoPanel::onRespondChanged()
{
    onSequencingToggled();
}

// Pounce, Reply and Wait & Call are the Wait features: each is a toggle on the sequencer, and the button
// shows what the sequencer says (a refused one springs back). They never key by themselves: a CQ or a message
// they pick turns Enable Tx on through startEnable(), like a double-click.
void Ft8QsoPanel::syncWaitButtons(const Ft8SeqUpdate& u)
{
    SyncGuard guard(m_syncing);
    m_pounce->setChecked(u.pounce);
    m_waitCall->setChecked(u.waitCall);
    refreshReplyButton(u);
    if (!u.pounce && !u.waitCall && !u.reply) {
        m_programController.reset();     // no program left: the next one is whoever sets it
        m_programReceiveOnly = false;
    }
}

// Who set the automatic response: an operator's click (no controller, may arm), or the automation bridge with
// the controller it captured (arms through it) or without one (receive-only: it can never arm).
void Ft8QsoPanel::setProgramController(const std::shared_ptr<TxController>& controller, bool receiveOnly)
{
    m_programController = controller;
    m_programReceiveOnly = receiveOnly;
}

void Ft8QsoPanel::onPounceClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setPounce(on, nullptr, false);
}

void Ft8QsoPanel::setPounce(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge)
{
    if (on) {
        setProgramController(fromBridge ? controller : nullptr, fromBridge && !controller);
    }
    applyUpdate(m_seq.pounce() != on ? m_seq.onPounceToggle() : m_seq.state());
}

void Ft8QsoPanel::onReplyClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setReply(on, nullptr, false);
}

void Ft8QsoPanel::setReply(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge)
{
    if (on) {
        setProgramController(fromBridge ? controller : nullptr, fromBridge && !controller);
    }
    applyUpdate(m_seq.onReplyButton(on));
}

void Ft8QsoPanel::onWaitCallClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setWaitCall(on, nullptr, false);
}

void Ft8QsoPanel::setWaitCall(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge)
{
    if (on) {
        setProgramController(fromBridge ? controller : nullptr, fromBridge && !controller);
    }
    applyUpdate(m_seq.onDxCallButton(on));
}

// ---- Call CQ -------------------------------------------------------------------------------------

QString Ft8QsoPanel::cqFieldTip()
{
    return tr("Who the CQ is for: 1 to 4 letters (POTA, DX, NA, TX) or 3 digits. Empty: anyone. It is empty again each "
              "time the window opens.");
}

// The words the field offers, from the settings; what it says stays.
void Ft8QsoPanel::fillCqField()
{
    SyncGuard guard(m_syncing);
    const QString now = m_cqField->currentText();
    m_cqField->clear();
    m_cqField->addItem(QString());
    m_cqField->addItems(m_tx.cqWords);
    m_cqField->setEditText(now);
}

// Whether the field may be used, and whether what it says can be sent.
void Ft8QsoPanel::refreshCqRow(bool usable, const QString& why)
{
    const bool cqAllowed = m_foxHound == Ft8FoxHound::None;   // a Fox calls from its queue, a Hound never does
    const bool wordAllowed = m_gen.cqWordAllowed();
    const QString word = m_cqField->currentText().trimmed().toUpper();
    const bool good = !wordAllowed || word.isEmpty() || ft8IsCqWord(word);
    const bool hasCq = !m_seq.txSet().tx[5].isEmpty();        // no grid, no CQ
    m_cqField->setEnabled(cqAllowed && wordAllowed);
    m_cqField->setToolTip(wordAllowed || !cqAllowed ? cqFieldTip()
                          : Ft8Contest::activity(m_contest) != Ft8SpecOp::None ? tr("A contest sends its own word after CQ")
                                                                              : tr("Your callsign leaves no room for a word after CQ"));
    m_callCq->setEnabled(usable && cqAllowed && good && hasCq);
    m_callCq->setToolTip(!usable       ? why
                         : !cqAllowed  ? tr("Not as a Fox or a Hound")
                         : !hasCq      ? tr("Enter your grid in Settings to call CQ")
                         : !good       ? tr("The field takes 1 to 4 letters or 3 digits")
                                       : tr("Call CQ: sends Tx6 in your next Tx slot and turns Enable TX on. The box below "
                                            "says who is answered."));
}

// The field's word goes into Tx6 when the operator is done with it, never letter by letter: an armed CQ must not go out
// as "CQ PO". A word the field can't send leaves Tx6 alone.
void Ft8QsoPanel::applyCqField()
{
    if (m_syncing != 0 || !m_gen.cqWordAllowed()) return;
    const QString word = m_cqField->currentText().trimmed().toUpper();
    if (!word.isEmpty() && !ft8IsCqWord(word)) return;
    const QString type = m_gen.cqType();
    m_gen.setCqWord(word);
    if (m_gen.cqType() != type) applyUpdate(m_seq.regenerate());
    if (word.isEmpty() || m_tx.cqWords.contains(word)) return;
    m_tx.cqWords.append(word);      // offered from now on
    while (m_tx.cqWords.size() > Ft8ToolConfig::Transmit::kMaxCqWords) m_tx.cqWords.removeFirst();
    fillCqField();
    emit sequencingChanged();
}

void Ft8QsoPanel::clearCqWord()
{
    m_cqField->setEditText(QString());
    applyCqField();
}

// Tx6 now, with Enable Tx: what the alternate F1 does. `controller` is the automation bridge's.
void Ft8QsoPanel::callCq(const std::shared_ptr<TxController>& controller)
{
    applyCqField();
    if (!m_callCq->isEnabled()) return;
    // Calling already: a second click must not restart the CQ on the air.
    if (m_port->isEnabled() && m_seq.ntx() == 6 && (!m_overActive || m_overMessage == m_seq.txMessage())) return;
    Ft8SeqUpdate u = m_seq.onEnableTx(true);
    u.enableTx = u.disableTx = false;
    startEnable(controller);
    applyUpdate(u);
    if (m_port->isEnabled()) selectNext(6, true);
}

void Ft8QsoPanel::onClockTick()
{
    m_decodeDriven = true;       // the clock only turns things off, but never arms either
    applyUpdate(m_seq.onTick());
    m_decodeDriven = false;
}

// ---- decodes ----------------------------------------------------------------------------------

void Ft8QsoPanel::onDecode(const Ft8SeqDecode& decode)
{
    if (m_foxHound == Ft8FoxHound::Fox) return;   // 7560
    m_decodeDriven = true;
    applyUpdate(m_seq.onDecode(decode));
    m_decodeDriven = false;
}

void Ft8QsoPanel::onDecodeDoubleClicked(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers,
                                        const std::shared_ptr<TxController>& controller)
{
    m_scopedController = controller;
    m_scopedNoArm = controller == nullptr;
    onDecodeDoubleClicked(decode, modifiers);
    m_scopedController.reset();
    m_scopedNoArm = false;
}

void Ft8QsoPanel::onDecodeDoubleClicked(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers)
{
    if (m_foxHound == Ft8FoxHound::Fox) return;   // a Fox works its queue
    Ft8SeqModifiers mod;
    mod.shift = modifiers.testFlag(Qt::ShiftModifier);
    mod.ctrl = modifiers.testFlag(Qt::ControlModifier);
    mod.alt = modifiers.testFlag(Qt::AltModifier);
    applyUpdate(m_seq.onDoubleClick(decode, mod));
}

// ---- offsets -----------------------------------------------------------------------------------

// ---- Fox --------------------------------------------------------------------------

void Ft8QsoPanel::applyFoxSettings()
{
    Ft8FoxSettings s = m_foxPage->settings();
    s.myCall = m_myCall;
    s.myGrid = m_myGrid;
    m_fox.setSettings(s);
    emit foxChanged();
}

void Ft8QsoPanel::collect(Ft8ToolConfig::Fox& fox) const { m_foxPage->collect(fox); }

void Ft8QsoPanel::onFoxDecode(const QString& message, int snr, int hz, qint64 slotStartMs)
{
    m_fox.onDecode(message, snr, hz, slotStartMs);
}

void Ft8QsoPanel::onFoxSlotDone(qint64 slotStartMs)
{
    m_fox.onSlotDone(slotStartMs);
    emit foxChanged();
}

void Ft8QsoPanel::enqueueHound(const QString& call, bool first)
{
    if (const QString why = m_fox.enqueue(call, first); !why.isEmpty()) emit status(why);
    emit foxChanged();
}

// The queues move on, and the QSOs whose RR73 is going out are logged: a Fox does that by itself (14852-14879,
// logqso.cpp:352), whatever the Logging page says.
void Ft8QsoPanel::foxOverStarted(const QString& message)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    for (const Ft8FoxDone& d : m_fox.commit(message)) {
        QString error;
        if (m_foxLog && !m_foxLog->add({now.toSecsSinceEpoch(), d.call, d.grid, d.sent, d.rcvd, m_power.band()}, &error)) emit status(error);
        Ft8QsoComplete q;
        q.dxCall = d.call;
        q.dxGrid = d.grid;
        q.rptSent = d.sent;
        q.rptRcvd = d.rcvd;
        q.on = q.off = now;
        q.txFreq = m_txOffset->value();
        emit logQsoRequested(q, true);
    }
    emit foxChanged();
}

void Ft8QsoPanel::setSerialNumber(int n) { m_serial->setValue(n); }

void Ft8QsoPanel::collect(Ft8ToolConfig::Transmit& t) const
{
    t.autoSeq = m_autoSeq->isChecked();
    t.respondCq = m_respond->currentIndex();
    t.sendRR73 = m_tx.sendRR73;
    t.skipTx1 = m_tx.skipTx1;
    t.cqWords = m_tx.cqWords;
    if (m_foxHound == Ft8FoxHound::None) {   // theirs are the mode's, not the operator's choice (1520)
        t.holdTxFreq = m_hold->isChecked();
        t.txFirst = m_txFirst->isChecked();
        t.txOffsetHz = m_txOffset->value();
    }
    t.serialNumber = m_serial->value();
    t.outAttenuation = m_power.value();
    t.pwrBandTxTable = m_power.txTable();
    t.pwrBandTuneTable = m_power.tuneTable();
}

int Ft8QsoPanel::txOffset() const { return m_txOffset->value(); }
int Ft8QsoPanel::rxOffset() const { return m_rxOffset->value(); }
bool Ft8QsoPanel::txFirst() const { return m_txFirst->isChecked(); }
QString Ft8QsoPanel::nextMessage() const
{
    return m_foxHound == Ft8FoxHound::Fox ? m_fox.next() : m_seq.txMessage();
}

void Ft8QsoPanel::setTxOffset(int hz)
{
    m_txOffset->setValue(hz);
}

// A click on the waterfall (setFreq4, mainwindow.cpp:12405): not applied while the box is disabled.
bool Ft8QsoPanel::txOffsetEditable() const { return m_txOffset->isEnabled(); }

void Ft8QsoPanel::setRxOffset(int hz)
{
    m_rxOffset->setValue(hz);
}

void Ft8QsoPanel::bumpOffsets(int rxDelta, int txDelta)
{
    if (rxDelta != 0) {
        setRxOffset(m_rxOffset->value() + rxDelta);
    }
    if (txDelta != 0) {
        setTxOffset(m_txOffset->value() + txDelta);
    }
}

// ---- UDP requests and the keyboard ----------------------------------------------------------------------

// replyToCQ after the decode was found (mainwindow.cpp:13317-13333): processMessage as a double-click
// would (the sequencer applies the CQ / 73 / Hold Tx Freq test of :13320), then tx_watchdog(false). Enable
// Tx follows the very path of a click (startEnable: My Call, a slice, the engine's own checks).
void Ft8QsoPanel::onUdpReply(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers)
{
    if (m_foxHound == Ft8FoxHound::Fox) return;
    Ft8SeqModifiers mod;
    mod.shift = modifiers.testFlag(Qt::ShiftModifier);
    mod.ctrl = modifiers.testFlag(Qt::ControlModifier);
    mod.alt = modifiers.testFlag(Qt::AltModifier);
    applyUpdate(m_seq.onUdpReply(decode, mod));
    if (m_port) {
        m_port->noteOperatorAction();
    }
}

// halt_tx (mainwindow.cpp:682-690). WSJT-X clicks the buttons, which does nothing when they are disabled;
// stopping is always allowed here, so the button state is not consulted.
void Ft8QsoPanel::onUdpHaltTx(bool autoOnly)
{
    if (autoOnly) {
        if (m_enable->isChecked()) {
            setEnabledTx(false, nullptr);
        }
    } else {
        doHalt();
    }
}

// free_text (mainwindow.cpp:692-710): a non-empty text becomes Tx5; `send` presses Tx5's Now button (the
// click, so a disabled button stays disabled); an empty text without send clears Tx5.
void Ft8QsoPanel::onUdpFreeText(const QString& text, bool send)
{
    if (m_port) {
        m_port->noteOperatorAction();    // tx_watchdog(false)
    }
    auto setTx5 = [this](const QString& t) {
        SyncGuard guard(m_syncing);
        m_tx5->setEditText(t.toUpper());
        m_seq.setTxText(5, t.toUpper());
    };
    if (!text.isEmpty()) {
        setTx5(text);
    }
    if (send) {
        m_now[4]->click();
    } else if (text.isEmpty()) {
        setTx5(text);
    }
    refreshState();
}

// remote_configure's DX Call, DX Grid and Generate Std Msgs (mainwindow.cpp:15427-15441): the box is set
// as typing would, call first (a new call clears the grid), then the grid, then the button.
void Ft8QsoPanel::onUdpConfigure(const QString& dxCall, const QString& dxGrid, bool generateMessages)
{
    if (!dxCall.isEmpty()) {
        m_dxCall->setText(dxCall);
        onDxCallEdited(m_dxCall->text());
        updateLookup(true);
    }
    if (!dxGrid.isEmpty()) {
        m_dxGrid->setText(dxGrid);
        onDxGridEdited(m_dxGrid->text());
    }
    if (generateMessages && m_genStd->isEnabled()) {
        m_genStd->click();
    }
    // (A new DX Call, from the network or typed, clears a Reply arm; nothing here arms one.)
    if (m_port) {
        m_port->noteOperatorAction();    // tx_watchdog(false)
    }
}

bool Ft8QsoPanel::handleKey(QKeyEvent* e)
{
    const Ft8KeyCommand c = ft8KeyCommand(e->key(), e->modifiers(), m_tx.alternateBindings);
    switch (c.key) {
    case Ft8Key::None:
        return false;
    case Ft8Key::HaltTx:
        doHalt();
        return true;
    case Ft8Key::AbortQso: {
        // Esc: stopTx first, then abortQSO (mainwindow.cpp:3994-3996).
        doHalt();
        applyUpdate(m_seq.onAbortQso());
        return true;
    }
    case Ft8Key::LogQso:
        onLogQsoClicked();
        return true;
    case Ft8Key::ClearDx:
        applyUpdate(m_seq.onClearDx());
        m_dxCall->setFocus();
        return true;
    case Ft8Key::GenStdMsgs:
        onGenerate();
        return true;
    case Ft8Key::TxNow:
        if (c.enableTx && txUsable()) {
            Ft8SeqUpdate u = m_seq.onEnableTx(true);
            u.enableTx = u.disableTx = false;
            startEnable();
            applyUpdate(u);
        }
        selectNext(c.n, true);
        return true;
    case Ft8Key::TxNext:
        selectNext(c.n, false);
        return true;
    case Ft8Key::ToggleCall1st:
        // Alt+C and the alternate F6 step the respond box: None, First, Max Dist, None (mainwindow.cpp:3886-3888).
        if (m_autoSeq->isChecked()) {
            m_respond->setCurrentIndex(ft8RespondNextByKey(m_respond->currentIndex()));
        }
        return true;
    case Ft8Key::BestSp:
        // Alt+B, WSJT-X's Best S+P: chooses New Ones and presses Pounce, or releases it.
        if (m_respond->isEnabled()) {
            const bool chosen = m_respond->currentIndex() == int(Ft8Respond::NewOnes);
            m_respond->setCurrentIndex(int(Ft8Respond::NewOnes));
            if (m_pounce->isEnabled() && (chosen || !m_pounce->isChecked())) m_pounce->click();
        }
        return true;
    case Ft8Key::ToggleEnableTx:
        if (m_enable->isEnabled()) {
            m_enable->click();
        }
        return true;
    case Ft8Key::ToggleTune:
        if (m_tune->isEnabled()) {
            m_tune->click();
        }
        return true;
    case Ft8Key::TxEven:
        m_txFirst->setChecked(true);
        return true;
    case Ft8Key::TxOdd:
        m_txFirst->setChecked(false);
        return true;
    case Ft8Key::Rr73:
    case Ft8Key::Rrr: {
        // Alt+R makes Tx4 RR73, Ctrl+R makes it RRR (not in FT4): toggle only when it is not so yet.
        const bool wantRr73 = c.key == Ft8Key::Rr73;
        if (m_seq.settings().sendRR73 != wantRr73) {
            onRr73DoubleClick();
        }
        return true;
    }
    case Ft8Key::OpenSettings:
        emit settingsRequested();
        return true;
    case Ft8Key::RxShift:
        bumpOffsets(c.n, 0);
        return true;
    case Ft8Key::RxTxShift:
        bumpOffsets(c.n, c.n);
        return true;
    case Ft8Key::TxShift:
        bumpOffsets(0, c.n * ft8TxShiftHz(m_mode == Ft8Mode::Ft4));
        return true;
    }
    return false;
}

} // namespace AetherSDR

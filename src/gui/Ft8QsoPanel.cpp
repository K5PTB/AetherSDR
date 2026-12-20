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
#include <QCheckBox>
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
#include <QStyleOptionButton>
#include <QToolTip>
#include <QCursor>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableWidget>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>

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

// A check box whose size hint holds its whole label. Under the window's sheet (the canon look paints its own
// indicator) QCheckBox's hint is short of it, and a row sized to the hint clipped the label ("Hold Tx Fre"). The hint
// is where the style starts the label, past the indicator and the spacing, plus the label, worked out when asked.
class FitCheckBox : public QCheckBox {
public:
    FitCheckBox(const QString& text, QWidget* parent) : QCheckBox(text, parent)
    {
        // The Mac style lays a check box out by its visual rect, smaller than the widget: boxes overlapped.
        setAttribute(Qt::WA_LayoutUsesWidgetRect);
    }
    QSize sizeHint() const override
    {
        QSize s = QCheckBox::sizeHint();
        QStyleOptionButton opt;
        initStyleOption(&opt);
        opt.rect = QRect(0, 0, 1000, s.height());
        const int start = style()->subElementRect(QStyle::SE_CheckBoxContents, &opt, this).left();
        s.setWidth(std::max(s.width(), start + fontMetrics().horizontalAdvance(text()) + 4));
        return s;
    }
    QSize minimumSizeHint() const override { return sizeHint(); }

protected:
    // The hint depends on the style and font, which the window's sheet sets after the layout first asked: ask again.
    void changeEvent(QEvent* event) override
    {
        QCheckBox::changeEvent(event);
        if (event->type() == QEvent::StyleChange || event->type() == QEvent::FontChange || event->type() == QEvent::Polish)
            updateGeometry();
    }
};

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
    // card on the right (layout v2, 2026-12-10). The left panel is a grid of short rows.
    auto* root = new QHBoxLayout(this);
    root->setContentsMargins(8, 8, 8, 8);
    root->setSpacing(6);
    auto* left = new QWidget(this);
    left->setObjectName(QStringLiteral("ft8QsoLeft"));
    auto* lg = new QGridLayout(left);
    m_leftGrid = lg;
    lg->setContentsMargins(0, 0, 0, 0);
    lg->setHorizontalSpacing(4);
    lg->setVerticalSpacing(3);
    // Every control is as wide as its own text, longest item or longest expected entry needs (Paul, 2026-12-11).
    // Each row packs its controls to the left (a shared column grid made every column as wide as its widest
    // control, and the panel wider than before); the space the window gives beyond that is at the right.
    lg->setColumnStretch(0, 1);

    // Row 0 is the window's station controls (band, mode, File, Settings: setStationControls). Rows 1-3: the
    // station worked, the report, the offsets.
    m_dxCall = new QLineEdit(this);
    m_dxCall->setObjectName(QStringLiteral("ft8DxCall"));
    m_dxCall->setMaxLength(20);
    // WSJT-X's "DX Call" button (DX_Call_Button): Wait & Call. A right-click clears the DX Call box.
    m_waitCall = plainButton(tr("DX Call"), "ft8WaitCall", this);
    m_waitCall->setCheckable(true);
    m_waitCall->setProperty("compact", true);
    m_waitCall->setToolTip(tr("Wait & Call: with a DX Call and Auto Seq, call that station when it sends CQ or signs "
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
    // WSJT-X's sbSerialNumber (mainwindow.ui:2033): "Tx# ", 1 to 4095, shown for EU VHF and for FT Roundup with
    // a "DX" or "#" exchange (mainwindow.cpp:10793-10799). It counts up after each logged QSO of an activity.
    m_serial = new QSpinBox(this);
    m_serial->setObjectName(QStringLiteral("ft8Serial"));
    m_serial->setRange(1, 4095);
    m_serial->setPrefix(tr("Tx# "));
    m_serial->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    m_serial->setToolTip(tr("The serial number you send: EU VHF, and FT Roundup when your exchange is DX or #. "
                            "It goes up by one after each logged QSO. Tx2 and Tx3 take it the next time they are made."));
    m_serial->setProperty("compact", true);
    m_serial->setVisible(false);
    m_genStd = plainButton(tr("Generate Std Msgs"), "ft8GenStd", this);
    m_genStd->setToolTip(tr("Make Tx1 to Tx6 from the DX Call, DX Grid and report (Alt+G)"));
    m_logQso = plainButton(tr("Log QSO"), "ft8LogQso", this);
    m_logQso->setToolTip(tr("Log this QSO (Alt+Q): opens the Log QSO dialog."));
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
    m_rxOffset->setToolTip(tr("Rx audio offset: the RX Frequency pane's center. A plain click on the waterfall sets it."));
    // The DX Grid box has no place on screen (Paul, 2026-12-11: the QRZ card shows the grid). It is kept, hidden: a
    // decode fills it, and the card, the log and the sequencer read it.
    m_dxGrid->hide();
    // Rows 3-5: transmit controls and the sequencing boxes. (Pwr, the watchdog and the state live in the
    // window's bottom strip.)
    m_enable = plainButton(tr("Enable TX"), "ft8EnableTx", this);
    m_enable->setCheckable(true);
    m_enable->setToolTip(tr("Arm transmit: the next Tx message goes out in your Tx slot (Alt+N). Red while armed. "
                            "It turns itself off after 73, on Halt, and when the Tx watchdog runs out."));
    m_halt = plainButton(tr("Halt TX"), "ft8HaltTx", this);
    m_halt->setToolTip(tr("Stop transmitting now and turn Enable Tx off (Alt+H, Esc)"));
    m_tune = plainButton(tr("Tune"), "ft8Tune", this);
    m_tune->setCheckable(true);
    m_tune->setToolTip(tr("A steady carrier at the Tx offset, for the tuner (Alt+T). It stops by itself "
                          "when the Tune watchdog runs out."));
    m_autoSeq = new FitCheckBox(tr("Auto Seq"), this);
    m_autoSeq->setObjectName(QStringLiteral("ft8AutoSeq"));
    m_autoSeq->setToolTip(tr("Pick the next message from what the other station sends"));
    m_respond = new QComboBox(this);
    m_respond->setObjectName(QStringLiteral("ft8Respond"));
    for (int i = 0; i < kFt8RespondCount; ++i) {
        m_respond->addItem(ft8RespondText(ft8RespondFromIndex(i)));
    }
    m_respond->setToolTip(tr("What to do with CQs and callers, with Auto Seq (Alt+C steps it). While you call CQ: "
                             "First answers the first caller, Max Dist the farthest, Max dB the strongest, Min dB "
                             "the weakest. With Pounce on, the same picks choose among the CQs you hear."));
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
    m_bestSp = plainButton(tr("Best S+P"), "ft8BestSp", this);
    m_bestSp->setCheckable(true);
    m_bestSp->setToolTip(tr("FT4: answer the first CQ that is a new call on this band, then a new DXCC (Alt+B). "
                            "Armed for 2 minutes, or until you transmit."));
    m_bestSp->setVisible(false);
    m_hold = new FitCheckBox(tr("Hold TX Freq"), this);
    m_hold->setObjectName(QStringLiteral("ft8HoldTx"));
    m_hold->setToolTip(tr("Keep the Tx offset when a station is picked"));
    m_txFirst = new FitCheckBox(tr("TX even/1st"), this);
    m_txFirst->setObjectName(QStringLiteral("ft8TxFirst"));
    m_txFirst->setToolTip(tr("Transmit in the first half of the minute (FT8: seconds 0 and 30; FT4: the even 7.5 s slots). "
                             "Ctrl+E on, Shift+E off."));
    // A Hound's "Rx All Freqs" (cbRxAll, mainwindow.ui:1503), a Fox's "Show Already Worked": the same box.
    m_rxAll = new FitCheckBox(tr("Rx All Freqs"), this);
    m_rxAll->setObjectName(QStringLiteral("ft8RxAll"));
    m_rxAll->setToolTip(tr("Decode other Hounds calling above 1000 Hz audio offset"));
    m_rxAll->setVisible(false);
    m_watchdog = new QLabel(this);
    m_watchdog->setObjectName(QStringLiteral("ft8TxWatchdog"));
    m_watchdog->setToolTip(tr("Minutes until the Tx watchdog turns Enable Tx off. Any key or click in this window resets it."));
    for (QWidget* w : std::initializer_list<QWidget*>{m_waitCall, m_genStd, m_logQso, m_enable, m_reply, m_pounce, m_halt,
                                                       m_tune, m_bestSp}) {
        w->setProperty("compact", true);
    }
    // One height for every control of the left grid: the window's sheet trims their padding, and a combo or
    // spin box keeps a tall hint under it, so those are capped (the Tx5 combo is capped the same way, at +10).
    for (QWidget* w : std::initializer_list<QWidget*>{m_dxCall, m_dxGrid, m_report, m_serial, m_txOffset, m_rxOffset,
                                                       m_respond}) {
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
    // Paul's order (layout v5, 2026-12-20), in a column whose rows all end at one right edge: the four buttons used
    // most, larger, two to a row; Reply, Pounce and Best S+P (FT4), compact, as they are used less; the station to
    // work and how to answer; Rx All Freqs / Tx# when the activity shows them; and the band and mode at the foot
    // (row 6, setStationControls). Auto Seq and the TX/RX group are at the column's right, level with Generate Std
    // Msgs and Tx1..Tx5.
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) {
        b->setProperty("big", true);
        b->setAttribute(Qt::WA_LayoutUsesWidgetRect);   // fixed: their width at the window's smallest (refitToFonts)
    }
    addLeftRow(0, {m_enable, m_halt});
    addLeftRow(1, {m_tune, m_logQso});
    addLeftRow(2, {m_reply, m_pounce, m_bestSp});
    addLeftRow(3, {m_waitCall, m_dxCall, m_respond});
    addLeftRow(4, {m_rxAll, m_serial});
    lg->setRowStretch(5, 1);
    // The group at the right of the panel (Paul, 2026-12-11), top to bottom as WSJT-X's main window has them; each
    // on the line of a Tx row (Paul, 2026-12-20). alignToTxRows sets its top margin and the heights.
    m_groupBox = new QVBoxLayout;
    m_groupBox->setContentsMargins(0, 0, 0, 0);
    m_groupBox->setSpacing(0);   // the gaps are spacers, each sized from the Tx column (alignToTxRows)
    // TX, RX and Report sit on the Tx4..Tx6 lines, so Report ends where the band and mode do (Paul, 2026-12-20); the
    // Tx3 line beside them is left empty.
    m_groupGap = new QWidget(left);
    m_groupGap->setObjectName(QStringLiteral("ft8GroupGap"));
    m_groupGap->setAttribute(Qt::WA_TransparentForMouseEvents);
    for (QWidget* w : std::initializer_list<QWidget*>{m_autoSeq, m_txFirst, m_hold, m_groupGap, m_txOffset, m_rxOffset,
                                                       m_report}) {
        if (w != m_autoSeq) {
            auto* gap = new QSpacerItem(0, kTxRowSpacing, QSizePolicy::Minimum, QSizePolicy::Fixed);
            m_groupSpacers.append(gap);
            m_groupBox->addSpacerItem(gap);
        }
        m_groupBox->addWidget(w, 0, Qt::AlignLeft);
    }
    m_groupBox->addStretch(1);
    lg->addLayout(m_groupBox, 0, 1, 7, 1, Qt::AlignTop);
    for (QWidget* w : std::initializer_list<QWidget*>{m_waitCall, m_dxCall, m_dxGrid, m_report,
                                                       m_txOffset, m_rxOffset, m_reply, m_pounce,
                                                       m_autoSeq, m_respond, m_hold, m_txFirst, m_bestSp, m_rxAll,
                                                       m_serial}) {
        fitToContent(w);
    }
    root->addWidget(left, 1, Qt::AlignTop);   // its foot (the band and mode) level with Tx6's (alignToTxRows)
    left->installEventFilter(this);

    // Tx1..Tx6 in one compact column. A row is the Next radio, the text and a small Now button. The text boxes
    // are sized for a standard message (22 characters, kTxBoxChars) and do not stretch: a free text is 13
    // characters; a rare compound-call message such as "<PJ4/VK2ABC> ZL1XYZ RR73" (24) or a contest exchange (up
    // to 38) scrolls in the box, with the whole text in its tooltip.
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
        // reaches 38 characters, and a limit would cut it (E2E T1 standard-message comparison, 2026-12-11).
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
    // Generate Std Msgs above Tx1, as in WSJT-X, left-aligned with the text boxes. It goes with the column: in Fox
    // mode the Fox page replaces both, as WSJT-X's Fox tab replaces the tab that holds the button.
    fitToContent(m_genStd);
    grid->addWidget(m_genStd, 0, 1, 1, 2, Qt::AlignLeft);
    grid->setRowStretch(7, 1);
    // In Fox mode the Fox page takes the place of Tx1..Tx6, as WSJT-X's Fox tab does.
    m_middleStack = new QStackedWidget(this);
    m_middleStack->setObjectName(QStringLiteral("ft8QsoMiddle"));
    m_middleStack->addWidget(middle);
    m_foxPage = new Ft8FoxPage(this);
    // The page never makes the panel taller or wider than the Tx column does (the tables scroll).
    m_foxPage->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Ignored);
    m_middleStack->addWidget(m_foxPage);
    root->addWidget(m_middleStack, 0);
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
    connect(m_serial, &QSpinBox::valueChanged, this, [this](int v) {
        m_gen.setSerial(v);
        if (m_syncing == 0) emit sequencingChanged();
    });
    connect(m_genStd, &QPushButton::clicked, this, &Ft8QsoPanel::onGenerate);
    connect(m_logQso, &QPushButton::clicked, this, [this] { onLogQsoClicked(); });
    connect(m_enable, &QPushButton::clicked, this, &Ft8QsoPanel::onEnableClicked);
    connect(m_halt, &QPushButton::clicked, this, [this] { doHalt(); });
    connect(m_tune, &QPushButton::clicked, this, &Ft8QsoPanel::onTuneClicked);
    for (QCheckBox* c : {m_autoSeq, m_hold, m_txFirst}) {
        connect(c, &QCheckBox::toggled, this, [this] { onSequencingToggled(); });
    }
    connect(m_respond, &QComboBox::currentIndexChanged, this, [this] { onRespondChanged(); });
    connect(m_rxAll, &QCheckBox::toggled, this, [this](bool on) {
        if (m_syncing == 0) emit rxAllChanged(on);
    });
    connect(m_pounce, &QPushButton::clicked, this, &Ft8QsoPanel::onPounceClicked);
    connect(m_waitCall, &QPushButton::clicked, this, &Ft8QsoPanel::onWaitCallClicked);
    connect(m_reply, &QPushButton::clicked, this, &Ft8QsoPanel::onReplyClicked);
    connect(m_bestSp, &QPushButton::clicked, this, &Ft8QsoPanel::onBestSpClicked);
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

    // The Fox page: its options are the window's persisted state, its lists tell what the operator did to the queues.
    connect(m_foxPage, &Ft8FoxPage::optionsChanged, this, [this] {
        m_foxPage->collect(m_fox);
        applyFoxSettings();
        emit foxChanged();
        emit sequencingChanged();
    });
    connect(m_foxPage, &Ft8FoxPage::resetRequested, this, [this] { foxReset(); });
    connect(m_foxPage, &Ft8FoxPage::queueActivated, this, [this](const QString& call, bool top) {
        if (top) m_foxSeq.moveToTop(call);
        else m_foxSeq.removeFromQueue(call);
        refreshFoxPage();
        emit foxChanged();
    });
    connect(m_foxPage, &Ft8FoxPage::inProgressActivated, this, [this](const QString& call) {
        m_foxSeq.timeOut(call);
        refreshFoxPage();
    });
    m_foxSeq.setClock([this] { return QDateTime::fromMSecsSinceEpoch(foxNowMs(), QTimeZone::utc()); });
    // What an armed Fox sends is chosen in these lists: for the automation bridge they are keying controls.
    gateDecodeTable(
        m_foxPage->queueTable(), [] { return true; },
        [this](QTableWidget* table, int row, const std::shared_ptr<TxController>&) {
            if (const QTableWidgetItem* item = table->item(row, 0)) {
                m_foxSeq.removeFromQueue(item->text());
                refreshFoxPage();
                emit foxChanged();
            }
        });
    gateDecodeTable(
        m_foxPage->inProgressTable(), [] { return true; },
        [this](QTableWidget* table, int row, const std::shared_ptr<TxController>&) {
            if (const QTableWidgetItem* item = table->item(row, 0)) {
                m_foxSeq.timeOut(item->text());
                refreshFoxPage();
            }
        });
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
// select the message an armed session sends, so they are marked as well. Log QSO and Generate Std Msgs
// never key and are not marked.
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
    // Pounce, Wait & Call and Best S+P are the receive controls that start an automatic response (the CQ they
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
    registerReceiveControlAction(m_bestSp,
        [this](const std::shared_ptr<TxController>& controller, const QString& action,
               const QString& value) -> TxKeyingAction::Prepared {
            if (!isToggleAction(action)) {
                return {};
            }
            const bool on = wantsOn(m_bestSp->isChecked(), action, value);
            return [this, controller, on] { setBestSp(on, controller, true); };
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

void Ft8QsoPanel::setConfig(const Ft8PocConfig& cfg, const QString& myCall, const QString& myGrid)
{
    SyncGuard guard(m_syncing);
    m_tx = cfg.transmit;
    m_log = cfg.logging;
    m_mode = Ft8ModeInfo::fromName(cfg.decoder.mode);
    m_myCall = myCall.trimmed().toUpper();
    m_hasStation = !m_myCall.isEmpty();
    m_myGrid = myGrid.trimmed().toUpper();
    m_miles = cfg.display.miles;
    refreshCard();
    m_gen.setStation(m_myCall, myGrid);
    // The activity (item 14): the messages, the sequencer, the serial box and whether Tx1 is left out.
    m_contest = cfg.contest;
    m_fox = cfg.fox;
    // Fox and Hound are FT8 only (mainwindow.cpp:3674-3678): in FT4 the activity is none.
    const Ft8SpecOp op = Ft8Contest::forMode(Ft8Contest::activity(m_contest), m_mode == Ft8Mode::Ft4);
    const bool opChanged = op != m_specOp;
    m_specOp = op;
    m_gen.setContest(m_contest);
    m_gen.setActivity(op);
    m_serial->setValue(cfg.transmit.serialNumber);
    m_gen.setSerial(m_serial->value());
    m_serial->setVisible(Ft8Contest::usesSerial(op, m_contest.rttyExchange.trimmed().toUpper()));
    m_bestSp->setVisible(m_mode == Ft8Mode::Ft4);      // the button is FT4's (mainwindow.cpp:1319)
    fitWaitRow();                                       // the row's buttons share its width

    // A Fox transmits at 900 Hz or below (7811-7819: above it, it moves to 500 Hz), and starts at 500 Hz (11041).
    m_txOffset->setRange(cfg.waterfall.startHz,
                         op == Ft8SpecOp::Fox ? std::min(cfg.waterfall.endHz, 900) : cfg.waterfall.endHz);
    m_rxOffset->setRange(cfg.waterfall.startHz, cfg.waterfall.endHz);
    m_txOffset->setValue(op == Ft8SpecOp::Fox && (opChanged || m_txOffset->value() > 900) ? 500 : m_tx.txOffsetHz);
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
    // set_mode (mainwindow.cpp:11020-11047, 11064-11070): Fox transmits first and Hound never does, both hold the
    // Tx frequency, and Auto Seq is not theirs to change (applyUsable()).
    if (Ft8Contest::isFoxHound(op)) {
        m_hold->setChecked(true);
        m_txFirst->setChecked(op == Ft8SpecOp::Fox);
    }
    m_rxAll->setChecked(m_fox.rxAll);
    m_rxAll->setText(op == Ft8SpecOp::Fox ? tr("Show Already Worked") : tr("Rx All Freqs"));
    m_rxAll->setToolTip(op == Ft8SpecOp::Fox ? tr("Also list Hounds that were already worked on this band")
                                             : tr("Decode other Hounds calling above 1000 Hz audio offset"));
    // A Fox's "Show Already Worked" guards a line that can never be reached (14629); it is not offered.
    m_rxAll->setVisible(op == Ft8SpecOp::Hound);
    m_middleStack->setCurrentIndex(op == Ft8SpecOp::Fox ? 1 : 0);
    m_foxPage->setFox(m_fox);
    applyFoxSettings();
    if (opChanged && op != Ft8SpecOp::Fox) m_foxSeq.abandon();

    // Tx5's list is the Tx Macros page; the text in the box stays.
    const QString tx5 = m_tx5->lineEdit()->text();
    m_tx5->clear();
    m_tx5->addItems(m_tx.macros);
    m_tx5->setEditText(tx5);

    applySeqSettings();
    m_gen.setTx1Enabled(m_gen.tx1Enabled() || !m_gen.elideTx1Allowed());
    // set_mode (mainwindow.cpp:3663-3668, 8238-8253): a new activity puts Tx1 back, then every activity but EU
    // VHF leaves it out (they start with Tx2) and EU VHF needs it.
    if (opChanged) m_gen.setTx1Enabled(true);
    if (Ft8Contest::startsWithTx2(op)) m_gen.setTx1Enabled(false);
    else if (op == Ft8SpecOp::EuVhf) m_gen.setTx1Enabled(true);
    // Tx1..Tx6 made again for this call and grid (Tx5 is kept unless the DX call changed).
    m_seq.regenerate();
    refreshTxBoxes();
    if (!m_gen.tx1Enabled() && m_seq.ntx() == 1) selectNext(2, false);
    applyUsable();
}

// The Fox's settings: the options of the Fox page, the station and the band.
void Ft8QsoPanel::applyFoxSettings()
{
    Ft8FoxSettings s;
    s.myCall = m_myCall;
    s.myGrid = m_myGrid;
    s.nSlots = m_foxPage->nSlots();
    s.nList = m_fox.nList;
    s.houndSort = m_fox.houndSort;
    s.workDupes = m_fox.workDupes;
    s.moreCQs = m_foxPage->moreCQs();
    s.sendFreeText = m_foxPage->sendFreeText();
    s.freeText = m_foxPage->freeText();
    s.cq = m_foxPage->cq();
    s.band = m_band;
    m_foxSeq.setSettings(s);
    m_foxSeq.setLog(&m_foxLog);
    m_foxSeq.setSimulated([this](const QString& call) { return m_isSimulated && m_isSimulated(call); });
    refreshFoxPage();
}

void Ft8QsoPanel::applySeqSettings()
{
    Ft8SeqSettings s;
    s.myCall = m_myCall;
    s.ft4 = m_mode == Ft8Mode::Ft4;
    s.autoSeq = m_autoSeq->isChecked();
    // The respond box is hidden in Fox and Hound mode (the widget masks of set_mode); its pick is not used.
    s.respond = Ft8Contest::isFoxHound(m_specOp) ? Ft8Respond::None : ft8RespondFromIndex(m_respond->currentIndex());
    s.waitFeatures = m_tx.waitFeatures;
    s.replyWaitMinutes = m_tx.watchdogMinutes > 0 ? m_tx.watchdogMinutes : 6;
    s.myGrid = m_myGrid;
    s.forceCall1st = m_tx.forceCall1st;
    s.holdTxFreq = m_hold->isChecked();
    s.disableTxOn73 = m_tx.disableTxAfter73;
    s.quickCall = m_tx.quickCall;
    s.sendRR73 = m_tx.sendRR73 || s.ft4;
    s.clearDxGrid = m_tx.clearDxGrid;
    s.specOp = m_specOp;
    s.zz00 = m_log.zz00;
    m_seq.setSettings(s);
    refreshReplyButton(m_seq.state());   // a change of mode, My Call, activity or Wait features clears a Reply arm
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
    const bool hound = m_specOp == Ft8SpecOp::Hound;
    for (int i = 0; i < 6; ++i) {
        // A Hound sends Tx1 and Tx3 only (11073-11080: txb2/4/5/6 and their radio buttons are disabled)
        const bool houndOff = hound && i != 0 && i != 2;
        m_now[i]->setEnabled(usable && !houndOff);
        m_next[i]->setEnabled(!houndOff);
    }
    m_autoSeq->setEnabled(!Ft8Contest::isFoxHound(m_specOp));          // 11037, 11067
    m_txFirst->setEnabled(!Ft8Contest::isFoxHound(m_specOp));          // 11036, 11066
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
    m_hold->setEnabled(offsetFree);
    // The respond box is WSJT-X's, shown with Auto Seq (on_cbAutoSeq_toggled, mainwindow.cpp:14092).
    m_respond->setEnabled(m_autoSeq->isChecked() && !Ft8Contest::isFoxHound(m_specOp));
    const bool pounceable = usable && m_autoSeq->isChecked() && m_tx.waitFeatures && !Ft8Contest::isFoxHound(m_specOp)
        && ft8RespondFromIndex(m_respond->currentIndex()) != Ft8Respond::None;
    // A pounce that is on can always be turned off.
    m_pounce->setEnabled(pounceable || m_pounce->isChecked());
    m_pounce->setToolTip(pounceable ? tr("Wait & Pounce: answer a CQ chosen by the respond box. Turns Enable Tx on "
                                        "when it picks one. WSJT-X's right-click on Enable Tx does the same.")
                                    : usable ? tr("Needs Auto Seq, Enable Wait features and a respond pick other than "
                                                  "CQ: None")
                                             : why);
    m_waitCall->setEnabled(usable || m_waitCall->isChecked());
    m_bestSp->setEnabled((usable && m_mode == Ft8Mode::Ft4) || m_bestSp->isChecked());
    // No transmit (a disconnect, no slice, no My Call, a replay): the Reply arm goes (RFC #8044 condition 2).
    if (!usable && m_seq.replyArmed()) {
        applyUpdate(m_seq.onReplyButton(false));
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

void Ft8QsoPanel::dropReplyArm()
{
    if (m_seq.replyArmed()) applyUpdate(m_seq.onReplyButton(false));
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
    // The Hound's own watchdog (8321-8336), in the same label: "HWD:2m" and "HWD:1m" while Tx1 is on the air,
    // "HWD:0m" once it has turned Enable Tx off.
    const int houndLeft = m_seq.houndWatchdogMinutes();
    if (houndLeft > 0) {
        m_watchdog->setText(tr(" HWD:%1m ").arg(houndLeft));
        m_watchdog->setVisible(true);
        m_watchdog->setProperty("warn", houndLeft <= 1);
    } else if (m_houndExpired && !(m_port && m_port->isEnabled())) {
        m_watchdog->setText(tr(" HWD:0m "));
        m_watchdog->setVisible(true);
        m_watchdog->setProperty("warn", true);
    } else {
        m_watchdog->setText(wd ? tr(" WD:%1m ").arg(left) : QString());
        m_watchdog->setVisible(wd);
        m_watchdog->setProperty("warn", wd && left <= 1);
    }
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
    if (on) m_houndExpired = false;
    if (!on && m_foxSeq.frozen() && !m_overActive) m_foxSeq.abandon();
    m_seq.setTxEnabled(on);
    setEnableChecked(on);
    refreshState();
}

void Ft8QsoPanel::onTuningChanged(bool on)
{
    m_seq.setTuning(on);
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
    m_seq.setTransmitting(true);
    if (foxMode()) {                    // a Fox's over is not a QSO's: its queues move, nothing else does
        foxCommit();
        refreshState();
        return;
    }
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
    if (m_foxSeq.frozen()) m_foxSeq.abandon();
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
        m_respond->setEnabled(m_autoSeq->isChecked());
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
        emit qsoComplete(*u.qsoComplete);
        // The log timer starts only when Prompt or Auto log is on (mainwindow.cpp:8113), and then the
        // dialog shows unless AutoLog is on and ContestingOnly is off (logqso.cpp:353).
        switch (Ft8Log::decide(m_log, m_specOp)) {
        case Ft8Log::Action::None:
            break;
        case Ft8Log::Action::Prompt:
            m_seq.onLogQsoOpened();
            emit logQsoRequested(*u.qsoComplete, false);
            break;
        case Ft8Log::Action::Auto:
            m_seq.onLogQsoOpened();
            emit logQsoRequested(*u.qsoComplete, true);
            break;
        }
    }
    if (!u.activityHint.isEmpty()) emit status(u.activityHint);
    if (u.houndWatchdog) {
        m_houndExpired = true;
        emit status(tr("Hound watchdog: Enable Tx was turned off after 5 minutes. Click Enable Tx to keep calling."));
    }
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
    if (m_specOp == Ft8SpecOp::Hound && n != 1 && n != 3) {      // a Hound sends Tx1 and Tx3 only
        refreshState();
        return;
    }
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
    if (m_foxSeq.frozen()) m_foxSeq.abandon();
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

// ---- the Pwr slider and its memory by band (item 12g) -------------------------------------------------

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
    if (foxMode() && !m_band.isEmpty()) foxReset();     // band_changed (12120): "don't preserve the Fox queues"
    m_band = band;
    applyFoxSettings();
    const int before = m_power.value();
    m_power.bandChanged(band);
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
    // As large as the four big buttons (Paul, 2026-12-11), after a gap: they set what everything else is on.
    for (QWidget* w : {band, mode}) {
        w->setProperty("compact", true);
        w->setProperty("big", true);
        if (auto* c = qobject_cast<QComboBox*>(w)) c->setSizeAdjustPolicy(QComboBox::AdjustToContents);
        fitToContent(w);
        m_bigCombos.append(w);
    }
    addLeftRow(6, {band, mode});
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

// The widths that come from the font the window's sheet sets: DX Call and DX Grid, for their longest entry (the check
// boxes work theirs out when asked: FitCheckBox).
void Ft8QsoPanel::refitToFonts()
{
    if (m_refitting) return;
    m_refitting = true;
    const QFontMetrics fm(m_dxCall->font());
    // Ten characters: a rare longer compound call scrolls in the box (Paul, 2026-12-11).
    m_dxCall->setFixedWidth(fm.horizontalAdvance(QStringLiteral("VK9/WW9WWW")) + 18);
    m_dxGrid->setFixedWidth(fm.horizontalAdvance(QStringLiteral("WW00WW00")) + 18);
    // TX, RX and Report are one width: the widest of the three (TX 3100 Hz), with this font and sheet.
    int w = 0;
    for (QSpinBox* box : {m_txOffset, m_rxOffset, m_report}) {
        box->ensurePolished();
        w = std::max(w, box->sizeHint().width());
    }
    for (QSpinBox* box : {m_txOffset, m_rxOffset, m_report}) box->setFixedWidth(w);
    // The four large buttons: half as tall again as the compact ones.
    m_waitCall->ensurePolished();
    const int bigHeight = qRound(m_waitCall->sizeHint().height() * 1.5);
    // One right edge for the column's rows (Paul, 2026-12-20): the column is as wide as its widest row at each
    // control's own width (the big pair, Reply/Pounce/Best S+P, DX Call/the call/the respond box, the band and mode),
    // and the others stretch to it: the big buttons two to a row, the respond box, the band box, the Reply row's
    // buttons. Fixed at that width, so a wider window leaves them as they are. A control's own width is its hint,
    // never a width set here (or each refit would ratchet it wider); the call box's is its fixed, font-made width.
    const auto ownWidth = [this](QWidget* w) {
        w->ensurePolished();
        if (w == m_dxCall) return w->minimumWidth();
        return std::max(w->sizeHint().width(), w->minimumSizeHint().width());
    };
    constexpr int gap = 4;
    const auto rowWidth = [&](const QList<QWidget*>& row) {
        int w = gap * std::max(int(row.size()) - 1, 0);
        for (QWidget* c : row) w += ownWidth(c);
        return w;
    };
    int bigOwn = 0;
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) bigOwn = std::max(bigOwn, ownWidth(b));
    // Best S+P counts though only FT4 shows it, so the column is one width in both modes.
    const int dxFixed = ownWidth(m_waitCall) + ownWidth(m_dxCall) + 2 * gap;
    m_columnWidth = std::max({2 * bigOwn + gap, rowWidth({m_reply, m_pounce, m_bestSp}), dxFixed + ownWidth(m_respond),
                              rowWidth(m_bigCombos)});
    const int leftBig = (m_columnWidth - gap) / 2;
    for (QPushButton* b : {m_enable, m_halt, m_tune, m_logQso}) {
        b->setFixedHeight(bigHeight);
        b->setFixedWidth(b == m_enable || b == m_tune ? leftBig : m_columnWidth - gap - leftBig);
    }
    m_respond->setFixedWidth(m_columnWidth - dxFixed);   // the respond box takes what the DX Call row leaves
    if (m_bigCombos.size() == 2) {                       // the band box takes what the mode leaves
        m_bigCombos[1]->setFixedWidth(ownWidth(m_bigCombos[1]));
        m_bigCombos[0]->setFixedWidth(m_columnWidth - gap - ownWidth(m_bigCombos[1]));
    }
    fitWaitRow();
    for (QWidget* w : std::as_const(m_bigCombos)) w->setFixedHeight(bigHeight);
    m_leftGrid->invalidate();   // the hints above are the new ones
    m_refitting = false;
}

// Reply, Pounce and Best S+P (FT4) share the column's width, so the row ends where the others do.
void Ft8QsoPanel::fitWaitRow()
{
    if (m_columnWidth <= 0) return;
    QList<QPushButton*> shown;
    for (QPushButton* b : {m_reply, m_pounce, m_bestSp}) {
        if (!b->isHidden()) shown << b;
    }
    if (shown.isEmpty()) return;
    constexpr int gap = 4;
    const int n = int(shown.size());
    const int room = m_columnWidth - gap * (n - 1);
    for (int i = 0; i < n; ++i) {
        // The last takes the remainder, so the row ends exactly at the column's edge.
        shown[i]->setFixedWidth(i + 1 < n ? room / n : room - (room / n) * (n - 1));
    }
}

// Auto Seq level with Generate Std Msgs, TX even/1st and Hold TX Freq on the Tx1 and Tx2 lines, TX, RX and Report on Tx4..Tx6, and the QRZ card down to the foot of Tx6 (Paul,
// 2026-12-20). Read from where the Tx column's grid has put its rows, each time it does: the rows' height comes from
// the style (the Mac's adds layout margins), so it is measured, never assumed.
void Ft8QsoPanel::alignToTxRows()
{
    // (On the Fox page the hidden Tx column keeps where it last put its rows.)
    if (!m_txGrid || !m_groupBox || !m_qrz) return;   // not built yet
    QWidget* column = m_txGrid->parentWidget();
    QWidget* left = m_leftGrid->parentWidget();
    // The group's lines and the Tx column's rows: Auto Seq on row 0 (Generate Std Msgs), then rows 1, 2, the empty
    // Tx3 line, 4, 5 and 6. Each line takes its own row's height and each gap its own spacing, measured, since the rows
    // differ by a pixel (the Tx5 combo).
    const QList<QWidget*> lines{m_autoSeq, m_txFirst, m_hold, m_groupGap, m_txOffset, m_rxOffset, m_report};
    QList<QRect> cells;
    for (int r = 0; r <= 6; ++r) cells.append(m_txGrid->cellRect(r, 1));
    for (const QRect& c : cells)
        if (!c.isValid()) return;                                                   // not laid out yet
    if (!m_txEdit[5]->isVisibleTo(column) || m_groupSpacers.size() != lines.size() - 1) return;
    // The group's top where Generate Std Msgs' row is, in the left panel (both columns start at the panel's top).
    const int top = std::max(column->mapTo(this, cells[0].topLeft()).y() - left->mapTo(this, QPoint(0, 0)).y(), 0);
    bool changed = false;
    if (m_groupBox->contentsMargins().top() != top) {
        m_groupBox->setContentsMargins(0, top, 0, 0);
        changed = true;
    }
    for (int i = 0; i < lines.size(); ++i) {
        const int h = cells[i].height();
        if (lines[i]->minimumHeight() != h || lines[i]->maximumHeight() != h) {
            lines[i]->setFixedHeight(h);
            changed = true;
        }
        if (i > 0) {
            const int gap = std::max(cells[i].top() - cells[i - 1].bottom() - 1, 0);
            QSpacerItem* s = m_groupSpacers[i - 1];
            if (s->sizeHint().height() != gap) {
                s->changeSize(0, gap, QSizePolicy::Minimum, QSizePolicy::Fixed);
                changed = true;
            }
        }
    }
    // The card ends where Tx6's text box does; its top is the Tx column's.
    const int cardHeight = m_txEdit[5]->geometry().bottom() + 1;
    if (m_qrz->minimumHeight() != cardHeight || m_qrz->maximumHeight() != cardHeight) m_qrz->setFixedHeight(cardHeight);
    // The left panel ends there too, so the band and mode at its foot line up with Tx6, unless its rows need more
    // (FT4's Best S+P, a Hound's Rx All Freqs or a contest's Tx# add one).
    const int leftHeight = std::max(cardHeight, m_leftGrid->minimumSize().height());
    if (left->minimumHeight() != leftHeight || left->maximumHeight() != leftHeight) left->setFixedHeight(leftHeight);
    if (changed) m_leftGrid->invalidate();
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
    // A station heard only in a simulated decode is not a station: nothing about it leaves the process.
    if (m_isSimulated && m_isSimulated(key)) {
        m_qrz->showSimulated(key);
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

QJsonObject Ft8QsoPanel::qrzSnapshot() const { return m_qrz->toJson(); }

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
    onToggleTx1(m_gen.elideTx1Allowed() ? !m_gen.tx1Enabled() : true);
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
    // A row of the left panel shown or hidden (FT4's Best S+P, a Hound's Rx All Freqs, a contest's Tx#): its height.
    if (event->type() == QEvent::LayoutRequest && m_leftGrid && watched == m_leftGrid->parentWidget()) alignToTxRows();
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

// The four boxes WSJT-X persists. Auto Seq, Call 1st and Hold Tx Freq change what the sequencer does;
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

// Pounce, Wait & Call and Best S+P are the Wait features: each is a toggle on the sequencer, and the button
// shows what the sequencer says (a refused one springs back). They never key by themselves: a CQ or a message
// they pick turns Enable Tx on through startEnable(), like a double-click.
void Ft8QsoPanel::syncWaitButtons(const Ft8SeqUpdate& u)
{
    SyncGuard guard(m_syncing);
    m_pounce->setChecked(u.pounce);
    m_waitCall->setChecked(u.waitCall);
    m_bestSp->setChecked(u.bestSp);
    refreshReplyButton(u);
    if (!u.pounce && !u.waitCall && !u.bestSp && !u.reply) {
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

void Ft8QsoPanel::onBestSpClicked(bool on)
{
    if (m_syncing != 0) {
        return;
    }
    setBestSp(on, nullptr, false);
}

void Ft8QsoPanel::setBestSp(bool on, const std::shared_ptr<TxController>& controller, bool fromBridge)
{
    if (on) {
        setProgramController(fromBridge ? controller : nullptr, fromBridge && !controller);
    }
    applyUpdate(m_seq.bestSp() != on ? m_seq.onBestSp() : m_seq.state());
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
    if (foxMode()) return;          // a Fox's decodes go to its queues (onFoxDecode), never to processMessage (7560)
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
    Ft8SeqModifiers mod;
    mod.shift = modifiers.testFlag(Qt::ShiftModifier);
    mod.ctrl = modifiers.testFlag(Qt::ControlModifier);
    mod.alt = modifiers.testFlag(Qt::AltModifier);
    applyUpdate(m_seq.onDoubleClick(decode, mod));
}

// ---- offsets -----------------------------------------------------------------------------------

void Ft8QsoPanel::collect(Ft8PocConfig::Fox& f) const
{
    f.rxAll = m_rxAll->isChecked();
}

bool Ft8QsoPanel::rxAll() const { return m_rxAll->isChecked(); }

void Ft8QsoPanel::collect(Ft8PocConfig::Transmit& t) const
{
    t.autoSeq = m_autoSeq->isChecked();
    t.respondCq = m_respond->currentIndex();
    t.holdTxFreq = m_hold->isChecked();
    t.txFirst = m_txFirst->isChecked();
    t.sendRR73 = m_tx.sendRR73;
    if (m_specOp != Ft8SpecOp::Fox) t.txOffsetHz = m_txOffset->value();   // 1520: a Fox's Tx offset is not saved
    t.outAttenuation = m_power.value();
    t.serialNumber = m_serial->value();
    t.pwrBandTxTable = m_power.txTable();
    t.pwrBandTuneTable = m_power.tuneTable();
}

void Ft8QsoPanel::setSerialNumber(int n) { m_serial->setValue(n); }
int Ft8QsoPanel::serialNumber() const { return m_serial->value(); }
bool Ft8QsoPanel::serialVisible() const { return !m_serial->isHidden(); }
int Ft8QsoPanel::txOffset() const { return m_txOffset->value(); }
int Ft8QsoPanel::rxOffset() const { return m_rxOffset->value(); }
bool Ft8QsoPanel::txFirst() const { return m_txFirst->isChecked(); }
QString Ft8QsoPanel::nextMessage()
{
    return foxMode() ? foxMessage() : m_seq.txMessage();
}

qint64 Ft8QsoPanel::foxNowMs() const
{
    return m_foxClock ? m_foxClock() : QDateTime::currentMSecsSinceEpoch();
}

// The Fox's plan of the next over (foxTxSequencer's choice of messages, 14704): "m1|m2|..." for the engine. Until a
// moment before the slot it is the plan as it would be made now; from then on it is frozen, and the engine's later
// questions (the encoder ahead of the slot, the key) get the same plan. A plan whose over never begins lapses.
QString Ft8QsoPanel::foxMessage()
{
    if (m_myCall.isEmpty()) return {};
    const qint64 nowMs = foxNowMs();
    if (m_foxSeq.frozen()) {
        if (nowMs < m_foxPlanSlotMs + kFoxPlanHoldMs) return m_foxSeq.freeze().joined();
        m_foxSeq.abandon();
        refreshFoxPage();
    }
    const qint64 nextSlot = Ft8TxTiming::nextTxSlotStartMs(nowMs, Ft8Mode::Ft8, true);
    if (nextSlot - nowMs <= kFoxFreezeLeadMs) {
        m_foxPlanSlotMs = nextSlot;
        return m_foxSeq.freeze().joined();
    }
    return m_foxSeq.preview().joined();
}

void Ft8QsoPanel::refreshFoxPage()
{
    m_foxPage->setState(m_foxSeq.state(), m_foxSeq.inProgressRows());
}

// The over began: the planned changes are made and the QSOs it finished are logged (foxTxSequencer 14852-14879,
// logqso.cpp:352: a Fox logs by itself).
void Ft8QsoPanel::foxCommit()
{
    if (!m_foxSeq.frozen()) m_foxSeq.freeze();      // an over that started without a plan frozen (a late arm)
    const QList<Ft8FoxToLog> logged = m_foxSeq.commit();
    const QDateTime now = QDateTime::fromMSecsSinceEpoch(foxNowMs(), QTimeZone::utc());
    for (const Ft8FoxToLog& item : logged) {
        if (item.dupe || !item.added) continue;
        Ft8QsoComplete q;
        q.dxCall = item.call;
        q.dxGrid = item.grid == QLatin1String("....") ? QString() : item.grid;
        q.rptSent = item.sent;
        q.rptRcvd = item.rcvd;
        q.on = now;
        q.off = now;
        q.txFreq = m_txOffset->value();
        emit qsoComplete(q);
        emit logQsoRequested(q, true);
    }
    refreshFoxPage();
    emit foxChanged();
}

void Ft8QsoPanel::foxTick()
{
    if (m_foxSeq.frozen() && foxNowMs() >= m_foxPlanSlotMs + kFoxPlanHoldMs) m_foxSeq.abandon();
    m_foxSeq.tick();
    refreshFoxPage();
}

void Ft8QsoPanel::onFoxDecode(const QString& message, int snr, int hz, qint64 slotStartMs)
{
    if (!foxMode()) return;
    m_foxSeq.onDecode(message, snr, hz, slotStartMs);
}

void Ft8QsoPanel::foxEndPeriod(qint64 slotStartMs)
{
    m_foxSeq.endOfDecodePeriod(slotStartMs);
    refreshFoxPage();
    emit foxChanged();
}

QList<Ft8HoundCaller> Ft8QsoPanel::foxCallers() const
{
    return m_foxSeq.callers(QDateTime::fromMSecsSinceEpoch(foxNowMs(), QTimeZone::utc()));
}

bool Ft8QsoPanel::foxSelectHound(const QString& call, bool top)
{
    const bool ok = m_foxSeq.selectHound(call, top);
    refreshFoxPage();
    emit foxChanged();
    return ok;
}

// "Reset" and a band change (FoxReset, 14291; 12120).
void Ft8QsoPanel::foxReset()
{
    m_foxSeq.reset();
    refreshFoxPage();
    emit foxChanged();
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

// ---- Log QSO and the keyboard ----------------------------------------------------------------------

// The Log QSO button (on_logQSOButton_clicked, mainwindow.cpp:10530-10600): Enable Tx goes off first when
// Auto Seq is on (cease_auto_Tx_after_QSO), a missing DX Call is warned about and the dialog opens anyway.
void Ft8QsoPanel::onLogQsoClicked()
{
    if (m_autoSeq->isChecked()) {
        setEnabledTx(false, nullptr);
    }
    if (m_seq.dxCall().isEmpty()) {
        emit status(tr("Warning: DX Call field is empty."));
    }
    m_seq.onLogQsoOpened();
    emit logQsoRequested(m_seq.currentQso(), false);
}

// acceptQSO's last part (mainwindow.cpp:10666-10699): the "after QSO" settings.
void Ft8QsoPanel::finishQso()
{
    m_seq.clearQsoStart();
    m_seq.clearExchange();
    // acceptQSO (mainwindow.cpp:10670-10672): the serial number goes up after a QSO of an activity.
    if (Ft8Contest::isContest(m_specOp)) m_serial->setValue(m_serial->value() + 1);
    if (m_tx.clearDxCall) {
        applyUpdate(m_seq.onClearDx());
    } else if (m_tx.clearDxGrid) {
        SyncGuard guard(m_syncing);
        m_dxGrid->clear();
        m_seq.setDxGrid(QString());
    }
    if (m_tx.rxToTxAfterQso) {
        setRxOffset(m_txOffset->value());
    }
}

// replyToCQ after the decode was found (mainwindow.cpp:13317-13333): processMessage as a double-click
// would (the sequencer applies the CQ / 73 / Hold Tx Freq test of :13320), then tx_watchdog(false). Enable
// Tx follows the very path of a click (startEnable: My Call, a slice, the engine's own checks).
void Ft8QsoPanel::onUdpReply(const Ft8SeqDecode& decode, Qt::KeyboardModifiers modifiers)
{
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
        if (m_bestSp->isVisible() && m_bestSp->isEnabled()) {
            m_bestSp->click();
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
    case Ft8Key::LogQso:
        onLogQsoClicked();
        return true;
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

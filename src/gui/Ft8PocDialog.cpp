// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8PocDialog.h"
#include "gui/KeyboardKeyingGuard.h"

#include "CanonIndicators.h"
#include "CanonMessageBox.h"
#include "CanonScrollBarStyle.h"
#include "CanonTableStyle.h"
#include "FramelessResizer.h"
#include "Ft8CabrilloWindow.h"
#include "Ft8FoxLogWindow.h"
#include "Ft8FoxWidgets.h"
#include "Ft8ConfigDialog.h"
#include "Ft8InputMeter.h"
#include "Ft8KeyGuard.h"
#include "Ft8LogQsoDialog.h"
#include "Ft8QsoPanel.h"
#include "Ft8WaterfallWidget.h"
#include "ModemChrome.h"
#include "core/AdifParser.h"
#include "core/AppSettings.h"
#include "core/CtyDatParser.h"
#include "core/DxccColorProvider.h"
#include "core/MaidenheadLocator.h"
#include "core/ThemeManager.h"
#include "map/MapDisplayWidget.h"
#include "GuardedSlider.h"
#include "models/BandSettings.h"
#include "models/Ft8AlertPlayer.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8WsjtxCredit.h"
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Contest.h"
#include "models/Ft8DecodeFilter.h"
#include "models/Ft8Highlighter.h"
#include "models/Ft8MapSelection.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/Ft8FrequencyList.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8Message.h"
#include "models/Ft8RxPaneRule.h"
#include "models/Ft8PskReporterSpotter.h"
#include "models/Ft8QsoLogger.h"
#include "models/Ft8AutomationArgs.h"
#include "models/Ft8ReplayFile.h"
#include "models/Ft8Saver.h"
#include "models/Ft8TxController.h"
#include "models/Ft8UdpServer.h"
#include "models/SliceModel.h"

#include <QApplication>
#include <QFileDialog>
#include <QJsonArray>
#include <QGeoView/QGVProjection.h>
#include <QGeoView/QGVMapQGView.h>
#include <QGeoView/QGVMap.h>
#include <QRegularExpression>
#include <QUrl>
#include <QMenu>
#include <QMessageBox>
#include <QButtonGroup>
#include <QComboBox>
#include <QCoreApplication>
#include <QCheckBox>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QScreen>
#include <QDoubleSpinBox>
#include <QFrame>
#include <QGroupBox>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QHideEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QSlider>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QPainter>
#include <QLoggingCategory>
#include <QPushButton>
#include <QScrollBar>
#include <QSpinBox>
#include <QSplitter>
#include <QStackedWidget>
#include <QStandardItemModel>
#include <QStyledItemDelegate>
#include <QTableWidget>
#include <QTimeZone>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

Q_DECLARE_LOGGING_CATEGORY(lcFt8Poc)

namespace AetherSDR {

namespace {

constexpr int kMaxActivityRows = 3000;
constexpr int kMaxQsoRows = 500;
constexpr qint64 kKeptMs = 30 * 60 * 1000;      // decodes kept for Reply, the snapshot and the UDP period
constexpr double kNearSpanDeg = 40.0;
constexpr double kWorldSpanDeg = 120.0;           // MapView's widest

enum Column { ColUtc, ColDb, ColDt, ColHz, ColMessage, ColCountry, ColDist, ColAz, ColCount };

// What each decode column must hold at its default width, in characters (item: layout v2). The UTC is
// "hh:mm:ss"; dB and DT are "-30" and "-0.9"; Hz up to 4 digits; a message is at most 37 characters; the
// Country is the longest entity name in resources/cty.dat ("Central African Republic" and five others, 24);
// the distance is at most 20037 km and the azimuth "359" and the degree sign. The widths are measured on the
// table's font ('0' wide, as the tables are monospace), not from the contents, which would stall the GUI.
constexpr int kColChars[ColCount] = {8, 3, 4, 4, 37, 24, 5, 4};
constexpr int kColPad = 16;           // the cell's margins and the section's own
const char kActivityColsKey[] = "Ft8PocDialogColsActivity";
const char kRxColsKey[] = "Ft8PocDialogColsRx";

// A decode row keeps its decode here (Reply, the snapshot, a UDP highlight's call and period).
constexpr int kDecodeRole = Qt::UserRole;
// A slot separator row in the Rx Frequency pane keeps its base text here.
constexpr int kHeaderRole = Qt::UserRole + 1;
// A message sent, shown in the Rx Frequency pane (Tx messages to Rx frequency window), is marked here.
constexpr int kTxRowRole = Qt::UserRole + 2;
// A row a UDP highlight recolored keeps the color and weight it was drawn with here, {foreground, bold}, to go
// back to when the highlight is cleared (WSJT-X's reset_selection restores the line's own format).
constexpr int kDrawnRole = Qt::UserRole + 3;
constexpr double kMilesPerKm = 0.621371;

QColor token(const char* name)
{
    return ThemeManager::instance().color(QString::fromLatin1(name));
}

QString hhmmss(int nutc)
{
    return QStringLiteral("%1:%2:%3")
        .arg(nutc / 10000, 2, 10, QChar('0'))
        .arg(nutc / 100 % 100, 2, 10, QChar('0'))
        .arg(nutc % 100, 2, 10, QChar('0'));
}

// A decode as the QSO sequencer takes it. `standard` is left unset: jt9 does not say whether a line is
// a standard message, so the sequencer guesses (Ft8QsoSequencer::guessStandard).
Ft8SeqDecode seqDecode(const Ft8PocDecode& d, bool eligible)
{
    Ft8SeqDecode sd;
    sd.message = d.message;
    sd.snr = d.snr;
    sd.dt = d.dt;
    sd.hz = d.hz;
    sd.slotSeconds = (d.slotStartMs / 1000) % 86400;
    sd.eligible = eligible;
    sd.simulated = d.simulated;
    return sd;
}

// A simulated decode's row says so in its tooltip as well as in its text, so no screenshot of one can pass for a
// real signal.
void tagSimulated(QTableWidget* table, int row, const Ft8PocDecode& d)
{
    if (!d.simulated) return;
    const QString tip = QObject::tr("SIM: a simulated decode injected by the automation bridge. It is not a real "
                                    "signal and it reaches no ALL.TXT, PSK Reporter, UDP client, map or real log.");
    for (int c = 0; c < table->columnCount(); ++c)
        if (QTableWidgetItem* item = table->item(row, c)) item->setToolTip(tip);
}

// A selected row keeps its highlight colour (Paul, 2026-12-20): the window's chrome sets one selection text colour for
// every view, which turned a double-clicked decode from its rule's colour to the default. The selection fill still
// marks the row; a row with no colour of its own keeps the table's text colour.
class KeepRowColorDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

protected:
    void initStyleOption(QStyleOptionViewItem* option, const QModelIndex& index) const override
    {
        QStyledItemDelegate::initStyleOption(option, index);
        if (!(option->state & QStyle::State_Selected)) return;
        const QVariant fg = index.data(Qt::ForegroundRole);
        const QColor color = fg.isValid() ? fg.value<QBrush>().color() : option->palette.color(QPalette::Text);
        option->palette.setColor(QPalette::HighlightedText, color);
    }
};

QTableWidget* makeTable(QWidget* parent)
{
    auto* t = new QTableWidget(0, ColCount, parent);
    t->setObjectName(QStringLiteral("ft8Table"));
    t->setHorizontalHeaderLabels({QObject::tr("UTC"), QObject::tr("dB"), QObject::tr("DT"), QObject::tr("Hz"),
                                  QObject::tr("Message"), QObject::tr("Country"), QObject::tr("km"), QObject::tr("Az")});
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setShowGrid(false);
    t->setWordWrap(false);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    // Fixed widths, set from the font in applyDisplayConfig(). ResizeToContents
    // re-measured every row on every insert: with Band activity's thousands of
    // rows and ~35 decodes a stage, that stalled the event loop for seconds,
    // late enough to skip the next slot (the watchdog logged 3.4 s stalls).
    // The Message column takes the room the others leave (fitMessageColumn), never less than
    // its 37 characters: a pane too narrow for all of them scrolls rather than elide.
    t->horizontalHeader()->setSectionResizeMode(QHeaderView::Interactive);
    t->horizontalHeader()->setStretchLastSection(false);
    t->horizontalHeader()->setMinimumSectionSize(24);
    t->setHorizontalScrollMode(QAbstractItemView::ScrollPerPixel);
    t->setItemDelegate(new KeepRowColorDelegate(t));
    return t;
}

} // namespace

// What else the tool owes, beyond WSJT-X: shown in the About box and the copyright notice box, not in the header's
// one line. The window's look began from a screenshot of OpenX6X00's FT8 page; none of its code is used (Paul,
// 2026-12-20).
static QString ft8Acknowledgments()
{
    return QObject::tr("User interface inspired by the FT8 page of the OpenX6X00 configurator.\n"
                       "Country data: cty.dat by Jim Reisert, AD1C (country-files.com).\n"
                       "Reception reports and spotting: PSK Reporter (pskreporter.info), by Philip Gladstone, N1DQ.\n"
                       "LoTW user list: ARRL Logbook of The World.\n"
                       "Map data %1 OpenStreetMap contributors.").arg(QChar(0x00A9));
}

// File > About FT8/FT4...: what the tool is, WSJT-X's copyright notice word for word (RFC #8044 D4) and the other
// acknowledgments, in the style guide's message box. Not modal: decoding goes on while it is up.
static void showAboutFt8(QWidget* window)
{
    auto* box = new CanonMessageBox(
        QObject::tr("About FT8/FT4"),
        QObject::tr("FT8 and FT4 in AetherSDR. Decoding is done by the jt9 program of an installed WSJT-X "
                    "(%1), and parts of this tool are derived from WSJT-X under the GNU General Public License, "
                    "version 3.").arg(Ft8Jt9Version::supportedText()) + QStringLiteral("\n\n") + ft8Acknowledgments(),
        window);
    box->setObjectName(QStringLiteral("ft8About"));
    box->setInformativeText(QString::fromLatin1(Ft8WsjtxCredit::kNotice));
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setDefaultButton(box->addButton(QObject::tr("OK"), CanonMessageBox::Role::Accept));
    box->open();
}

// The header's credit to WSJT-X, right-justified against the close button: one line, with WSJT-X's own copyright
// notice in its tooltip, and in a message box on a click (as WSJT-X's Help > Copyright Notice shows it).
class WsjtxCreditLabel : public QLabel {
public:
    explicit WsjtxCreditLabel(QWidget* parent) : QLabel(QString::fromUtf8(Ft8WsjtxCredit::kShortCredit), parent)
    {
        setObjectName(QStringLiteral("ft8WsjtxCredit"));
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        setCursor(Qt::PointingHandCursor);
        const QString notice = QString::fromLatin1(Ft8WsjtxCredit::kNotice);
        // Rich text, so the tooltip wraps instead of running one line across the screen.
        setToolTip(QStringLiteral("<qt>%1</qt>").arg(notice.toHtmlEscaped()));
        setAccessibleName(tr("WSJT-X copyright notice"));
        setAccessibleDescription(notice);
    }

protected:
    void mousePressEvent(QMouseEvent*) override
    {
        // The style guide's message box, as the rest of the window is (Paul, 2026-12-20).
        auto* box = new CanonMessageBox(tr("WSJT-X copyright notice"), QString::fromLatin1(Ft8WsjtxCredit::kNotice), window());
        box->setObjectName(QStringLiteral("ft8WsjtxNotice"));
        box->setInformativeText(ft8Acknowledgments());
        box->setAttribute(Qt::WA_DeleteOnClose);
        box->setDefaultButton(box->addButton(tr("OK"), CanonMessageBox::Role::Accept));
        box->open();   // not exec(): decoding goes on while it is up
    }
};

// The header's warning chip: one line, elided to the room there is, the whole text in its tooltip. A click
// dismisses it. Hidden while there is nothing to say.
class WarningChip : public QLabel {
public:
    explicit WarningChip(QWidget* parent) : QLabel(parent)
    {
        setObjectName(QStringLiteral("ft8Warning"));
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        hide();
    }
    void setFullText(const QString& text)
    {
        m_full = text;
        setToolTip(text.isEmpty() ? QString() : tr("%1\n(click to dismiss)").arg(text));
        setVisible(!text.isEmpty());
        elide();
    }
    const QString& fullText() const { return m_full; }
    // The whole text's width, rounded up from the font's fractional advance: a whole-pixel advance can be a fraction
    // short, and a chip that size cut a short warning ("My Call is not s…") with the header's room to spare beside it.
    QSize sizeHint() const override { return {textWidth() + kPad, QLabel::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {60, QLabel::sizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QLabel::resizeEvent(event);
        elide();
    }
    // The sheet's font comes with the polish, after the text may have been set.
    void changeEvent(QEvent* event) override
    {
        QLabel::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
            updateGeometry();
            elide();
        }
    }
    void mousePressEvent(QMouseEvent*) override { setFullText(QString()); }

private:
    // The sheet's padding and the rounded ends, which the label's own width includes.
    static constexpr int kPad = 24;
    int textWidth() const { return int(std::ceil(QFontMetricsF(font()).horizontalAdvance(m_full))) + 1; }
    void elide()
    {
        const int room = std::max(0, width() - kPad);
        // Whole whenever it fits; elidedText alone could still cut a text that fits by its fraction of a pixel.
        setText(room >= textWidth() ? m_full : fontMetrics().elidedText(m_full, Qt::ElideRight, room));
        updateGeometry();
    }
    QString m_full;
};

// The slot clock: where the clock is in the slot (15 s FT8, 7.5 s FT4), with ticks at the
// decode stages (11.8, 13.5 and 14.4 s for the standard FT8 decoder, 6.05 s for FT4; the
// model's schedule).
class Ft8SlotClock : public QWidget {
public:
    explicit Ft8SlotClock(QWidget* parent) : QWidget(parent) { setMinimumSize(225, 24); }   // 150 + 50% (Paul)
    void setRunning(bool running) { m_running = running; update(); }
    void setStages(const QVector<double>& seconds) { m_stages = seconds; update(); }
    void setMode(Ft8Mode mode) { m_mode = mode; update(); }
    // Saved files are being decoded: the clock says so instead of the live slot.
    void setReplay(const QString& text) { m_replay = text; update(); }
    // "Turn progress bar red while transmitting": the fill is the Tx color while this is on.
    void setTransmitting(bool on) { if (on != m_transmitting) { m_transmitting = on; update(); } }
    QSize sizeHint() const override { return {255, 24}; }

protected:
    void paintEvent(QPaintEvent*) override
    {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing);
        const qint64 now = QDateTime::currentMSecsSinceEpoch();
        const qint64 slotMs = Ft8ModeInfo::slotMs(m_mode);
        const double slotS = double(slotMs) / 1000.0;
        const double s = double(now % slotMs) / 1000.0;
        const QRectF bar(1, height() - 8, width() - 2, 6);
        p.setPen(Qt::NoPen);
        p.setBrush(token("color.canon.control"));
        p.drawRoundedRect(bar, 4, 4);
        QRectF fill = bar;
        fill.setWidth(m_replay.isEmpty() ? bar.width() * s / slotS : 0.0);
        p.setBrush(m_transmitting ? token("color.accent.danger")
                                  : m_running ? token("color.canon.cyan") : token("color.canon.muted"));
        p.drawRoundedRect(fill, 4, 4);
        p.setPen(QPen(token("color.canon.ink"), 1));
        for (double stage : m_stages) {
            const double x = bar.left() + bar.width() * stage / slotS;
            p.drawLine(QPointF(x, bar.top() - 2), QPointF(x, bar.bottom()));
        }
        QFont f = font();
        f.setPixelSize(11);
        p.setFont(f);
        p.setPen(token("color.canon.inkSoft"));
        const QString slot = QDateTime::fromMSecsSinceEpoch(now - now % slotMs, QTimeZone::UTC)
                                 .toString(QStringLiteral("hh:mm:ss"));
        if (!m_replay.isEmpty()) {
            p.drawText(QRectF(0, 0, width(), height() - 9), Qt::AlignLeft | Qt::AlignVCenter, m_replay);
            return;
        }
        p.drawText(QRectF(0, 0, width(), height() - 9), Qt::AlignLeft | Qt::AlignVCenter,
                   QObject::tr("Slot %1").arg(slot));
        p.drawText(QRectF(0, 0, width(), height() - 9), Qt::AlignRight | Qt::AlignVCenter,
                   QStringLiteral("%1 s").arg(s, 0, 'f', 1));
    }

private:
    bool m_running = false;
    bool m_transmitting = false;
    QString m_replay;
    Ft8Mode m_mode = Ft8Mode::Ft8;
    QVector<double> m_stages{11.8, 13.5, 14.4};
};

Ft8PocDialog::Ft8PocDialog(Ft8Jt9PocModel* model, DxccColorProvider* dxcc, QWidget* parent)
    : CanonWindow(QStringLiteral("FT8/FT4"), parent, Kind::Workspace)
    , m_model(model)
    , m_dxcc(dxcc)
    , m_cty(dxcc ? dxcc->ctyParser() : nullptr)
{
    setObjectName(QStringLiteral("Ft8PocDialog"));
    theme::setContainer(this, QStringLiteral("canon/ft8Poc"));
    setGeometryKey(QStringLiteral("Ft8PocDialogGeometry"));
    FramelessResizer::install(this);
    // No fixed minimum: the layout sets it from what the panes need with this platform's fonts, so the window can
    // never be made smaller than its contents (a fixed 720 high once hid a layout that needed 797 and clipped the
    // QSO panel). The layout is kept small enough to fit a 1024x768 screen less a taskbar or a menu bar and Dock
    // (about 965x670 with macOS's font, 990x690 with the offscreen platform's wider one; ft8_poc_dialog_test).
    // The first-open size is capped to the screen's free area, for the same small screens.
    {
        QSize launch(1280, 980);
        if (const QScreen* screen = parent ? parent->screen() : QGuiApplication::primaryScreen())
            launch = launch.boundedTo(screen->availableGeometry().size());
        resize(launch);
    }
    // Return in DX Call or a Tx box must never press a button: Enable Tx and Tune are buttons.
    setReturnClicksDefault(false);
    // Selection is left to the canon table's control band (never the accent).
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + canonTableRules() + canonScrollBarRules() + canonSpinArrowRules()
               + QStringLiteral(R"(
QFrame#ft8Card {
    background: {{color.canon.raised}};
    border: 1px solid {{color.canon.line}};
    border-radius: 8px;
}
QLabel#ft8CardTitle { color: {{color.canon.ink}}; font-size: 14px; font-weight: 700; }
QLabel#ft8CardSub, QLabel#ft8Muted { color: {{color.canon.muted}}; font-size: 12px; }
QTableWidget#ft8Table {
    font-family: "SF Mono", "Menlo", "Consolas", monospace;
    font-size: 13px;
}
QHeaderView::section { padding: 3px 6px; font-size: 11px; }
/* A divider between columns: where a drag resizes one (Paul: no scanning for it with the pointer). */
QTableView QHeaderView::section:horizontal { border-right: 1px solid {{color.canon.muted}}; }
QToolButton[chip="true"] {
    color: {{color.canon.inkSoft}};
    background: {{color.canon.control}};
    border: 1px solid {{color.canon.lineHi}};
    border-radius: 10px;
    padding: 1px 10px;
}
QToolButton[chip="true"]:checked { color: {{color.canon.onAccent}}; background: {{color.canon.cyan}}; }
/* The six Tx rows are compact (Ft8QsoPanel): less padding than the window's controls. */
QLineEdit[compact="true"] { padding: 1px 6px; }
QComboBox[compact="true"] { padding: 1px 6px; min-height: 0px; }
/* Tx5 is an editable drop-down: its text field takes the combo's font, not the QLineEdit rule above it in the
   chrome, so it is given the same monospace face and size as the Tx1-Tx6 text boxes (Paul, 2026-12-20). */
QComboBox#ft8Tx5 { font-family: "SF Mono", "Menlo", "Consolas", monospace; font-size: 13px; }
/* The respond box: its padding trimmed so the DX Call row ends where the big buttons do (Paul, 2026-12-20). */
QComboBox[tight="true"] { padding: 1px 2px; }
QSpinBox[compact="true"] { padding: 1px 16px 1px 6px; min-height: 0px; }   /* the right padding is the steppers' */
QPushButton[compact="true"] { padding: 1px 6px; }
/* The four buttons used most (Enable TX, Halt TX, Tune, Log QSO): larger, bold. */
QPushButton[big="true"], QComboBox[big="true"] { font-size: 15px; font-weight: 700; }
/* A plain drop-down list, not the Mac's menu-style popup: under this sheet the Mac popup opened as a 7 px strip
   (only the current item could be seen). */
QComboBox { combobox-popup: 0; }
/* The dial is on none of the frequency list's entries: the band selector says "Other" in bold red (syncBandCombo). */
QComboBox[offList="true"] { color: {{color.accent.danger}}; font-weight: 700; }
/* File is a push button with a menu, like Settings beside it; no arrow. */
QPushButton#ft8FileBtn::menu-indicator { image: none; width: 0px; }
QFrame#ft8QrzCard {
    background: {{color.canon.nested}};
    border: 1px solid {{color.canon.line}};
    border-radius: 6px;
}
QLabel#ft8QrzName, QLabel#ft8QrzLocation, QLabel#ft8QrzGrid, QLabel#ft8QrzClass { color: {{color.canon.inkSoft}}; font-size: 12px; }
QLabel#ft8QrzCall { color: {{color.canon.ink}}; font-size: 14px; font-weight: 700; }
QLabel#ft8QrzCall:disabled { color: {{color.canon.muted}}; }
QLabel#ft8QrzNote { color: {{color.canon.muted}}; font-size: 12px; }
/* The Display popups (waterfall and map) and the menus are windows of their own, so the canon sheet's transparent
   descendants would let the window behind show through: each gets the raised panel back. */
QFrame#ft8DisplayPanel, QFrame#ft8MapPanel {
    background: {{color.canon.raised}};
    border: 1px solid {{color.canon.lineHi}};
    border-radius: 8px;
}
QFrame#ft8DisplayPanel QGroupBox {
    color: {{color.canon.cyan}};
    border: 1px solid {{color.canon.line}};
    border-radius: 6px;
    margin-top: 16px;
    font-weight: 700;
}
QFrame#ft8DisplayPanel QGroupBox::title { subcontrol-origin: margin; left: 8px; }
QFrame#ft8DisplayPanel QCheckBox:disabled, QFrame#ft8MapPanel QCheckBox:disabled { color: {{color.control.unavailable}}; }
/* Selection is left to the platform highlight, never the accent (favorites_picker_selection_test). */
QMenu {
    color: {{color.canon.inkSoft}};
    background: {{color.canon.raised}};
    border: 1px solid {{color.canon.lineHi}};
}
QMenu::item { padding: 4px 18px; }
QMenu::item:disabled { color: {{color.control.unavailable}}; }
QMenu::separator { height: 1px; margin: 4px 8px; background: {{color.canon.line}}; }
/* Drop-down lists of the combos (the Display panel's palette, levels and
   labels): the panel's colors, not the platform's white. Selection is left to
   the platform highlight, never the accent. */
QComboBox QAbstractItemView {
    color: {{color.canon.ink}};
    background: {{color.canon.raised}};
    border: 1px solid {{color.canon.lineHi}};
    outline: 0;
}
QSplitter::handle { background: transparent; }
QPushButton#ft8EnableTx:checked, QPushButton#ft8Tune:checked {
    background: {{color.accent.danger}};
    color: {{color.canon.onAccent}};
}
QLabel#ft8TxWatchdog[warn="true"] { color: {{color.canon.onAccent}}; background: {{color.accent.warning}}; border-radius: 4px; }
QLabel#ft8WsjtxCredit { color: {{color.canon.inkSoft}}; font-size: 11px; }
QLabel#ft8Activity { color: {{color.canon.ink}}; background: {{color.canon.raised}}; border: 1px solid {{color.canon.lineHi}}; border-radius: 9px; padding: 1px 8px; font-size: 12px; }
QLabel#ft8Warning { color: {{color.canon.onAccent}}; background: {{color.accent.warning}}; border-radius: 9px; padding: 1px 8px; font-size: 12px; }
QSpinBox:disabled, QLineEdit:disabled { color: {{color.control.unavailable}}; }
)");
    });

    auto* root = new QVBoxLayout(bodyWidget());
    root->setContentsMargins(10, 10, 10, 10);
    root->setSpacing(6);
    root->addWidget(buildHeaderBar());

    // The four panes.
    m_waterfall = new Ft8WaterfallWidget(bodyWidget());
    m_waterfall->setConfig(m_model->config().waterfall);
    m_waterfall->setMode(m_model->mode());
    m_callsChip = new QToolButton(bodyWidget());
    m_callsChip->setObjectName(QStringLiteral("ft8CallsChip"));
    m_callsChip->setText(tr("Calls"));
    m_callsChip->setProperty("chip", true);
    m_callsChip->setCheckable(true);
    m_callsChip->setToolTip(tr("Show the decoded callsigns on the waterfall"));
    m_callsChip->setChecked(m_model->config().waterfall.showLabels);
    m_displayBtn = new QToolButton(bodyWidget());
    m_displayBtn->setObjectName(QStringLiteral("ft8DisplayBtn"));
    m_displayBtn->setText(tr("Display"));
    m_displayBtn->setProperty("chip", true);
    m_displayBtn->setToolTip(tr("Palette, levels, time span and callsign labels"));
    m_displayPanel = buildDisplayPanel();
    m_saveTimer = new QTimer(this);
    m_saveTimer->setSingleShot(true);
    m_saveTimer->setInterval(500);
    connect(m_saveTimer, &QTimer::timeout, this, [this] { m_pendingSave.save(); });
    connect(m_displayBtn, &QToolButton::clicked, this, &Ft8PocDialog::showDisplayPanel);
    connect(m_callsChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8PocConfig cfg = m_model->config();
        cfg.waterfall.showLabels = on;
        applyWaterfallConfig(cfg);
    });
    QWidget* waterfallCard = makeCard(tr("Waterfall"), &m_waterfallSub, m_waterfall,
                                      {m_callsChip, m_displayBtn});

    m_map = new MapDisplayWidget(bodyWidget());
    m_map->setMinimumSize(240, 100);   // with the waterfall's 100, the top panes fit a 768-high screen
    // One chip for the span (Paul, 2026-12-12; it was two, Near and World): its text names the span shown, a click
    // switches to the other, as the Heard/Sent chip does.
    m_spanBtn = new QToolButton(bodyWidget());
    m_spanBtn->setObjectName(QStringLiteral("ft8MapSpanBtn"));
    m_spanBtn->setProperty("chip", true);
    m_spanBtn->setText(tr("Near"));
    m_spanBtn->setToolTip(tr("Near: the stations around you. World: the whole map. Click to switch."));
    connect(m_spanBtn, &QToolButton::clicked, this, [this] { setMapNear(!m_mapNear); });
    m_viewBtn = new QToolButton(bodyWidget());
    m_viewBtn->setObjectName(QStringLiteral("ft8MapViewBtn"));
    m_viewBtn->setProperty("chip", true);
    m_viewBtn->setToolTip(tr("Heard: stations decoded here. Sent: stations that heard my signal (PSK Reporter reports). "
                             "Click to switch."));
    connect(m_viewBtn, &QToolButton::clicked, this, [this] { setMapView(!heardByView()); });
    m_mapDisplayBtn = new QToolButton(bodyWidget());
    m_mapDisplayBtn->setObjectName(QStringLiteral("ft8MapDisplayBtn"));
    m_mapDisplayBtn->setText(tr("Display"));
    m_mapDisplayBtn->setProperty("chip", true);
    m_mapDisplayBtn->setToolTip(tr("How long stations stay, which ones, and callsign labels"));
    m_mapPanel = buildMapPanel();
    connect(m_mapDisplayBtn, &QToolButton::clicked, this, &Ft8PocDialog::showMapPanel);
    m_viewBtn->setText(m_model->config().map.view == QLatin1String("heardBy") ? tr("Sent") : tr("Heard"));
    applyMapLook();
    QWidget* mapCard = makeCard(tr("Map"), &m_mapSub, m_map, {m_spanBtn, m_viewBtn, m_mapDisplayBtn});

    m_activity = makeTable(bodyWidget());
    m_clearChip = new QToolButton(bodyWidget());
    m_clearChip->setObjectName(QStringLiteral("ft8ClearChip"));
    m_clearChip->setText(tr("Clear"));
    m_clearChip->setProperty("chip", true);
    m_clearChip->setContextMenuPolicy(Qt::CustomContextMenu);   // right-click erases the Rx Frequency pane
    connect(m_clearChip, &QToolButton::clicked, this, [this] { onEraseClicked(false); });
    connect(m_clearChip, &QToolButton::customContextMenuRequested, this, [this] { onEraseClicked(true); });
    m_cqChip = new QToolButton(bodyWidget());
    m_cqChip->setObjectName(QStringLiteral("ft8CqOnlyChip"));
    m_cqChip->setProperty("chip", true);
    m_cqChip->setCheckable(true);
    m_cqChip->setChecked(m_model->config().filters.cqOnly);   // its text and tooltip: syncFilterChips
    connect(m_cqChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8PocConfig cfg = m_model->config();
        cfg.filters.cqOnly = on;
        applyWaterfallConfig(cfg);   // from the next decode on, as WSJT-X's cbCQonly (no redraw)
    });
    // Bypass (WSJT-X's BP check box, cbBypass, mainwindow.ui:726): the Filters page stops hiding decodes. CQ only still does.
    m_bpChip = new QToolButton(bodyWidget());
    m_bpChip->setObjectName(QStringLiteral("ft8BypassChip"));
    m_bpChip->setText(tr("Bypass"));
    m_bpChip->setProperty("chip", true);
    m_bpChip->setCheckable(true);
    m_bpChip->setToolTip(tr("Bypass Filters toggled via Settings or the Filters menu."));
    m_bpChip->setChecked(m_model->config().filters.bypass);
    connect(m_bpChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8PocConfig cfg = m_model->config();
        cfg.filters.bypass = on;
        applyWaterfallConfig(cfg);   // from the next decode on, as WSJT-X's cbBypass (no redraw)
    });
    syncFilterChips();
    // In Fox mode the list of Hounds calling takes the place of Band activity (WSJT-X's left window, 11023-11026).
    m_foxCallers = new Ft8FoxCallersTable(bodyWidget());
    m_activityStack = new QStackedWidget(bodyWidget());
    m_activityStack->setObjectName(QStringLiteral("ft8ActivityStack"));
    m_activityStack->addWidget(m_activity);
    m_activityStack->addWidget(m_foxCallers);
    m_foxCallers->setMinimumHeight(0);
    QWidget* activityCard = makeCard(tr("Band activity"), &m_activitySub, m_activityStack, {m_cqChip, m_bpChip, m_clearChip});
    m_activityTitle = activityCard->findChild<QLabel*>(QStringLiteral("ft8CardTitle"));

    m_qso = makeTable(bodyWidget());
    // The operator's column widths: a drag marks the table (the Message column stops following the pane) and
    // saves, after 500 ms of quiet and when the window hides.
    m_colTimer = new QTimer(this);
    m_colTimer->setSingleShot(true);
    m_colTimer->setInterval(500);
    connect(m_colTimer, &QTimer::timeout, this, &Ft8PocDialog::saveColumnWidths);
    for (QTableWidget* t : {m_activity, m_qso}) {
        connect(t->horizontalHeader(), &QHeaderView::sectionResized, this, [this, t](int column, int, int) {
            if (m_columnsBusy > 0 || t->isColumnHidden(column)) return;
            t->setProperty("ft8UserCols", true);
            m_colTimer->start();
        });
    }
    // Ours (Paul, 2026-12-12): a Clear chip of the pane's own, at its top right as Band activity's is. It erases
    // this pane only; WSJT-X reaches it through the one Erase button (right-click, or the alternate behavior).
    m_qsoClearChip = new QToolButton(bodyWidget());
    m_qsoClearChip->setObjectName(QStringLiteral("ft8RxClearChip"));
    m_qsoClearChip->setText(tr("Clear"));
    m_qsoClearChip->setProperty("chip", true);
    m_qsoClearChip->setToolTip(tr("Erase the RX Frequency pane."));
    connect(m_qsoClearChip, &QToolButton::clicked, this, &Ft8PocDialog::eraseQso);
    QWidget* qsoCard = makeCard(tr("RX Frequency"), &m_qsoSub, m_qso, {m_qsoClearChip});
    updateRxSubtitle();
    m_waterfall->setRxOffset(m_model->config().decoder.rxOffsetHz);
    m_waterfall->setClicksEnabled(!m_model->config().decoder.disableWaterfallClicks);
    m_waterfall->setLabelDoubleClickEnabled(m_model->config().decoder.labelDoubleClick);
    connect(m_waterfall, &Ft8WaterfallWidget::rxOffsetClicked, this, &Ft8PocDialog::onRxOffsetClicked);
    // Shift-click / right-click: Tx only; Ctrl-click: both (CPlotter::mouseReleaseEvent). Not applied while
    // the Tx offset box is disabled (setFreq4).
    connect(m_waterfall, &Ft8WaterfallWidget::txOffsetClicked, this, [this](int hz) {
        if (m_qsoPanel->txOffsetEditable()) {
            m_qsoPanel->setTxOffset(hz);
        }
    });
    // A double-clicked callsign label: its decode, double-clicked as in Band activity (Paul, 2026-12-11).
    connect(m_waterfall, &Ft8WaterfallWidget::labelDoubleClicked, this, &Ft8PocDialog::onLabelDoubleClicked);
    connect(m_waterfall, &Ft8WaterfallWidget::rxTxOffsetClicked, this, [this](int hz) {
        onRxOffsetClicked(hz);
        if (m_qsoPanel->txOffsetEditable()) {
            m_qsoPanel->setTxOffset(hz);
        }
    });

    // Highlighting: the LoTW users list (cached, refreshed weekly) and the log color the decodes that arrive
    // after they change. As in WSJT-X (its Rescan only rereads the log), rows already shown keep their colors:
    // redrawing a few thousand rows held the event loop for 9-14 s on Paul's Mac (2026-12-19).
    m_lotw = new Ft8LotwUsers(this);
    m_lotw->load(m_model->config().highlight.lotwUrl);

    auto* top = new QSplitter(Qt::Horizontal, bodyWidget());
    top->addWidget(waterfallCard);
    top->addWidget(mapCard);
    top->setStretchFactor(0, 3);
    top->setStretchFactor(1, 2);
    auto* bottom = new QSplitter(Qt::Horizontal, bodyWidget());
    bottom->addWidget(activityCard);
    bottom->addWidget(qsoCard);
    bottom->setStretchFactor(0, 3);
    bottom->setStretchFactor(1, 2);
    auto* panes = new QSplitter(Qt::Vertical, bodyWidget());
    panes->addWidget(top);
    panes->addWidget(bottom);
    panes->setStretchFactor(0, 1);
    panes->setStretchFactor(1, 1);
    for (QSplitter* s : {top, bottom, panes}) {
        s->setChildrenCollapsible(false);
        s->setHandleWidth(8);
    }
    root->addWidget(panes, 1);
    m_topSplit = top;
    m_paneSplit = panes;
    m_splitTimer = new QTimer(this);
    m_splitTimer->setSingleShot(true);
    m_splitTimer->setInterval(500);
    connect(m_splitTimer, &QTimer::timeout, this, &Ft8PocDialog::saveSplitters);
    for (QSplitter* s : {top, panes})
        connect(s, &QSplitter::splitterMoved, m_splitTimer, qOverload<>(&QTimer::start));

    // The QSO controls. The engine is attached later (setTxController); without one every transmit
    // control stays off.
    m_qsoPanel = new Ft8QsoPanel(bodyWidget());
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());
    m_waterfall->setTxOffset(m_model->config().transmit.txOffsetHz);
    root->addWidget(m_qsoPanel);
    buildStationControls();
    root->addWidget(buildBottomStrip());
    // The QRZ card: AetherSDR's lookup service, but never for a call heard only in a simulated decode.
    m_qsoPanel->setSimulatedCheck([this](const QString& call) { return m_simCalls.contains(Ft8Message::baseCall(call)); });
    m_qsoPanel->useLookupService();
    connect(m_qsoPanel, &Ft8QsoPanel::sequencingChanged, this, &Ft8PocDialog::onPanelSequencingChanged);
    connect(m_qsoPanel, &Ft8QsoPanel::rxAllChanged, this, &Ft8PocDialog::onPanelSequencingChanged);
    connect(m_qsoPanel, &Ft8QsoPanel::txOffsetChanged, this, &Ft8PocDialog::onPanelTxOffset);
    connect(m_qsoPanel, &Ft8QsoPanel::rxOffsetChanged, this, &Ft8PocDialog::onPanelRxOffset);
    connect(m_qsoPanel, &Ft8QsoPanel::engineSettingsChanged, this, &Ft8PocDialog::pushTxSettings);
    connect(m_qsoPanel, &Ft8QsoPanel::settingsRequested, this, &Ft8PocDialog::openSettings);
    connect(m_qsoPanel, &Ft8QsoPanel::status, this, &Ft8PocDialog::showWarning);
    // What the state label said ("Receiving", "Tx enabled · next: ...") is the slot clock's tooltip.
    connect(m_qsoPanel, &Ft8QsoPanel::stateChanged, this,
            [this](const QString& text, bool) { m_clock->setToolTip(text); });
    connect(m_qsoPanel, &Ft8QsoPanel::logQsoRequested, this, &Ft8PocDialog::onLogQsoRequested);
    // The Fox: the callers list (a double-click or Return queues a Hound; Alt puts it on top), its continent lookup,
    // and the keying gate for the bridge (what an armed Fox sends changes with it).
    connect(m_foxCallers, &Ft8FoxCallersTable::houndActivated, m_qsoPanel,
            [this](const QString& call, bool top) { m_qsoPanel->foxSelectHound(call, top); });
    connect(m_qsoPanel, &Ft8QsoPanel::foxChanged, this, &Ft8PocDialog::refreshFox);
    m_qsoPanel->setFoxContinent([this](const QString& call) {
        const DxccEntity* e = m_cty ? m_cty->entityForCallsign(call) : nullptr;
        return e ? e->continent : QString();
    });
    // The QRZ card's country line works without a QRZ record: cty.dat's country and continent.
    m_qsoPanel->setCountryLookup([this](const QString& call) {
        const DxccEntity* e = m_cty ? m_cty->entityForCallsign(call) : nullptr;
        return e ? std::make_pair(e->name, e->continent) : std::pair<QString, QString>();
    });
    Ft8QsoPanel::gateDecodeTable(
        m_foxCallers, [] { return true; },
        [this](QTableWidget* table, int row, const std::shared_ptr<TxController>&) {
            if (const QTableWidgetItem* item = table->item(row, 0)) m_qsoPanel->foxSelectHound(item->text(), false);
        });
    // A double-click on a decode arms Tx while QuickCall is on: the bridge gets it as a keying control.
    for (QTableWidget* t : {m_activity, m_qso}) {
        Ft8QsoPanel::gateDecodeTable(
            t, [this] { return m_model->config().transmit.quickCall; },
            [this](QTableWidget* table, int row, const std::shared_ptr<TxController>& controller) {
                onDecodeDoubleClicked(table, row, controller);
            });
    }
    m_activity->setAccessibleName(tr("FT8 Band activity"));
    m_qso->setAccessibleName(tr("FT8 RX Frequency"));
    m_waterfall->setObjectName(QStringLiteral("ft8Waterfall"));
    m_map->setObjectName(QStringLiteral("ft8Map"));
    m_activitySub->setAccessibleName(tr("FT8 Band activity summary"));
    m_qsoSub->setAccessibleName(tr("FT8 RX Frequency summary"));
    m_waterfallSub->setAccessibleName(tr("FT8 waterfall summary"));
    m_mapSub->setAccessibleName(tr("FT8 map summary"));
    connect(m_activity, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int) { onDecodeDoubleClicked(m_activity, row); });
    connect(m_qso, &QTableWidget::cellDoubleClicked, this,
            [this](int row, int) { onDecodeDoubleClicked(m_qso, row); });
    // Any key or click in this window is an operator action: it resets the Tx watchdog
    // (the event filter of mainwindow.cpp:4339-4346).
    qApp->installEventFilter(this);
    // Space (PTT hold) and T (MOX toggle) do nothing in this window. Installed after MainWindow's own
    // application filter, so it runs before it (Ft8KeyGuard.h).
    qApp->installEventFilter(new Ft8KeyGuard(this));

    connect(m_model, &Ft8Jt9PocModel::inputLevel, m_meter, &Ft8InputMeter::setLevel);
    setProperty(kBlocksKeyboardKeyingProperty, true);   // no Space PTT / CW key shortcuts while this window is active
    connect(m_band, &QComboBox::activated, this, &Ft8PocDialog::onBandActivated);
    connect(m_mode, &QComboBox::activated, this, &Ft8PocDialog::onModeActivated);
    connect(m_model, &Ft8Jt9PocModel::runningChanged, this, &Ft8PocDialog::onRunningChanged);
    connect(m_model, &Ft8Jt9PocModel::statusChanged, this, &Ft8PocDialog::showWarning);
    connect(m_model, &Ft8Jt9PocModel::slotStarted, this, &Ft8PocDialog::onSlotStarted);
    connect(m_model, &Ft8Jt9PocModel::decoded, this, &Ft8PocDialog::onDecoded);
    connect(m_model, &Ft8Jt9PocModel::stageFinished, this, &Ft8PocDialog::onStageFinished);
    // Live map: the slot just decoded to the end replaces the one shown.
    connect(m_model, &Ft8Jt9PocModel::slotDecodesFinal, this, [this](qint64 slotStartMs) {
        m_liveSlotMs = slotStartMs;
        refreshMap();
    });
    // A map double-click: the shared map reports a press on a marker (markerClicked); the double-click that follows
    // is caught in eventFilter, before the map would zoom on it.
    connect(m_map, &MapDisplayWidget::markerClicked, this, [this](const MapDisplayWidget::Marker& m) {
        if (heardByView()) return;   // a receiver has no decode here
        m_mapPressCall = m.tooltip.section(QLatin1Char(' '), 0, 0).trimmed();   // refreshMap's "CALL  -10 dB\n..."
        m_mapPressMs = QDateTime::currentMSecsSinceEpoch();
    });
    connect(m_model, &Ft8Jt9PocModel::replayChanged, this, &Ft8PocDialog::onReplayChanged);
    connect(m_model, &Ft8Jt9PocModel::replayFinished, this, [this](int files, int decodes, const QString& note) {
        m_lastReplayNote = note;
        showWarning(tr("Replay finished: %1 file(s), %2 decode(s)").arg(files).arg(decodes));
    });
    m_alertPlayer = new Ft8AlertPlayer(this);
    connect(m_model, &Ft8Jt9PocModel::stageFinished, this, [this] { playAlert(m_alertGate.finish()); });
    connect(m_model, &Ft8Jt9PocModel::spectrumLine, this, [this](qint64 utcMs, const QVector<float>& db) {
        // Paused while transmitting (Paul, 2026-12-11): what comes back then is our own signal. WSJT-X's waterfall
        // stops because no audio reaches it; here the line is dropped and the waterfall leaves the time out.
        if (txBusy() || m_model->isTxActive()) {
            m_waterfall->pauseForTransmit();
            return;
        }
        m_waterfall->addLine(utcMs, db, Ft8Jt9PocModel::kSpecBinHz);
    });

    m_udp = new Ft8UdpServer(this);
    m_udp->setConfig(m_model->config().network);
    connect(m_udp, &Ft8UdpServer::clearRequested, this, &Ft8PocDialog::onUdpClear);
    connect(m_udp, &Ft8UdpServer::highlightRequested, this, &Ft8PocDialog::onUdpHighlight);
    connect(m_udp, &Ft8UdpServer::locationRequested, this, &Ft8PocDialog::onUdpLocation);
    connect(m_udp, &Ft8UdpServer::replyRequested, this, &Ft8PocDialog::onUdpReply);
    connect(m_udp, &Ft8UdpServer::haltTxRequested, this, &Ft8PocDialog::onUdpHaltTx);
    connect(m_udp, &Ft8UdpServer::freeTextRequested, this, &Ft8PocDialog::onUdpFreeText);
    connect(m_udp, &Ft8UdpServer::configureRequested, this, &Ft8PocDialog::onUdpConfigure);
    connect(m_udp, &Ft8UdpServer::error, this, &Ft8PocDialog::showWarning);
    connect(m_model, &Ft8Jt9PocModel::decodingChanged, this, &Ft8PocDialog::sendUdpStatus);

    // Logging: the keychain secrets, and what an accepted QSO does (Ft8QsoLogger).
    m_secrets = new Ft8LogSecrets(createDefaultKiwiSdrCredentialStore(), this);
    m_secrets->load();
    m_logger = new Ft8QsoLogger(this);
    m_logger->setUdp(m_udp);
    m_logger->setSecrets(m_secrets);
    m_cabrillo = new Ft8CabrilloLog;
    m_logger->setCabrillo(m_cabrillo);
    m_logger->setWorkedSink([this](const Ft8LogQso& q) {
        if (!m_dxcc) return;
        QsoRecord rec;   // what AdifParser would read from the record: FT8 and FT4 are DATA
        rec.callsign = q.call.toUpper();
        rec.band = q.band.toLower();
        rec.modeGroup = QStringLiteral("DATA");
        rec.mode = q.mode.toUpper();   // FT8 or FT4, for Highlight by Mode
        rec.gridsquare = q.grid.left(4).toUpper();
        rec.qsoDate = q.on.date();
        m_dxcc->addQso(rec);
    });
    // The app's ADIF log (SpotHub > Display): a logged QSO is added to it too (Logging::addToAppLog).
    m_logger->setAppLogSource([] { return AppSettings::instance().value(QStringLiteral("DxccAdifFilePath"), QString()).toString(); });
    connect(m_logger, &Ft8QsoLogger::warning, this, &Ft8PocDialog::showWarning);
    applyLoggingConfig();
    // WSJT-X reads its own wsjtx_log.adi into worked-before at startup (WorkedBefore.cpp); so does the tool.
    if (m_dxcc) {
        m_dxcc->enableWorkedBefore();
        m_dxcc->loadOwnLog(m_logger->logPath());
    }

    m_psk = new Ft8PskReporterSpotter(this);
    m_psk->setConfig(m_model->config().pskReporter);
    {
        const QString version = QCoreApplication::applicationVersion().isEmpty()
                                    ? QStringLiteral("dev") : QCoreApplication::applicationVersion();
        m_psk->setProgramInfo(QStringLiteral("AetherSDR %1 FT8 (jt9)").arg(version));
    }
    connect(m_psk, &Ft8PskReporterSpotter::error, this, &Ft8PocDialog::showWarning);

    m_timer = new QTimer(this);
    m_timer->setInterval(250);
    connect(m_timer, &QTimer::timeout, this, &Ft8PocDialog::tick);
    m_timer->start();

    applyMyGrid();
    applyDisplayConfig();
    rebuildBandCombo();
    setMapNear(true);
    onRunningChanged(m_model->isRunning());
    refreshSlice();
    tick();
}

Ft8PocDialog::~Ft8PocDialog()
{
    if (m_txCtl) {
        m_txCtl->shutdown();
    }
    flushSave();
    delete m_cabrillo;   // the logger that holds it is a child, already gone or going: it is not used again
    m_cabrillo = nullptr;
}

void Ft8PocDialog::setTxController(Ft8TxController* ctl)
{
    m_txCtl = ctl;
    m_txPort = ctl ? std::make_unique<Ft8TxControllerPort>(ctl) : nullptr;
    m_qsoPanel->setPort(m_txPort.get());
    if (!ctl) {
        return;
    }
    ctl->setMessageProvider([panel = QPointer<Ft8QsoPanel>(m_qsoPanel)] {
        return panel ? panel->nextMessage() : QString();
    });
    ctl->setSlice(m_model->slice());
    // The state label shows every status; the header warns of the engine's refusals and faults only.
    connect(ctl, &Ft8TxController::statusChanged, this,
            [this](const QString& text, Ft8TxController::Level level) {
                m_qsoPanel->onEngineStatus(text);
                if (level == Ft8TxController::Level::Warning) showWarning(text);
            });
    connect(ctl, &Ft8TxController::enabledChanged, m_qsoPanel, &Ft8QsoPanel::onEnabledChanged);
    connect(ctl, &Ft8TxController::tuningChanged, m_qsoPanel, &Ft8QsoPanel::onTuningChanged);
    connect(ctl, &Ft8TxController::overStarted, this,
            [this](const QString& message, qint64 slotStartMs) {
                noteMyOver(slotStartMs);
                noteTransmitted(message);
                m_qsoPanel->onOverStarted(message);
            });
    connect(ctl, &Ft8TxController::overFinished, this,
            [this](const QString&, bool) { m_qsoPanel->onOverFinished(); });
    // (A stop that is a fault or a watchdog has already been warned of, by its Warning status.)
    connect(ctl, &Ft8TxController::stopped, this,
            [this](const QString&, Ft8TxController::StopKind) { m_qsoPanel->onStopped(); });
    // The decoder skips our Tx slots at once, not when the radio's own report arrives.
    connect(ctl, &Ft8TxController::transmittingChanged, this, [this](bool on) { m_model->setTxActive(on); });
    pushTxSettings();
}

// A message keyed (MainWindow::guiUpdate at PTT on, mainwindow.cpp:8185-8200): to ALL.TXT always (a Fox's plan
// "m1|m2|..." one line per message, as writeFoxTxMsgs writes them, :15063-15070), and to the Rx Frequency pane
// with "Tx messages to Rx frequency window", except for a Fox (displayTransmittedText, displaytext.cpp:699-739:
// "hhmmss  Tx      1554 ~  message" in the Transmitted message color). Tune is not a message (keyTune emits no
// overStarted).
void Ft8PocDialog::noteTransmitted(const QString& message)
{
    const int txHz = m_qsoPanel->txOffset();
    SliceModel* slice = m_model->slice();
    const double dialMhz = slice ? slice->frequency() : 0.0;
    const bool fox = activityNow() == Ft8SpecOp::Fox;
    const QStringList parts = fox ? message.split(QLatin1Char('|'), Qt::SkipEmptyParts) : QStringList{message};
    for (const QString& part : parts) m_model->saveTransmitted(part.trimmed(), txHz, dialMhz);
    if (fox || !m_model->config().display.txToRxPane) return;
    const QString now = QDateTime::currentDateTimeUtc().toString(QStringLiteral("hhmmss"));
    const int row = addRow(m_qso, m_qso->rowCount(),
                           {now, tr("Tx"), QString(), QString::number(txHz), message.trimmed(), QString(), QString(), QString()},
                           QColor(), false);
    // set_colours with the one type Highlight::Tx: the "Transmitted message" rule's color when it is enabled.
    Ft8Highlight hl;
    for (const auto& rule : m_model->config().highlight.rules)
        if (rule.key == QLatin1String("tx") && rule.enabled) {
            hl.matched = true;
            hl.key = rule.key;
            hl.color = rule.color;
        }
    applyHighlight(m_qso, row, hl);
    if (QTableWidgetItem* first = m_qso->item(row, 0)) first->setData(kTxRowRole, true);
}

// What the engine reads at its next over, from the settings and the QSO panel.
void Ft8PocDialog::pushTxSettings()
{
    if (!m_txCtl) {
        return;
    }
    const Ft8PocConfig& cfg = m_model->config();
    Ft8TxController::Settings st = m_txCtl->settings();
    st.mode = Ft8ModeInfo::fromName(cfg.decoder.mode);
    st.myCall = m_model->myCall();
    st.txFreqHz = m_qsoPanel->txOffset();
    st.txFirst = m_qsoPanel->txFirst();
    st.outAttenuation = m_qsoPanel->outAttenuation();
    st.txDelayS = cfg.transmit.txDelayS;
    st.watchdogMinutes = cfg.transmit.watchdogMinutes;
    st.tuneWatchdog = cfg.transmit.tuneWatchdog;
    st.tuneWatchdogS = cfg.transmit.tuneWatchdogS;
    st.toolDir = QFileInfo(m_model->jt9Path()).absolutePath();
    st.encoder = cfg.transmit.encoder;
    st.fox = activityNow() == Ft8SpecOp::Fox;   // a Fox's over is the plan "m1|m2|...", sent as foxgen's sum
    m_txCtl->setSettings(st);
}

void Ft8PocDialog::startMonitoringAtOpen()
{
    startHeardBy();
    if (m_model->isRunning()) {
        return;
    }
    startMonitoring();
}

bool Ft8PocDialog::txBusy() const
{
    return m_model->isTransmitting() || (m_txCtl && (m_txCtl->isTransmitting() || m_txCtl->isTuning()));
}

// The panel's persisted boxes and the Tx offset, kept in the config and saved after 500 ms of quiet.
void Ft8PocDialog::onPanelSequencingChanged()
{
    Ft8PocConfig cfg = m_model->config();
    m_qsoPanel->collect(cfg.transmit);
    m_qsoPanel->collect(cfg.fox);
    m_model->setConfig(cfg);
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

void Ft8PocDialog::onPanelTxOffset(int hz)
{
    m_waterfall->setTxOffset(hz);
    onPanelSequencingChanged();
    sendUdpStatus();
}

void Ft8PocDialog::onPanelRxOffset(int hz)
{
    if (hz != m_model->config().decoder.rxOffsetHz) {
        onRxOffsetClicked(hz);
    }
}

void Ft8PocDialog::onDecodeDoubleClicked(QTableWidget* table, int row)
{
    const QTableWidgetItem* first = table->item(row, 0);
    const QVariant v = first ? first->data(kDecodeRole) : QVariant();
    if (!v.isValid()) {
        return;   // a slot separator
    }
    m_qsoPanel->onDecodeDoubleClicked(seqDecode(v.value<Ft8PocDecode>(), true), QGuiApplication::keyboardModifiers());
}

void Ft8PocDialog::onDecodeDoubleClicked(QTableWidget* table, int row, const std::shared_ptr<TxController>& controller)
{
    const QTableWidgetItem* first = table->item(row, 0);
    const QVariant v = first ? first->data(kDecodeRole) : QVariant();
    if (!v.isValid()) {
        return;   // a slot separator
    }
    m_qsoPanel->onDecodeDoubleClicked(seqDecode(v.value<Ft8PocDecode>(), true), Qt::NoModifier, controller);
}

// The decode a waterfall label names (its slot, its sender, its offset; the newest if it was heard twice), double-
// clicked as its Band activity row would be: DX Call, the messages, the offsets, and Enable TX only as the Settings
// option for a double-click on a call says. A simulated decode never arms (the panel's own rule).
void Ft8PocDialog::onLabelDoubleClicked(qint64 slotStartMs, const QString& call, int hz)
{
    for (auto it = m_kept.crbegin(); it != m_kept.crend(); ++it) {
        if (it->slotStartMs != slotStartMs || it->hz != hz) continue;
        const Ft8Message msg = Ft8Message::parse(it->message);
        if (msg.from != call) continue;
        m_qsoPanel->onDecodeDoubleClicked(seqDecode(*it, true), QGuiApplication::keyboardModifiers());
        return;
    }
}

// The station whose marker is under a point of the flat map's viewport (within 10 px; the map repeats sideways, so the
// copies a world-width away count too), or empty. Only the stations the map shows now.
QString Ft8PocDialog::mapStationAt(QWidget* where, const QPoint& pos) const
{
    auto* qgv = m_map->findChild<QGVMap*>();
    if (!qgv || !qgv->isVisible() || where != qgv->geoView()->viewport()) return {};
    const QGVProjection* proj = qgv->getProjection();
    if (!proj) return {};
    const double worldWidth = proj->boundaryProjRect().width();
    constexpr int kHitPx = 10;
    QString best;
    int bestSq = kHitPx * kHitPx + 1;
    for (const QString& call : m_mapShown) {
        const auto st = m_stations.constFind(call);
        if (st == m_stations.cend()) continue;
        const QPointF p = proj->geoToProj(QGV::GeoPos(st->lat, st->lon));
        for (int k = -1; k <= 1; ++k) {
            const QPoint at = qgv->geoView()->mapFromScene(p + QPointF(k * worldWidth, 0));
            const int dx = at.x() - pos.x(), dy = at.y() - pos.y();
            if (dx * dx + dy * dy < bestSq) {
                bestSq = dx * dx + dy * dy;
                best = call;
            }
        }
    }
    return best;
}

// A station double-clicked on the map: its latest decode that reached the map (never a simulated one), worked as
// its Band activity line would be.
void Ft8PocDialog::onMapStationDoubleClicked(const QString& call)
{
    for (auto it = m_kept.crbegin(); it != m_kept.crend(); ++it) {
        if (!it->toMap()) continue;
        if (Ft8Message::parse(it->message).from != call) continue;
        m_qsoPanel->onDecodeDoubleClicked(seqDecode(*it, true), QGuiApplication::keyboardModifiers());
        return;
    }
}

// WSJT-X's keyPressEvent (mainwindow.cpp:3833), for this window only: it sees a key only while it is
// the active window, and only when no child took it.
void Ft8PocDialog::keyPressEvent(QKeyEvent* event)
{
    if (m_qsoPanel->handleKey(event)) {
        event->accept();
        return;
    }
    CanonWindow::keyPressEvent(event);
}

bool Ft8PocDialog::eventFilter(QObject* watched, QEvent* event)
{
    if (event->type() == QEvent::Resize && m_activity && m_qso) {
        for (QTableWidget* t : {m_activity, m_qso})
            if (watched == t->viewport()) fitMessageColumn(t);
    }
    // A double-click on a station marker on the map (Settings, the same option as the waterfall's; default off): the
    // station's latest decode, worked as its Band activity line. The map itself would zoom on a double-click; on a
    // marker it does not. A real mouse double-click only (the bridge's are not spontaneous).
    if (event->type() == QEvent::MouseButtonDblClick && event->spontaneous() && m_map && !heardByView()
        && m_model->config().decoder.labelDoubleClick && !m_model->config().decoder.disableWaterfallClicks) {
        auto* w = qobject_cast<QWidget*>(watched);
        const auto* me = static_cast<QMouseEvent*>(event);
        if (w && (w == m_map || m_map->isAncestorOf(w)) && me->button() == Qt::LeftButton) {
            // The flat map: which of our stations is under the pointer, from where each is drawn (the shared map
            // reports no marker presses here). The globe: the press it reported (markerClicked) just before.
            QString call = mapStationAt(w, me->position().toPoint());
            if (call.isEmpty() && !m_mapPressCall.isEmpty()
                && QDateTime::currentMSecsSinceEpoch() - m_mapPressMs <= QApplication::doubleClickInterval() + 100)
                call = m_mapPressCall;
            m_mapPressCall.clear();
            if (!call.isEmpty()) {
                onMapStationDoubleClicked(call);
                return true;   // not a zoom
            }
        }
    }
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress) && m_txPort) {
        const auto* w = qobject_cast<QWidget*>(watched);
        if (w && w->window() == this) {
            m_txPort->noteOperatorAction();
        }
    }
    return CanonWindow::eventFilter(watched, event);
}

void Ft8PocDialog::flushSave()
{
    if (!m_saveTimer || !m_saveTimer->isActive()) return;
    m_saveTimer->stop();
    m_pendingSave.save();
}

// The header bar: as tall as the window's close button, with the two badges (the special operating activity and the
// warning). Empty space in it moves the window (CanonWindow::mousePressEvent). Built before anything that can warn.
QWidget* Ft8PocDialog::buildHeaderBar()
{
    auto* bar = new QWidget(bodyWidget());
    bar->setObjectName(QStringLiteral("ft8Header"));
    bar->setFixedHeight(30);   // the close button's 26, and a little air
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    m_specOpChip = new QLabel(bar);
    m_specOpChip->setObjectName(QStringLiteral("ft8Activity"));
    m_specOpChip->setAccessibleName(tr("FT8 special operating activity"));
    m_specOpChip->hide();
    row->addWidget(m_specOpChip);
    m_warning = new WarningChip(bar);
    m_warning->setAccessibleName(tr("FT8 warning"));
    row->addWidget(m_warning);
    row->addStretch(1);
    row->addWidget(new WsjtxCreditLabel(bar));   // right-justified, against the close button
    row->addSpacing(40);   // clear of the window's close button
    return bar;
}

// The band and the mode (row 0 of the QSO panel's left grid, placed by the panel), File and Settings (the bottom
// strip's left end). Created here: their signals and tooltips are the window's.
void Ft8PocDialog::buildStationControls()
{
    // The band selector: tunes the slice and sets DIGU.
    m_band = new QComboBox(bodyWidget());
    m_band->setObjectName(QStringLiteral("ft8BandCombo"));
    m_band->setMinimumContentsLength(6);   // narrow: it must not widen the left grid
    m_band->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    const QString bandTip = tr("Tune the slice to a working frequency and set its mode to DIGU. "
                               "The list is the Frequencies page's, for the IARU region on the Station page.");
    m_band->setToolTip(bandTip);
    m_band->setProperty("baseTip", bandTip);   // updateBandOffList adds the off-list line
    connect(m_band, &QComboBox::currentIndexChanged, this, [this] { updateBandOffList(); });
    m_mode = new QComboBox(bodyWidget());
    m_mode->setObjectName(QStringLiteral("ft8Mode"));
    m_mode->addItems({QStringLiteral("FT8"), QStringLiteral("FT4")});
    m_mode->setCurrentText(Ft8ModeInfo::name(m_model->mode()));
    m_mode->setToolTip(tr("Mode: FT8 (15 s slots) or FT4 (7.5 s slots). Switching retunes to the new mode's "
                          "frequency on the same band, as WSJT-X does."));
    m_fileBtn = new QPushButton(tr("File"), bodyWidget());
    m_fileBtn->setObjectName(QStringLiteral("ft8FileBtn"));
    m_fileBtn->setAutoDefault(false);
    m_fileBtn->setToolTip(tr("Decode saved slot .wav files (WSJT-X's File > Open); Tx is off while it runs."));
    {
        auto* menu = new QMenu(m_fileBtn);
        menu->addAction(tr("Open..."), this, [this] { openReplayFile(false); });
        menu->addAction(tr("Decode remaining files in directory..."), this, [this] { openReplayFile(true); });
        menu->addAction(tr("Open folder..."), this, [this] { openReplayFolder(); });
        menu->addSeparator();
        // WSJT-X's File menu: Contest Log, Export Cabrillo log, Reset Cabrillo log (mainwindow.cpp:4870, 11991, 11971).
        menu->addAction(tr("Contest log..."), this, [this] { showCabrilloLog(); });
        menu->addAction(tr("Export Cabrillo log..."), this, [this] { exportCabrillo(); });
        menu->addAction(tr("Reset Cabrillo log..."), this, [this] { resetCabrillo(); });
        menu->addAction(tr("Fox log..."), this, [this] { showFoxLog(); });   // on_fox_log_action_triggered (4853)
        menu->addSeparator();
        // WSJT-X's File > Open log directory (mainwindow.cpp:12021-12024): the folder of ALL.TXT and wsjtx_log.adi
        // (ours: Ft8Saver::allTxtDir, where the QSO logger writes too).
        auto* logDir = menu->addAction(tr("Open log directory"), this, [this] {
            const QString dir = Ft8Saver::allTxtDir(m_model->config().saving);
            QDir().mkpath(dir);
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        });
        logDir->setObjectName(QStringLiteral("ft8OpenLogDir"));
        // jt9's scratch folder for the slot in progress (not WSJT-X's: it has no such item).
        m_outputAction = menu->addAction(tr("Show jt9 working folder"), this, [this] {
            if (!m_model->outputDir().isEmpty()) QDesktopServices::openUrl(QUrl::fromLocalFile(m_model->outputDir()));
        });
        // Where ALL.TXT and the slot files go: the folder while decoding, the saved one otherwise.
        connect(menu, &QMenu::aboutToShow, this, [this, logDir] {
            logDir->setToolTip(Ft8Saver::allTxtDir(m_model->config().saving));
            const QString dir = m_model->outputDir();
            m_outputAction->setEnabled(!dir.isEmpty());
            m_outputAction->setToolTip(dir.isEmpty() ? tr("Nothing is written while decoding is stopped") : dir);
        });
        menu->addSeparator();
        auto* about = menu->addAction(tr("About FT8/FT4..."), this, [this] { showAboutFt8(this); });
        about->setObjectName(QStringLiteral("ft8AboutAction"));
        m_fileBtn->setMenu(menu);
    }
    m_settingsBtn = new QPushButton(tr("Settings"), bodyWidget());
    m_settingsBtn->setObjectName(QStringLiteral("ft8SettingsBtn"));
    m_settingsBtn->setToolTip(tr("My call and grid, decoder, waterfall range and the rest"));
    m_settingsBtn->setAccessibleName(tr("FT8 settings"));
    connect(m_settingsBtn, &QPushButton::clicked, this, &Ft8PocDialog::openSettings);
    for (QWidget* w : {static_cast<QWidget*>(m_fileBtn), static_cast<QWidget*>(m_settingsBtn)}) {
        w->setProperty("compact", true);
        w->setSizePolicy(QSizePolicy::Fixed, w->sizePolicy().verticalPolicy());
    }
    m_qsoPanel->setStationControls(m_band, m_mode);
}

// The bottom strip, along the window's foot: File and Settings at the left; Pwr, the input level meter, the slot
// clock and the Tx watchdog at the right. Pwr and the watchdog are the QSO panel's (it keeps their logic); they are moved in here.
QWidget* Ft8PocDialog::buildBottomStrip()
{
    auto* strip = new QWidget(bodyWidget());
    strip->setObjectName(QStringLiteral("ft8BottomStrip"));
    auto* row = new QHBoxLayout(strip);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(10);
    // File and Settings at the left (Paul, 2026-12-11), the meters at the right.
    m_fileBtn->setParent(strip);
    m_settingsBtn->setParent(strip);
    row->addWidget(m_fileBtn);
    row->addWidget(m_settingsBtn);
    row->addStretch(1);
    QWidget* pwr = m_qsoPanel->powerControl();
    pwr->setParent(strip);
    row->addWidget(pwr);
    pwr->show();
    // Rx: the receive audio's gain, which sets the meter's level (ours; WSJT-X leaves it to the sound card, so a
    // Flex user moved the DAX slider, which this window's audio does not pass through). Right is more gain.
    {
        auto* box = new QWidget(strip);
        box->setObjectName(QStringLiteral("ft8RxGainBox"));
        auto* lay = new QHBoxLayout(box);
        lay->setContentsMargins(0, 0, 0, 0);
        lay->setSpacing(4);
        auto* label = new QLabel(tr("Rx"), box);
        m_rxGain = new QSlider(Qt::Horizontal, box);
        m_rxGain->setObjectName(QStringLiteral("ft8RxGain"));
        m_rxGain->setAccessibleName(tr("Rx audio gain"));
        m_rxGain->setFixedWidth(100);
        m_rxGain->setRange(Ft8PocConfig::Decoder::kMinRxGainDb, Ft8PocConfig::Decoder::kMaxRxGainDb);
        m_rxGain->setTickPosition(QSlider::TicksBelow);
        m_rxGain->setTickInterval(10);
        m_rxGain->setToolTip(tr("Adjust Rx audio level: what the decoder hears and the meter shows.\n"
                                "About 30 dB with only noise; red on the meter means the peaks may clip."));
        m_rxGainValue = new QLabel(box);
        m_rxGainValue->setObjectName(QStringLiteral("ft8RxGainValue"));
        m_rxGainValue->setMinimumWidth(m_rxGainValue->fontMetrics().horizontalAdvance(QStringLiteral("-50")));
        lay->addWidget(label);
        lay->addWidget(m_rxGain);
        lay->addWidget(m_rxGainValue);
        row->addWidget(box);
        showRxGain();
        connect(m_rxGain, &QSlider::valueChanged, this, &Ft8PocDialog::onRxGainMoved);
    }
    m_meter = new Ft8InputMeter(strip);
    row->addWidget(m_meter);
    m_clock = new Ft8SlotClock(strip);
    m_clock->setObjectName(QStringLiteral("ft8SlotClock"));
    m_clock->setMode(m_model->mode());
    m_clock->setStages(m_model->stageSeconds());
    row->addWidget(m_clock);
    QLabel* watchdog = m_qsoPanel->watchdogLabel();
    watchdog->setParent(strip);   // hidden until the watchdog is running (Ft8QsoPanel::refreshState)
    row->addWidget(watchdog);
    m_qsoPanel->refreshState();
    return strip;
}

// A real problem: shown in the header chip (the whole text in its tooltip), and logged. Routine status
// (listening, stopped, where the files go) is not shown anywhere. An empty text clears the chip.
void Ft8PocDialog::showWarning(const QString& text)
{
    if (!text.isEmpty()) qCInfo(lcFt8Poc).noquote() << "warning:" << text;
    m_warning->setFullText(text);
}

QString Ft8PocDialog::warningText() const
{
    return m_warning->fullText();
}

QWidget* Ft8PocDialog::makeCard(const QString& title, QLabel** subtitle, QWidget* content,
                                const QList<QWidget*>& headerRight)
{
    auto* card = new QFrame(bodyWidget());
    card->setObjectName(QStringLiteral("ft8Card"));
    auto* v = new QVBoxLayout(card);
    v->setContentsMargins(10, 8, 10, 10);
    v->setSpacing(6);
    auto* head = new QHBoxLayout;
    auto* t = new QLabel(title, card);
    t->setObjectName(QStringLiteral("ft8CardTitle"));
    head->addWidget(t);
    auto* sub = new QLabel(card);
    sub->setObjectName(QStringLiteral("ft8CardSub"));
    head->addWidget(sub);
    head->addStretch();
    for (QWidget* w : headerRight) head->addWidget(w);
    v->addLayout(head);
    v->addWidget(content, 1);
    if (subtitle) *subtitle = sub;
    return card;
}

namespace {
// The first pane's share of a splitter, in thousandths, kept off the extremes so a state saved at
// one window size can never leave a pane squeezed away at another.
constexpr int kMinShare = 150;
constexpr int kMaxShare = 850;
const char kTopSplitKey[] = "Ft8PocDialogSplitTop";
const char kPaneSplitKey[] = "Ft8PocDialogSplitPanes";
}

void Ft8PocDialog::showEvent(QShowEvent* event)
{
    CanonWindow::showEvent(event);
    // After the first layout has settled; a splitter sized before then has no real extent.
    if (!m_splitRestored)
        QTimer::singleShot(0, this, &Ft8PocDialog::restoreSplitters);
}

void Ft8PocDialog::restoreSplitters()
{
    if (m_splitRestored) return;
    m_splitRestored = true;
    const auto apply = [](QSplitter* s, const char* key) {
        const int share = AppSettings::instance().value(QLatin1String(key), 0).toInt();
        if (share <= 0) return;   // nothing saved: the stretch factors' layout stands
        const QList<int> now = s->sizes();
        const int total = now.value(0) + now.value(1);
        if (total <= 0) return;
        const int first = total * std::clamp(share, kMinShare, kMaxShare) / 1000;
        s->setSizes({first, total - first});
    };
    apply(m_topSplit, kTopSplitKey);
    apply(m_paneSplit, kPaneSplitKey);
}

void Ft8PocDialog::saveSplitters()
{
    m_splitTimer->stop();
    if (!m_splitRestored) return;   // never write the constructed layout over the saved one
    const auto store = [](QSplitter* s, const char* key) {
        const QList<int> now = s->sizes();
        const int total = now.value(0) + now.value(1);
        if (total <= 0) return;
        AppSettings::instance().setValue(QLatin1String(key),
            std::clamp(now.value(0) * 1000 / total, kMinShare, kMaxShare));
    };
    store(m_topSplit, kTopSplitKey);
    store(m_paneSplit, kPaneSplitKey);
    AppSettings::instance().save();
}

void Ft8PocDialog::hideEvent(QHideEvent* event)
{
    CanonWindow::hideEvent(event);
    saveSplitters();
    if (m_colTimer && m_colTimer->isActive()) saveColumnWidths();
    flushSave();
    // Closing the window (close button, Escape, Cmd/Ctrl+W) stops decoding, so
    // no jt9 runs unseen; minimizing does not.
    if (!event->spontaneous()) {
        stopHeardBy();
        // Closing the window halts and disables transmit, before anything else, and clears a Reply arm.
        if (m_txCtl) {
            m_txCtl->shutdown();
        }
        m_qsoPanel->dropReplyArm();
        m_model->stop();
    }
}

void Ft8PocDialog::refreshSlice()
{
    tick();
}

void Ft8PocDialog::tick()
{
    SliceModel* s = m_model->slice();
    if (s) {
        m_waterfallSub->setText(tr("audio of Slice %1").arg(s->letter()));
    } else {
        m_waterfallSub->clear();
    }
    syncBandCombo(s);
    if (m_txCtl) {
        m_txCtl->setSlice(s);
    }
    m_qsoPanel->setTxAvailable(s != nullptr, tr("No active slice"));
    if (s) {
        m_qsoPanel->setBand(BandSettings::bandForFrequency(s->frequency()));   // the power memory by band
    }
    m_waterfall->setBand(s ? BandSettings::bandForFrequency(s->frequency()) : QString());   // each slot's band label
    if (m_qsoPanel->foxMode()) {
        // The slot of the last decode is over 16 s after it began: its callers are final (and age on).
        if (m_foxPeriodMs != 0 && QDateTime::currentMSecsSinceEpoch() - m_foxPeriodMs > 16000) {
            m_qsoPanel->foxEndPeriod(m_foxPeriodMs);
            m_foxPeriodMs = 0;
        }
        m_qsoPanel->foxTick();
        m_qsoPanel->setTxAvailable(s != nullptr && !Ft8FoxSequencer::onFtEightFrequency(s->frequency()),
                                   s ? tr("A Fox must be 3 kHz away from the FT8 calling frequencies") : tr("No active slice"));
    }
    m_qsoPanel->onClockTick();
    m_qsoPanel->refreshState();
    m_clock->setTransmitting(m_txCtl && (m_txCtl->isTransmitting() || m_txCtl->isTuning())
                             && m_model->config().transmit.progressRed);
    m_myCall = Ft8Message::baseCall(m_model->myCall());
    // With no My Call nothing can be sent (the Tx controls are off, their tooltips say why). The header said so
    // before the info row went; now the warning chip does, whenever it has nothing else to say.
    if (m_myCall.isEmpty() && warningText().isEmpty()) {
        showWarning(tr("My Call is not set: enter your callsign in Settings before transmitting"));
    }
    m_clock->update();
    if (currentMapBand() != m_mapBand) refreshMap();   // the band changed: its stations at once
    sendUdpStatus();
}

void Ft8PocDialog::applyMyGrid()
{
    const QString grid = m_model->myGrid();
    m_haveHome = MaidenheadLocator::toLatLon(grid, m_homeLat, m_homeLon);
    if (m_haveHome) {
        m_map->setHomePosition(m_homeLat, m_homeLon, m_model->myCall());
        m_map->resetToHome();
    }
    refreshMap();
}

void Ft8PocDialog::openSettings()
{
    Ft8ConfigDialog dlg(m_model->config(), m_model->radioCallsign(), m_model->radioGpsGrid(), this, m_dxcc, m_lotw,
                        nullptr, m_secrets);
    if (dlg.exec() != QDialog::Accepted) return;
    const Ft8PocConfig cfg = dlg.config();
    cfg.save();                              // 1
    applyWaterfallConfig(cfg);               // 2, 3 (and the panel)
    applyDisplayConfig();                    // the Decode Lists and Display settings
    syncFilterChips();                       // CQ/73 follows Highlight 73
    m_clock->setStages(m_model->stageSeconds());   // the decoder's stages
    // Colors, Filters and the Decode Lists apply from the next decode on, as in WSJT-X: no row is drawn again.
    m_saveTimer->stop();                     // the whole config is on disk now
    m_myCall = Ft8Message::baseCall(m_model->myCall());   // 5
    if (m_heardByClient && m_heardByClient->isRunning()
        && Ft8Message::baseCall(m_heardByClient->callsign()) != m_myCall) {
        stopHeardBy();   // a new My Call: its reports, not the old one's
        m_heardBy.clear();
        startHeardBy();
    }
    applyMyGrid();                           // 4: the map home and the call/grid row
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());   // Transmit, Tx Macros
    m_waterfall->setTxOffset(m_qsoPanel->txOffset());
    pushTxSettings();
    rebuildBandCombo();                      // the Frequencies page and the IARU region
    m_udp->setConfig(m_model->config().network);   // the UDP server: a new address restarts it
    applyLoggingConfig();   // also the activity indicator
    m_psk->setConfig(m_model->config().pskReporter);
    updatePskStation(m_lastBand);                  // a new call, grid or antenna
    tick();
}

// The Mode combo: the mode is applied at once (the model drops the slot in progress and decodes the
// next one in it), saved with the debounce, and the dial follows WSJT-X's switch_mode
// (mainwindow.cpp:11662): the same band's best working frequency in the new mode, whenever the
// dial is in a band that has one (WSJT-X has no "on a listed frequency" condition), and never
// while transmitting. The tune goes through tuneRequested like the band selector's, so the
// slice-lock check there applies.
void Ft8PocDialog::onModeActivated(int)
{
    switchMode(m_mode->currentText());
}

bool Ft8PocDialog::switchMode(const QString& name)
{
    if (name == m_model->config().decoder.mode) return true;
    if (txBusy()) {   // WSJT-X disables the Mode menu while transmitting
        m_mode->setCurrentText(m_model->config().decoder.mode);
        return false;
    }
    m_mode->setCurrentText(name);
    SliceModel* s = m_model->slice();
    Ft8PocConfig cfg = m_model->config();
    cfg.decoder.mode = name;
    m_model->setConfig(cfg);
    m_pendingSave = m_model->config();
    m_saveTimer->start();
    applyMode();
    if (!s || txBusy()) return true;
    const int entry = Ft8FrequencyList::bestInBand(m_bandEntries, qint64(std::llround(s->frequency() * 1.0e6)));
    if (entry < 0) return true;
    requestRetune(double(m_bandEntries[entry].hz) / 1.0e6);
    return true;
}

// The one place the window asks for a retune. An armed Enable Tx survives it when the old Tx signal is
// still inside the new waterfall (the engine is told the new dial); a "blind" QSY, which would leave it
// outside, halts and disables Tx (band_changed, mainwindow.cpp:12090-12100). A dial move made anywhere
// else is not announced to the engine and still stops the session at its next key.
void Ft8PocDialog::requestRetune(double mhz)
{
    SliceModel* s = m_model->slice();
    const double oldMhz = s ? s->frequency() : 0.0;
    m_bandPendingMhz = mhz;
    m_bandPendingMs = QDateTime::currentMSecsSinceEpoch();
    emit tuneRequested(mhz, QStringLiteral("DIGU"));
    if (!m_txCtl || oldMhz <= 0.0) {
        return;
    }
    const Ft8PocConfig::Waterfall& w = m_model->config().waterfall;
    const bool wasEnabled = m_txCtl->isEnabled();
    if (!m_txCtl->windowRetuned(oldMhz, mhz, w.startHz, w.endHz - w.startHz) && wasEnabled && !m_txCtl->isEnabled()) {
        showWarning(tr("Tx disabled: the new frequency leaves the Tx offset outside the waterfall"));
    }
}

// Everything that follows the mode: the slot clock, the waterfall's slots and the
// band selector's rows. The decodes already shown stay.
void Ft8PocDialog::applyMode()
{
    const Ft8Mode mode = m_model->mode();
    m_clock->setMode(mode);
    m_clock->setStages(m_model->stageSeconds());
    m_waterfall->setMode(mode);
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());   // FT4: RR73, 7.5 s slots
    updateActivityIndicator();                                                        // Fox and Hound are FT8's
    pushTxSettings();                                                                 // a mode change halts transmit
    rebuildBandCombo();
    sendUdpStatus();
}

void Ft8PocDialog::rebuildBandCombo()
{
    const Ft8PocConfig& cfg = m_model->config();
    int preferred = 0;
    m_bandEntries = Ft8FrequencyList::selectable(
        cfg.frequencies.list, cfg.station.iaruRegion, cfg.decoder.mode,
        QDateTime::currentDateTimeUtc(), &preferred);
    m_band->clear();
    // "Other" is only shown, when the dial is on none of the entries.
    m_band->addItem(tr("Other"), -1);
    if (auto* items = qobject_cast<QStandardItemModel*>(m_band->model()))
        items->item(0)->setEnabled(false);
    for (int i = 0; i < m_bandEntries.size(); ++i) {
        if (i == preferred && preferred > 0) m_band->insertSeparator(m_band->count());
        m_band->addItem(Ft8FrequencyList::label(m_bandEntries[i]), i);
        const QString tip = m_bandEntries[i].description;
        if (!tip.isEmpty()) m_band->setItemData(m_band->count() - 1, tip, Qt::ToolTipRole);
    }
    m_bandPendingMhz = 0;
    syncBandCombo(m_model->slice());
}

// The entry the slice's dial is on, or "Other". Off while transmitting.
void Ft8PocDialog::syncBandCombo(SliceModel* slice)
{
    m_band->setEnabled(slice && !m_model->isTransmitting());
    if (m_model->isRunning() && slice) rememberDial();
    if (m_band->view()->isVisible()) return;   // the operator is choosing
    int entry = -1;
    if (slice) {
        // A selection the radio has not echoed yet stays shown for a moment.
        if (m_bandPendingMhz > 0
            && QDateTime::currentMSecsSinceEpoch() - m_bandPendingMs < 3000
            && std::abs(slice->frequency() - m_bandPendingMhz) > 0.0000005)
            return;
        m_bandPendingMhz = 0;
        entry = Ft8FrequencyList::indexOfDial(m_bandEntries, slice->frequency());
    }
    const int row = m_band->findData(entry);
    if (row >= 0 && row != m_band->currentIndex()) m_band->setCurrentIndex(row);
    updateBandOffList();
}

// "Other" (the dial is on no entry of the list) is shown bold and red, so it is not missed: a property the window's
// sheet styles, re-polished so it follows a theme change too.
void Ft8PocDialog::updateBandOffList()
{
    const bool off = m_band->currentData().toInt() < 0;
    if (m_band->property("offList").toBool() != off) {
        m_band->setProperty("offList", off);
        m_band->style()->unpolish(m_band);
        m_band->style()->polish(m_band);
        m_band->update();
    }
    const QString baseTip = m_band->property("baseTip").toString();
    m_band->setToolTip(off ? baseTip + QLatin1Char('\n')
                                 + tr("The dial is not on a frequency in the list (Settings, Frequencies)")
                           : baseTip);
}

void Ft8PocDialog::onBandActivated(int index)
{
    const QVariant data = m_band->itemData(index);
    SliceModel* s = m_model->slice();
    const int entry = data.isValid() ? data.toInt() : -1;
    // Ignored while transmitting, and with no slice; the selector snaps back.
    if (entry < 0 || entry >= m_bandEntries.size() || !s || txBusy()) {
        syncBandCombo(s);
        return;
    }
    requestRetune(double(m_bandEntries[entry].hz) / 1.0e6);
}

// "Monitor returns to last used frequency" (WSJT-X mainwindow.cpp on_monitorButton_clicked):
// starting puts the slice back on the dial the tool last used.
void Ft8PocDialog::startMonitoring()
{
    showWarning(QString());   // a new start: what it finds wrong is shown afresh
    const Ft8PocConfig::Transmit& t = m_model->config().transmit;
    if (t.monitorLastUsed && t.lastDialHz > 0 && m_model->slice() && !txBusy()) {
        requestRetune(double(t.lastDialHz) / 1.0e6);
    }
    m_model->start();
}

// While decoding, the dial in use is the one starting returns to (WSJT-X keeps
// m_lastMonitoredFrequency up to date while monitoring, mainwindow.cpp:12523).
void Ft8PocDialog::rememberDial()
{
    SliceModel* s = m_model->slice();
    if (!s) return;
    const qint64 hz = qint64(std::llround(s->frequency() * 1.0e6));
    // The slice may still be on its old dial while a start tune is on its way.
    if (hz <= 0 || hz == m_model->config().transmit.lastDialHz || m_bandPendingMhz > 0) return;
    Ft8PocConfig cfg = m_model->config();
    cfg.transmit.lastDialHz = hz;
    m_model->setConfig(cfg);
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

// ---- the waterfall's live look controls -----------------------------------------

namespace {

QSpinBox* panelSpin(int lo, int hi, int step, const QString& suffix = QString())
{
    auto* s = new QSpinBox;
    // Typed values apply when finished, not per keystroke: a time span typed
    // digit by digit would otherwise clear the waterfall at every digit.
    s->setKeyboardTracking(false);
    s->setRange(lo, hi);
    s->setSingleStep(step);
    s->setSuffix(suffix);
    return s;
}

} // namespace

QFrame* Ft8PocDialog::buildDisplayPanel()
{
    auto* panel = new QFrame(bodyWidget(), Qt::Popup);
    panel->setObjectName(QStringLiteral("ft8DisplayPanel"));
    auto* v = new QVBoxLayout(panel);
    v->setContentsMargins(12, 10, 12, 12);
    v->setSpacing(6);

    m_palette = new QComboBox(panel);
    m_palette->setObjectName(QStringLiteral("ft8DisplayPalette"));
    for (const char* p : {"default", "blue", "fire", "glacier", "grayscale", "plasma", "purple"}) {
        QString name = QString::fromLatin1(p);
        name[0] = name[0].toUpper();
        m_palette->addItem(name, QString::fromLatin1(p));
    }
    m_levelMode = new QComboBox(panel);
    m_levelMode->setObjectName(QStringLiteral("ft8DisplayLevelMode"));
    m_levelMode->addItem(tr("Auto"), QStringLiteral("auto"));
    m_levelMode->addItem(tr("Manual"), QStringLiteral("manual"));
    m_autoOffset = panelSpin(0, 20, 1, tr(" dB"));
    m_autoRange = panelSpin(10, 60, 1, tr(" dB"));
    m_floorTrack = new QDoubleSpinBox(panel);
    m_floorTrack->setKeyboardTracking(false);
    m_floorTrack->setRange(0.5, 30.0);
    m_floorTrack->setDecimals(1);
    m_floorTrack->setSingleStep(0.5);
    m_floorTrack->setSuffix(tr(" s"));
    m_manualBottom = panelSpin(-160, 0, 1, tr(" dB"));
    m_manualRange = panelSpin(10, 60, 1, tr(" dB"));
    m_timeSpan = panelSpin(60, 600, 15, tr(" s"));
    m_labelKinds = new QComboBox(panel);
    m_labelKinds->setObjectName(QStringLiteral("ft8DisplayLabelKinds"));
    m_labelKinds->addItem(tr("All"), QStringLiteral("all"));
    m_labelKinds->addItem(tr("CQ and calls to me"), QStringLiteral("cqAndMe"));
    m_labelKinds->addItem(tr("Calls to me only"), QStringLiteral("meOnly"));
    m_labelFont = panelSpin(8, 16, 1, tr(" px"));

    auto* form = new QGridLayout;
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(5);
    int row = 0;
    auto add = [&](const QString& label, QWidget* w) {
        form->addWidget(new QLabel(label, panel), row, 0);
        form->addWidget(w, row, 1);
        ++row;
    };
    add(tr("Palette"), m_palette);
    add(tr("Levels"), m_levelMode);
    add(tr("Floor offset"), m_autoOffset);
    add(tr("Range"), m_autoRange);
    add(tr("Floor tracking"), m_floorTrack);
    add(tr("Bottom"), m_manualBottom);
    add(tr("Range (manual)"), m_manualRange);
    add(tr("Time span"), m_timeSpan);
    add(tr("Callsign labels"), m_labelKinds);
    add(tr("Label size"), m_labelFont);
    v->addLayout(form);

    // The rest of WSJT-X's Wide Graph, laid out but not built.
    auto* ny = new QGroupBox(tr("Wide Graph \u2014 not yet"), panel);
    auto* grid = new QGridLayout(ny);
    grid->setContentsMargins(8, 4, 8, 6);
    int n = 0;
    for (const char* name : {"Bins/Pixel", "N Avg", "Flatten", "Ref Spec", "Spec %", "Current", "Cumulative",
                             "Linear Avg", "Reference", "Smooth", "Time stamp", "Bars", "Freq",
                             "Waterfall spectra"}) {
        auto* c = new QCheckBox(QString::fromLatin1(name), ny);
        c->setEnabled(false);
        c->setToolTip(tr("Not yet in AetherSDR's FT8 tool"));
        grid->addWidget(c, n / 3, n % 3);
        ++n;
    }
    v->addWidget(ny);

    for (QComboBox* c : {m_palette, m_levelMode, m_labelKinds})
        connect(c, &QComboBox::currentIndexChanged, this, [this] { onDisplayChanged(); });
    for (QSpinBox* s : {m_autoOffset, m_autoRange, m_manualBottom, m_manualRange, m_timeSpan, m_labelFont})
        connect(s, &QSpinBox::valueChanged, this, [this] { onDisplayChanged(); });
    connect(m_floorTrack, &QDoubleSpinBox::valueChanged, this, [this] { onDisplayChanged(); });
    return panel;
}

// The CQ chip and the BP chip from the config. WSJT-X labels the first "CQ/73" while Highlight 73 is on
// (mainwindow.cpp:8500-8506).
void Ft8PocDialog::syncFilterChips()
{
    const Ft8PocConfig& cfg = m_model->config();
    const bool also73 = cfg.highlight.also73;
    m_cqChip->setText(also73 ? tr("CQ/73") : tr("CQ only"));
    m_cqChip->setToolTip(also73 ? tr("CQ or 73 messages only.") : tr("CQ messages only."));
    const QSignalBlocker cq(m_cqChip);
    const QSignalBlocker bp(m_bpChip);
    m_cqChip->setChecked(cfg.filters.cqOnly);
    m_bpChip->setChecked(cfg.filters.bypass);
}

void Ft8PocDialog::showDisplayPanel()
{
    syncDisplayControls();
    m_displayPanel->adjustSize();
    const QPoint below = m_displayBtn->mapToGlobal(QPoint(m_displayBtn->width(), m_displayBtn->height() + 2));
    m_displayPanel->move(below.x() - m_displayPanel->width(), below.y());
    m_displayPanel->show();
}

// Controls and chip from the model's config.
// The Rx slider: the model applies the gain to the next audio at once; the save waits like the Display panel's.
void Ft8PocDialog::onRxGainMoved(int db)
{
    if (db == m_model->config().decoder.rxGainDb) return;
    Ft8PocConfig cfg = m_model->config();
    cfg.decoder.rxGainDb = db;
    m_model->setConfig(cfg);
    showRxGain();
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

void Ft8PocDialog::showRxGain()
{
    if (!m_rxGain) return;
    const int db = m_model->config().decoder.rxGainDb;
    {
        const QSignalBlocker block(m_rxGain);
        m_rxGain->setValue(db);
    }
    m_rxGainValue->setText(db > 0 ? QStringLiteral("+%1").arg(db) : QString::number(db));
    m_rxGainValue->setToolTip(tr("Rx audio gain %1 dB").arg(m_rxGainValue->text()));
}

void Ft8PocDialog::syncDisplayControls()
{
    showRxGain();   // a whole new config (Settings, Import) may carry another Rx gain
    const Ft8PocConfig::Waterfall& w = m_model->config().waterfall;
    m_syncing = true;
    m_palette->setCurrentIndex(std::max(0, m_palette->findData(w.palette)));
    m_levelMode->setCurrentIndex(std::max(0, m_levelMode->findData(w.levelMode)));
    m_autoOffset->setValue(w.autoOffsetDb);
    m_autoRange->setValue(w.autoRangeDb);
    m_floorTrack->setValue(w.floorTrackS);
    m_manualBottom->setValue(w.manualBottomDb);
    m_manualRange->setValue(w.manualRangeDb);
    m_timeSpan->setValue(w.timeSpanS);
    m_labelKinds->setCurrentIndex(std::max(0, m_labelKinds->findData(w.labelKinds)));
    m_labelFont->setValue(w.labelFontPx);
    m_callsChip->setChecked(w.showLabels);
    syncFilterChips();
    // Only the fields of the mode in force are live.
    const bool autoLevels = w.levelMode == QLatin1String("auto");
    for (QWidget* f : {static_cast<QWidget*>(m_autoOffset), static_cast<QWidget*>(m_autoRange),
                       static_cast<QWidget*>(m_floorTrack)})
        f->setEnabled(autoLevels);
    m_manualBottom->setEnabled(!autoLevels);
    m_manualRange->setEnabled(!autoLevels);
    m_syncing = false;
}

void Ft8PocDialog::onDisplayChanged()
{
    if (m_syncing) return;
    Ft8PocConfig cfg = m_model->config();
    Ft8PocConfig::Waterfall& w = cfg.waterfall;
    w.palette = m_palette->currentData().toString();
    w.levelMode = m_levelMode->currentData().toString();
    w.autoOffsetDb = m_autoOffset->value();
    w.autoRangeDb = m_autoRange->value();
    w.floorTrackS = m_floorTrack->value();
    w.manualBottomDb = m_manualBottom->value();
    w.manualRangeDb = m_manualRange->value();
    w.timeSpanS = m_timeSpan->value();
    w.labelKinds = m_labelKinds->currentData().toString();
    w.labelFontPx = m_labelFont->value();
    applyWaterfallConfig(cfg);
}

// To the model and the waterfall at once; the save waits for 500 ms of quiet.
void Ft8PocDialog::applyWaterfallConfig(const Ft8PocConfig& cfg)
{
    m_model->setConfig(cfg);
    m_waterfall->setConfig(m_model->config().waterfall);
    m_waterfall->setRxOffset(m_model->config().decoder.rxOffsetHz);
    m_waterfall->setClicksEnabled(!m_model->config().decoder.disableWaterfallClicks);
    m_waterfall->setLabelDoubleClickEnabled(m_model->config().decoder.labelDoubleClick);
    if (m_qsoPanel) {
        m_qsoPanel->setRxOffset(m_model->config().decoder.rxOffsetHz);
    }
    updateRxSubtitle();
    syncDisplayControls();
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

// A click on the waterfall sets the Rx offset now; the save waits like the
// Display panel's. Rows already shown stay where they are (WSJT-X does not
// re-filter either): the next decodes follow the new offset.
void Ft8PocDialog::onRxOffsetClicked(int hz)
{
    Ft8PocConfig cfg = m_model->config();
    cfg.decoder.rxOffsetHz = hz;
    applyWaterfallConfig(cfg);
}

void Ft8PocDialog::updateRxSubtitle()
{
    QString text = tr("%1 Hz \u00b1%2, and messages to me")
                       .arg(m_model->config().decoder.rxOffsetHz).arg(Ft8RxPaneRule::kTolHz);
    if (!m_qsoLastFrom.isEmpty()) text += tr(" \u00b7 last from %1").arg(m_qsoLastFrom);
    m_qsoSub->setText(text);
}

// ---- the map's live look controls ---------------------------------------------------

QFrame* Ft8PocDialog::buildMapPanel()
{
    auto* panel = new QFrame(bodyWidget(), Qt::Popup);
    panel->setObjectName(QStringLiteral("ft8MapPanel"));
    auto* form = new QGridLayout(panel);
    form->setContentsMargins(12, 10, 12, 12);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(5);

    m_mapAge = panelSpin(0, 30, 1, tr(" min"));
    m_mapAge->setObjectName(QStringLiteral("ft8MapAge"));
    m_mapAge->setSpecialValueText(tr("Live"));   // 0: only the last slot's stations (Paul, 2026-12-11)
    m_mapAge->setToolTip(tr("A station leaves the map this long after it was last decoded. Live: only the stations of "
                            "the last slot, replaced when the next slot's decoding ends."));
    m_mapShow = new QComboBox(panel);
    m_mapShow->setObjectName(QStringLiteral("ft8MapShow"));
    m_mapShow->addItem(tr("All stations"), QStringLiteral("all"));
    m_mapShow->addItem(tr("Highlighted only"), QStringLiteral("highlighted"));
    m_mapShow->addItem(tr("CQs only"), QStringLiteral("cq"));
    m_mapShow->setToolTip(tr("Highlighted: some color rule applies. CQs: its last message was a CQ."));
    m_mapLabels = new QCheckBox(tr("Callsign labels"), panel);
    m_mapLabels->setObjectName(QStringLiteral("ft8MapLabels"));

    form->addWidget(new QLabel(tr("Stations stay"), panel), 0, 0);
    form->addWidget(m_mapAge, 0, 1);
    form->addWidget(new QLabel(tr("Show"), panel), 1, 0);
    form->addWidget(m_mapShow, 1, 1);
    form->addWidget(m_mapLabels, 2, 0, 1, 2);

    // The basemap, as AetherMap's: Globe, Paths, Day/night, Dark map and Brightness.
    m_mapGlobe = new QCheckBox(tr("Globe"), panel);
    m_mapGlobe->setObjectName(QStringLiteral("ft8MapGlobe"));
    m_mapGlobe->setToolTip(tr("Switch between the flat world map and an interactive globe"));
    m_mapPaths = new QCheckBox(tr("Paths"), panel);
    m_mapPaths->setObjectName(QStringLiteral("ft8MapPaths"));
    m_mapPaths->setToolTip(tr("Draw a great-circle path from My Grid to each station"));
    m_mapDayNight = new QCheckBox(tr("Day/night"), panel);
    m_mapDayNight->setObjectName(QStringLiteral("ft8MapDayNight"));
    m_mapDayNight->setToolTip(tr("Show the current night shadow on the map"));
    m_mapDark = new QCheckBox(tr("Dark map"), panel);
    m_mapDark->setObjectName(QStringLiteral("ft8MapDark"));
    m_mapDark->setToolTip(tr("Remap the map to dark backgrounds and light printed labels"));
    m_mapBrightness = new GuardedSlider(Qt::Horizontal, panel);
    m_mapBrightness->setObjectName(QStringLiteral("ft8MapBrightness"));
    m_mapBrightness->setRange(20, 100);
    m_mapBrightness->setFocusPolicy(Qt::StrongFocus);
    m_mapBrightness->setToolTip(tr("Dim the basemap without dimming the stations"));
    m_mapBrightnessValue = new QLabel(tr("%1%").arg(m_mapBrightness->value()), panel);
    form->addWidget(m_mapGlobe, 3, 0, 1, 2);
    form->addWidget(m_mapPaths, 4, 0, 1, 2);
    form->addWidget(m_mapDayNight, 5, 0, 1, 2);
    form->addWidget(m_mapDark, 6, 0, 1, 2);
    form->addWidget(new QLabel(tr("Brightness"), panel), 7, 0);
    auto* brightRow = new QHBoxLayout;
    brightRow->addWidget(m_mapBrightness, 1);
    brightRow->addWidget(m_mapBrightnessValue);
    form->addLayout(brightRow, 7, 1);

    for (QCheckBox* box : {m_mapGlobe, m_mapPaths, m_mapDayNight, m_mapDark})
        connect(box, &QCheckBox::toggled, this, [this] { onMapDisplayChanged(); });
    connect(m_mapBrightness, &QSlider::valueChanged, this, [this](int v) {
        m_mapBrightnessValue->setText(tr("%1%").arg(v));
        onMapDisplayChanged();
    });
    connect(m_mapAge, &QSpinBox::valueChanged, this, [this] { onMapDisplayChanged(); });
    connect(m_mapShow, &QComboBox::currentIndexChanged, this, [this] { onMapDisplayChanged(); });
    connect(m_mapLabels, &QCheckBox::toggled, this, [this] { onMapDisplayChanged(); });
    return panel;
}

void Ft8PocDialog::showMapPanel()
{
    syncMapControls();
    m_mapPanel->adjustSize();
    const QPoint below = m_mapDisplayBtn->mapToGlobal(QPoint(m_mapDisplayBtn->width(), m_mapDisplayBtn->height() + 2));
    m_mapPanel->move(below.x() - m_mapPanel->width(), below.y());
    m_mapPanel->show();
}

void Ft8PocDialog::syncMapControls()
{
    const Ft8PocConfig::Map& mp = m_model->config().map;
    m_syncing = true;
    m_mapAge->setValue(mp.ageMinutes);
    m_mapShow->setCurrentIndex(std::max(0, m_mapShow->findData(mp.show)));
    m_mapLabels->setChecked(mp.labels);
    m_mapGlobe->setChecked(mp.globe);
    m_mapPaths->setChecked(mp.paths);
    m_mapDayNight->setChecked(mp.dayNight);
    m_mapDark->setChecked(mp.dark);
    m_mapBrightness->setValue(mp.brightness);
    m_mapBrightnessValue->setText(tr("%1%").arg(mp.brightness));
    m_syncing = false;
}

// To the model and the map at once; the save waits for 500 ms of quiet, like the waterfall's.
void Ft8PocDialog::onMapDisplayChanged()
{
    if (m_syncing) return;
    Ft8PocConfig cfg = m_model->config();
    cfg.map.ageMinutes = m_mapAge->value();
    cfg.map.show = m_mapShow->currentData().toString();
    cfg.map.labels = m_mapLabels->isChecked();
    cfg.map.globe = m_mapGlobe->isChecked();
    cfg.map.paths = m_mapPaths->isChecked();
    cfg.map.dayNight = m_mapDayNight->isChecked();
    cfg.map.dark = m_mapDark->isChecked();
    cfg.map.brightness = m_mapBrightness->value();
    m_model->setConfig(cfg);
    m_pendingSave = m_model->config();
    m_saveTimer->start();
    applyMapLook();
    refreshMap();
}

void Ft8PocDialog::applyMapLook()
{
    const Ft8PocConfig::Map& mp = m_model->config().map;
    m_map->setProjectionMode(mp.globe ? MapDisplayWidget::ProjectionMode::Globe : MapDisplayWidget::ProjectionMode::Flat);
    m_map->setPathsVisible(mp.paths);
    m_map->setDayNightTerminatorVisible(mp.dayNight);
    m_map->setBasemapDarkEnabled(mp.dark);
    // Each callsign in its dot and path colour, with no outline, on either basemap; the station's own in the plain
    // colour, as an "Other" station's (Paul, 2026-12-20).
    m_map->setColoredMarkerLabels(true, mapMarkerColor(QColor()));
    m_map->setBasemapBrightness(mp.brightness);
}

QString Ft8PocDialog::currentMapBand() const
{
    SliceModel* slice = m_model->slice();
    return slice ? BandSettings::bandForFrequency(slice->frequency()) : m_bandNoSlice;
}

void Ft8PocDialog::setMapBandWithoutSlice(const QString& band)
{
    m_bandNoSlice = band;
    if (currentMapBand() != m_mapBand) refreshMap();
}

bool Ft8PocDialog::heardByView() const
{
    return m_model->config().map.view == QLatin1String("heardBy");
}

void Ft8PocDialog::setMapView(bool heardBy)
{
    Ft8PocConfig cfg = m_model->config();
    cfg.map.view = heardBy ? QStringLiteral("heardBy") : QStringLiteral("hear");
    m_model->setConfig(cfg);
    m_pendingSave = m_model->config();
    m_saveTimer->start();
    m_viewBtn->setText(heardBy ? tr("Sent") : tr("Heard"));
    m_legend.clear();   // the legend differs between the views
    refreshMap();
}

// ---- Sent: who reports my signal on PSK Reporter ----------------------------------

void Ft8PocDialog::setHeardByClient(PskReporterClient* client)
{
    if (m_heardByClient) m_heardByClient->disconnect(this);
    m_heardByClient = client;
    if (client)
        connect(client, &PskReporterClient::spotsUpdated, this, [this] { onHeardBySpots(m_heardByClient->spots()); });
}

// Started with My Call, 30 minutes back (the longest Stations stay); not without a call.
void Ft8PocDialog::startHeardBy()
{
    if (!m_heardByClient || m_heardByClient->isRunning()) return;
    const QString call = Ft8Message::baseCall(m_model->myCall());
    if (call.isEmpty()) return;
    m_heardByClient->setCallsign(call);
    m_heardByClient->setLookbackSeconds(30 * 60);
    m_heardByClient->start(PskReporterClient::kLiveMqtt);
    onHeardBySpots(m_heardByClient->spots());
}

void Ft8PocDialog::stopHeardBy()
{
    if (m_heardByClient) m_heardByClient->stop();
}

// Kept: the reports of My Call's signal that carry a locator. The band, the mode and the time window are applied
// when the map is drawn, so a band change or a longer Stations stay needs no new report.
void Ft8PocDialog::onHeardBySpots(const QVector<PskReporterSpot>& spots)
{
    const QString mine = Ft8Message::baseCall(m_model->myCall());
    m_heardBy.clear();
    if (!mine.isEmpty()) {
        for (const PskReporterSpot& sp : spots) {
            if (Ft8Message::baseCall(sp.senderCallsign) != mine) continue;
            HeardByReport r;
            if (!MaidenheadLocator::toLatLon(sp.receiverLocator, r.lat, r.lon)) continue;
            r.call = sp.receiverCallsign.trimmed().toUpper();
            if (r.call.isEmpty()) continue;
            r.mode = sp.mode.trimmed().toUpper();
            r.freqHz = sp.frequencyHz;
            r.snr = sp.snr;
            r.flowStartS = sp.flowStartSeconds;
            m_heardBy.append(r);
        }
    }
    if (heardByView()) refreshMap();
}

void Ft8PocDialog::noteMyOver(qint64 slotStartMs)
{
    m_myOverSlotMs = slotStartMs;
    if (heardByView()) refreshMap();
}

// "Sent" (stations that heard me): one marker per receiver (its latest report) on the slice's band and in the window's mode, colored
// by the report's SNR.
void Ft8PocDialog::refreshHeardByMap()
{
    const Ft8PocConfig::Map& mapCfg = m_model->config().map;
    const qint64 nowS = QDateTime::currentSecsSinceEpoch();
    const bool live = mapCfg.ageMinutes == 0;
    const QString band = currentMapBand();
    m_mapBand = band;
    const QString mode = m_model->config().decoder.mode.toUpper();
    constexpr qint64 kSlackS = 1;   // either side of my over's slot
    const qint64 slotS = m_myOverSlotMs / 1000;
    const qint64 slotLenS = Ft8ModeInfo::slotMs(Ft8ModeInfo::fromName(m_model->config().decoder.mode)) / 1000;

    QHash<QString, HeardByReport> latest;
    for (const HeardByReport& r : m_heardBy) {
        if (band.isEmpty() || BandSettings::bandForFrequency(double(r.freqHz) / 1e6) != band) continue;
        if (r.mode != mode) continue;
        if (live) {
            if (m_myOverSlotMs < 0 || r.flowStartS < slotS - kSlackS || r.flowStartS > slotS + slotLenS + kSlackS)
                continue;
        } else if (r.flowStartS < nowS - qint64(mapCfg.ageMinutes) * 60) {
            continue;
        }
        const auto have = latest.constFind(r.call);
        if (have == latest.cend() || r.flowStartS >= have->flowStartS) latest.insert(r.call, r);
    }

    const bool paths = mapCfg.paths && m_haveHome;
    QStringList calls = latest.keys();
    calls.sort();
    QVector<MapDisplayWidget::Marker> markers;
    m_mapShown.clear();
    for (const QString& call : calls) {
        const HeardByReport& r = latest.value(call);
        MapDisplayWidget::Marker mk;
        mk.lat = r.lat;
        mk.lon = r.lon;
        mk.label = mapCfg.labels ? call : QString();
        const QString snrText = r.snr == -999 ? tr("SNR not reported") : tr("%1 dB").arg(r.snr);
        mk.tooltip = tr("%1  %2\nheard me on %3 MHz at %4 UTC")
                         .arg(call, snrText)
                         .arg(double(r.freqHz) / 1e6, 0, 'f', 3)
                         .arg(QDateTime::fromSecsSinceEpoch(r.flowStartS, QTimeZone::UTC).toString(QStringLiteral("hh:mm")));
        mk.color = token(Ft8MapSelection::snrToken(r.snr));
        mk.pathEnabled = paths;
        if (paths) {
            mk.hasPathOrigin = true;
            mk.pathFromLat = m_homeLat;
            mk.pathFromLon = m_homeLon;
        }
        markers.append(mk);
        m_mapShown.append(call);
    }
    m_map->setMarkers(markers);

    const QVector<QPair<QString, QColor>> legend = {
        {tr("0 dB or better"), token("color.map.snr.strong")},
        {tr("-1 to -10 dB"), token("color.map.snr.good")},
        {tr("-11 to -15 dB"), token("color.map.snr.fair")},
        {tr("-16 to -20 dB"), token("color.map.snr.weak")},
        {tr("below -20 dB"), token("color.map.snr.faint")},
    };
    if (legend != m_legend) {
        m_legend = legend;
        m_map->setLegend(legend);
    }
    setMapSubtitle(int(markers.size()), live, mapCfg.ageMinutes);
}

void Ft8PocDialog::setMapSubtitle(int stations, bool live, int ageMinutes)
{
    const QString count = stations == 1 ? tr("1 station") : tr("%1 stations").arg(stations);
    m_mapSub->setText(live ? tr("%1, Live").arg(count) : tr("%1, last %2 min").arg(count).arg(ageMinutes));
}

void Ft8PocDialog::setMapNear(bool near)
{
    m_mapNear = near;
    m_spanBtn->setText(near ? tr("Near") : tr("World"));
    m_map->setHomeSpanDegrees(near ? kNearSpanDeg : kWorldSpanDeg);
    if (m_haveHome) m_map->resetToHome();
}

void Ft8PocDialog::refreshMap()
{
    if (heardByView()) {
        refreshHeardByMap();
        return;
    }
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const Ft8PocConfig::Map& mapCfg = m_model->config().map;
    QVector<MapDisplayWidget::Marker> markers;
    // The legend lists the rules in use: each marker color with its rule's name.
    QVector<QPair<QString, QColor>> legend;
    QStringList seen;
    bool anyOther = false;
    const QColor plain = mapMarkerColor(QColor());
    // Live (0): only the last slot decoded to the end; stations are kept 30 min, as the longest setting would.
    const bool live = mapCfg.ageMinutes == 0;
    const QString band = currentMapBand();
    m_mapBand = band;
    m_mapShown.clear();
    for (auto it = m_stations.begin(); it != m_stations.end();) {
        if (Ft8MapSelection::expired(it->heardMs, now, live ? 30 : mapCfg.ageMinutes)) {
            it = m_stations.erase(it);
            continue;
        }
        if (it->band != band || (live && it->heardMs != m_liveSlotMs)
            || !Ft8MapSelection::shown(mapCfg.show, it->priority != Station::kNoRule, it->cq)) {
            ++it;
            continue;
        }
        MapDisplayWidget::Marker mk;
        mk.lat = it->lat;
        mk.lon = it->lon;
        mk.label = mapCfg.labels ? it.key() : QString();   // the tooltip still names it
        mk.tooltip = QStringLiteral("%1  %2 dB\n%3").arg(it.key()).arg(it->snr).arg(it->lastMessage);
        mk.color = mapMarkerColor(it->color);
        if (it->priority == Station::kNoRule) {
            anyOther = true;
        } else if (!seen.contains(it->rule)) {
            seen.append(it->rule);
            legend.append({it->rule == Ft8Highlighter::kExternalKey ? tr("UDP highlight")
                                                                    : Ft8PocConfig::Highlight::ruleName(it->rule),
                           mk.color});
        }
        mk.pathEnabled = mapCfg.paths && m_haveHome;   // in the highlight color: the marker's
        if (mk.pathEnabled) {
            mk.hasPathOrigin = true;
            mk.pathFromLat = m_homeLat;
            mk.pathFromLon = m_homeLon;
        }
        markers.append(mk);
        m_mapShown.append(it.key());
        ++it;
    }
    m_map->setMarkers(markers);
    if (anyOther || legend.isEmpty()) legend.prepend({tr("Other"), plain});
    if (legend != m_legend) {
        m_legend = legend;
        m_map->setLegend(legend);
    }
    setMapSubtitle(int(markers.size()), live, mapCfg.ageMinutes);
}

QColor Ft8PocDialog::mapMarkerColor(const QColor& ruleColor)
{
    const QColor mapBackground = token("color.map.darkBackground");   // the map's (dark basemap) surface
    return Ft8Highlighter::readable(ruleColor.isValid() ? ruleColor : token("color.canon.ink"), mapBackground);
}

void Ft8PocDialog::onRunningChanged(bool running)
{
    // The UDP server runs while the tool decodes: Heartbeat and Status at the start, Close at the stop.
    if (running) {
        sendUdpStatus();
        m_udp->start();
        updatePskStation(m_lastBand);
        m_psk->start();
    } else {
        m_udp->stop();
        m_psk->stop();   // sends what is queued
    }
    m_clock->setRunning(running);
}

void Ft8PocDialog::onSlotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding)
{
    Q_UNUSED(dialMhz);
    refreshSlice();
    refreshMap();   // ages stations out
    if (!band.isEmpty()) {
        if (band != m_lastBand) {
            m_psk->flush();   // WSJT-X uploads the queued spots before a band change
            updatePskStation(band);
        }
        if (m_model->config().display.eraseOnBandChange && !m_lastBand.isEmpty() && band != m_lastBand) {
            eraseActivityTable();
            eraseQso();
        }
        m_lastBand = band;
    }
    if (!decoding) return;   // a skipped slot gets no header
    SlotHeader h;
    h.base = QStringLiteral("%1 · %2 · %3").arg(hhmmss(slotUtc), Ft8ModeInfo::name(m_model->mode()), band);
    // The row is always there: it anchors the slot's decodes. The settings
    // decide whether it shows as a time stamp, a blank line or not at all.
    h.row = addRow(m_activity, m_activity->rowCount(), {h.base}, token("color.accent.warning"), true,
                   !m_model->config().display.decodesFromTop);
    m_headers.insert(slotUtc, h);
    m_topSlot = slotUtc;
    presentHeader(slotUtc);
    keepTopSlotInView();
}

// The Rx Frequency pane's separator, once per slot, when the slot's first row
// arrives (WSJT-X's right window gets its spacer the same way). It follows the
// Decode Lists settings like Band activity's.
void Ft8PocDialog::addQsoHeader(const Ft8PocDecode& d)
{
    if (d.slotUtc == m_qsoHeaderSlot) return;
    m_qsoHeaderSlot = d.slotUtc;
    const QString base = QStringLiteral("%1 \u00b7 %2 \u00b7 %3").arg(hhmmss(d.slotUtc), d.mode, d.band);
    const int row = addRow(m_qso, m_qso->rowCount(), {base}, token("color.accent.warning"), true);
    m_qso->item(row, 0)->setData(kHeaderRole, base);
    presentQsoHeaders();
}

void Ft8PocDialog::presentQsoHeaders()
{
    const Ft8PocConfig::Display& dp = m_model->config().display;
    for (int r = 0; r < m_qso->rowCount(); ++r) {
        QTableWidgetItem* item = m_qso->item(r, 0);
        if (!item || !item->data(kHeaderRole).isValid()) continue;
        item->setText(dp.insertBlank && dp.detailedBlank ? item->data(kHeaderRole).toString() : QString());
        m_qso->setRowHidden(r, !dp.insertBlank);
    }
}

// A slot's separator row, as the settings want it: WSJT-X's "blank line
// between decoding periods" with or without its time stamp. WSJT-X's own
// defaults (both on) give today's time-stamped header rows.
void Ft8PocDialog::presentHeader(int slotUtc)
{
    const auto it = m_headers.constFind(slotUtc);
    if (it == m_headers.constEnd() || it->row < 0 || it->row >= m_activity->rowCount()) return;
    const Ft8PocConfig::Display& dp = m_model->config().display;
    QString text;
    if (dp.insertBlank && dp.detailedBlank)
        text = it->stages.isEmpty() ? it->base : QStringLiteral("%1     %2").arg(it->base, it->stages);
    if (QTableWidgetItem* item = m_activity->item(it->row, 0)) item->setText(text);
    m_activity->setRowHidden(it->row, !dp.insertBlank);
}

QStringList Ft8PocDialog::decodeCells(const Ft8PocDecode& d, const Ft8Message& msg) const
{
    const Ft8PocConfig& cfg = m_model->config();
    const Ft8PocConfig::Display& dp = cfg.display;

    // As WSJT-X: the country (or principal prefix) of the sender on CQ, CQDX and QRZ messages, on 73 / RR73 when
    // "Highlight also 73" is on (displaytext.cpp:505-511 CQcall), and on every message with "Show DXCC for all
    // messages".
    QString country;
    const bool cqCall = msg.cq || Ft8DecodeFilter::isCqMessage(d.message, cfg.highlight.also73);
    if (dp.showDxcc && m_cty && msg.hasSender() && (cqCall || dp.dxccAllMessages))
        if (const DxccEntity* e = m_cty->entityForCallsign(msg.from))
            country = dp.principalPrefix ? e->displayPrefix
                                           : Ft8Highlighter::countryName(e->name, cfg.highlight.includeWae);

    // Distance and azimuth only for a message that carries a grid.
    QString dist, az;
    double lat = 0, lon = 0;
    if (m_haveHome && !msg.grid.isEmpty() && MaidenheadLocator::toLatLon(msg.grid, lat, lon)) {
        const double km = MaidenheadLocator::distanceKm(m_homeLat, m_homeLon, lat, lon);
        dist = QString::number(std::lround(dp.miles ? km * kMilesPerKm : km));
        az = QString::number(int(std::lround(MaidenheadLocator::bearingDeg(m_homeLat, m_homeLon, lat, lon))) % 360)
             + QString::fromUtf8("\xc2\xb0");
    }

    QString text;
    if (cfg.decoder.hideAp) {
        text = d.message;
        text.remove(QLatin1Char('?'));
        text = text.trimmed();
    } else {
        text = d.ap.isEmpty() ? d.message : QStringLiteral("%1  %2").arg(d.message, d.ap);
    }
    if (d.simulated) text = QStringLiteral("[SIM] ") + text;
    return {hhmmss(d.slotUtc), QStringLiteral("%1").arg(d.snr, 3, 10, QChar(' ')),
            QString::number(d.dt, 'f', 1), QString::number(d.hz), text, country, dist, az};
}

void Ft8PocDialog::onDecoded(const Ft8PocDecode& d)
{
    // WSJT-X's false decode steps: a dropped decode goes nowhere (the model has already logged it to decodes.tsv).
    // One that passes is kept for the repeat check of step 1. ALLCALL7.TXT is read on the first decode that needs
    // it (below -20 dB), then kept; its check only hides a decode (filteredOut).
    const Ft8FalseDecodeFilter::Context fdr = fdrContext(d);
    if (fdr.reduceFalseDecodes && d.snr < -20) m_fdr.loadAllCallFor(m_model->jt9Path());
    if (m_fdr.shouldDrop(d.raw, fdr)) return;
    m_fdr.noteShown(d.raw, fdr);
    // ALL.TXT, as WSJT-X writes it: before the display filters. A replayed decode is written with its file's
    // time stamp; a simulated one never (the model refuses it). PSK Reporter likewise never gets either
    // (the spotter refuses them), and neither does a UDP server (postDecode).
    m_model->saveDecode(d);
    m_psk->addDecode(d, d.mode);   // WSJT-X posts every decode, shown or filtered out
    const Ft8Message msg = Ft8Message::parse(d.message);
    if (d.simulated && msg.hasSender()) m_simCalls.insert(Ft8Message::baseCall(msg.from));
    const bool toMe = !m_myCall.isEmpty() && Ft8Message::baseCall(msg.to) == m_myCall;
    const bool fromMe = !m_myCall.isEmpty() && Ft8Message::baseCall(msg.from) == m_myCall;
    const QStringList cells = decodeCells(d, msg);

    const Ft8Highlight hl = highlightFor(d);
    m_kept.append(d);
    while (!m_kept.isEmpty() && m_kept.first().slotStartMs < d.slotStartMs - kKeptMs) m_kept.removeFirst();
    const bool hide = filteredOut(d);
    // Auto sequencing and Call 1st see every decode, in jt9's order. A replayed one is history: it never
    // reaches the sequencer, so it cannot start a QSO.
    if (!d.replayed) feedFox(d);   // a Fox's queues (the panel then keeps the decode from its sequencer)
    if (!d.replayed) m_qsoPanel->onDecode(sequencerDecode(d));

    // Band activity: under the decode's own slot (stage 50 finishes after the
    // next slot has begun).
    if (!hide) {
        const bool fromTop = m_model->config().display.decodesFromTop;
        const int row = addRow(m_activity, endOfSlot(d.slotUtc), cells, QColor(), false, !fromTop);
        applyHighlight(m_activity, row, hl);
        m_activity->item(row, 0)->setData(kDecodeRole, QVariant::fromValue(d));
        tagSimulated(m_activity, row, d);
        m_udp->postDecode(d);   // what Band activity shows is what a UDP server hears
        trimActivity();
        keepTopSlotInView();
        auto hit = m_headers.find(d.slotUtc);
        if (hit != m_headers.end()) ++hit->decodes;
    }

    // The Rx Frequency pane: WSJT-X's rule (for us, or within 10 Hz of the Rx
    // offset), and also what I sent, as before.
    // While a pounce is on, or Best S+P is armed in FT4, the right-hand window takes nothing new (mainwindow.cpp:7365).
    const Ft8QsoSequencer& seq = m_qsoPanel->sequencer();
    const bool paneQuiet = seq.pounce() || (seq.bestSp() && Ft8ModeInfo::fromName(d.mode) == Ft8Mode::Ft4);
    if (!listDropped(d) && (fromMe || (!paneQuiet && Ft8RxPaneRule::shows(d.message, m_model->myCall(), d.hz, m_model->config().decoder.rxOffsetHz,
                                                        activityNow())))) {
        addQsoHeader(d);
        const int qrow = addRow(m_qso, m_qso->rowCount(), cells, QColor(), false);
        applyHighlight(m_qso, qrow, hl);
        m_qso->item(qrow, 0)->setData(kDecodeRole, QVariant::fromValue(d));
        tagSimulated(m_qso, qrow, d);
        while (m_qso->rowCount() > kMaxQsoRows) m_qso->removeRow(0);
        if (toMe) {
            m_qsoLastFrom = msg.from;
            updateRxSubtitle();
        }
    }

    if (hide) return;   // not on the waterfall or the map either
    const Ft8PocConfig& acfg = m_model->config();
    playAlert(m_alertGate.offer(d.slotStartMs, d.stage,
                                Ft8Alerts::category(d.message, acfg.alerts, acfg.highlight, highlightContext(d))));
    noteDecode(d, msg, hl, toMe);
}

// A decode that is shown: its waterfall label and its station on the map.
void Ft8PocDialog::noteDecode(const Ft8PocDecode& d, const Ft8Message& msg, const Ft8Highlight& hl, bool toMe)
{
    if (!msg.hasSender()) return;
    if (!d.toMap()) return;   // no waterfall label and no map station for a signal that is not there
    const Ft8WaterfallWidget::LabelKind kind = toMe ? Ft8WaterfallWidget::LabelKind::ToMe
                                               : msg.cq ? Ft8WaterfallWidget::LabelKind::Cq
                                                        : Ft8WaterfallWidget::LabelKind::Other;
    m_waterfall->addLabel(d.slotStartMs, d.hz, d.snr, msg.from, kind,
                          hl.color.isEmpty() ? QColor() : QColor(hl.color));

    // The map: a station is placed by the grid it sent, now or earlier (the cache keeps it after the station ages off).
    double lat = 0, lon = 0;
    const bool hasGrid = !msg.grid.isEmpty() && MaidenheadLocator::toLatLon(msg.grid, lat, lon);
    if (hasGrid) m_gridCache.insert(msg.from, {lat, lon});
    auto st = m_stations.find(msg.from);
    if (st == m_stations.end()) {
        const auto cached = m_gridCache.constFind(msg.from);
        if (!hasGrid && cached == m_gridCache.cend()) return;
        st = m_stations.insert(msg.from, Station{});
        if (!hasGrid) {
            st->lat = cached->first;
            st->lon = cached->second;
        }
    } else if (st->heardMs != d.slotStartMs) {
        st->priority = Station::kNoRule;   // a new slot: what it is doing now
        st->rule.clear();
        st->color = QColor();
    }
    if (hasGrid) {
        st->lat = lat;
        st->lon = lon;
    }
    // The highest-priority rule (lowest index) seen from it in this slot.
    if (hl.matched && hl.priority < st->priority) {
        st->priority = hl.priority;
        st->rule = hl.key;
        st->color = QColor(hl.color);
    }
    st->heardMs = d.slotStartMs;
    st->lastMessage = d.message;
    st->cq = msg.cq;
    st->snr = d.snr;
    st->band = BandSettings::bandForFrequency(d.dialMhz);
}

void Ft8PocDialog::onStageFinished(int slotUtc, int stage, int decodes, double startS, double doneS)
{
    Q_UNUSED(startS);
    refreshMap();
    auto it = m_headers.find(slotUtc);
    if (it == m_headers.end() || it->row < 0 || it->row >= m_activity->rowCount()) return;
    if (stage == 50) {
        m_subSlot = slotUtc;
        m_activitySub->setText(tr("%1 in the last slot").arg(it->decodes));
    }
    if (stage == 47 && decodes == 0) return;   // the subtraction-only stage
    const QString part = QStringLiteral("%1: %2 @ %3 s").arg(stage).arg(decodes).arg(doneS, 0, 'f', 1);
    it->stages = it->stages.isEmpty() ? part : it->stages + QStringLiteral(" · ") + part;
    presentHeader(slotUtc);
}

int Ft8PocDialog::endOfSlot(int slotUtc) const
{
    // The row just past the slot's group: the next header below it, or the end.
    int end = m_activity->rowCount();
    const auto it = m_headers.constFind(slotUtc);
    if (it == m_headers.constEnd()) return end;
    for (const SlotHeader& h : m_headers)
        if (h.row > it->row && h.row < end) end = h.row;
    return end;
}

int Ft8PocDialog::addRow(QTableWidget* table, int row, const QStringList& cells, const QColor& color, bool header,
                         bool follow)
{
    QScrollBar* bar = table->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 2;
    table->insertRow(row);
    if (table == m_activity)
        for (SlotHeader& h : m_headers)
            if (h.row >= row) ++h.row;
    for (int c = 0; c < cells.size(); ++c) {
        auto* item = new QTableWidgetItem(cells[c]);
        if (color.isValid()) item->setForeground(color);
        if (header) {
            QFont f = item->font();
            f.setBold(true);
            item->setFont(f);
        }
        if (c == ColDb || c == ColDt || c == ColHz || c == ColDist || c == ColAz)
            item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        table->setItem(row, c, item);
    }
    if (header) table->setSpan(row, 0, 1, ColCount);
    if (follow && atBottom) table->scrollToBottom();
    return row;
}

void Ft8PocDialog::trimActivity()
{
    const int excess = m_activity->rowCount() - kMaxActivityRows;
    if (excess <= 0) return;
    for (int i = 0; i < excess; ++i) m_activity->removeRow(0);
    for (auto it = m_headers.begin(); it != m_headers.end();) {
        it->row -= excess;
        if (it->row < 0) it = m_headers.erase(it);
        else ++it;
    }
}

// ---- the Decode Lists settings --------------------------------------------------

void Ft8PocDialog::applyDisplayConfig()
{
    const Ft8PocConfig::Display& dp = m_model->config().display;

    // The font: the stylesheet's monospace unless the operator chose one.
    QString sheet;
    int rowHeight = 20;
    if (!dp.fontFamily.isEmpty() || dp.fontPt > 0) {
        QString rule;
        QFont probe = font();
        if (!dp.fontFamily.isEmpty()) {
            QString family = dp.fontFamily;
            family.remove(QLatin1Char('"'));
            rule += QStringLiteral("font-family: \"%1\"; ").arg(family);
            probe.setFamily(dp.fontFamily);
        }
        if (dp.fontPt > 0) {
            rule += QStringLiteral("font-size: %1pt; ").arg(dp.fontPt);
            probe.setPointSize(dp.fontPt);
        }
        sheet = QStringLiteral("QTableWidget#ft8Table { %1}").arg(rule);
        rowHeight = std::max(20, QFontMetrics(probe).height() + 6);
    }
    for (QTableWidget* t : {m_activity, m_qso}) {
        t->setStyleSheet(sheet);
        t->verticalHeader()->setDefaultSectionSize(rowHeight);
        // Column widths from the font in force, once, not per row (see makeTable).
        t->ensurePolished();
        t->horizontalHeader()->ensurePolished();
        t->horizontalHeaderItem(ColDist)->setText(dp.miles ? tr("mi") : tr("km"));
        applyColumnWidths(t);
        ++m_columnsBusy;   // hiding and showing a column is not the operator resizing it
        t->setColumnHidden(ColCountry, !dp.showDxcc);
        t->setColumnHidden(ColDist, !dp.showDistance);
        t->setColumnHidden(ColAz, !dp.showAzimuth);
        --m_columnsBusy;
        fitMessageColumn(t);
    }
    for (auto it = m_headers.cbegin(); it != m_headers.cend(); ++it) presentHeader(it.key());
    presentQsoHeaders();
    m_clearChip->setToolTip(dp.alternateErase
        ? tr("Click: erase Band activity. Right-click: erase the RX Frequency pane. Double-click: both.")
        : tr("Click: erase the RX Frequency pane. Double-click: both panes."));
    keepTopSlotInView();
}

int Ft8PocDialog::tableIndex(const QTableWidget* t) const
{
    return t == m_qso ? 1 : 0;
}

// What each column needs, from the table's font and its header's (kColChars): never narrower than the header's
// own label. Measured, not asked of the contents (see makeTable).
QVector<int> Ft8PocDialog::defaultColumnWidths(const QTableWidget* t) const
{
    const QFontMetrics fm(t->font());
    QFont headFont = t->horizontalHeader()->font();
    headFont.setPixelSize(11);   // the sheet's QHeaderView::section size
    const QFontMetrics hm(headFont);
    QVector<int> widths(ColCount);
    for (int c = 0; c < ColCount; ++c) {
        const int cells = fm.horizontalAdvance(QString(kColChars[c], QLatin1Char('0'))) + kColPad;
        const int head = hm.horizontalAdvance(t->horizontalHeaderItem(c)->text()) + 2 * 6 + 6;
        widths[c] = std::max(cells, head);
    }
    return widths;
}

// The font in force, as the saved widths were measured against: other font, other widths.
QString Ft8PocDialog::columnSignature() const
{
    const Ft8PocConfig::Display& dp = m_model->config().display;
    return QStringLiteral("%1|%2").arg(dp.fontFamily).arg(dp.fontPt);
}

// The defaults, or the operator's saved widths for this font. A column the operator has dragged stays where he
// left it (and the Message column stops following the pane).
void Ft8PocDialog::applyColumnWidths(QTableWidget* t)
{
    const int idx = tableIndex(t);
    m_colDefault[idx] = defaultColumnWidths(t);
    QVector<int> widths = m_colDefault[idx];
    bool saved = false;
    const QStringList parts = AppSettings::instance()
        .value(QLatin1String(idx == 1 ? kRxColsKey : kActivityColsKey)).toString().split(QLatin1Char(';'));
    if (parts.size() == 2 && parts[0] == columnSignature()) {
        const QStringList ws = parts[1].split(QLatin1Char(','));
        if (ws.size() == ColCount) {
            QVector<int> read;
            for (const QString& w : ws) read.append(w.toInt());
            if (std::all_of(read.cbegin(), read.cend(), [](int w) { return w > 0 && w < 4000; })) {
                widths = read;
                saved = true;
            }
        }
    }
    t->setProperty("ft8UserCols", saved);
    ++m_columnsBusy;
    for (int c = 0; c < ColCount; ++c) t->setColumnWidth(c, widths[c]);
    --m_columnsBusy;
}

// The Message column takes the room the other columns leave in the pane, and never less than its 37
// characters. Not once the operator has set a width by hand.
void Ft8PocDialog::fitMessageColumn(QTableWidget* t)
{
    if (t->property("ft8UserCols").toBool() || m_colDefault[tableIndex(t)].isEmpty()) return;
    int others = 0;
    for (int c = 0; c < ColCount; ++c)
        if (c != ColMessage && !t->isColumnHidden(c)) others += t->columnWidth(c);
    const int want = std::max(m_colDefault[tableIndex(t)][ColMessage], t->viewport()->width() - others);
    if (want == t->columnWidth(ColMessage)) return;
    ++m_columnsBusy;
    t->setColumnWidth(ColMessage, want);
    --m_columnsBusy;
}

// The operator's widths of the two tables, in AppSettings next to the splitters. A hidden column keeps its default.
void Ft8PocDialog::saveColumnWidths()
{
    m_colTimer->stop();
    bool any = false;
    for (QTableWidget* t : {m_activity, m_qso}) {
        if (!t->property("ft8UserCols").toBool()) continue;
        const int idx = tableIndex(t);
        QStringList ws;
        for (int c = 0; c < ColCount; ++c)
            ws << QString::number(t->isColumnHidden(c) ? m_colDefault[idx].value(c, 60) : t->columnWidth(c));
        AppSettings::instance().setValue(QLatin1String(idx == 1 ? kRxColsKey : kActivityColsKey),
                                         columnSignature() + QLatin1Char(';') + ws.join(QLatin1Char(',')));
        any = true;
    }
    if (any) AppSettings::instance().save();
}

// The one place a decode is classified (Ft8Highlighter), for the tables, the
// map and the waterfall labels.
Ft8HighlightContext Ft8PocDialog::highlightContext(const Ft8PocDecode& d) const
{
    const Ft8PocConfig& cfg = m_model->config();
    Ft8HighlightContext ctx;
    ctx.myCall = m_model->myCall();
    ctx.band = d.band;
    ctx.worked = m_dxcc ? &m_dxcc->workedBefore() : nullptr;
    ctx.cty = m_cty;
    ctx.lotw = m_lotw;
    ctx.workedBeforeRules = cfg.display.showDxcc;
    ctx.filters = &cfg.filters;
    ctx.today = QDateTime::currentDateTimeUtc().date();   // the log's QSO dates are UTC
    ctx.external = &m_external;
    ctx.slotStartMs = d.slotStartMs;
    ctx.modeGroup = d.mode.toUpper();   // the decode's own mode, FT8 or FT4 (Highlight by Mode, as WSJT-X)
    return ctx;
}

Ft8Highlight Ft8PocDialog::highlightFor(const Ft8PocDecode& d) const
{
    return Ft8Highlighter::classify(d.message, m_model->config().highlight, highlightContext(d));
}

void Ft8PocDialog::playAlert(const QString& category)
{
    if (category.isEmpty()) return;
    // Never while transmitting: if the default output were routed to the radio
    // (the hazard WSJT-X's Alerts page warns about), a tone would go on the air.
    if (m_model->isTransmitting()) return;
    QString error;
    if (!m_alertPlayer->play(category, &error)) showWarning(error);
}

// What the Filters page needs to judge one decode.
Ft8FilterContext Ft8PocDialog::filterContext(const Ft8PocDecode& d) const
{
    const Ft8PocConfig& cfg = m_model->config();
    Ft8FilterContext ctx;
    ctx.band = d.band;
    ctx.mode = cfg.highlight.byMode ? d.mode.toUpper() : QString();   // FT8 or FT4, as WSJT-X compares the log's modes
    ctx.worked = m_dxcc ? &m_dxcc->workedBefore() : nullptr;
    ctx.cty = m_cty;
    ctx.also73 = cfg.highlight.also73;
    ctx.today = QDateTime::currentDateTimeUtc().date();
    ctx.bypass = cfg.filters.bypass;
    return ctx;
}

// The Filters page's verdict on one decode: kept out of Band activity, the map and the waterfall labels. "CQ only"
// is the chip's display filter; "Use filters for Wait and Pounce only" leaves every other filter to the picks, and
// the decode on screen (mainwindow.cpp:2706, 6523: filtered is set, but the decode is not dropped).
bool Ft8PocDialog::filteredOut(const Ft8PocDecode& d) const
{
    const Ft8PocConfig& cfg = m_model->config();
    if (cfg.filters.cqOnly && !Ft8DecodeFilter::isCqMessage(d.message, cfg.highlight.also73)) return true;
    // The ALLCALL7 check sets WSJT-X's `filtered` whatever Bypass says (mainwindow.cpp:6307, 6315); "Use filters for
    // Wait and Pounce only" still shows the line (:6893).
    if (!cfg.filters.forWaitAndPounceOnly && m_fdr.callsignCheckFails(d.raw, fdrContext(d))) return true;
    if (cfg.filters.forWaitAndPounceOnly || cfg.filters.bypass) return false;
    return filteredForPicks(d);
}

// A hide / show-only list hit with neither Bypass nor "Use filters for Wait and Pounce only": WSJT-X drops the decode
// (mainwindow.cpp:6522, 6551, 6671, 6700 `return`): not in Band activity, not in the Rx Frequency pane, and the
// sequencer sees it only for the Wait features that come before (Paul, 2026-12-11: as WSJT-X).
bool Ft8PocDialog::listDropped(const Ft8PocDecode& d) const
{
    const Ft8PocConfig::Filters& f = m_model->config().filters;
    if (f.bypass || f.forWaitAndPounceOnly) return false;
    return Ft8DecodeFilter::hiddenByLists(d.message, f, filterContext(d));
}

// `filtered` as the CQ: First, Max Dist, Max dB, Min dB, pounce and Best S+P picks read it: every filter but the CQ
// only chip, which only decides what is displayed.
bool Ft8PocDialog::filteredForPicks(const Ft8PocDecode& d) const
{
    if (m_fdr.callsignCheckFails(d.raw, fdrContext(d))) return true;   // WSJT-X's `filtered`, set before the picks
    Ft8PocConfig::Filters f = m_model->config().filters;
    f.cqOnly = false;
    return Ft8DecodeFilter::hidden(d.message, f, filterContext(d));
}

// A decode as the QSO sequencer takes it: what the Filters page, the Ignore items, the log and the highlight
// rules say about it (item 12h). Never for a double-click, which names its own station.
Ft8SeqDecode Ft8PocDialog::sequencerDecode(const Ft8PocDecode& d) const
{
    const Ft8PocConfig& cfg = m_model->config();
    Ft8SeqDecode sd = seqDecode(d, !filteredForPicks(d));
    Ft8PocConfig::Filters f = cfg.filters;
    f.cqOnly = false;
    const Ft8FilterContext ctx = filterContext(d);
    sd.listFiltered = Ft8DecodeFilter::hiddenByLists(d.message, f, ctx);
    sd.listDropped = listDropped(d);
    const QSet<QString> keys = Ft8DecodeFilter::highlightKeys(d.message, f, ctx);
    sd.ignored = (f.ignoreIgnored && keys.contains(QStringLiteral("ignored")))
        || (f.ignoreWorkedToday && keys.contains(QStringLiteral("workedToday")));
    // The BP chip also lifts the Ignore "worked before on band" (mainwindow.cpp:3008, 6832).
    sd.ignoredWorkedBand = f.ignoreWorkedBand && !f.bypass && keys.contains(QStringLiteral("workedBand"));
    const Ft8Message msg = Ft8Message::parse(d.message);
    // `txLog.contains(deCall)`: the call is in our log on any band (the pick modes skip it).
    sd.loggedBefore = m_dxcc && msg.hasSender() && m_dxcc->workedBefore().callWorked(msg.from, QString(), QString());
    // DisplayText's CQPriority: set for a CQ (and for 73 / RR73 when those are highlighted).
    if (msg.cq || (cfg.highlight.also73 && Ft8QsoSequencer::is73Message(d.message))) {
        sd.highlightKey = highlightFor(d).key;
    }
    return sd;
}

// A row's text in the rule's color, made readable on the table's surface; no
// background fill (the waterfall and the map can show one color only). "My Call
// in message" is also bold.
void Ft8PocDialog::applyHighlight(QTableWidget* table, int row, const Ft8Highlight& hl)
{
    QVariant fg;
    if (hl.matched && !hl.color.isEmpty())
        fg = Ft8Highlighter::readable(QColor(hl.color), token("color.canon.nested"));
    const bool bold = hl.matched && hl.key == QLatin1String("myCall");
    for (int c = 0; c < table->columnCount(); ++c)
        if (QTableWidgetItem* item = table->item(row, c)) {
            item->setData(Qt::ForegroundRole, fg);
            item->setData(Qt::BackgroundRole, QVariant());
            QFont f = item->font();
            f.setBold(bold);
            item->setFont(f);
        }
}

// "Start new period decodes at top": the newest period's separator (or its
// first decode when the separator is off) is held at the top of Band activity,
// so the period fills downward and older periods are above it.
void Ft8PocDialog::keepTopSlotInView()
{
    if (!m_model->config().display.decodesFromTop || m_topSlot < 0) return;
    const auto it = m_headers.constFind(m_topSlot);
    if (it == m_headers.constEnd()) return;
    int row = it->row;
    if (m_activity->isRowHidden(row)) ++row;
    if (row < 0 || row >= m_activity->rowCount()) return;
    m_activity->scrollTo(m_activity->model()->index(row, 0), QAbstractItemView::PositionAtTop);
}

void Ft8PocDialog::eraseActivityTable()
{
    m_activity->setRowCount(0);
    m_headers.clear();
    m_topSlot = -1;
    m_subSlot = -1;
    m_kept.clear();
    m_activitySub->clear();
    m_udp->postClear();   // WSJT-X: DisplayText::erased -> band_activity_cleared -> Clear
}

// The Clear chip's Band activity erase also drops what the map and the
// waterfall labels remember.
void Ft8PocDialog::eraseActivity()
{
    eraseActivityTable();
    m_stations.clear();
    m_waterfall->clear();
    refreshMap();
}

void Ft8PocDialog::eraseQso()
{
    m_qso->setRowCount(0);
    m_qsoHeaderSlot = -1;
    m_qsoLastFrom.clear();
    updateRxSubtitle();
}

// WSJT-X's Erase button (mainwindow.cpp on_EraseButton_clicked): Band activity
// is its left window, the Rx Frequency pane its right. Alternate behavior (the
// default): click erases Band activity, right-click the QSO pane, a second
// click within half a second both. Otherwise a click erases the QSO pane and a
// double-click both.
void Ft8PocDialog::onEraseClicked(bool rightClick)
{
    const bool alternate = m_model->config().display.alternateErase;
    if (rightClick) {
        if (alternate) eraseQso();
        return;
    }
    const qint64 ms = QDateTime::currentMSecsSinceEpoch();
    const bool again = ms - m_msErase < 500;
    if (alternate) {
        eraseActivity();
        if (again) eraseQso();
    } else {
        eraseQso();
        if (again) eraseActivity();
    }
    m_msErase = ms;
}

// ---- the WSJT-X UDP server -------------------------------------------------------

// The Status message from the tool's state; the server sends it only when it changed, so this is
// called wherever the state might have (the clock tick, decoding starting and stopping).
// WSJT-X's pskSetLocal: my call and grid, and the antenna described for the band in Station Information.
void Ft8PocDialog::updatePskStation(const QString& band)
{
    m_psk->setLocalStation(m_model->myCall(), m_model->myGrid(),
                           Ft8PskReporterSpotter::antennaForBand(m_model->config().frequencies.stations, band),
                           QStringLiteral("N/A (AetherSDR)"));
}

void Ft8PocDialog::sendUdpStatus()
{
    if (m_blockUdpStatus) return;   // m_block_udp_status_updates (mainwindow.cpp:13957)
    Ft8Udp::StatusFields s;
    if (SliceModel* slice = m_model->slice()) s.dialHz = quint64(std::llround(slice->frequency() * 1.0e6));
    s.mode = s.txMode = Ft8ModeInfo::name(m_model->mode());
    s.decoding = m_model->isDecoding();
    s.rxDf = quint32(std::max(m_model->config().decoder.rxOffsetHz, 0));
    s.txDf = quint32(std::max(m_qsoPanel ? m_qsoPanel->txOffset() : m_model->config().transmit.txOffsetHz, 0));
    if (m_qsoPanel) {
        s.dxCall = m_qsoPanel->sequencer().dxCall();
        s.dxGrid = m_qsoPanel->sequencer().dxGrid();
    }
    if (m_txCtl) {
        s.txEnabled = m_txCtl->isEnabled();
        s.transmitting = m_txCtl->isTransmitting();
        s.txMessage = m_txCtl->currentMessage();
    }
    s.deCall = m_model->myCall();
    s.deGrid = m_model->myGrid();
    m_udp->setStatus(s);
}

// WSJT-X's clear_decodes handler (mainwindow.cpp:667): 0 Band Activity, 1 Rx Frequency, 2 both.
void Ft8PocDialog::onUdpClear(int window)
{
    if (window == 0 || window == 2) eraseActivity();
    if (window == 1 || window == 2) eraseQso();
}

// A HighlightCallsign request is a rule above all others (Ft8Highlighter) for the decodes that arrive, and the
// shown rows carrying the call are recolored, as WSJT-X's highlight_callsign (displaytext.cpp:822) does.
void Ft8PocDialog::onUdpHighlight(const QString& call, const QColor& background, const QColor& foreground,
                                  bool lastOnly)
{
    // "The last period" is the newest one with decodes.
    const qint64 slot = m_kept.isEmpty() ? 0 : m_kept.last().slotStartMs;
    Ft8Highlighter::applyExternal(m_external, call, background, foreground, lastOnly, slot);
    recolorCall(call, lastOnly, slot);
}

// The rows of both tables whose message has the call as a word (or <call>, a hashed one), as WSJT-X finds it
// (FindWholeWords) and as Ft8Highlighter::classify matches it for new decodes; with lastOnly only the last
// period's. Every other row keeps its colors.
void Ft8PocDialog::recolorCall(const QString& call, bool lastOnly, qint64 slotStartMs)
{
    if (call.trimmed().isEmpty()) return;
    for (QTableWidget* table : {m_activity, m_qso}) {
        for (int r = 0; r < table->rowCount(); ++r) {
            QTableWidgetItem* lead = table->item(r, 0);
            const QVariant v = lead ? lead->data(kDecodeRole) : QVariant();
            if (!v.isValid()) continue;
            const Ft8PocDecode d = v.value<Ft8PocDecode>();
            if (lastOnly && d.slotStartMs != slotStartMs) continue;
            bool has = false;
            for (const QString& w : d.message.split(QLatin1Char(' '), Qt::SkipEmptyParts))
                has = has || w == call || Ft8Message::bareCall(w) == call;
            if (!has) continue;
            if (!lead->data(kDrawnRole).isValid())
                lead->setData(kDrawnRole, QVariantList{lead->data(Qt::ForegroundRole), lead->font().bold()});
            const Ft8Highlight hl = highlightFor(d);
            if (hl.external) {
                applyHighlight(table, r, hl);
                continue;
            }
            // Cleared: the row as it was drawn, not as today's rules would draw it.
            const QVariantList drawn = lead->data(kDrawnRole).toList();
            for (int c = 0; c < table->columnCount(); ++c)
                if (QTableWidgetItem* item = table->item(r, c)) {
                    item->setData(Qt::ForegroundRole, drawn.value(0));
                    QFont f = item->font();
                    f.setBold(drawn.value(1).toBool());
                    item->setFont(f);
                }
        }
    }
}

// WSJT-X MainWindow::locationChange: the grid for this session, over the configured one.
void Ft8PocDialog::onUdpLocation(const QString& grid)
{
    m_model->setSessionGrid(grid);
    applyMyGrid();
    tick();
}

// "Notify on accepted UDP request" and "Accepted UDP request restores window": WSJT-X applies them to a
// Reply that found its decode and to a Configure (mainwindow.cpp:13303-13311, 15443-15453).
void Ft8PocDialog::bringForward()
{
    const Ft8PocConfig::Network& nw = m_model->config().network;
    if (nw.notify) {
        show();
        raise();
        activateWindow();
    }
    if (nw.restoreWindow && isMinimized()) {
        showNormal();
        raise();
    }
}

// replyToCQ (mainwindow.cpp:13279-13333): the decode the request names must be one of Band activity's lines;
// then the window comes forward and the panel does what a double-click does (and resets the Tx watchdog).
void Ft8PocDialog::onUdpReply(const Ft8Udp::Request& r)
{
    const Ft8PocDecode* found = nullptr;
    for (int i = int(m_kept.size()) - 1; i >= 0 && !found; --i) {   // the newest first, as the backward search
        if (!filteredOut(m_kept[i]) && Ft8UdpServer::replyMatches(r, m_kept[i])) found = &m_kept[i];
    }
    if (!found) {
        qCInfo(lcFt8Poc) << "UDP Reply ignored, decode not found:" << r.replyMessage;
        return;
    }
    bringForward();
    const Ft8PocDecode decode = *found;   // the panel may change the list
    m_qsoPanel->onUdpReply(seqDecode(decode, true), Qt::KeyboardModifiers(quint32(r.replyModifiers) << 24));
    QApplication::alert(this);
}

void Ft8PocDialog::onUdpHaltTx(bool autoOnly)
{
    m_qsoPanel->onUdpHaltTx(autoOnly);
}

void Ft8PocDialog::onUdpFreeText(const QString& text, bool send)
{
    m_qsoPanel->onUdpFreeText(text, send);
    QApplication::alert(this);
}

// remote_configure (mainwindow.cpp:15373-15455) as FT8 and FT4 have it. Mode: FT8 and FT4 only (another
// mode is ignored with a log line, the rest still applies). The frequency tolerance, sub-mode, fast mode and
// T/R period have no visible widget in these modes (10740-10750), so WSJT-X ignores them too.
void Ft8PocDialog::onUdpConfigure(const Ft8Udp::Request& r)
{
    if (!r.cfgMode.isEmpty() && r.cfgMode != m_model->config().decoder.mode) {
        if (r.cfgMode == QLatin1String("FT8") || r.cfgMode == QLatin1String("FT4")) {
            if (!switchMode(r.cfgMode))
                qCInfo(lcFt8Poc) << "UDP Configure: mode" << r.cfgMode << "not set while transmitting";
        } else {
            qCInfo(lcFt8Poc) << "UDP Configure: mode" << r.cfgMode << "is not available here, ignored";
        }
    }
    if (r.cfgRxDf != Ft8Udp::kNotApplicable) {
        m_blockUdpStatus = true;
        m_qsoPanel->setRxOffset(int(std::min<quint32>(r.cfgRxDf, 100000)));
        m_blockUdpStatus = false;
    }
    m_qsoPanel->onUdpConfigure(r.cfgDxCall, r.cfgDxGrid, r.cfgGenerateMessages);
    bringForward();
    QApplication::alert(this);
    sendUdpStatus();
}

// ---- logging -------------------------------------------------------------------------

void Ft8PocDialog::applyLoggingConfig()
{
    const Ft8PocConfig& cfg = m_model->config();
    m_logger->setConfig(cfg.logging);
    m_logger->setLogDir(Ft8Saver::allTxtDir(cfg.saving));   // next to ALL.TXT, never WSJT-X's own folder
    // The contest log lives there too; a new folder has its own.
    const QString cabrilloPath = Ft8CabrilloLog::filePath(Ft8Saver::allTxtDir(cfg.saving));
    if (m_cabrillo && m_cabrillo->path() != cabrilloPath) {
        m_cabrillo->setPath(cabrilloPath);
        if (m_cabrilloWindow) m_cabrilloWindow->refresh();
    }
    // The Fox log lives there too (it holds only what a Fox logged).
    const QString foxLogPath = Ft8Saver::allTxtDir(cfg.saving) + QStringLiteral("/fox_log.tsv");
    if (m_qsoPanel->foxLog().path() != foxLogPath) {
        m_qsoPanel->foxLog().load(foxLogPath);
        if (m_foxLogWindow) refreshFox();
    }
    updateActivityIndicator();
    if (m_dxcc) m_dxcc->loadOwnLog(m_logger->logPath());   // a new folder's log counts too (a QSO in both counts once)
}

// logQSOTimer.start(0): after the event that completed the QSO (mainwindow.cpp:1028).
void Ft8PocDialog::onLogQsoRequested(const Ft8QsoComplete& qso, bool automatic)
{
    QTimer::singleShot(0, this, [this, qso, automatic] { startLogging(qso, automatic); });
}

// LogQSO::initLogQSO (logqso.cpp:214): nothing happens while the dialog is already showing; otherwise it is
// filled and shown, or accepted at once for an automatic log.
void Ft8PocDialog::startLogging(const Ft8QsoComplete& qso, bool automatic)
{
    if (m_logDialog && m_logDialog->isVisible()) return;
    const Ft8PocConfig& cfg = m_model->config();
    SliceModel* slice = m_model->slice();
    // The logged frequency is the dial plus the Tx offset (mainwindow.cpp:10594).
    const quint64 dialHz = slice ? quint64(std::llround(slice->frequency() * 1.0e6)) + quint64(std::max(qso.txFreq, 0)) : 0;
    const Ft8LogQso initial = Ft8Log::initialQso(qso, Ft8ModeInfo::name(m_model->mode()), dialHz,
                                                 Ft8FrequencyList::bandName(qint64(dialHz)), m_model->myCall(),
                                                 m_model->myGrid(), cfg.logging, cfg.contest);
    // A QSO with a station heard in a simulated decode is not a QSO: it goes to the test log, never the real one.
    const bool simulated = m_simCalls.contains(Ft8Message::baseCall(qso.dxCall.toUpper()));
    // An automatic log of an activity's QSO needs its exchange (LogQSO::accept, logqso.cpp:379-426); without it the
    // dialog opens, as it does in WSJT-X.
    Ft8LogQso automaticQso = initial;
    QString why;
    if (automatic && Ft8Contest::finalizeQso(initial.specOp, automaticQso, &why)) {
        onQsoAccepted(automaticQso, cfg.logging.remember, false, simulated);
        return;
    }
    m_logDialog = new Ft8LogQsoDialog(
        initial, cfg.logging.remember, simulated ? m_logger->testLogPath() : m_logger->logPath(), this,
        simulated ? tr("SIMULATED QSO: this contact used decodes injected by the automation bridge. It goes to the "
                       "test log (%1), not your log, and is not sent to UDP, Cloudlog or eQSL.")
                        .arg(m_logger->testLogPath())
                  : QString());
    connect(m_logDialog, &Ft8LogQsoDialog::qsoAccepted, this,
            [this, simulated](const Ft8LogQso& q, const Ft8PocConfig::Logging::Remember& r) {
                onQsoAccepted(q, r, true, simulated);
            });
    m_logDialog->show();
    m_logDialog->raise();
}

// acceptQSO (mainwindow.cpp:10619): the logger does steps 1-5, the panel step 6.
void Ft8PocDialog::onQsoAccepted(const Ft8LogQso& q, const Ft8PocConfig::Logging::Remember& remember,
                                 bool storeRemember, bool simulated)
{
    QString error;
    if (simulated) {
        // The test log only: no real log, worked-before, UDP, N1MM, Cloudlog or eQSL (Ft8QsoLogger::acceptSimulated).
        if (m_logger->acceptSimulated(q, &error))
            showWarning(tr("Simulated QSO with %1 written to the test log %2 only").arg(q.call, m_logger->testLogPath()));
        else
            showWarning(error);
        m_simCalls.remove(Ft8Message::baseCall(q.call.toUpper()));   // logged: the next QSO with it is judged afresh
        m_qsoPanel->finishQso();
        return;
    }
    if (!m_logger->accept(q, &error)) {
        showWarning(error);
        if (m_logger->lastRefused()) return;   // not logged at all (an activity's QSO the contest log refused)
    }
    m_qsoPanel->finishQso();
    if (m_cabrilloWindow) m_cabrilloWindow->refresh();
    if (storeRemember && !(remember == m_model->config().logging.remember)) {
        Ft8PocConfig cfg = m_model->config();
        cfg.logging.remember = remember;
        m_model->setConfig(cfg);
        m_pendingSave = m_model->config();
        m_saveTimer->start();
    }
}

// ---- special operating activity (item 14) ---------------------------------------------------------

// The activity in force: the Special Operating Activity page's, but Fox and Hound are FT8's only (3674-3678).
Ft8SpecOp Ft8PocDialog::activityNow() const
{
    return Ft8Contest::forMode(Ft8Contest::activity(m_model->config().contest), m_model->mode() == Ft8Mode::Ft4);
}

Ft8FalseDecodeFilter::Context Ft8PocDialog::fdrContext(const Ft8PocDecode& d) const
{
    Ft8FalseDecodeFilter::Context c;
    c.reduceFalseDecodes = m_model->config().decoder.reduceFalseDecodes;
    c.mode = Ft8ModeInfo::fromName(d.mode);
    c.specOpNone = Ft8Contest::forMode(Ft8Contest::activity(m_model->config().contest), c.mode == Ft8Mode::Ft4)
                   == Ft8SpecOp::None;
    const Ft8MultithreadSettings mt = m_model->effectiveMultithread();
    c.multithread = c.mode == Ft8Mode::Ft8 && mt.enabled;
    c.multithreadEarly = c.multithread && mt.decoderStart < 2;   // 2-Stage, 3-Stage (Ft8StageSchedule)
    c.dialMhz = d.dialMhz;
    c.slotStartMs = d.slotStartMs;
    return c;
}

// The indicator (WSJT-X's labDXped, mainwindow.cpp:11051-11118): the activity's name, only while one is selected.
void Ft8PocDialog::updateActivityIndicator()
{
    const Ft8SpecOp op = activityNow();
    m_specOpChip->setText(Ft8Contest::indicatorText(op));
    m_specOpChip->setToolTip(op == Ft8SpecOp::None ? QString()
                                                 : tr("Special operating activity: %1. Change it in Settings, Special "
                                                      "Operating Activity.").arg(Ft8Contest::pageName(op)));
    m_specOpChip->setVisible(op != Ft8SpecOp::None);
    // Fox: "Stations calling DXpedition <call>" instead of Band activity (mainwindow.cpp:11020-11024).
    if (m_activityStack) {
        const bool fox = op == Ft8SpecOp::Fox;
        m_activityStack->setCurrentIndex(fox ? 1 : 0);
        m_cqChip->setVisible(!fox);
        m_bpChip->setVisible(!fox);
        if (m_activityTitle) {
            m_activityTitle->setText(fox ? tr("Stations calling DXpedition %1").arg(m_model->myCall()) : tr("Band activity"));
        }
        if (fox) refreshFox();
    }
}

// on_contest_log_action_triggered (mainwindow.cpp:4870).
void Ft8PocDialog::showCabrilloLog()
{
    if (!m_cabrilloWindow) m_cabrilloWindow = new Ft8CabrilloLogWindow(m_cabrillo, this);
    m_cabrilloWindow->refresh();
    m_cabrilloWindow->show();
    m_cabrilloWindow->raise();
}

// ---- Fox (sprint item 15) -------------------------------------------------------------------------------------

// A Fox's decodes go to its queues (7560: no processMessage for a Fox); a new slot ends the last one's list
// (houndCallers() runs when a decode is done, 5742).
void Ft8PocDialog::feedFox(const Ft8PocDecode& d)
{
    if (!m_qsoPanel->foxMode()) return;
    if (d.slotStartMs != m_foxPeriodMs) {
        if (m_foxPeriodMs != 0) m_qsoPanel->foxEndPeriod(m_foxPeriodMs);
        m_foxPeriodMs = d.slotStartMs;
    }
    m_qsoPanel->onFoxDecode(d.message, d.snr, d.hz, d.slotStartMs);
}

// The callers list, the Fox log window's counts and rate.
void Ft8PocDialog::refreshFox()
{
    if (!m_foxCallers) return;
    if (m_qsoPanel->foxMode()) {
        const QList<Ft8HoundCaller> callers = m_qsoPanel->foxCallers();
        m_foxCallers->setCallers(callers);
        m_activitySub->setText(tr("%1 calling").arg(callers.size()));
    }
    if (m_foxLogWindow) {
        m_foxLogWindow->setCounts(m_qsoPanel->foxSequencer().callersCount(),
                                  int(m_qsoPanel->foxSequencer().state().inProgress.size()));
        m_foxLogWindow->refresh(QDateTime::currentDateTimeUtc());
    }
}

// on_fox_log_action_triggered (mainwindow.cpp:4853): the Fox log lives next to ALL.TXT.
void Ft8PocDialog::showFoxLog()
{
    if (!m_foxLogWindow) {
        m_foxLogWindow = new Ft8FoxLogWindow(&m_qsoPanel->foxLog(), this);
        connect(m_foxLogWindow, &Ft8FoxLogWindow::exportRequested, this, [this] { exportFoxLog(); });
        connect(m_foxLogWindow, &Ft8FoxLogWindow::resetRequested, this, [this] { resetFoxLog(); });
    }
    refreshFox();
    m_foxLogWindow->show();
    m_foxLogWindow->raise();
}

void Ft8PocDialog::exportFoxLog()
{
    const QString path = QFileDialog::getSaveFileName(this, tr("Export ADIF Log File"),
                                                      Ft8Saver::allTxtDir(m_model->config().saving), tr("ADIF Log (*.adi)"));
    if (path.isEmpty()) return;
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Text)) {
        showWarning(tr("Cannot open \"%1\" for writing: %2").arg(path, f.errorString()));
        return;
    }
    f.write(m_qsoPanel->foxLog().exportAdif(m_model->myCall(), m_model->myGrid(), m_model->config().logging.opCall));
    showWarning(tr("Fox log saved to %1").arg(path));
}

void Ft8PocDialog::resetFoxLog()
{
    if (QMessageBox::question(this, tr("Confirm Reset"),
                              tr("Are you sure you want to erase the Fox log and start a new one?")) != QMessageBox::Yes)
        return;
    m_qsoPanel->foxLog().reset();
    refreshFox();
}

// on_actionExport_Cabrillo_log_triggered (mainwindow.cpp:11991): the fields, then where to save. Nothing is written
// anywhere but the file the operator picks.
void Ft8PocDialog::exportCabrillo()
{
    auto* dlg = new Ft8CabrilloExportDialog(m_model->config().contest.cabrillo, this);
    connect(dlg, &Ft8CabrilloExportDialog::exportRequested, this,
            [this](const Ft8PocConfig::Contest::Cabrillo& header) {
                Ft8PocConfig cfg = m_model->config();
                cfg.contest.cabrillo = header;
                m_model->setConfig(cfg);
                m_pendingSave = m_model->config();
                m_saveTimer->start();
                const QString path = QFileDialog::getSaveFileName(
                    this, tr("Save Log File"), Ft8Saver::allTxtDir(m_model->config().saving),
                    tr("Cabrillo Log (*.cbr)"));
                if (path.isEmpty()) return;
                QString error;
                if (m_cabrillo->exportTo(path, m_model->config().contest.cabrillo, m_model->myCall(), &error))
                    showWarning(tr("Cabrillo log saved to %1").arg(path));
                else
                    showWarning(error);
            });
    dlg->show();
    dlg->raise();
}

// on_reset_cabrillo_log_action_triggered (mainwindow.cpp:11971): after a confirmation. The serial number goes back
// to 1 (not for the "SCC" exchange); the ADIF log keeps the QSOs.
void Ft8PocDialog::resetCabrillo()
{
    if (QMessageBox::question(this, tr("Confirm Reset"),
                              tr("Are you sure you want to erase your contest log?\n\nDoing this will remove all QSO "
                                 "records for the current contest. They will be kept in the ADIF log file but will not "
                                 "be available for export in your Cabrillo log.")) != QMessageBox::Yes)
        return;
    QString error;
    if (!m_cabrillo->reset(&error)) {
        showWarning(error);
        return;
    }
    if (m_model->config().contest.rttyExchange != QLatin1String("SCC")) m_qsoPanel->setSerialNumber(1);
    if (m_cabrilloWindow) m_cabrilloWindow->refresh();
}

// ---- automation support (sprint item 17) ----------------------------------------------------------

namespace {

QString progressName(Ft8QsoProgress p)
{
    switch (p) {
    case Ft8QsoProgress::Calling: return QStringLiteral("Calling");
    case Ft8QsoProgress::Replying: return QStringLiteral("Replying");
    case Ft8QsoProgress::Report: return QStringLiteral("Report");
    case Ft8QsoProgress::RogerReport: return QStringLiteral("RogerReport");
    case Ft8QsoProgress::Rogers: return QStringLiteral("Rogers");
    case Ft8QsoProgress::Signoff: return QStringLiteral("Signoff");
    }
    return QString();
}

QString txStateName(Ft8TxController::State s)
{
    switch (s) {
    case Ft8TxController::State::Off: return QStringLiteral("Off");
    case Ft8TxController::State::Armed: return QStringLiteral("Armed");
    case Ft8TxController::State::Transmitting: return QStringLiteral("Transmitting");
    case Ft8TxController::State::Tuning: return QStringLiteral("Tuning");
    }
    return QString();
}

QString stopKindName(Ft8TxController::StopKind k)
{
    switch (k) {
    case Ft8TxController::StopKind::Halt: return QStringLiteral("Halt");
    case Ft8TxController::StopKind::Fault: return QStringLiteral("Fault");
    case Ft8TxController::StopKind::Watchdog: return QStringLiteral("Watchdog");
    case Ft8TxController::StopKind::TuneWatchdog: return QStringLiteral("TuneWatchdog");
    case Ft8TxController::StopKind::Shutdown: return QStringLiteral("Shutdown");
    }
    return QString();
}

} // namespace

QJsonObject Ft8PocDialog::automationSnapshot(const QString& selectorIn, int limit) const
{
    const QString selector = selectorIn.trimmed().toLower();
    const Ft8PocConfig& cfg = m_model->config();
    SliceModel* slice = m_model->slice();
    const bool all = selector.isEmpty();
    QJsonObject out;

    if (all) {
        out[QStringLiteral("window")] = QJsonObject{
            {QStringLiteral("open"), isVisible()},
            {QStringLiteral("monitoring"), m_model->isRunning()},
            {QStringLiteral("decoding"), m_model->isDecoding()},
            {QStringLiteral("replaying"), m_model->isReplaying()},
            {QStringLiteral("replayText"), m_model->replayText()},
            {QStringLiteral("lastReplay"), m_lastReplayNote},
            {QStringLiteral("mode"), Ft8ModeInfo::name(m_model->mode())},
            {QStringLiteral("dialMhz"), slice ? slice->frequency() : 0.0},
            {QStringLiteral("band"), slice ? BandSettings::bandForFrequency(slice->frequency()) : QString()},
            {QStringLiteral("rxOffsetHz"), m_qsoPanel->rxOffset()},
            {QStringLiteral("rxGainDb"), m_model->config().decoder.rxGainDb},
            {QStringLiteral("txOffsetHz"), m_qsoPanel->txOffset()},
            {QStringLiteral("myCall"), m_model->myCall()},
            {QStringLiteral("myGrid"), m_model->myGrid()},
            {QStringLiteral("mapStations"), m_stations.size()},
            {QStringLiteral("mapView"), cfg.map.view},
            {QStringLiteral("mapShown"), QJsonArray::fromStringList(m_mapShown)},
            {QStringLiteral("bandActivityRows"), m_activity->rowCount()},
        };
    }

    if (all || selector == QLatin1String("decodes")) {
        QJsonArray rows;
        const qsizetype first = std::max<qsizetype>(0, m_kept.size() - limit);
        for (qsizetype i = first; i < m_kept.size(); ++i) {
            const Ft8PocDecode& d = m_kept[i];
            const Ft8Highlight hl = highlightFor(d);
            rows.append(QJsonObject{
                {QStringLiteral("slotUtc"), hhmmss(d.slotUtc)},
                {QStringLiteral("stage"), d.stage},
                {QStringLiteral("snr"), d.snr},
                {QStringLiteral("dt"), d.dt},
                {QStringLiteral("hz"), d.hz},
                {QStringLiteral("message"), d.message},
                {QStringLiteral("ap"), d.ap},
                {QStringLiteral("mode"), d.mode},
                {QStringLiteral("band"), d.band},
                {QStringLiteral("highlight"), hl.matched ? QJsonValue(hl.key) : QJsonValue()},
                {QStringLiteral("filteredOut"), filteredOut(d)},
                {QStringLiteral("simulated"), d.simulated},
                {QStringLiteral("replayed"), d.replayed},
            });
        }
        out[QStringLiteral("decodes")] = rows;
    }

    if (all || selector == QLatin1String("slots")) {
        QJsonArray rows;
        const QVector<Ft8SlotRecord> recs = m_model->slotRecords();
        const qsizetype first = std::max<qsizetype>(0, recs.size() - limit);
        for (qsizetype i = first; i < recs.size(); ++i) {
            const Ft8SlotRecord& r = recs[i];
            QJsonArray stages;
            for (const Ft8SlotRecord::Stage& st : r.stages)
                stages.append(QJsonObject{{QStringLiteral("stage"), st.stage}, {QStringLiteral("startS"), st.startS},
                                          {QStringLiteral("doneS"), st.doneS}, {QStringLiteral("decodes"), st.decodes}});
            rows.append(QJsonObject{
                {QStringLiteral("slotUtc"), hhmmss(r.slotUtc)},
                {QStringLiteral("mode"), r.mode},
                {QStringLiteral("band"), r.band},
                {QStringLiteral("decoded"), r.decoded},
                {QStringLiteral("skipReason"), r.skipReason},
                {QStringLiteral("captureMs"), double(r.captureMs)},
                {QStringLiteral("processedMs"), double(r.processedMs)},
                {QStringLiteral("lagMs"), double(r.lagMs())},
                {QStringLiteral("stages"), stages},
                {QStringLiteral("decodes"), r.decodes},
                {QStringLiteral("replayed"), r.replayed},
            });
        }
        out[QStringLiteral("slots")] = rows;
    }

    if (all || selector == QLatin1String("qso")) {
        const Ft8QsoSequencer& q = m_qsoPanel->sequencer();
        QJsonArray tx;
        for (const QString& t : q.txSet().tx) tx.append(t);
        out[QStringLiteral("qso")] = QJsonObject{
            {QStringLiteral("progress"), progressName(q.progress())},
            {QStringLiteral("ntx"), q.ntx()},
            {QStringLiteral("tx"), tx},
            {QStringLiteral("txMessage"), q.txMessage()},
            {QStringLiteral("dxCall"), q.dxCall()},
            {QStringLiteral("dxGrid"), q.dxGrid()},
            {QStringLiteral("report"), q.report()},
            {QStringLiteral("rptSent"), q.rptSent()},
            {QStringLiteral("rptRcvd"), q.rptRcvd()},
            {QStringLiteral("callingCq"), q.callingCq()},
            {QStringLiteral("txFirst"), m_qsoPanel->txFirst()},   // the box keying uses, not the sequencer's last pick
            {QStringLiteral("txEnabled"), q.txEnabled()},
            {QStringLiteral("respond"), ft8RespondText(q.settings().respond)},
            {QStringLiteral("pounce"), q.pounce()},
            {QStringLiteral("waitCall"), q.waitCall()},
            {QStringLiteral("bestSp"), q.bestSp()},
            {QStringLiteral("qrz"), m_qsoPanel->qrzSnapshot()},
        };
    }

    if (all || selector == QLatin1String("tx")) {
        QJsonObject t;
        if (m_txCtl) {
            t = QJsonObject{
                {QStringLiteral("state"), txStateName(m_txCtl->state())},
                {QStringLiteral("enabled"), m_txCtl->isEnabled()},
                {QStringLiteral("status"), m_txCtl->statusText()},
                {QStringLiteral("watchdogMinutesLeft"), m_txCtl->watchdogMinutesLeft()},
                {QStringLiteral("overMessage"), m_txCtl->currentMessage()},
                {QStringLiteral("overSlotUtc"), m_txCtl->overSlotStartMs() > 0
                     ? QJsonValue(hhmmss(Ft8ModeInfo::nutc(m_txCtl->overSlotStartMs()))) : QJsonValue()},
                {QStringLiteral("blocked"), m_txCtl->blockReason()},
                {QStringLiteral("lastStopReason"), m_txCtl->hasStopped() ? QJsonValue(m_txCtl->lastStopReason()) : QJsonValue()},
                {QStringLiteral("lastStopKind"), m_txCtl->hasStopped() ? QJsonValue(stopKindName(m_txCtl->lastStopKind())) : QJsonValue()},
            };
        } else {
            t = QJsonObject{{QStringLiteral("state"), QStringLiteral("Off")}, {QStringLiteral("enabled"), false},
                            {QStringLiteral("status"), tr("Transmit is not available")}};
        }
        out[QStringLiteral("tx")] = t;
    }

    if (all || selector == QLatin1String("config")) {
        const QJsonObject c = Ft8AutomationArgs::configSnapshot(
            cfg, m_secrets && !m_secrets->cloudlogApiKey().isEmpty(), m_secrets && !m_secrets->eqslPassword().isEmpty());
        out[QStringLiteral("config")] = c;
    }
    return out;
}

bool Ft8PocDialog::replayFiles(const QString& path, bool all, QString* error)
{
    auto refuse = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    QString why;
    const QStringList files = Ft8Replay::filesFor(path, all, &why);
    if (files.isEmpty()) return refuse(why);
    // Decoding files while the transmitter is armed or on the air would let a replayed signal start a QSO.
    if (txBusy() || (m_txCtl && m_txCtl->isEnabled())) return refuse(tr("Halt Tx first"));
    if (!m_model->startReplay(files, &why)) return refuse(why);
    return true;
}

bool Ft8PocDialog::injectDecode(const Ft8Jt9PocModel::Injection& injection, QString* error)
{
    return m_model->injectDecode(injection, error);
}

// The model started or finished a replay: Tx is refused for as long as it runs (WSJT-X allows Tx during disk
// decode; replayed decodes must never start a real QSO), and the slot clock says "Replay".
void Ft8PocDialog::onReplayChanged(bool on, const QString& text)
{
    m_qsoPanel->setReplaying(on);
    if (m_txCtl) m_txCtl->setBlocked(on ? tr("Replaying files") : QString());
    m_clock->setReplay(on ? (text.isEmpty() ? tr("Replay") : text) : QString());
    if (on) showWarning(text);
}

void Ft8PocDialog::openReplayFile(bool all)
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Open File"), Ft8Saver::saveDir(m_model->config().saving),
                                                      tr("WSJT Files (*.wav)"));
    if (path.isEmpty()) return;
    QString error;
    if (!replayFiles(path, all, &error)) showWarning(tr("Cannot replay: %1").arg(error));
}

void Ft8PocDialog::openReplayFolder()
{
    const QString path = QFileDialog::getExistingDirectory(this, tr("Open Folder"), Ft8Saver::saveDir(m_model->config().saving));
    if (path.isEmpty()) return;
    QString error;
    if (!replayFiles(path, true, &error)) showWarning(tr("Cannot replay: %1").arg(error));
}

} // namespace AetherSDR

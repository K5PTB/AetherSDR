// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Window.h"

#include "CanonIndicators.h"
#include "GlassControls.h"
#include "GlassGround.h"
#include "CanonMessageBox.h"
#include "CanonScrollBarStyle.h"
#include "CanonTableStyle.h"
#include "FramelessResizer.h"
#include "Ft8CabrilloWindow.h"
#include "Ft8ConfigDialog.h"
#include "Ft8LogQsoDialog.h"
#include "Ft8QsoPanel.h"
#include "KeyboardKeyingGuard.h"
#include "Ft8InputMeter.h"
#include "Ft8WaterfallWidget.h"
#include "ModemChrome.h"
#include "core/AppSettings.h"
#include "core/CtyDatParser.h"
#include "core/DxccColorProvider.h"
#include "core/MaidenheadLocator.h"
#include "core/PskReporterClient.h"
#include "core/ThemeManager.h"
#include "map/MapDisplayWidget.h"
#include "GuardedSlider.h"
#include "models/BandSettings.h"
#include "models/Ft8AlertPlayer.h"
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8Jt9Version.h"
#include "models/Ft8LotwUsers.h"
#include "models/Ft8WsjtxCredit.h"
#include "models/Ft8MapSelection.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8PskReporterSpotter.h"
#include "models/Ft8QsoLogger.h"
#include "models/Ft8TxController.h"
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8UdpServer.h"
#include "models/Ft8FrequencyList.h"
#include "models/Ft8Message.h"
#include "models/Ft8RxPaneRule.h"
#include "models/Ft8ReplayFile.h"
#include "models/Ft8Saver.h"
#include "models/SliceModel.h"

#include <QFileDialog>
#include <QJsonDocument>
#include <QJsonObject>
#include <QUrl>
#include <QMap>
#include <QActionGroup>
#include <QMenu>
#include <QComboBox>
#include <QKeyEvent>
#include <QCheckBox>
#include <QApplication>
#include <QDateTime>
#include <QDesktopServices>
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
#include <QLabel>
#include <QLoggingCategory>
#include <QSlider>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QResizeEvent>
#include <QPainter>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QStyledItemDelegate>
#include <QSpinBox>
#include <QSplitter>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QTimeZone>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <utility>

Q_DECLARE_LOGGING_CATEGORY(lcFt8)

namespace AetherSDR {

namespace {
// What the lists, the waterfall and the map call the color's reason: the rule, or a program's own highlight.
QString highlightName(const QString& key)
{
    return key == Ft8Highlighter::kExternalKey ? Ft8Window::tr("UDP highlight") : Ft8ToolConfig::Highlight::ruleName(key);
}

constexpr int kMaxActivityRows = 3000;
constexpr int kMaxQsoRows = 500;
constexpr double kNearSpanDeg = 40.0;
constexpr double kWorldSpanDeg = 120.0;           // MapView's widest

enum Column { ColUtc, ColDb, ColDt, ColHz, ColMessage, ColCountry, ColDist, ColAz, ColCount };

// What each decode column must hold at its default width, in characters. The UTC is
// "hh:mm:ss"; dB and DT are "-30" and "-0.9"; Hz up to 4 digits; a message is at most 37 characters; the
// Country is the longest entity name in resources/cty.dat ("Central African Republic" and five others, 24);
// the distance is at most 20037 km and the azimuth "359" and the degree sign. The widths are measured on the
// table's font ('0' wide, as the tables are monospace), not from the contents, which would stall the GUI.
constexpr int kColChars[ColCount] = {8, 3, 4, 4, 37, 24, 5, 4};
constexpr int kColPad = 16;           // the cell's margins and the section's own

// The operator's splitters and column widths: one JSON object under one key.
const char kLayoutKey[] = "Ft8WindowLayout";
const char kActivityColsKey[] = "activityColumns";
const char kRxColsKey[] = "rxColumns";
const char kTopSplitKey[] = "topSplit";
const char kPaneSplitKey[] = "paneSplit";
// The same two with RX/QSO beside the waterfall: another arrangement, with shares of its own.
const char kTopBesideSplitKey[] = "topSplitRxBeside";
const char kPaneBesideSplitKey[] = "paneSplitRxBeside";
const char kPanelsKey[] = "panels";

QJsonObject savedLayout()
{
    return QJsonDocument::fromJson(AppSettings::instance().value(QLatin1String(kLayoutKey)).toString().toUtf8()).object();
}

void saveLayout(const QJsonObject& layout)
{
    AppSettings::instance().setValue(QLatin1String(kLayoutKey),
        QString::fromUtf8(QJsonDocument(layout).toJson(QJsonDocument::Compact)));
    AppSettings::instance().save();
}

// A slot separator row in the Rx Frequency pane keeps its base text here.
constexpr int kHeaderRole = Qt::UserRole + 2;
constexpr double kMilesPerKm = 0.621371;

// A decode row keeps its decode in its first cell (a UDP highlight's call and period) and, once a UDP highlight
// recolored it, the color and weight it was drawn with, {foreground, bold}, to go back to when that is cleared
// (WSJT-X's reset_selection).
constexpr int kDecodeRole = Qt::UserRole;
constexpr int kDrawnRole = Qt::UserRole + 1;

// A decode as the QSO sequencer takes it. `standard` stays unset: jt9 does not say whether a line is a standard
// message, so the sequencer works it out. One from a saved file can never turn Enable Tx on.
Ft8SeqDecode seqDecode(const Ft8Decode& d, bool eligible)
{
    Ft8SeqDecode sd;
    sd.message = d.message;
    sd.snr = d.snr;
    sd.dt = d.dt;
    sd.hz = d.hz;
    sd.slotSeconds = (d.slotStartMs / 1000) % 86400;
    sd.eligible = eligible;
    sd.simulated = d.replayed;
    return sd;
}

// The decode a row keeps; false for a separator row and for a message of ours.
bool rowDecode(const QTableWidget* table, int row, Ft8Decode* decode)
{
    const QTableWidgetItem* first = table->item(row, 0);
    const QVariant v = first ? first->data(kDecodeRole) : QVariant();
    if (!v.isValid()) return false;
    *decode = v.value<Ft8Decode>();
    return true;
}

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

// A selected row keeps its highlight color: the window's chrome sets one selection text color for
// every view, which turned a double-clicked decode from its rule's color to the default. The selection fill still
// marks the row; a row with no color of its own keeps the table's text color.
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
// one line. The window's look began from a screenshot of OpenX6X00's FT8 page; none of its code is used.
static QString ft8Acknowledgments()
{
    return QObject::tr("User interface inspired by the FT8 page of the OpenX6X00 configurator.\n"
                       "Country data: cty.dat by Jim Reisert, AD1C (country-files.com).\n"
                       "LoTW user list: ARRL Logbook of The World.\n"
                       "Reception reports: PSK Reporter (pskreporter.info), by Philip Gladstone, N1DQ; its live feed "
                       "(mqtt.pskreporter.info), by Tom Fanning, M0LTE.\n"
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

// The bottom strip: two groups on one line, or on two when the window is too narrow for one.
class WrappingStrip : public QWidget {
public:
    explicit WrappingStrip(QWidget* parent) : QWidget(parent)
    {
        m_lines = new QBoxLayout(QBoxLayout::LeftToRight, this);
        m_lines->setContentsMargins(0, 0, 0, 0);
        m_lines->setSpacing(kGap);
        for (QHBoxLayout** group : {&m_first, &m_second}) {
            *group = new QHBoxLayout;
            (*group)->setSpacing(kGap);
            m_lines->addLayout(*group, group == &m_first ? 1 : 0);
        }
    }
    QHBoxLayout* first() const { return m_first; }
    QHBoxLayout* second() const { return m_second; }
    // As narrow as the wider group: the window may shrink to that, and the strip then takes a second line.
    QSize minimumSizeHint() const override
    {
        return {std::max(m_first->minimumSize().width(), m_second->minimumSize().width()), m_lines->minimumSize().height()};
    }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QWidget::resizeEvent(event);
        wrap();
    }
    bool event(QEvent* event) override
    {
        const bool done = QWidget::event(event);
        if (event->type() == QEvent::LayoutRequest) wrap();   // the watchdog came or went
        return done;
    }

private:
    void wrap()
    {
        const bool two = width() < m_first->minimumSize().width() + kGap + m_second->minimumSize().width();
        const auto direction = two ? QBoxLayout::TopToBottom : QBoxLayout::LeftToRight;
        if (m_lines->direction() == direction) return;
        m_lines->setDirection(direction);
        updateGeometry();
    }

    static constexpr int kGap = 10;
    QBoxLayout* m_lines;
    QHBoxLayout* m_first{nullptr};
    QHBoxLayout* m_second{nullptr};
};

// The header's credit to WSJT-X, right-justified against the close button: one line, with WSJT-X's own copyright
// notice in its tooltip, and in a message box on a click (as WSJT-X's Help > Copyright Notice shows it).
class WsjtxCreditButton : public QPushButton {
public:
    explicit WsjtxCreditButton(QWidget* parent) : QPushButton(QString::fromUtf8(Ft8WsjtxCredit::kShortCredit), parent)
    {
        setObjectName(QStringLiteral("ft8WsjtxCredit"));
        setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
        setFlat(true);
        setAutoDefault(false);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        const QString notice = QString::fromLatin1(Ft8WsjtxCredit::kNotice);
        // Rich text, so the tooltip wraps instead of running one line across the screen.
        setToolTip(QStringLiteral("<qt>%1</qt>").arg(notice.toHtmlEscaped()));
        setAccessibleName(tr("WSJT-X copyright notice"));
        setAccessibleDescription(notice);
        connect(this, &QPushButton::clicked, this, &WsjtxCreditButton::openNotice);
    }

private:
    void openNotice()
    {
        // The style guide's message box, as the rest of the window is.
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
class WarningChip : public QPushButton {
public:
    explicit WarningChip(QWidget* parent) : QPushButton(parent)
    {
        setObjectName(QStringLiteral("ft8Warning"));
        setFlat(true);
        setAutoDefault(false);
        connect(this, &QPushButton::clicked, this, [this] { setFullText(QString()); });
        setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Fixed);
        setCursor(Qt::PointingHandCursor);
        setFocusPolicy(Qt::StrongFocus);
        hide();
    }
    void setFullText(const QString& text)
    {
        m_full = text;
        setAccessibleName(text);
        setAccessibleDescription(tr("Press Space to dismiss"));
        setToolTip(text.isEmpty() ? QString() : tr("<qt>%1<br>(click to dismiss)</qt>").arg(text.toHtmlEscaped()));
        setVisible(!text.isEmpty());
        elide();
    }
    const QString& fullText() const { return m_full; }
    // The whole text's width, rounded up from the font's fractional advance: a whole-pixel advance can be a fraction
    // short, and a chip that size cut a short warning ("My Call is not s…") with the header's room to spare beside it.
    QSize sizeHint() const override { return {textWidth() + kPad, QPushButton::sizeHint().height()}; }
    QSize minimumSizeHint() const override { return {60, QPushButton::sizeHint().height()}; }

protected:
    void resizeEvent(QResizeEvent* event) override
    {
        QPushButton::resizeEvent(event);
        elide();
    }
    // The sheet's font comes with the polish, after the text may have been set.
    void changeEvent(QEvent* event) override
    {
        QPushButton::changeEvent(event);
        if (event->type() == QEvent::FontChange || event->type() == QEvent::StyleChange) {
            updateGeometry();
            elide();
        }
    }
private:
    // The sheet's padding and the rounded ends, which the label's own width includes.
    static constexpr int kPad = 24;
    int textWidth() const { return int(std::ceil(QFontMetricsF(font()).horizontalAdvance(m_full))) + 1; }
    void elide()
    {
        const int room = std::max(0, width() - kPad);
        // Whole whenever it fits; elidedText alone could still cut a text that fits by its fraction of a pixel.
        QString visible = room >= textWidth() ? m_full : fontMetrics().elidedText(m_full, Qt::ElideRight, room);
        setText(visible.replace(QLatin1Char('&'), QStringLiteral("&&")));
        updateGeometry();
    }
    QString m_full;
};

// The slot clock: where the clock is in the slot (15 s FT8, 7.5 s FT4), with ticks at the
// decode stages (11.8, 13.5 and 14.4 s for the standard FT8 decoder, 6.05 s for FT4; the
// model's schedule).
class Ft8SlotClock : public QWidget {
public:
    explicit Ft8SlotClock(QWidget* parent) : QWidget(parent) { setMinimumSize(225, 24); }   // 150 + 50%
    void setRunning(bool running) { m_running = running; update(); }
    void setStages(const QVector<double>& seconds) { m_stages = seconds; update(); }
    void setMode(Ft8Mode mode) { m_mode = mode; update(); }
    // "Turn progress bar red while transmitting": the fill is the Tx color while this is on.
    void setTransmitting(bool on) { if (on != m_transmitting) { m_transmitting = on; update(); } }
    // Saved files are being decoded: the clock says so instead of the live slot.
    void setReplay(const QString& text) { m_replay = text; update(); }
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
                   m_running ? QObject::tr("Slot %1").arg(slot) : QObject::tr("Stopped"));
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

Ft8Window::Ft8Window(Ft8ReceiveModel* model, DxccColorProvider* dxcc, QWidget* parent)
    : CanonWindow(QStringLiteral("FT8/FT4"), parent, Kind::Workspace)
    , m_model(model)
    , m_dxcc(dxcc)
    , m_cty(dxcc ? dxcc->ctyParser() : nullptr)
{
    setObjectName(QStringLiteral("Ft8Window"));
    theme::setContainer(this, QStringLiteral("canon/ft8"));
    setGeometryKey(QStringLiteral("Ft8WindowGeometry"));
    FramelessResizer::install(this);
    // No fixed minimum: the layout sets it from what the panes need with this platform's fonts, so the window can
    // never be made smaller than its contents (a fixed 720 high once hid a layout that needed 797 and clipped the
    // QSO panel). The layout is kept small enough to fit a 1024x768 screen less a taskbar or a menu bar and Dock
    // (about 965x670 with macOS's font).
    // The first-open size is capped to the screen's free area, for the same small screens.
    {
        QSize launch(1280, 980);
        if (const QScreen* screen = parent ? parent->screen() : QGuiApplication::primaryScreen())
            launch = launch.boundedTo(screen->availableGeometry().size());
        resize(launch);
    }
    setReturnClicksDefault(false);
    // Selection is left to the canon table's control band (never the accent).
    applyCanonSheet(bodyWidget(), [this] {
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
/* The chrome's 10 px a side is more than the measured column widths allow (kColPad). */
QTableWidget#ft8Table::item { padding: 2px 4px; }
QHeaderView::section { padding: 3px 6px; font-size: 11px; }
/* A divider between columns: where a drag resizes one. */
QTableView QHeaderView::section:horizontal { border-right: 1px solid {{color.canon.muted}}; }
QToolButton[chip="true"] {
    color: {{color.canon.inkSoft}};
    background: {{color.canon.key|color.canon.control}};
    border: 1px solid {{color.canon.lineHi}};
    border-radius: 10px;
    padding: 1px 10px;
}
QToolButton[chip="true"]:checked { color: {{color.canon.keyOnInk|color.canon.onAccent}}; background: {{color.canon.keyOn|color.canon.cyan}}; }
QComboBox[compact="true"] { padding: 1px 6px; min-height: 0px; }
QPushButton[compact="true"] { padding: 1px 6px; }
/* The six Tx rows are compact (Ft8QsoPanel): less padding than the window's controls. */
QLineEdit[compact="true"] { padding: 1px 6px; }
/* Tx5 is an editable drop-down: its text field takes the combo's font, so the combo gets the Tx boxes' face. */
QComboBox#ft8Tx5 { font-family: "SF Mono", "Menlo", "Consolas", monospace; font-size: 13px; }
/* The respond box: its padding trimmed so the DX Call row ends where the big buttons do. */
QComboBox[tight="true"] { padding: 1px 2px; }
QSpinBox[compact="true"] { padding: 1px 16px 1px 6px; min-height: 0px; }   /* the right padding is the steppers' */
/* The controls used most (Enable TX, Halt TX, Tune, the band and the mode): larger, bold. */
QPushButton[big="true"], QComboBox[big="true"] { font-size: 15px; font-weight: 700; }
/* A plain drop-down list, not the Mac's menu-style popup: under this sheet the Mac popup opened as a 7 px strip
   (only the current item could be seen). */
QComboBox { combobox-popup: 0; }
/* The dial is on none of the frequency list's entries: the band selector says "Other" in bold red (syncBandCombo). */
QComboBox[offList="true"] { color: {{color.accent.danger}}; font-weight: 700; }
/* File and View are push buttons with a menu, like Settings beside them; no arrow. */
QPushButton#ft8FileBtn::menu-indicator, QPushButton#ft8ViewBtn::menu-indicator { image: none; width: 0px; }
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
QPushButton#ft8WsjtxCredit { border: none; background: transparent; padding: 0px; color: {{color.canon.inkSoft}}; font-size: 11px; }
QPushButton#ft8Warning { border: none; color: {{color.canon.onAccent}}; background: {{color.accent.warning}}; border-radius: 9px; padding: 1px 8px; font-size: 12px; }
/* Auto and Hold TX light up while on, in the chips' color: the chrome's amber is for the armed buttons (Pounce, Reply,
   DX Call), which must stand out. */
QPushButton#ft8AutoSeq:checked:enabled, QPushButton#ft8HoldTx:checked:enabled {
    color: {{color.canon.keyOnInk|color.canon.onAccent}};
    background: {{color.canon.keyOn|color.canon.cyan}};
    border-color: {{color.canon.cyan}};
}
/* TX even / TX odd names one of two choices, neither of them "off": it does not light up. */
QPushButton#ft8TxFirst:checked:enabled {
    color: {{color.canon.cyan}};
    background: {{color.canon.key|color.canon.control}};
    border-color: {{color.canon.lineHi}};
}
QPushButton#ft8TxFirst:checked:enabled:hover { border-color: {{color.canon.aqua}}; }
QPushButton#ft8EnableTx:checked, QPushButton#ft8Tune:checked {
    background: {{color.accent.danger}};
    color: {{color.canon.onAccent}};
}
QLabel#ft8TxWatchdog[warn="true"] { color: {{color.canon.onAccent}}; background: {{color.accent.warning}}; border-radius: 4px; }
QSpinBox:disabled, QLineEdit:disabled { color: {{color.control.unavailable}}; }
)")
             + (GlassGround::active(this)
                    ? QStringLiteral("QToolButton[chip=\"true\"]:checked { border: 2px solid {{color.canon.cyan}}; padding: 0px 9px; }")
                    : QString());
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
    connect(m_displayBtn, &QToolButton::clicked, this, &Ft8Window::showDisplayPanel);
    connect(m_callsChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8ToolConfig cfg = m_model->config();
        cfg.waterfall.showLabels = on;
        applyWaterfallConfig(cfg);
    });
    QWidget* waterfallCard = makeCard(tr("Waterfall"), &m_waterfallSub, m_waterfall,
                                      {m_callsChip, m_displayBtn});

    m_map = new MapDisplayWidget(bodyWidget());
    m_map->setMinimumSize(240, 100);   // with the waterfall's 100, the top panes fit a 768-high screen
    // One chip for the span: its text names the span shown, a click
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
    m_viewBtn->setText(heardByView() ? tr("Sent") : tr("Heard"));
    m_viewBtn->setToolTip(tr("Heard: the stations decoded here. Sent: the stations that reported my signal to PSK "
                             "Reporter. Click to switch."));
    connect(m_viewBtn, &QToolButton::clicked, this, [this] { setMapView(!heardByView()); });
    connect(m_map, &MapDisplayWidget::markerDoubleClicked, this,
            [this](const MapDisplayWidget::Marker& m) { onMapStationDoubleClicked(m.id); });
    m_mapDisplayBtn = new QToolButton(bodyWidget());
    m_mapDisplayBtn->setObjectName(QStringLiteral("ft8MapDisplayBtn"));
    m_mapDisplayBtn->setText(tr("Display"));
    m_mapDisplayBtn->setProperty("chip", true);
    m_mapDisplayBtn->setToolTip(tr("How long stations stay, which ones, and callsign labels"));
    m_mapPanel = buildMapPanel();
    connect(m_mapDisplayBtn, &QToolButton::clicked, this, &Ft8Window::showMapPanel);
    applyMapLook();
    applyMapClicks();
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
        Ft8ToolConfig cfg = m_model->config();
        cfg.filters.cqOnly = on;
        applyWaterfallConfig(cfg);   // from the next decode on, as WSJT-X's cbCQonly (no redraw)
    });
    // Bypass (WSJT-X's BP check box, cbBypass, mainwindow.ui:726): the Filters page stops hiding decodes. CQ only still does.
    m_bpChip = new QToolButton(bodyWidget());
    m_bpChip->setObjectName(QStringLiteral("ft8BypassChip"));
    m_bpChip->setText(tr("Bypass"));
    m_bpChip->setProperty("chip", true);
    m_bpChip->setCheckable(true);
    m_bpChip->setToolTip(tr("Show what the Filters page of the settings hides. The CQ button still applies."));
    m_bpChip->setChecked(m_model->config().filters.bypass);
    connect(m_bpChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8ToolConfig cfg = m_model->config();
        cfg.filters.bypass = on;
        applyWaterfallConfig(cfg);   // from the next decode on, as WSJT-X's cbBypass (no redraw)
    });
    syncFilterChips();
    m_rxAllChip = new QToolButton(bodyWidget());
    m_rxAllChip->setObjectName(QStringLiteral("ft8RxAllChip"));
    m_rxAllChip->setText(tr("Rx All"));
    m_rxAllChip->setProperty("chip", true);
    m_rxAllChip->setCheckable(true);
    m_rxAllChip->setToolTip(tr("A Hound decodes below 1000 Hz only, where the Fox is. On: the other Hounds above it too."));
    connect(m_rxAllChip, &QToolButton::toggled, this, [this](bool on) {
        if (m_syncing) return;
        Ft8ToolConfig cfg = m_model->config();
        cfg.contest.houndRxAll = on;
        m_model->setConfig(cfg);
        saveSoon();
    });
    QWidget* activityCard = makeCard(tr("Band activity"), &m_activitySub, m_activity, {m_rxAllChip, m_cqChip, m_bpChip, m_clearChip});
    m_activityCard = activityCard;

    m_qso = makeTable(bodyWidget());
    // The operator's column widths: a drag marks the table (the Message column stops following the pane) and
    // saves, after 500 ms of quiet and when the window hides.
    m_colTimer = new QTimer(this);
    m_colTimer->setSingleShot(true);
    m_colTimer->setInterval(500);
    connect(m_colTimer, &QTimer::timeout, this, &Ft8Window::saveColumnWidths);
    for (QTableWidget* t : {m_activity, m_qso}) {
        connect(t->horizontalHeader(), &QHeaderView::sectionResized, this, [this, t](int column, int, int) {
            if (m_columnsBusy > 0 || t->isColumnHidden(column)) return;
            t->setProperty("ft8UserCols", true);
            m_colTimer->start();
        });
    }
    // Ours: a Clear chip of the pane's own, at its top right as Band activity's is. It erases
    // this pane only; WSJT-X reaches it through the one Erase button (right-click, or the alternate behavior).
    m_qsoClearChip = new QToolButton(bodyWidget());
    m_qsoClearChip->setObjectName(QStringLiteral("ft8RxClearChip"));
    m_qsoClearChip->setText(tr("Clear"));
    m_qsoClearChip->setProperty("chip", true);
    m_qsoClearChip->setToolTip(tr("Erase the RX/QSO pane."));
    connect(m_qsoClearChip, &QToolButton::clicked, this, &Ft8Window::eraseQso);
    QWidget* qsoCard = makeCard(tr("RX/QSO"), &m_qsoSub, m_qso, {m_qsoClearChip});
    m_nextTx = new QLabel(qsoCard);
    m_nextTx->setObjectName(QStringLiteral("ft8NextTx"));
    m_nextTx->setAccessibleName(tr("FT8 next transmission"));
    m_nextTx->setTextFormat(Qt::PlainText);
    m_nextTx->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Fixed);   // a long message never widens the window
    m_nextTx->setMinimumHeight(m_nextTx->fontMetrics().height());        // nor does an empty line move the pane
    qsoCard->layout()->addWidget(m_nextTx);
    updateRxSubtitle();
    m_waterfall->setRxOffset(m_model->config().decoder.rxOffsetHz);
    m_waterfall->setClicksEnabled(!m_model->config().decoder.disableWaterfallClicks);
    connect(m_waterfall, &Ft8WaterfallWidget::rxOffsetClicked, this, &Ft8Window::onRxOffsetClicked);
    // Shift-click or right-click: Tx only; Ctrl-click: both (CPlotter::mouseReleaseEvent). The Tx offset stays where
    // it is while its box is disabled (setFreq4).
    connect(m_waterfall, &Ft8WaterfallWidget::txOffsetClicked, this, [this](int hz) {
        if (m_qsoPanel->txOffsetEditable()) m_qsoPanel->setTxOffset(hz);
    });
    connect(m_waterfall, &Ft8WaterfallWidget::rxTxOffsetClicked, this, [this](int hz) {
        onRxOffsetClicked(hz);
        if (m_qsoPanel->txOffsetEditable()) m_qsoPanel->setTxOffset(hz);
    });
    connect(m_waterfall, &Ft8WaterfallWidget::labelDoubleClicked, this, &Ft8Window::onLabelDoubleClicked);
    // Highlighting: the LoTW users list (cached, refreshed weekly) and the log color the decodes that arrive
    // after they change. As in WSJT-X (its Rescan only rereads the log), rows already shown keep their colors:
    // redrawing a few thousand rows held the event loop for 9-14 s on an M2 Mac.
    m_lotw = new Ft8LotwUsers(this);
    m_lotw->load(m_model->config().highlight.lotwUrl);

    // Two rows of two; applyPanels() puts the map and RX/QSO in the second place of one row or the other.
    m_waterfallCard = waterfallCard;
    m_mapCard = mapCard;
    m_qsoCard = qsoCard;
    auto* top = new QSplitter(Qt::Horizontal, bodyWidget());
    top->setObjectName(QStringLiteral("ft8TopSplit"));
    top->addWidget(waterfallCard);
    auto* bottom = new QSplitter(Qt::Horizontal, bodyWidget());
    bottom->setObjectName(QStringLiteral("ft8BottomSplit"));
    bottom->addWidget(activityCard);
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
    m_bottomSplit = bottom;
    m_paneSplit = panes;
    m_splitTimer = new QTimer(this);
    m_splitTimer->setSingleShot(true);
    m_splitTimer->setInterval(500);
    connect(m_splitTimer, &QTimer::timeout, this, &Ft8Window::saveSplitters);
    for (QSplitter* s : {top, panes})
        connect(s, &QSplitter::splitterMoved, m_splitTimer, qOverload<>(&QTimer::start));

    // The QSO controls. MainWindow attaches the engine (setTxController); without one every transmit control is off.
    m_qsoPanel = new Ft8QsoPanel(bodyWidget());
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());
    m_waterfall->setTxOffset(m_qsoPanel->txOffset());
    root->addWidget(m_qsoPanel);
    buildStationControls();
    buildViewMenu();
    root->addWidget(buildBottomStrip());
    m_activity->viewport()->installEventFilter(this);
    m_qso->viewport()->installEventFilter(this);
    m_panels = Ft8Panels::fromJson(savedLayout().value(QLatin1String(kPanelsKey)).toObject());
    applyPanels();
    m_qsoPanel->useLookupService();
    connect(m_qsoPanel, &Ft8QsoPanel::stateChanged, this, [this](const QString&, bool keyed) { showNextTx(keyed); });
    connect(m_qsoPanel, &Ft8QsoPanel::sequencingChanged, this, &Ft8Window::onPanelSequencingChanged);
    connect(m_qsoPanel, &Ft8QsoPanel::txOffsetChanged, this, &Ft8Window::onPanelTxOffset);
    connect(m_qsoPanel, &Ft8QsoPanel::rxOffsetChanged, this, &Ft8Window::onPanelRxOffset);
    connect(m_qsoPanel, &Ft8QsoPanel::engineSettingsChanged, this, &Ft8Window::pushTxSettings);
    connect(m_qsoPanel, &Ft8QsoPanel::logQsoRequested, this, &Ft8Window::onLogQsoRequested);
    connect(m_qsoPanel, &Ft8QsoPanel::settingsRequested, this, &Ft8Window::openSettings);
    connect(m_qsoPanel, &Ft8QsoPanel::status, this, &Ft8Window::showWarning);
    connect(m_qsoPanel, &Ft8QsoPanel::stateChanged, this,
            [this](const QString& text, bool) { m_clock->setToolTip(text); });
    // The QRZ card's country line needs no QRZ record: cty.dat has the country and the continent.
    m_qsoPanel->setCountryLookup([this](const QString& call) {
        const DxccEntity* e = m_cty ? m_cty->entityForCallsign(call) : nullptr;
        return e ? std::make_pair(e->name, e->continent) : std::pair<QString, QString>();
    });
    // A double-click on a decode arms Tx while "Double-click on call sets Tx enable" is on, so the automation bridge
    // gets the lists as keying controls.
    for (QTableWidget* t : {m_activity, m_qso}) {
        connect(t, &QTableWidget::cellDoubleClicked, this, [this, t](int row, int) { onDecodeDoubleClicked(t, row); });
        Ft8QsoPanel::gateDecodeTable(
            t, [this] { return m_model->config().transmit.quickCall; },
            [this](QTableWidget* table, int row, const std::shared_ptr<TxController>& controller) {
                onDecodeDoubleClicked(table, row, controller);
            });
    }
    // Any key or click in this window is an operator action: it resets the Tx watchdog (mainwindow.cpp:4339-4346).
    qApp->installEventFilter(this);
    // Space (PTT) and the CW keys do not key the radio while this window is active. T (MOX) and the other shortcuts
    // are the main window's own and never fire here.
    setProperty(kBlocksKeyboardKeyingProperty, true);
    m_activity->setAccessibleName(tr("FT8 Band activity"));
    m_qso->setAccessibleName(tr("FT8 RX/QSO"));
    m_waterfall->setObjectName(QStringLiteral("ft8Waterfall"));
    m_map->setObjectName(QStringLiteral("ft8Map"));
    m_activitySub->setAccessibleName(tr("FT8 Band activity summary"));
    m_qsoSub->setAccessibleName(tr("FT8 RX/QSO summary"));
    m_waterfallSub->setAccessibleName(tr("FT8 waterfall summary"));
    m_mapSub->setAccessibleName(tr("FT8 map summary"));
    connect(m_model, &Ft8ReceiveModel::inputLevel, m_meter, &Ft8InputMeter::setLevel);
    connect(m_band, &QComboBox::activated, this, &Ft8Window::onBandActivated);
    connect(m_mode, &QComboBox::activated, this, &Ft8Window::onModeActivated);
    connect(m_model, &Ft8ReceiveModel::runningChanged, this, &Ft8Window::onRunningChanged);
    connect(m_model, &Ft8ReceiveModel::statusChanged, this, &Ft8Window::showWarning);
    connect(m_model, &Ft8ReceiveModel::slotStarted, this, &Ft8Window::onSlotStarted);
    connect(m_model, &Ft8ReceiveModel::decoded, this, &Ft8Window::onDecoded);
    connect(m_model, &Ft8ReceiveModel::stageFinished, this, &Ft8Window::onStageFinished);
    // Live map: the slot just decoded to the end replaces the one shown.
    connect(m_model, &Ft8ReceiveModel::slotDecodesFinal, this, [this](qint64 slotStartMs) {
        m_liveSlotMs = slotStartMs;
        const auto it = m_headers.constFind(Ft8ModeInfo::nutc(slotStartMs));
        if (it != m_headers.constEnd()) m_activitySub->setText(tr("%1 in the last slot").arg(it->decodes));
        refreshMap();
    });
    connect(m_model, &Ft8ReceiveModel::replayChanged, this, &Ft8Window::onReplayChanged);
    connect(m_model, &Ft8ReceiveModel::replayFinished, this, [this](int files, int decodes) {
        showWarning(tr("Replay finished: %1 file(s), %2 decode(s)").arg(files).arg(decodes));
    });
    m_alertPlayer = new Ft8AlertPlayer(this);
    m_alertPlayer->setTransmitting(m_model->isTransmitting());
    connect(m_model, &Ft8ReceiveModel::transmittingChanged, m_alertPlayer, &Ft8AlertPlayer::setTransmitting);
    connect(m_model, &Ft8ReceiveModel::stageFinished, this, [this] { playAlert(m_alertGate.finish()); });
    connect(m_model, &Ft8ReceiveModel::spectrumLine, this, [this](qint64 utcMs, const QVector<float>& db) {
        // Paused while transmitting: what comes back then is our own signal. WSJT-X's waterfall
        // stops because no audio reaches it; here the line is dropped and the waterfall leaves the time out.
        if (txBusy() || m_model->isTxActive()) {
            m_waterfall->pauseForTransmit();
            return;
        }
        m_waterfall->addLine(utcMs, db, Ft8ReceiveModel::kSpecBinHz);
    });
    // A radio that sends no audio while it transmits (TCI) brings no line to pause on: pause at the key.
    connect(m_model, &Ft8ReceiveModel::transmittingChanged, this, [this](bool on) {
        if (on) m_waterfall->pauseForTransmit();
    });

    // Worked before: the log is read again and indexed off this thread; decodes that arrive before it is
    // ready are judged against an empty log, as WSJT-X judges them while it reads its own.
    if (m_dxcc) m_dxcc->enableWorkedBefore();

    m_model->setQsoSource([window = QPointer<Ft8Window>(this)] { return window ? window->qsoState() : Ft8QsoState{}; });

    m_udp = new Ft8UdpServer(this);
    m_udp->setConfig(m_model->config().network);
    connect(m_udp, &Ft8UdpServer::clearRequested, this, &Ft8Window::onUdpClear);
    connect(m_udp, &Ft8UdpServer::highlightRequested, this, &Ft8Window::onUdpHighlight);
    connect(m_udp, &Ft8UdpServer::locationRequested, this, &Ft8Window::onUdpLocation);
    connect(m_udp, &Ft8UdpServer::configureRequested, this, &Ft8Window::onUdpConfigure);
    connect(m_udp, &Ft8UdpServer::replyRequested, this, &Ft8Window::onUdpReply);
    connect(m_udp, &Ft8UdpServer::haltTxRequested, m_qsoPanel, &Ft8QsoPanel::onUdpHaltTx);
    connect(m_udp, &Ft8UdpServer::freeTextRequested, this, &Ft8Window::onUdpFreeText);
    connect(m_udp, &Ft8UdpServer::error, this, &Ft8Window::showWarning);
    connect(m_model, &Ft8ReceiveModel::decodingChanged, this, &Ft8Window::sendUdpStatus);
    m_psk = new Ft8PskReporterSpotter(this);
    m_psk->setConfig(m_model->config().pskReporter);
    const QString version = QCoreApplication::applicationVersion();
    m_psk->setProgramInfo(QStringLiteral("AetherSDR %1 FT8").arg(version.isEmpty() ? QStringLiteral("dev") : version));
    connect(m_psk, &Ft8PskReporterSpotter::error, this, &Ft8Window::showWarning);

    m_logger = new Ft8QsoLogger(this);
    m_logger->setUdp(m_udp);
    m_contestLog = std::make_unique<Ft8CabrilloLog>();
    m_logger->setContestLog(m_contestLog.get());
    m_logger->setAppLogSource([] {
        return AppSettings::instance().value(QStringLiteral("DxccAdifFilePath"), QString()).toString();
    });
    m_logger->setWorkedSink([this](const Ft8LogQso& q) {
        if (!m_dxcc) return;
        QsoRecord r;   // what AdifParser reads from the record
        r.callsign = q.call;
        r.band = q.band.toLower();
        r.modeGroup = QStringLiteral("DATA");
        r.mode = q.mode.toUpper();
        r.gridsquare = q.grid.left(4);
        r.qsoDate = q.on.toUTC().date();
        m_dxcc->addQso(r);
    });
    connect(m_logger, &Ft8QsoLogger::warning, this, &Ft8Window::showWarning);
    m_secrets = new Ft8LogSecrets(createDefaultKiwiSdrCredentialStore(), this);
    connect(m_secrets, &Ft8LogSecrets::storeFailed, this, &Ft8Window::showWarning);
    m_uploads = new Ft8LogUploads(this);
    m_uploads->setSecrets(m_secrets);
    connect(m_logger, &Ft8QsoLogger::logged, m_uploads, &Ft8LogUploads::upload);
    connect(m_uploads, &Ft8LogUploads::failed, this, &Ft8Window::showWarning);
    applyLogging();

    m_timer = new QTimer(this);
    m_timer->setInterval(250);
    connect(m_timer, &QTimer::timeout, this, &Ft8Window::tick);
    m_timer->start();

    applyMyGrid();
    applyDisplayConfig();
    rebuildBandCombo();
    setMapNear(true);
    onRunningChanged(m_model->isRunning());
    refreshSlice();
    tick();
}

Ft8Window::~Ft8Window()
{
    if (m_txCtl) m_txCtl->shutdown();
    // The panel goes after this destructor, with the other children: it must not use the port, nor call back here
    // (MainWindow may have destroyed the model already).
    m_qsoPanel->disconnect(this);
    m_qsoPanel->setPort(nullptr);
    flushSave();
}

// ---- transmit -------------------------------------------------------------------

void Ft8Window::setTxController(Ft8TxController* ctl)
{
    if (m_txCtl) {
        m_txCtl->shutdown();
        m_txCtl->disconnect(this);
        m_txCtl->disconnect(m_qsoPanel);
    }
    auto port = ctl ? std::make_unique<Ft8TxControllerPort>(ctl) : nullptr;
    m_qsoPanel->setPort(port.get());   // before the old port goes
    m_txPort = std::move(port);
    m_txCtl = ctl;
    if (!ctl) return;
    ctl->setMessageProvider([panel = QPointer<Ft8QsoPanel>(m_qsoPanel)] { return panel ? panel->nextMessage() : QString(); });
    // The slot clock's tooltip has every status; the header warns of refusals and faults only.
    connect(ctl, &Ft8TxController::statusChanged, this, [this](const QString& text, Ft8TxController::Level level) {
        m_qsoPanel->onEngineStatus(text);
        if (level == Ft8TxController::Level::Warning) showWarning(text);
    });
    connect(ctl, &Ft8TxController::enabledChanged, m_qsoPanel, &Ft8QsoPanel::onEnabledChanged);
    connect(ctl, &Ft8TxController::tuningChanged, m_qsoPanel, &Ft8QsoPanel::onTuningChanged);
    connect(ctl, &Ft8TxController::overStarted, this, [this](const QString& message, qint64 slotStartMs) {
        noteTransmitted(message);
        m_myOverSlotMs = slotStartMs;
        if (heardByView()) refreshMap();   // Live: the reports of this over from now on
        m_qsoPanel->onOverStarted(message);
    });
    connect(ctl, &Ft8TxController::overFinished, m_qsoPanel, [this](const QString&, bool) { m_qsoPanel->onOverFinished(); });
    connect(ctl, &Ft8TxController::stopped, m_qsoPanel,
            [this](const QString&, Ft8TxController::StopKind) { m_qsoPanel->onStopped(); });
    const auto noteTx = [this] { m_lastTxMs = QDateTime::currentMSecsSinceEpoch(); };
    connect(ctl, &Ft8TxController::enabledChanged, this, noteTx);
    connect(ctl, &Ft8TxController::tuningChanged, this, noteTx);
    connect(ctl, &Ft8TxController::transmittingChanged, this, noteTx);
    // The decoder skips our Tx slots at once, not when the radio's own report arrives.
    connect(ctl, &Ft8TxController::transmittingChanged, this, [this](bool on) { m_model->setTxActive(on); });
    pushTxSettings();
    tick();
}

// A message keyed (guiUpdate at PTT on, mainwindow.cpp:8185-8200): to ALL.TXT always, and to the Rx Frequency pane
// with "Tx messages to Rx frequency window" (displayTransmittedText), in the "Transmitted message" color.
void Ft8Window::noteTransmitted(const QString& message)
{
    const int txHz = m_qsoPanel->txOffset();
    const SliceModel* slice = m_model->slice();
    m_model->saveTransmitted(message, txHz, slice ? slice->frequency() : 0.0);
    if (!m_model->config().display.txToRxPane) return;
    const QString now = QDateTime::currentDateTimeUtc().toString(QStringLiteral("hh:mm:ss"));
    const int row = addRow(m_qso, m_qso->rowCount(),
                           {now, tr("Tx"), QString(), QString::number(txHz), message.trimmed(), QString(), QString(), QString()},
                           QColor(), false);
    Ft8Highlight hl;
    for (const auto& rule : m_model->config().highlight.rules) {
        if (rule.key != QLatin1String("tx") || !rule.enabled) continue;
        hl.matched = true;
        hl.key = rule.key;
        hl.color = rule.color;
    }
    applyHighlight(m_qso, row, hl);
    while (m_qso->rowCount() > kMaxQsoRows) m_qso->removeRow(0);
}

// What the engine reads at its next over, from the settings and the QSO panel.
void Ft8Window::pushTxSettings()
{
    if (!m_txCtl) return;
    const Ft8ToolConfig::Transmit& t = m_model->config().transmit;
    Ft8TxController::Settings st = m_txCtl->settings();
    st.mode = m_model->mode();
    st.myCall = m_model->myCall();
    st.txFreqHz = m_qsoPanel->txOffset();
    st.txFirst = m_qsoPanel->txFirst();
    st.outAttenuation = m_qsoPanel->outAttenuation();
    st.txDelayS = t.txDelayS;
    st.watchdogMinutes = t.watchdogMinutes;
    st.tuneWatchdog = t.tuneWatchdog;
    st.tuneWatchdogS = t.tuneWatchdogS;
    m_txCtl->setSettings(st);
}

// The DX call, grid and QSO state let jt9 find weaker messages: to us, and from the station we work.
Ft8QsoState Ft8Window::qsoState()
{
    const Ft8QsoSequencer& seq = m_qsoPanel->sequencer();
    const bool enabled = m_txCtl && m_txCtl->isEnabled();
    if (enabled || (m_txCtl && (m_txCtl->isTransmitting() || m_txCtl->isTuning())))
        m_lastTxMs = QDateTime::currentMSecsSinceEpoch();   // all the time it is on (guiUpdate, mainwindow.cpp:7726)
    Ft8QsoState q;
    q.dxCall = seq.dxCall();
    q.dxGrid = seq.dxGrid();
    q.progress = int(seq.progress());
    q.txOffsetHz = m_qsoPanel->txOffset();
    q.lastTxMs = m_lastTxMs;
    // Not for a station just logged, until the band changes (mainwindow.cpp:5591, 10631, 12121).
    const SliceModel* slice = m_model->slice();
    const bool logged = q.dxCall == m_loggedCall && slice
        && BandSettings::bandForFrequency(slice->frequency()) == m_loggedBand;
    q.searchBand = !enabled && !logged;
    return q;
}

bool Ft8Window::txBusy() const
{
    return m_model->isTransmitting() || (m_txCtl && (m_txCtl->isTransmitting() || m_txCtl->isTuning()));
}

// The config as it is now, written after 500 ms of quiet.
void Ft8Window::saveSoon()
{
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

// The panel's persisted boxes and the Tx offset.
void Ft8Window::onPanelSequencingChanged()
{
    Ft8ToolConfig cfg = m_model->config();
    m_qsoPanel->collect(cfg.transmit);
    m_model->setConfig(cfg);
    saveSoon();
}

// The message that goes out next, under the RX/QSO pane. Empty on the air: the pane lists what is being sent, and what
// follows waits for the answer.
void Ft8Window::showNextTx(bool keyed)
{
    const QString next = keyed ? QString() : m_qsoPanel->nextMessage();
    const bool on = m_qsoPanel->sequencer().txEnabled();
    const QString text = next.isEmpty() ? QString() : on ? tr("Next: %1").arg(next) : tr("Next: %1 (TX is off)").arg(next);
    if (m_nextTx->text() == text) return;
    m_nextTx->setText(text);
    m_nextTx->setToolTip(text);
}

void Ft8Window::onPanelTxOffset(int hz)
{
    m_waterfall->setTxOffset(hz);
    onPanelSequencingChanged();
    sendUdpStatus();
}

void Ft8Window::onPanelRxOffset(int hz)
{
    if (hz != m_model->config().decoder.rxOffsetHz) onRxOffsetClicked(hz);
}

void Ft8Window::onDecodeDoubleClicked(QTableWidget* table, int row)
{
    Ft8Decode d;
    if (rowDecode(table, row, &d)) m_qsoPanel->onDecodeDoubleClicked(seqDecode(d, true), QGuiApplication::keyboardModifiers());
}

void Ft8Window::onDecodeDoubleClicked(QTableWidget* table, int row, const std::shared_ptr<TxController>& controller)
{
    Ft8Decode d;
    if (rowDecode(table, row, &d)) m_qsoPanel->onDecodeDoubleClicked(seqDecode(d, true), Qt::NoModifier, controller);
}

// A callsign on the waterfall, double-clicked: the Band activity row it belongs to, by its slot, its offset and its
// sender. The newest wins if a station was decoded twice.
void Ft8Window::onLabelDoubleClicked(qint64 slotStartMs, const QString& call, int hz)
{
    Ft8Decode d;
    for (int row = m_activity->rowCount() - 1; row >= 0; --row) {
        if (rowDecode(m_activity, row, &d) && d.slotStartMs == slotStartMs && d.hz == hz
            && Ft8Message::parse(d.message).from == call) {
            onDecodeDoubleClicked(m_activity, row);
            return;
        }
    }
}

// ---- logging --------------------------------------------------------------------

// The log is beside ALL.TXT. The one in a newly chosen folder counts as worked before too.
void Ft8Window::applyLogging()
{
    const QString before = m_logger->logPath();
    m_logger->setConfig(m_model->config().logging);
    m_uploads->setConfig(m_model->config().logging);
    m_logger->setLogDir(Ft8Saver::allTxtDir(m_model->config().saving));
    const QString contestPath = Ft8CabrilloLog::filePath(Ft8Saver::allTxtDir(m_model->config().saving));
    if (m_contestLog->path() != contestPath) m_contestLog->setPath(contestPath);
    updateContest();
    if (m_dxcc && m_logger->logPath() != before) m_dxcc->loadOwnLog(m_logger->logPath());
}

// The fields as they start, with what the window retained from the QSO before.
Ft8LogQso Ft8Window::logEntry(const WaitingQso& w) const
{
    return Ft8Log::initialQso(w.qso, w.mode, w.freqHz, w.band, m_model->myCall(), m_model->myGrid(), m_model->config().logging,
                              m_model->config().contest);
}

void Ft8Window::onLogQsoRequested(const Ft8QsoComplete& complete, bool automatic)
{
    WaitingQso w{complete, Ft8ModeInfo::name(m_model->mode()), {}, 0, {}};
    if (const SliceModel* s = m_model->slice()) {
        w.band = BandSettings::bandForFrequency(s->frequency());
        // The dial plus the Tx offset (mainwindow.cpp:10594).
        w.freqHz = quint64(std::llround(s->frequency() * 1.0e6)) + quint64(std::max(complete.txFreq, 0));
    }
    if (automatic) {
        w.error = logQso(logEntry(w), m_model->config().logging.remember);
        if (w.error.isEmpty()) return;
    }
    // Asked for twice (the button, after the window opened by itself): the one window.
    const auto same = [&w](const QString& call, const QString& band, const QString& mode) {
        return call == w.qso.dxCall && band == w.band && mode == w.mode;
    };
    const bool asked = (m_logDialog && same(m_logDialog->initial().call, m_logDialog->initial().band, m_logDialog->initial().mode))
                       || std::any_of(m_logQueue.cbegin(), m_logQueue.cend(),
                                      [&](const WaitingQso& q) { return same(q.qso.dxCall, q.band, q.mode); });
    // WSJT-X drops a QSO that ends while its window is open (logqso.cpp:216); here it waits its turn.
    if (!asked) m_logQueue.append(w);
    QTimer::singleShot(0, this, &Ft8Window::openLogDialog);
}

// Empty when it was logged. Then the "after QSO" settings act.
QString Ft8Window::logQso(const Ft8LogQso& qso, const Ft8ToolConfig::Logging::Remember& remember)
{
    QString error;
    if (!m_logger->log(qso, &error)) return error;
    m_loggedCall = qso.call.trimmed().toUpper();
    m_loggedBand = qso.band;
    m_qsoPanel->finishQso(qso.call);
    if (m_contestWindow) m_contestWindow->refresh();
    if (remember != m_model->config().logging.remember) {
        Ft8ToolConfig cfg = m_model->config();
        cfg.logging.remember = remember;
        m_model->setConfig(cfg);
        saveSoon();
    }
    return {};
}

void Ft8Window::openLogDialog()
{
    if (m_logDialog) {
        m_logDialog->raise();
        return;
    }
    if (m_logQueue.isEmpty()) return;
    const WaitingQso w = m_logQueue.takeFirst();
    m_logDialog = new Ft8LogQsoDialog(
        logEntry(w), m_model->config().logging.remember,
        [this](const Ft8LogQso& q, const Ft8ToolConfig::Logging::Remember& r) { return logQso(q, r); }, w.error, this);
    connect(m_logDialog, &QObject::destroyed, this, &Ft8Window::openLogDialog, Qt::QueuedConnection);
    m_logDialog->show();
    m_logDialog->raise();
}

// ---- the contest log ----------------------------------------------------------------

Ft8SpecOp Ft8Window::contest() const { return Ft8Contest::activity(m_model->config().contest); }

void Ft8Window::updateContest()
{
    const QString name = hound() ? tr("Hound") : Ft8Contest::shortName(contest());
    m_contestChip->setText(name);
    m_contestChip->setToolTip(tr("%1. Settings, Special Operating Activity, changes it.")
                                  .arg(hound() ? name : Ft8Contest::pageName(contest())));
    m_contestChip->setVisible(!name.isEmpty());
    if (m_contestWindow) m_contestWindow->refresh();
    m_syncing = true;
    m_rxAllChip->setChecked(m_model->config().contest.houndRxAll);
    m_syncing = false;
    m_rxAllChip->setVisible(hound());
}

void Ft8Window::showContestLog()
{
    if (!m_contestWindow) m_contestWindow = new Ft8CabrilloWindow(m_contestLog.get(), this);
    m_contestWindow->refresh();
    m_contestWindow->show();
    m_contestWindow->raise();
}

void Ft8Window::exportCabrillo()
{
    Ft8ToolConfig::Contest::Cabrillo header = m_model->config().contest.cabrillo;
    if (header.callsign.isEmpty()) header.callsign = m_model->myCall();
    Ft8CabrilloExportDialog dlg(header, this);
    if (dlg.exec() != QDialog::Accepted) return;
    Ft8ToolConfig cfg = m_model->config();
    cfg.contest.cabrillo = dlg.header();
    m_model->setConfig(cfg);
    saveSoon();
    const QString path = QFileDialog::getSaveFileName(this, tr("Save Cabrillo log"), Ft8Saver::allTxtDir(cfg.saving),
                                                      tr("Cabrillo log (*.cbr *.log)"));
    if (path.isEmpty()) return;
    QString error;
    if (m_contestLog->exportTo(path, m_model->config().contest.cabrillo, m_model->myCall(), &error)) error = tr("Cabrillo log saved: %1").arg(path);
    showWarning(error);
}

void Ft8Window::resetContestLog()
{
    CanonMessageBox box(tr("Reset contest log"), tr("Start an empty contest log?"), this);
    box.setInformativeText(tr("Do this before a new contest. The old log is kept beside it under another name, and the "
                              "QSOs stay in the ADIF log."));
    QPushButton* cancel = box.addButton(tr("Cancel"), CanonMessageBox::Role::Reject);
    QPushButton* reset = box.addButton(tr("Reset"), CanonMessageBox::Role::Accept);
    box.setDefaultButton(cancel);
    box.exec();
    if (box.clickedButton() != reset) return;
    QString kept, error;
    if (!m_contestLog->reset(QDateTime::currentDateTimeUtc(), &kept, &error)) {
        showWarning(error);
        return;
    }
    // The serial numbers start again; not with the exchange SCC, whose numbers aren't serials (11979).
    if (m_model->config().contest.rttyExchange != QLatin1String("SCC")) m_qsoPanel->setSerialNumber(1);
    if (m_contestWindow) m_contestWindow->refresh();
    if (!kept.isEmpty()) showWarning(tr("The old contest log is kept: %1").arg(kept));
}

// WSJT-X's keyPressEvent (mainwindow.cpp:3833), for a key no control in the window took. Escape is Halt Tx here, not
// Close.
void Ft8Window::keyPressEvent(QKeyEvent* event)
{
    if (m_qsoPanel->handleKey(event)) {
        event->accept();
        return;
    }
    CanonWindow::keyPressEvent(event);
}

void Ft8Window::startMonitoringAtOpen()
{
    m_heardByOn = true;
    syncHeardBy();
    if (m_model->isRunning()) {
        return;
    }
    startMonitoring();
}

bool Ft8Window::eventFilter(QObject* watched, QEvent* event)
{
    if ((watched == m_mode || watched == m_band) && event->type() == QEvent::KeyPress) {
        auto* combo = static_cast<QComboBox*>(watched);
        const int key = static_cast<QKeyEvent*>(event)->key();
        const QString typed = static_cast<QKeyEvent*>(event)->text();
        // A letter or a digit would pick an entry by its text ("4": 40 m), and tune to it.
        const bool search = key != Qt::Key_Space && !typed.isEmpty() && typed.at(0).isPrint();
        if (ControlsLock::isLocked()) { return true; }
        if (!combo->view()->isVisible() && (search || key == Qt::Key_Up || key == Qt::Key_Down
            || key == Qt::Key_Left || key == Qt::Key_Right || key == Qt::Key_Home || key == Qt::Key_End
            || key == Qt::Key_PageUp || key == Qt::Key_PageDown)) {
            return true;
        }
    }
    if (event->type() == QEvent::Resize && m_activity && m_qso) {
        for (QTableWidget* t : {m_activity, m_qso})
            if (watched == t->viewport()) fitMessageColumn(t);
    }
    if ((event->type() == QEvent::KeyPress || event->type() == QEvent::MouseButtonPress) && m_txPort) {
        const auto* w = qobject_cast<QWidget*>(watched);
        if (w && w->window() == this) m_txPort->noteOperatorAction();
    }
    return CanonWindow::eventFilter(watched, event);
}

void Ft8Window::flushSave()
{
    if (!m_saveTimer || !m_saveTimer->isActive()) return;
    m_saveTimer->stop();
    m_pendingSave.save();
}

// The header bar: as tall as the window's close button, with the warning chip. Empty space in it moves the window
// (CanonWindow::mousePressEvent). Built before anything that can warn.
QWidget* Ft8Window::buildHeaderBar()
{
    auto* bar = new QWidget(bodyWidget());
    bar->setObjectName(QStringLiteral("ft8Header"));
    bar->setFixedHeight(30);   // the close button's 26, and a little air
    auto* row = new QHBoxLayout(bar);
    row->setContentsMargins(0, 0, 0, 0);
    row->setSpacing(8);
    m_warning = new WarningChip(bar);
    m_warning->setAccessibleName(tr("FT8 warning"));
    row->addWidget(m_warning);
    m_contestChip = new QLabel(bar);   // labDXped (mainwindow.cpp:11111-11118)
    m_contestChip->setObjectName(QStringLiteral("ft8ContestChip"));
    m_contestChip->hide();
    row->addWidget(m_contestChip);
    row->addStretch(1);
    row->addWidget(new WsjtxCreditButton(bar));   // right-justified, against the close button
    row->addSpacing(40);   // clear of the window's close button
    return bar;
}

// The band and the mode (the QSO panel places them), File and Settings (the bottom strip's left end).
void Ft8Window::buildStationControls()
{
    // The band selector: tunes the slice and sets DIGU.
    m_band = new GuardedComboBox(bodyWidget());
    m_band->setAccessibleName(tr("Working frequency"));
    m_band->installEventFilter(this);
    m_band->setObjectName(QStringLiteral("ft8BandCombo"));
    m_band->setMinimumContentsLength(6);   // narrow: it must not widen the left grid
    m_band->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    const QString bandTip = tr("Tune the slice to a working frequency and set its mode to DIGU. "
                               "The list is the Frequencies page's, for the IARU region on the Station page.");
    m_band->setToolTip(bandTip);
    m_band->setProperty("baseTip", bandTip);   // updateBandOffList adds the off-list line
    connect(m_band, &QComboBox::currentIndexChanged, this, [this] { updateBandOffList(); });
    m_mode = new GuardedComboBox(bodyWidget());
    m_mode->setAccessibleName(tr("Decoder mode"));
    m_mode->installEventFilter(this);
    m_mode->setObjectName(QStringLiteral("ft8Mode"));
    m_mode->addItems({QStringLiteral("FT8"), QStringLiteral("FT4")});
    m_mode->setCurrentText(Ft8ModeInfo::name(m_model->mode()));
    m_mode->setToolTip(tr("Mode: FT8 (15 s slots) or FT4 (7.5 s slots). Switching retunes to the new mode's "
                          "frequency on the same band, as WSJT-X does."));
    m_fileBtn = new QPushButton(tr("File"), bodyWidget());
    m_fileBtn->setObjectName(QStringLiteral("ft8FileBtn"));
    m_fileBtn->setAutoDefault(false);
    m_fileBtn->setToolTip(tr("Decode saved slot .wav files (WSJT-X's File > Open). Transmit is off meanwhile."));
    {
        auto* menu = new QMenu(m_fileBtn);
        menu->addAction(tr("Open..."), this, [this] { openReplayFile(false); });
        menu->addAction(tr("Decode remaining files in directory..."), this, [this] { openReplayFile(true); });
        menu->addAction(tr("Open folder..."), this, [this] { openReplayFolder(); });
        menu->addSeparator();
        // WSJT-X's File > Open log directory (mainwindow.cpp:12021-12024): the folder of ALL.TXT.
        auto* logDir = menu->addAction(tr("Open log directory"), this, [this] {
            const QString dir = Ft8Saver::allTxtDir(m_model->config().saving);
            QDir().mkpath(dir);
            QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
        });
        logDir->setObjectName(QStringLiteral("ft8OpenLogDir"));
        // WSJT-X's View > Contest Log, and File's export and reset (mainwindow.cpp:4870, 11991, 11971).
        menu->addSeparator();
        menu->addAction(tr("Contest log..."), this, &Ft8Window::showContestLog)->setObjectName(QStringLiteral("ft8ContestLog"));
        menu->addAction(tr("Export Cabrillo log..."), this, &Ft8Window::exportCabrillo)->setObjectName(QStringLiteral("ft8ExportCabrillo"));
        menu->addAction(tr("Reset contest log..."), this, &Ft8Window::resetContestLog)->setObjectName(QStringLiteral("ft8ResetContestLog"));
        menu->addSeparator();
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
            m_outputAction->setStatusTip(m_outputAction->toolTip());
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
    connect(m_settingsBtn, &QPushButton::clicked, this, &Ft8Window::openSettings);
    m_panelsBtn = new QPushButton(tr("View"), bodyWidget());
    m_panelsBtn->setObjectName(QStringLiteral("ft8ViewBtn"));
    m_panelsBtn->setAutoDefault(false);
    m_panelsBtn->setToolTip(tr("Which panels are shown, and where"));
    for (QPushButton* b : {m_fileBtn, m_panelsBtn, m_settingsBtn}) {
        b->setProperty("compact", true);
        b->setSizePolicy(QSizePolicy::Fixed, b->sizePolicy().verticalPolicy());
    }
    m_qsoPanel->setStationControls(m_band, m_mode);
}

// The bottom strip, along the window's foot (two lines in a narrow window): File, View and Settings at the left; the Tx power, the Rx gain, the input
// level meter, the slot clock and the Tx watchdog at the right. The power and the watchdog are the QSO panel's.
QWidget* Ft8Window::buildBottomStrip()
{
    auto* strip = new WrappingStrip(bodyWidget());
    strip->setObjectName(QStringLiteral("ft8BottomStrip"));
    QHBoxLayout* row = strip->first();
    row->addWidget(m_fileBtn);
    row->addWidget(m_panelsBtn);
    row->addWidget(m_settingsBtn);
    row->addStretch(1);
    QWidget* pwr = m_qsoPanel->powerControl();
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
        m_rxGain->setRange(Ft8ToolConfig::Decoder::kMinRxGainDb, Ft8ToolConfig::Decoder::kMaxRxGainDb);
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
        connect(m_rxGain, &QSlider::valueChanged, this, &Ft8Window::onRxGainMoved);
    }
    row = strip->second();
    m_meter = new Ft8InputMeter(strip);
    row->addWidget(m_meter);
    m_clock = new Ft8SlotClock(strip);
    m_clock->setObjectName(QStringLiteral("ft8SlotClock"));
    m_clock->setMode(m_model->mode());
    m_clock->setStages(m_model->stageSeconds());
    row->addWidget(m_clock);
    row->addWidget(m_qsoPanel->watchdogLabel());   // hidden until the watchdog runs
    return strip;
}

// A real problem: shown in the header chip (the whole text in its tooltip), and logged. Routine status
// (listening, stopped, where the files go) is not shown anywhere. An empty text clears the chip.
void Ft8Window::showWarning(const QString& text)
{
    if (!text.isEmpty()) qCInfo(lcFt8).noquote() << "warning:" << text;
    m_warning->setFullText(text);
}

QString Ft8Window::warningText() const
{
    return m_warning->fullText();
}

QWidget* Ft8Window::makeCard(const QString& title, QLabel** subtitle, QWidget* content,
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
}

// ---- the View menu --------------------------------------------------------------------------

// Every panel is named. The three that are always shown are ticked and greyed, so that it is plain they can't be hidden.
void Ft8Window::buildViewMenu()
{
    auto* menu = new QMenu(m_panelsBtn);
    menu->setObjectName(QStringLiteral("ft8ViewMenu"));
    menu->setToolTipsVisible(true);
    const auto item = [&](const QString& text, const char* name) {
        QAction* a = menu->addAction(text);
        a->setObjectName(QLatin1String(name));
        a->setCheckable(true);
        a->setChecked(true);
        return a;
    };
    for (const auto& [text, name] : {std::pair{tr("Waterfall"), "ft8ViewWaterfall"}, std::pair{tr("RX/QSO"), "ft8ViewRxQso"},
                                     std::pair{tr("Controls"), "ft8ViewControls"}}) {
        QAction* a = item(text, name);
        a->setEnabled(false);
        a->setToolTip(tr("Always shown"));
    }
    menu->addSeparator();
    const auto choice = [&](const QString& text, const char* name, bool Ft8Panels::* field) {
        QAction* a = item(text, name);
        connect(a, &QAction::triggered, this, [this, field](bool on) {
            Ft8Panels p = m_panels;
            p.*field = on;
            setPanels(p);
        });
        return a;
    };
    QAction* map = choice(tr("Map"), "ft8ViewMap", &Ft8Panels::map);
    QAction* activity = choice(tr("Band activity"), "ft8ViewActivity", &Ft8Panels::activity);
    QAction* qrz = choice(tr("QRZ card"), "ft8ViewQrz", &Ft8Panels::qrz);
    QAction* txRows = choice(tr("Tx1 to Tx6"), "ft8ViewTxRows", &Ft8Panels::txRows);
    menu->addSeparator();
    auto* place = new QActionGroup(menu);
    QAction* below = item(tr("RX/QSO below the waterfall"), "ft8ViewRxBelow");
    QAction* beside = item(tr("RX/QSO beside the waterfall"), "ft8ViewRxBeside");
    beside->setChecked(false);   // a group doesn't clear a tick that was there before it: both would stay
    for (QAction* a : {below, beside}) {
        place->addAction(a);
        connect(a, &QAction::triggered, this, [this, a, beside] {
            Ft8Panels p = m_panels;
            p.rxBeside = a == beside;
            setPanels(p);
        });
    }
    menu->addSeparator();
    QAction* reset = menu->addAction(tr("Reset layout"), this, &Ft8Window::resetLayout);
    reset->setObjectName(QStringLiteral("ft8ViewReset"));
    reset->setToolTip(tr("The panels, their sizes and the column widths as they came"));
    // What each says now. One that is needed whatever the operator chose is ticked and greyed, and says why.
    connect(menu, &QMenu::aboutToShow, this, [=, this] {
        map->setChecked(m_panels.map);
        activity->setChecked(m_panels.activity);
        qrz->setChecked(m_panels.qrz);
        const bool forced = m_qsoPanel->txRowsForced();
        txRows->setChecked(m_panels.txRows || forced);
        txRows->setEnabled(!forced);
        txRows->setToolTip(forced ? tr("Shown while Auto is off") : QString());
        (m_panels.rxBeside ? beside : below)->setChecked(true);
    });
    m_panelsBtn->setMenu(menu);
}

void Ft8Window::setPanels(const Ft8Panels& panels)
{
    if (panels == m_panels) return;
    if (m_splitRestored) saveSplitters();   // the shares of the arrangement left
    m_panels = panels;
    QJsonObject layout = savedLayout();
    layout.insert(QLatin1String(kPanelsKey), m_panels.toJson());
    saveLayout(layout);
    applyPanels();
    if (m_splitRestored) QTimer::singleShot(0, this, &Ft8Window::applySplitters);   // once the panes have their sizes
}

void Ft8Window::applyPanels()
{
    if (!m_bottomSplit || !m_qsoPanel) return;   // not built yet
    QWidget* besideWaterfall = m_panels.rxBeside ? m_qsoCard : m_mapCard;
    QWidget* belowWaterfall = m_panels.rxBeside ? m_mapCard : m_qsoCard;
    if (m_topSplit->indexOf(besideWaterfall) != 1 || m_bottomSplit->indexOf(belowWaterfall) != 1) {
        m_topSplit->insertWidget(1, besideWaterfall);
        m_bottomSplit->insertWidget(1, belowWaterfall);
        for (QSplitter* s : {m_topSplit, m_bottomSplit}) {
            s->setStretchFactor(0, 3);
            s->setStretchFactor(1, 2);
        }
    }
    m_mapCard->setVisible(m_panels.map);
    m_activityCard->setVisible(m_panels.activity);
    m_qsoCard->setVisible(true);
    m_bottomSplit->setVisible(m_panels.activity || !m_panels.rxBeside || m_panels.map);
    m_qsoPanel->setTxRowsWanted(m_panels.txRows);
    m_qsoPanel->setQrzShown(m_panels.qrz);
    applyLabelClicks();
}

// Without Band activity the callsigns on the waterfall are what there is to double-click, whatever the setting says.
void Ft8Window::applyLabelClicks()
{
    m_waterfall->setLabelDoubleClickEnabled(m_model->config().decoder.labelDoubleClick || m_activityCard->isHidden());
}

void Ft8Window::resetLayout()
{
    m_splitTimer->stop();
    m_colTimer->stop();
    m_panels = {};
    saveLayout({});
    applyPanels();
    for (QTableWidget* t : {m_activity, m_qso}) {
        applyColumnWidths(t);
        fitMessageColumn(t);
    }
    const auto share = [](QSplitter* s, int first, int second) {
        const int total = s->orientation() == Qt::Horizontal ? s->width() : s->height();
        s->setSizes({total * first / (first + second), total * second / (first + second)});
    };
    share(m_topSplit, 3, 2);
    share(m_bottomSplit, 3, 2);
    share(m_paneSplit, 1, 1);
}

void Ft8Window::showEvent(QShowEvent* event)
{
    CanonWindow::showEvent(event);
    // After the first layout has settled; a splitter sized before then has no real extent.
    if (!m_splitRestored)
        QTimer::singleShot(0, this, &Ft8Window::restoreSplitters);
}

void Ft8Window::restoreSplitters()
{
    if (m_splitRestored) return;
    m_splitRestored = true;
    applySplitters();
}

void Ft8Window::applySplitters()
{
    const auto apply = [layout = savedLayout()](QSplitter* s, const char* key, int unsaved) {
        const int share = layout.value(QLatin1String(key)).toInt(unsaved);
        if (share <= 0) return;   // nothing saved: the stretch factors' layout stands
        if (s->count() < 2 || s->widget(0)->isHidden() || s->widget(1)->isHidden()) return;   // one pane has it all
        const QList<int> now = s->sizes();
        const int total = now.value(0) + now.value(1);
        if (total <= 0) return;
        const int first = total * std::clamp(share, kMinShare, kMaxShare) / 1000;
        s->setSizes({first, total - first});
    };
    if (m_panels.rxBeside) {
        apply(m_topSplit, kTopBesideSplitKey, 600);
        apply(m_paneSplit, kPaneBesideSplitKey, 500);
    } else {
        apply(m_topSplit, kTopSplitKey, 0);
        apply(m_paneSplit, kPaneSplitKey, 0);
    }
}

void Ft8Window::saveSplitters()
{
    m_splitTimer->stop();
    if (!m_splitRestored) return;   // never write the constructed layout over the saved one
    QJsonObject layout = savedLayout();
    const auto store = [&layout](QSplitter* s, const char* key) {
        if (s->count() < 2 || s->widget(0)->isHidden() || s->widget(1)->isHidden()) return;   // no share to keep
        const QList<int> now = s->sizes();
        const int total = now.value(0) + now.value(1);
        if (total <= 0) return;
        layout.insert(QLatin1String(key), std::clamp(now.value(0) * 1000 / total, kMinShare, kMaxShare));
    };
    store(m_topSplit, m_panels.rxBeside ? kTopBesideSplitKey : kTopSplitKey);
    store(m_paneSplit, m_panels.rxBeside ? kPaneBesideSplitKey : kPaneSplitKey);
    saveLayout(layout);
}

void Ft8Window::hideEvent(QHideEvent* event)
{
    CanonWindow::hideEvent(event);
    saveSplitters();
    if (m_colTimer && m_colTimer->isActive()) saveColumnWidths();
    flushSave();
    // Closing the window (close button, Escape, Cmd/Ctrl+W) stops decoding, so
    // no jt9 runs unseen; minimizing does not. Nor does Qt making the native
    // window anew, as it does for the map's first globe: it hides the window
    // without one, and shows it again at once.
    if (!event->spontaneous() && testAttribute(Qt::WA_WState_Created)) {
        // Transmit first: halted and disabled, and no arm is left to key the radio with the window gone.
        if (m_txCtl) m_txCtl->shutdown();
        m_qsoPanel->dropArms();
        m_qsoPanel->clearCqWord();   // yesterday's "POTA" must not go out today
        m_model->stop();
        m_heardByOn = false;
        if (m_heardByClient) m_heardByClient->stop();
    }
}

void Ft8Window::refreshSlice()
{
    tick();
}

void Ft8Window::tick()
{
    SliceModel* s = m_model->slice();
    if (s) {
        m_waterfallSub->setText(tr("audio of Slice %1").arg(s->letter()));
    } else {
        m_waterfallSub->clear();
    }
    syncBandCombo(s);
    m_waterfall->setBand(s ? BandSettings::bandForFrequency(s->frequency()) : QString());   // each slot's band label
    m_myCall = Ft8Message::baseCall(m_model->myCall());
    if (m_homeGrid != m_model->myGrid()) { applyMyGrid(); }
    if (m_txCtl) m_txCtl->setSlice(s);
    const bool connected = m_model->isRadioConnected();
    m_qsoPanel->setTxAvailable(s && connected, connected ? tr("No active slice") : tr("Not connected to a radio"));
    if (s) m_qsoPanel->setBand(BandSettings::bandForFrequency(s->frequency()));   // the power memory by band
    m_qsoPanel->onClockTick();
    m_qsoPanel->refreshState();
    m_clock->setTransmitting(m_txCtl && (m_txCtl->isTransmitting() || m_txCtl->isTuning())
                             && m_model->config().transmit.progressRed);
    m_clock->update();
    // Without My Call nothing can be sent: the header says so while it has nothing else to say.
    if (m_txCtl && m_myCall.isEmpty() && warningText().isEmpty())
        showWarning(tr("My Call is not set: enter your callsign in Settings before transmitting"));
    syncHeardBy();
    if (std::exchange(m_heardByNew, false) && m_heardByClient) readHeardBy(m_heardByClient->spots());
    if (currentMapBand() != m_mapBand) refreshMap();   // the band changed: its stations at once
    sendUdpStatus();
}

void Ft8Window::applyMyGrid()
{
    const QString grid = m_model->myGrid();
    m_homeGrid = grid;
    m_haveHome = MaidenheadLocator::toLatLon(grid, m_homeLat, m_homeLon);
    if (m_haveHome) {
        m_map->setHomePosition(m_homeLat, m_homeLon, m_model->myCall());
        m_map->resetToHome();
    }
    refreshMap();
}

void Ft8Window::openSettings()
{
    Ft8ConfigDialog dlg(m_model->config(), m_model->radioCallsign(), m_model->radioGpsGrid(), this, m_dxcc, m_lotw,
                        nullptr, m_alertPlayer, m_secrets);
    if (dlg.exec() != QDialog::Accepted) return;
    Ft8ToolConfig cfg = dlg.config();
    // Only an import changes the mode there. It then goes the Mode box's way, below, once the band list is the new one.
    const QString mode = std::exchange(cfg.decoder.mode, m_model->config().decoder.mode);
    cfg.save();
    applyWaterfallConfig(cfg);
    applyDisplayConfig();                    // the Decode Lists and Display settings
    syncFilterChips();                       // CQ/73 follows Highlight 73
    m_clock->setStages(m_model->stageSeconds());   // the decoder's stages
    // Colors, Filters and the Decode Lists apply from the next decode on, as in WSJT-X: no row is drawn again.
    m_saveTimer->stop();                     // the whole config is on disk now
    m_myCall = Ft8Message::baseCall(m_model->myCall());
    applyMyGrid();
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());   // Transmit, Tx Macros
    m_waterfall->setTxOffset(m_qsoPanel->txOffset());
    pushTxSettings();                        // a new call halts transmit
    rebuildBandCombo();                      // the Frequencies page and the IARU region
    m_udp->setConfig(m_model->config().network);
    applyLogging();
    m_psk->setConfig(m_model->config().pskReporter);
    updatePskStation(m_lastBand);            // a new call, grid or antenna
    switchMode(mode);
    tick();
}

// The Mode combo: the mode is applied at once (the model drops the slot in progress and decodes the
// next one in it), saved with the debounce, and the dial follows WSJT-X's switch_mode
// (mainwindow.cpp:11662): the same band's best working frequency in the new mode, whenever the
// dial is in a band that has one (WSJT-X has no "on a listed frequency" condition), and never
// while transmitting. The tune goes through tuneRequested like the band selector's, so the
// slice-lock check there applies.
void Ft8Window::onModeActivated(int)
{
    switchMode(m_mode->currentText());
}

bool Ft8Window::switchMode(const QString& name)
{
    if (name == m_model->config().decoder.mode) return true;
    if (ControlsLock::isLocked() || txBusy()) {   // WSJT-X disables the Mode menu while transmitting
        m_mode->setCurrentText(m_model->config().decoder.mode);
        return false;
    }
    m_mode->setCurrentText(name);
    SliceModel* s = m_model->slice();
    Ft8ToolConfig cfg = m_model->config();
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

// The one place the window asks for a retune. An armed Enable Tx survives it while the old Tx signal is still inside
// the new waterfall (the engine is told the new dial). A "blind" QSY, which would leave it outside, halts transmit
// (band_changed, mainwindow.cpp:12090-12100). A dial moved anywhere else stops the session at its next key.
void Ft8Window::requestRetune(double mhz)
{
    const SliceModel* s = m_model->slice();
    const double oldMhz = s ? s->frequency() : 0.0;
    m_bandPendingMhz = mhz;
    m_bandPendingMs = QDateTime::currentMSecsSinceEpoch();
    emit tuneRequested(mhz, QStringLiteral("DIGU"));
    if (!m_txCtl || oldMhz <= 0.0) return;
    const Ft8ToolConfig::Waterfall& w = m_model->config().waterfall;
    const bool wasEnabled = m_txCtl->isEnabled();
    if (!m_txCtl->windowRetuned(oldMhz, mhz, w.startHz, w.endHz - w.startHz) && wasEnabled && !m_txCtl->isEnabled())
        showWarning(tr("Tx disabled: the new frequency leaves the Tx offset outside the waterfall"));
}

// Everything that follows the mode: the slot clock, the waterfall's slots and the
// band selector's rows. The decodes already shown stay.
void Ft8Window::applyMode()
{
    const Ft8Mode mode = Ft8ModeInfo::fromName(m_model->config().decoder.mode);   // a replayed file has its own
    m_clock->setMode(mode);
    m_clock->setStages(m_model->stageSeconds());
    m_waterfall->setMode(mode);
    m_qsoPanel->setConfig(m_model->config(), m_model->myCall(), m_model->myGrid());   // FT4: RR73, 7.5 s slots
    updateContest();                                                                  // Hound is FT8's
    pushTxSettings();                                                                 // a new mode halts transmit
    if (heardByView()) refreshMap();   // the reports are those of one mode
    rebuildBandCombo();
    sendUdpStatus();
}

void Ft8Window::rebuildBandCombo()
{
    const Ft8ToolConfig& cfg = m_model->config();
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
void Ft8Window::syncBandCombo(SliceModel* slice)
{
    if (m_model->isRunning() && slice) rememberDial();
    const QString reason = !slice ? tr("No active slice") : txBusy()
        ? tr("Cannot tune while transmitting") : slice->isLocked() ? tr("Unlock the slice to tune")
        : !slice->modeList().isEmpty() && !slice->modeList().contains(QStringLiteral("DIGU"))
        ? tr("DIGU is unavailable on this slice") : QString();
    m_band->setEnabled(reason.isEmpty());
    m_band->setAccessibleDescription(reason);
    if (!reason.isEmpty()) { m_band->setToolTip(reason); }
    else if (m_band->toolTip() != m_band->property("baseTip").toString()) { updateBandOffList(); }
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
void Ft8Window::updateBandOffList()
{
    const bool off = m_band->currentData().toInt() < 0;
    if (m_band->property("offList").toBool() != off) {
        m_band->setProperty("offList", off);
        m_band->setProperty(glasscontrol::kCueInkProperty, off ? QStringLiteral("color.accent.danger") : QString());
        m_band->style()->unpolish(m_band);
        m_band->style()->polish(m_band);
        m_band->update();
    }
    if (!m_band->isEnabled()) { return; }
    const QString baseTip = m_band->property("baseTip").toString();
    m_band->setToolTip(off ? baseTip + QLatin1Char('\n')
                                 + tr("The dial is not on a frequency in the list (Settings, Frequencies)")
                           : baseTip);
}

void Ft8Window::onBandActivated(int index)
{
    const QVariant data = m_band->itemData(index);
    SliceModel* s = m_model->slice();
    const int entry = data.isValid() ? data.toInt() : -1;
    // Ignored while transmitting, and with no slice; the selector snaps back.
    if (ControlsLock::isLocked() || entry < 0 || entry >= m_bandEntries.size() || !s || txBusy()) {
        syncBandCombo(s);
        return;
    }
    requestRetune(double(m_bandEntries[entry].hz) / 1.0e6);
}

void Ft8Window::startMonitoring()
{
    showWarning(QString());   // a new start: what it finds wrong is shown afresh
    // "Monitor returns to last used frequency" (on_monitorButton_clicked).
    const Ft8ToolConfig::Transmit& t = m_model->config().transmit;
    if (t.monitorLastUsed && t.lastDialHz > 0 && m_model->slice() && !txBusy()) requestRetune(double(t.lastDialHz) / 1.0e6);
    m_model->start();
}

// While decoding, the dial in use is the one the next start returns to (m_lastMonitoredFrequency,
// mainwindow.cpp:12523). Not while a tune is on its way: the slice is still on the old dial.
void Ft8Window::rememberDial()
{
    const SliceModel* s = m_model->slice();
    const qint64 hz = s ? qint64(std::llround(s->frequency() * 1.0e6)) : 0;
    if (hz <= 0 || hz == m_model->config().transmit.lastDialHz || m_bandPendingMhz > 0) return;
    Ft8ToolConfig cfg = m_model->config();
    cfg.transmit.lastDialHz = hz;
    m_model->setConfig(cfg);
    saveSoon();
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

QFrame* Ft8Window::buildDisplayPanel()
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
        c->setAccessibleDescription(c->toolTip());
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
void Ft8Window::syncFilterChips()
{
    const Ft8ToolConfig& cfg = m_model->config();
    const bool also73 = cfg.highlight.also73;
    m_cqChip->setText(also73 ? tr("CQ/73") : tr("CQ only"));
    m_cqChip->setToolTip(also73 ? tr("CQ or 73 messages only.") : tr("CQ messages only."));
    const QSignalBlocker cq(m_cqChip);
    const QSignalBlocker bp(m_bpChip);
    m_cqChip->setChecked(cfg.filters.cqOnly);
    m_bpChip->setChecked(cfg.filters.bypass);
}

void Ft8Window::showDisplayPanel()
{
    syncDisplayControls();
    m_displayPanel->adjustSize();
    const QPoint below = m_displayBtn->mapToGlobal(QPoint(m_displayBtn->width(), m_displayBtn->height() + 2));
    m_displayPanel->move(below.x() - m_displayPanel->width(), below.y());
    m_displayPanel->show();
}

// Controls and chip from the model's config.
// The Rx slider: the model applies the gain to the next audio at once; the save waits like the Display panel's.
void Ft8Window::onRxGainMoved(int db)
{
    if (db == m_model->config().decoder.rxGainDb) return;
    Ft8ToolConfig cfg = m_model->config();
    cfg.decoder.rxGainDb = db;
    m_model->setConfig(cfg);
    showRxGain();
    m_pendingSave = m_model->config();
    m_saveTimer->start();
}

void Ft8Window::showRxGain()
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

void Ft8Window::syncDisplayControls()
{
    showRxGain();   // a whole new config (Settings, Import) may carry another Rx gain
    const Ft8ToolConfig::Waterfall& w = m_model->config().waterfall;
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

void Ft8Window::onDisplayChanged()
{
    if (m_syncing) return;
    Ft8ToolConfig cfg = m_model->config();
    Ft8ToolConfig::Waterfall& w = cfg.waterfall;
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
void Ft8Window::applyWaterfallConfig(const Ft8ToolConfig& cfg)
{
    m_model->setConfig(cfg);
    m_waterfall->setConfig(m_model->config().waterfall);
    m_waterfall->setRxOffset(m_model->config().decoder.rxOffsetHz);
    m_waterfall->setClicksEnabled(!m_model->config().decoder.disableWaterfallClicks);
    applyLabelClicks();
    applyMapClicks();
    m_qsoPanel->setRxOffset(m_model->config().decoder.rxOffsetHz);
    updateRxSubtitle();
    syncDisplayControls();
    saveSoon();
}

// A click on the waterfall sets the Rx offset now; the save waits like the
// Display panel's. Rows already shown stay where they are (WSJT-X does not
// re-filter either): the next decodes follow the new offset.
void Ft8Window::onRxOffsetClicked(int hz)
{
    Ft8ToolConfig cfg = m_model->config();
    cfg.decoder.rxOffsetHz = hz;
    applyWaterfallConfig(cfg);
}

void Ft8Window::updateRxSubtitle()
{
    QString text = tr("%1 Hz \u00b1%2, and messages to me")
                       .arg(m_model->config().decoder.rxOffsetHz).arg(Ft8RxPaneRule::kTolHz);
    if (!m_qsoLastFrom.isEmpty()) text += tr(" \u00b7 last from %1").arg(m_qsoLastFrom);
    m_qsoSub->setText(text);
}

// ---- the map's live look controls ---------------------------------------------------

QFrame* Ft8Window::buildMapPanel()
{
    auto* panel = new QFrame(bodyWidget(), Qt::Popup);
    panel->setObjectName(QStringLiteral("ft8MapPanel"));
    auto* form = new QGridLayout(panel);
    form->setContentsMargins(12, 10, 12, 12);
    form->setHorizontalSpacing(10);
    form->setVerticalSpacing(5);

    m_mapAge = panelSpin(0, 30, 1, tr(" min"));
    m_mapAge->setObjectName(QStringLiteral("ft8MapAge"));
    m_mapAge->setSpecialValueText(tr("Live"));   // 0: only the last slot's stations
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

void Ft8Window::showMapPanel()
{
    syncMapControls();
    m_mapPanel->adjustSize();
    const QPoint below = m_mapDisplayBtn->mapToGlobal(QPoint(m_mapDisplayBtn->width(), m_mapDisplayBtn->height() + 2));
    m_mapPanel->move(below.x() - m_mapPanel->width(), below.y());
    m_mapPanel->show();
}

void Ft8Window::syncMapControls()
{
    const Ft8ToolConfig::Map& mp = m_model->config().map;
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
void Ft8Window::onMapDisplayChanged()
{
    if (m_syncing) return;
    Ft8ToolConfig cfg = m_model->config();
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

void Ft8Window::applyMapLook()
{
    const Ft8ToolConfig::Map& mp = m_model->config().map;
    m_map->setProjectionMode(mp.globe ? MapDisplayWidget::ProjectionMode::Globe : MapDisplayWidget::ProjectionMode::Flat);
    m_map->setPathsVisible(mp.paths);
    m_map->setDayNightTerminatorVisible(mp.dayNight);
    m_map->setBasemapDarkEnabled(mp.dark);
    // Each callsign in its dot and path color (outlined on the light basemap); the station's own in the plain color,
    // as an "Other" station's.
    m_map->setColoredMarkerLabels(true, mapMarkerColor(QColor()));
    m_map->setBasemapBrightness(mp.brightness);
}

QString Ft8Window::currentMapBand() const
{
    SliceModel* slice = m_model->slice();
    return slice ? BandSettings::bandForFrequency(slice->frequency()) : m_bandNoSlice;
}

void Ft8Window::setMapBandWithoutSlice(const QString& band)
{
    m_bandNoSlice = band;
    if (currentMapBand() != m_mapBand) refreshMap();
}

bool Ft8Window::heardByView() const
{
    return m_model->config().map.view == QLatin1String("heardBy");
}

void Ft8Window::setMapView(bool heardBy)
{
    Ft8ToolConfig cfg = m_model->config();
    cfg.map.view = heardBy ? QStringLiteral("heardBy") : QStringLiteral("hear");
    m_model->setConfig(cfg);
    saveSoon();
    m_viewBtn->setText(heardBy ? tr("Sent") : tr("Heard"));
    applyMapClicks();
    refreshMap();
}

// One option for the waterfall's callsigns and the map's stations. A station in the Sent view has no decode here to
// answer.
void Ft8Window::applyMapClicks()
{
    const Ft8ToolConfig::Decoder& d = m_model->config().decoder;
    m_map->setMarkerDoubleClickEnabled(d.labelDoubleClick && !d.disableWaterfallClicks && !heardByView());
}

// As a double-click on the Band activity line of the station's last decode.
void Ft8Window::onMapStationDoubleClicked(const QString& call)
{
    const auto it = m_stations.constFind(call);
    if (it != m_stations.cend()) m_qsoPanel->onDecodeDoubleClicked(seqDecode(it->decode, true), QGuiApplication::keyboardModifiers());
}

// ---- the Sent view: who reported my signal ------------------------------------------

void Ft8Window::setHeardByClient(PskReporterClient* client)
{
    if (m_heardByClient) {
        m_heardByClient->stop();
        m_heardByClient->disconnect(this);
    }
    m_heardByClient = client;
    if (!client) return;
    client->setSentReportsOnly(true);
    client->setLookbackSeconds(30 * 60);   // the longest "Stations stay"
    // The live feed sends its reports one by one, in bursts: they are read at the next tick.
    connect(client, &PskReporterClient::spotsUpdated, this, [this] { m_heardByNew = true; });
    connect(client, &PskReporterClient::statusChanged, this, [this](const QString& text) {
        m_heardByStatus = text;
        if (heardByView()) m_mapSub->setToolTip(text);
    });
    syncHeardBy();
}

void Ft8Window::syncHeardBy()
{
    if (!m_heardByClient || !m_heardByOn) return;
    if (!m_panels.map) {   // nobody sees the reports
        if (m_heardByClient->isRunning()) m_heardByClient->stop();
        return;
    }
    const QString call = m_model->myCall().trimmed().toUpper();
    if (m_heardByClient->isRunning() && m_heardByClient->callsign() == call) return;
    if (call.isEmpty()) {
        // Without a call the client would ask for everyone's reports.
        if (m_heardByClient->isRunning()) {
            m_heardByClient->stop();
            readHeardBy({});
        }
        return;
    }
    m_heardByClient->stop();
    m_heardByClient->setCallsign(call);
#ifdef HAVE_MQTT
    m_heardByClient->start(PskReporterClient::kLiveMqtt);
#else
    m_heardByClient->start(PskReporterClient::kMinPollMs);
#endif
    m_heardByNew = true;
}

// The band, the mode and the age are applied when the map is drawn, so a change of those needs no new report.
void Ft8Window::readHeardBy(const QVector<PskReporterSpot>& spots)
{
    // The hover card guesses whether its text is HTML, and a receiver's name is whatever its owner typed.
    static const QRegularExpression notInACall(QStringLiteral("[^A-Z0-9/_.-]"));
    const QString mine = m_model->myCall().trimmed().toUpper();
    m_heardBy.clear();
    for (const PskReporterSpot& sp : spots) {
        HeardByReport r;
        r.call = sp.receiverCallsign.toUpper().remove(notInACall).left(20);
        if (mine.isEmpty() || r.call.isEmpty() || sp.senderCallsign.trimmed().toUpper() != mine
            || !MaidenheadLocator::toLatLon(sp.receiverLocator, r.lat, r.lon)) {
            continue;
        }
        r.mode = sp.mode.trimmed().toUpper();
        r.freqHz = sp.frequencyHz;
        r.snr = sp.snr;
        r.heardS = sp.flowStartSeconds;
        r.overS = sp.txStartSeconds > 0 ? sp.txStartSeconds : sp.flowStartSeconds;
        m_heardBy.append(r);
    }
    if (heardByView()) refreshMap();
}

// The path from my station to a marker, in the marker's color.
static void addPath(MapDisplayWidget::Marker& marker, bool on, double fromLat, double fromLon)
{
    marker.pathEnabled = on;
    if (!on) return;
    marker.hasPathOrigin = true;
    marker.pathFromLat = fromLat;
    marker.pathFromLon = fromLon;
}

// One marker for each station that reported my signal on this band and in this mode, colored by its report.
void Ft8Window::refreshHeardByMap()
{
    const Ft8ToolConfig::Map& mapCfg = m_model->config().map;
    const bool live = mapCfg.ageMinutes == 0;
    const qint64 oldestS = QDateTime::currentSecsSinceEpoch() - qint64(mapCfg.ageMinutes) * 60;
    const double slotLenS = double(Ft8ModeInfo::slotMs(m_model->mode())) / 1000.0;
    const QString mode = Ft8ModeInfo::name(m_model->mode());
    m_mapBand = currentMapBand();

    QMap<QString, HeardByReport> latest;
    for (const HeardByReport& r : m_heardBy) {
        if (m_mapBand.isEmpty() || BandSettings::bandForFrequency(double(r.freqHz) / 1.0e6) != m_mapBand || r.mode != mode)
            continue;
        if (live ? !Ft8MapSelection::ofMyOver(r.overS, m_myOverSlotMs / 1000, slotLenS) : r.heardS < oldestS) continue;
        const auto have = latest.constFind(r.call);
        if (have == latest.cend() || r.heardS >= have->heardS) latest.insert(r.call, r);
    }

    QVector<MapDisplayWidget::Marker> markers;
    for (const HeardByReport& r : std::as_const(latest)) {
        MapDisplayWidget::Marker mk;
        mk.id = r.call;
        mk.lat = r.lat;
        mk.lon = r.lon;
        mk.label = mapCfg.labels ? r.call : QString();
        mk.tooltip = tr("%1  %2\nheard me on %3 MHz at %4 UTC")
                         .arg(r.call, r.snr == -999 ? tr("SNR not reported") : tr("%1 dB").arg(Ft8WaterfallWidget::snrText(r.snr)),
                              QString::number(double(r.freqHz) / 1.0e6, 'f', 3),
                              QDateTime::fromSecsSinceEpoch(r.heardS, QTimeZone::UTC).toString(QStringLiteral("hh:mm")));
        mk.color = token(Ft8MapSelection::snrToken(r.snr));
        addPath(mk, mapCfg.paths && m_haveHome, m_homeLat, m_homeLon);
        markers.append(mk);
    }
    m_map->setMarkers(markers);
    const auto color = [](int snr) { return token(Ft8MapSelection::snrToken(snr)); };
    setMapLegend({{tr("0 dB or better"), color(0)},
                  {tr("-1 to -10 dB"), color(-10)},
                  {tr("-11 to -15 dB"), color(-15)},
                  {tr("-16 to -20 dB"), color(-20)},
                  {tr("below -20 dB"), color(-21)}});
    m_mapSub->setToolTip(m_heardByStatus);
    if (m_model->myCall().trimmed().isEmpty()) {
        m_mapSub->setText(tr("My Call is not set"));
        return;
    }
    setMapSubtitle(int(markers.size()), live, mapCfg.ageMinutes);
}

void Ft8Window::setMapLegend(const QVector<QPair<QString, QColor>>& legend)
{
    if (legend == m_legend) return;
    m_legend = legend;
    m_map->setLegend(legend);
}

void Ft8Window::setMapSubtitle(int stations, bool live, int ageMinutes)
{
    const QString count = stations == 1 ? tr("1 station") : tr("%1 stations").arg(stations);
    m_mapSub->setText(live ? tr("%1, Live").arg(count) : tr("%1, last %2 min").arg(count).arg(ageMinutes));
}

void Ft8Window::setMapNear(bool near)
{
    m_mapNear = near;
    m_spanBtn->setText(near ? tr("Near") : tr("World"));
    m_map->setHomeSpanDegrees(near ? kNearSpanDeg : kWorldSpanDeg);
    if (m_haveHome) m_map->resetToHome();
}

void Ft8Window::refreshMap()
{
    if (heardByView()) {
        refreshHeardByMap();
        return;
    }
    m_mapSub->setToolTip(QString());
    const qint64 now = QDateTime::currentMSecsSinceEpoch();
    const Ft8ToolConfig::Map& mapCfg = m_model->config().map;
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
        mk.id = it.key();
        mk.label = mapCfg.labels ? it.key() : QString();   // without it, the tooltip names the station
        const QString rule = it->priority == Station::kNoRule ? QString() : highlightName(it->rule);
        mk.tooltip = (mapCfg.labels ? QString() : it.key() + QStringLiteral("  ")) + Ft8WaterfallWidget::snrText(it->decode.snr) + QStringLiteral(" dB")
                     + (rule.isEmpty() ? QString() : QStringLiteral("  ") + rule);
        mk.color = mapMarkerColor(it->color);
        if (it->priority == Station::kNoRule) {
            anyOther = true;
        } else if (!seen.contains(it->rule)) {
            seen.append(it->rule);
            legend.append({rule, mk.color});
        }
        addPath(mk, mapCfg.paths && m_haveHome, m_homeLat, m_homeLon);
        markers.append(mk);
        ++it;
    }
    m_map->setMarkers(markers);
    if (anyOther || legend.isEmpty()) legend.prepend({tr("Other"), plain});
    setMapLegend(legend);
    setMapSubtitle(int(markers.size()), live, mapCfg.ageMinutes);
}

QColor Ft8Window::mapMarkerColor(const QColor& ruleColor)
{
    const QColor mapBackground = token("color.map.darkBackground");   // the map's (dark basemap) surface
    return Ft8Highlighter::readable(ruleColor.isValid() ? ruleColor : token("color.canon.ink"), mapBackground);
}

void Ft8Window::onRunningChanged(bool running)
{
    m_clock->setRunning(running);
    m_clock->setStages(m_model->stageSeconds());
    // Heartbeat and Status when decoding starts; Close, and the spots still queued, when it stops.
    if (running) {
        sendUdpStatus();
        m_udp->start();
        updatePskStation(m_lastBand);
        m_psk->start();
    } else {
        m_udp->stop();
        m_psk->stop();
    }
}

void Ft8Window::onSlotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding)
{
    Q_UNUSED(dialMhz);
    refreshSlice();
    refreshMap();   // ages stations out
    if (!band.isEmpty()) {
        if (band != m_lastBand) {
            m_psk->flush();   // WSJT-X sends the queued spots before a band change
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
void Ft8Window::addQsoHeader(const Ft8Decode& d)
{
    if (d.slotUtc == m_qsoHeaderSlot) return;
    m_qsoHeaderSlot = d.slotUtc;
    const QString base = QStringLiteral("%1 \u00b7 %2 \u00b7 %3").arg(hhmmss(d.slotUtc), d.mode, d.band);
    const int row = addRow(m_qso, m_qso->rowCount(), {base}, token("color.accent.warning"), true);
    m_qso->item(row, 0)->setData(kHeaderRole, base);
    presentQsoHeaders();
}

void Ft8Window::presentQsoHeaders()
{
    const Ft8ToolConfig::Display& dp = m_model->config().display;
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
void Ft8Window::presentHeader(int slotUtc)
{
    const auto it = m_headers.constFind(slotUtc);
    if (it == m_headers.constEnd() || it->row < 0 || it->row >= m_activity->rowCount()) return;
    const Ft8ToolConfig::Display& dp = m_model->config().display;
    QString text;
    if (dp.insertBlank && dp.detailedBlank)
        text = it->stages.isEmpty() ? it->base : QStringLiteral("%1     %2").arg(it->base, it->stages);
    if (QTableWidgetItem* item = m_activity->item(it->row, 0)) item->setText(text);
    m_activity->setRowHidden(it->row, !dp.insertBlank);
}

QStringList Ft8Window::decodeCells(const Ft8Decode& d, const Ft8Message& msg) const
{
    const Ft8ToolConfig& cfg = m_model->config();
    const Ft8ToolConfig::Display& dp = cfg.display;

    // As WSJT-X: the sender's country (or principal prefix) on CQ, CQDX and QRZ messages, on 73 / RR73 when
    // "Highlight also 73" is on, and on every message with "Show DXCC for all messages". A WAE entity such as
    // Sicily shows as its DXCC entity unless WAE entities are included.
    QString country;
    if (dp.showDxcc && m_cty && msg.hasSender() && (msg.cq || dp.dxccAllMessages
            || Ft8DecodeFilter::isCqMessage(d.message, cfg.highlight.also73))) {
        const DxccEntity* e = m_cty->entityForCallsign(msg.from);
        if (const DxccEntity* dxcc = e && !cfg.highlight.includeWae ? m_cty->entityByPrefix(e->dxccPrefix) : nullptr) e = dxcc;
        if (e) country = dp.principalPrefix ? e->displayPrefix : e->name;
        // cty.dat names the ARRL's Turkey for the half that is no WAE entity.
        if (!cfg.highlight.includeWae && country == QLatin1String("Asiatic Turkey")) country = QStringLiteral("Turkey");
    }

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
    return {hhmmss(d.slotUtc), Ft8WaterfallWidget::snrText(d.snr).rightJustified(3),
            QString::number(d.dt, 'f', 1), QString::number(d.hz), text, country, dist, az};
}

void Ft8Window::onDecoded(const Ft8Decode& d)
{
    // WSJT-X's false decode steps: a dropped decode goes nowhere. One that passes is kept for the repeat check
    // of step 1. ALLCALL7.TXT is read on the first decode that needs it (below -20 dB), then kept; its check only
    // hides a decode (filteredOut).
    const Ft8FalseDecodeFilter::Context fdr = fdrContext(d);
    if (fdr.reduceFalseDecodes && d.snr < -20) m_fdr.loadAllCallFor(m_model->jt9Path());
    if (m_fdr.shouldDrop(d.raw, fdr)) return;
    m_fdr.noteShown(d.raw, fdr);
    // ALL.TXT, as WSJT-X writes it: before the display filters.
    m_model->saveDecode(d);
    if (!hound()) m_psk->addDecode(d, d.mode);   // every decode, shown or not, but a Hound's (7431)
    m_lastDecodeSlotMs = std::max(m_lastDecodeSlotMs, d.slotStartMs);
    const Ft8Message msg = Ft8Message::parse(d.message);
    const bool toMe = !m_myCall.isEmpty() && Ft8Message::baseCall(msg.to) == m_myCall;
    const bool fromMe = !m_myCall.isEmpty() && Ft8Message::baseCall(msg.from) == m_myCall;
    const QStringList cells = decodeCells(d, msg);

    const Ft8Highlight hl = highlightFor(d);
    const bool hide = filteredOut(d);

    // The sequencer sees every live decode, in jt9's order. One from a saved file is history: it cannot start a QSO.
    if (!d.replayed) m_qsoPanel->onDecode(sequencerDecode(d));

    // Band activity: under the decode's own slot (the last pass finishes after the next slot has begun).
    if (!hide) {
        const int row = addRow(m_activity, endOfSlot(d.slotUtc), cells, QColor(), false,
                               !m_model->config().display.decodesFromTop);
        applyHighlight(m_activity, row, hl);
        m_activity->item(row, 0)->setData(kDecodeRole, QVariant::fromValue(d));
        m_udp->postDecode(d);   // what Band activity shows is what a UDP server hears
        trimActivity();
        keepTopSlotInView();
        auto hit = m_headers.find(d.slotUtc);
        if (hit != m_headers.end()) ++hit->decodes;
    }

    // The Rx Frequency pane: WSJT-X's rule (for us, or within 10 Hz of the Rx offset), and what I sent.
    // Of the filters only the three lists apply to it. While Wait & Pounce is on, only messages of
    // mine are added (mainwindow.cpp:7365).
    const Ft8QsoSequencer& seq = m_qsoPanel->sequencer();
    const bool quiet = seq.pounce();
    if (!listDropped(d)
        && (fromMe || (!quiet && Ft8RxPaneRule::shows(d.message, m_model->myCall(), d.hz, m_model->config().decoder.rxOffsetHz, hound())))) {
        addQsoHeader(d);
        const int row = addRow(m_qso, m_qso->rowCount(), cells, QColor(), false);
        applyHighlight(m_qso, row, hl);
        m_qso->item(row, 0)->setData(kDecodeRole, QVariant::fromValue(d));
        while (m_qso->rowCount() > kMaxQsoRows) m_qso->removeRow(0);
        if (toMe) {
            m_qsoLastFrom = msg.from;
            updateRxSubtitle();
        }
    }
    // A hidden decode is silent, but not a call to me that the Rx Frequency pane shows.
    const Ft8ToolConfig& cfg = m_model->config();
    const QString category = Ft8Alerts::category(d.message, cfg.alerts, cfg.highlight, highlightContext(d));
    if (!hide || (category == QLatin1String("myCall") && !listDropped(d))) {
        playAlert(m_alertGate.offer(d.slotStartMs, d.stage, category));
    }
    if (hide) return;   // not on the waterfall or the map either
    noteDecode(d, msg, hl, toMe);
}

// A decode that is shown: its waterfall label and its station on the map.
void Ft8Window::noteDecode(const Ft8Decode& d, const Ft8Message& msg, const Ft8Highlight& hl, bool toMe)
{
    if (!msg.hasSender()) return;
    const Ft8WaterfallWidget::LabelKind kind = toMe ? Ft8WaterfallWidget::LabelKind::ToMe
                                               : msg.cq ? Ft8WaterfallWidget::LabelKind::Cq
                                                        : Ft8WaterfallWidget::LabelKind::Other;
    m_waterfall->addLabel(d.slotStartMs, d.hz, d.snr, msg.from, kind,
                          hl.color.isEmpty() ? QColor() : QColor(hl.color),
                          hl.matched ? highlightName(hl.key) : QString());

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
    st->decode = d;
    st->cq = msg.cq;
    st->band = BandSettings::bandForFrequency(d.dialMhz);
}

void Ft8Window::onStageFinished(int slotUtc, int stage, int decodes, double startS, double doneS)
{
    Q_UNUSED(startS);
    refreshMap();
    auto it = m_headers.find(slotUtc);
    if (it == m_headers.end() || it->row < 0 || it->row >= m_activity->rowCount()) return;
    if (stage == 47 && decodes == 0) return;   // the subtraction-only stage
    const QString part = QStringLiteral("%1: %2 @ %3 s").arg(stage).arg(decodes).arg(doneS, 0, 'f', 1);
    it->stages = it->stages.isEmpty() ? part : it->stages + QStringLiteral(" · ") + part;
    presentHeader(slotUtc);
}

int Ft8Window::endOfSlot(int slotUtc) const
{
    // The row just past the slot's group: the next header below it, or the end.
    int end = m_activity->rowCount();
    const auto it = m_headers.constFind(slotUtc);
    if (it == m_headers.constEnd()) return end;
    for (const SlotHeader& h : m_headers)
        if (h.row > it->row && h.row < end) end = h.row;
    return end;
}

int Ft8Window::addRow(QTableWidget* table, int row, const QStringList& cells, const QColor& color, bool header,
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

void Ft8Window::trimActivity()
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

void Ft8Window::applyDisplayConfig()
{
    const Ft8ToolConfig::Display& dp = m_model->config().display;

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
        ThemeManager::instance().applyStyleSheet(t, sheet);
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
        ? tr("Click: erase Band activity. Right-click: erase the RX/QSO pane. Double-click: both.")
        : tr("Click: erase the RX/QSO pane. Double-click: both panes."));
    keepTopSlotInView();
}

int Ft8Window::tableIndex(const QTableWidget* t) const
{
    return t == m_qso ? 1 : 0;
}

// What each column needs, from the table's font and its header's (kColChars): never narrower than the header's
// own label. Measured, not asked of the contents (see makeTable).
QVector<int> Ft8Window::defaultColumnWidths(const QTableWidget* t) const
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
QString Ft8Window::columnSignature() const
{
    const Ft8ToolConfig::Display& dp = m_model->config().display;
    return QStringLiteral("%1|%2").arg(dp.fontFamily).arg(dp.fontPt);
}

// The defaults, or the operator's saved widths for this font. A column the operator has dragged stays where he
// left it (and the Message column stops following the pane).
void Ft8Window::applyColumnWidths(QTableWidget* t)
{
    const int idx = tableIndex(t);
    m_colDefault[idx] = defaultColumnWidths(t);
    QVector<int> widths = m_colDefault[idx];
    bool saved = false;
    const QStringList parts = savedLayout().value(QLatin1String(idx == 1 ? kRxColsKey : kActivityColsKey))
        .toString().split(QLatin1Char(';'));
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
void Ft8Window::fitMessageColumn(QTableWidget* t)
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
void Ft8Window::saveColumnWidths()
{
    m_colTimer->stop();
    bool any = false;
    QJsonObject layout = savedLayout();
    for (QTableWidget* t : {m_activity, m_qso}) {
        if (!t->property("ft8UserCols").toBool()) continue;
        const int idx = tableIndex(t);
        QStringList ws;
        for (int c = 0; c < ColCount; ++c)
            ws << QString::number(t->isColumnHidden(c) ? m_colDefault[idx].value(c, 60) : t->columnWidth(c));
        layout.insert(QLatin1String(idx == 1 ? kRxColsKey : kActivityColsKey),
                      columnSignature() + QLatin1Char(';') + ws.join(QLatin1Char(',')));
        any = true;
    }
    if (any) saveLayout(layout);
}

// The one place a decode is classified (Ft8Highlighter), for the tables, the
// map and the waterfall labels.
Ft8HighlightContext Ft8Window::highlightContext(const Ft8Decode& d) const
{
    const Ft8ToolConfig& cfg = m_model->config();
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

Ft8Highlight Ft8Window::highlightFor(const Ft8Decode& d) const
{
    return Ft8Highlighter::classify(d.message, m_model->config().highlight, highlightContext(d));
}

void Ft8Window::playAlert(const QString& category)
{
    if (category.isEmpty()) return;
    if (m_model->isTransmitting()) return;   // the player would refuse, which is no error here
    QString error;
    if (!m_alertPlayer->play(category, &error)) showWarning(error);
}

// What the Filters page needs to judge one decode.
Ft8FilterContext Ft8Window::filterContext(const Ft8Decode& d) const
{
    const Ft8ToolConfig& cfg = m_model->config();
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
// is the chip's display filter, which Bypass doesn't switch off. "Use filters for Wait and Pounce only" leaves every
// other filter to the picks, and the decode on screen (mainwindow.cpp:2706, 6523, 6893).
bool Ft8Window::filteredOut(const Ft8Decode& d) const
{
    const Ft8ToolConfig& cfg = m_model->config();
    if (cfg.filters.cqOnly && !Ft8DecodeFilter::isCqMessage(d.message, cfg.highlight.also73)) return true;
    if (cfg.filters.forWaitAndPounceOnly) return false;
    // The ALLCALL7 check hides whatever Bypass says (mainwindow.cpp:6307, 6315).
    if (cfg.filters.bypass) return m_fdr.callsignCheckFails(d.raw, fdrContext(d));
    return filteredForPicks(d);
}

// What the automatic picks (CQ: First and the others, Wait & Pounce) must not answer: every filter but the
// CQ only chip, which only decides what is shown.
bool Ft8Window::filteredForPicks(const Ft8Decode& d) const
{
    if (m_fdr.callsignCheckFails(d.raw, fdrContext(d))) return true;
    Ft8ToolConfig::Filters f = m_model->config().filters;
    f.cqOnly = false;
    return Ft8DecodeFilter::hidden(d.message, f, filterContext(d));
}

// A decode as the sequencer takes it, with what the Filters page, the Ignore items, the log and the colors say of it.
Ft8SeqDecode Ft8Window::sequencerDecode(const Ft8Decode& d) const
{
    const Ft8ToolConfig& cfg = m_model->config();
    Ft8ToolConfig::Filters f = cfg.filters;
    f.cqOnly = false;
    const Ft8FilterContext ctx = filterContext(d);
    Ft8SeqDecode sd = seqDecode(d, !filteredForPicks(d));
    sd.listFiltered = Ft8DecodeFilter::hiddenByLists(d.message, f, ctx);
    sd.listDropped = listDropped(d);
    const QSet<QString> keys = Ft8DecodeFilter::highlightKeys(d.message, f, ctx);
    sd.ignored = (f.ignoreIgnored && keys.contains(QStringLiteral("ignored")))
                 || (f.ignoreWorkedToday && keys.contains(QStringLiteral("workedToday")));
    // Bypass also lifts "Ignore worked before on band" (mainwindow.cpp:3008, 6832).
    sd.ignoredWorkedBand = f.ignoreWorkedBand && !f.bypass && keys.contains(QStringLiteral("workedBand"));
    const Ft8Message msg = Ft8Message::parse(d.message);
    sd.loggedBefore = m_dxcc && msg.hasSender() && m_dxcc->workedBefore().callWorked(msg.from, QString(), QString());
    if (msg.cq || (cfg.highlight.also73 && Ft8QsoSequencer::is73Message(d.message))) sd.highlightKey = highlightFor(d).key;
    return sd;
}

// A hide / show-only list hit with neither Bypass nor "Use filters for Wait and Pounce only": WSJT-X drops the decode
// (mainwindow.cpp:6522, 6551, 6671, 6700 `return`), so it is not in the Rx Frequency pane either.
bool Ft8Window::listDropped(const Ft8Decode& d) const
{
    const Ft8ToolConfig::Filters& f = m_model->config().filters;
    if (f.bypass || f.forWaitAndPounceOnly) return false;
    return Ft8DecodeFilter::hiddenByLists(d.message, f, filterContext(d));
}

Ft8FalseDecodeFilter::Context Ft8Window::fdrContext(const Ft8Decode& d) const
{
    Ft8FalseDecodeFilter::Context c;
    c.reduceFalseDecodes = m_model->config().decoder.reduceFalseDecodes;
    c.mode = Ft8ModeInfo::fromName(d.mode);
    c.specOpNone = contest() == Ft8SpecOp::None && !hound();
    const Ft8MultithreadSettings mt = m_model->effectiveMultithread();
    c.multithread = c.mode == Ft8Mode::Ft8 && mt.enabled;
    c.multithreadEarly = c.multithread && mt.decoderStart < 2;   // 2-Stage, 3-Stage (Ft8StageSchedule)
    c.dialMhz = d.dialMhz;
    c.slotStartMs = d.slotStartMs;
    return c;
}

// A row's text in the rule's color, made readable on the table's surface; no
// background fill (the waterfall and the map can show one color only). "My Call
// in message" is also bold.
void Ft8Window::applyHighlight(QTableWidget* table, int row, const Ft8Highlight& hl)
{
    QVariant fg;
    if (hl.matched && !hl.color.isEmpty())
        fg = Ft8Highlighter::readable(QColor(hl.color), token("color.canon.nested"));
    const bool bold = hl.matched && hl.key == QLatin1String("myCall");
    const QString rule = hl.matched ? highlightName(hl.key) : QString();
    for (int c = 0; c < table->columnCount(); ++c)
        if (QTableWidgetItem* item = table->item(row, c)) {
            item->setData(Qt::ForegroundRole, fg);
            item->setData(Qt::BackgroundRole, QVariant());
            // The rule in words too: the color alone doesn't say it to everyone.
            item->setToolTip(rule);
            if (c == ColMessage) item->setData(Qt::AccessibleDescriptionRole, rule);
            QFont f = item->font();
            f.setBold(bold);
            item->setFont(f);
        }
}

// "Start new period decodes at top": the newest period's separator (or its
// first decode when the separator is off) is held at the top of Band activity,
// so the period fills downward and older periods are above it.
void Ft8Window::keepTopSlotInView()
{
    if (!m_model->config().display.decodesFromTop || m_topSlot < 0) return;
    const auto it = m_headers.constFind(m_topSlot);
    if (it == m_headers.constEnd()) return;
    int row = it->row;
    if (m_activity->isRowHidden(row)) ++row;
    if (row < 0 || row >= m_activity->rowCount()) return;
    m_activity->scrollTo(m_activity->model()->index(row, 0), QAbstractItemView::PositionAtTop);
}

void Ft8Window::eraseActivityTable()
{
    m_activity->setRowCount(0);
    m_headers.clear();
    m_topSlot = -1;
    m_activitySub->clear();
    m_udp->postClear();
}

// The Clear chip's Band activity erase also drops what the map and the
// waterfall labels remember.
void Ft8Window::eraseActivity()
{
    eraseActivityTable();
    m_stations.clear();
    m_waterfall->clear();
    refreshMap();
}

void Ft8Window::eraseQso()
{
    m_qso->setRowCount(0);
    m_qsoHeaderSlot = -1;
    m_qsoLastFrom.clear();
    updateRxSubtitle();
}

// WSJT-X's Erase button (mainwindow.cpp on_EraseButton_clicked): Band activity
// is its left window, the Rx Frequency pane its right. Alternate behavior (the
// default): click erases Band activity, right-click the Rx Frequency pane, a second
// click within half a second both. Otherwise a click erases the Rx Frequency pane and a
// double-click both.
void Ft8Window::onEraseClicked(bool rightClick)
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

bool Ft8Window::replayFiles(const QString& path, bool all, QString* error)
{
    auto refuse = [&](const QString& why) {
        if (error) *error = why;
        return false;
    };
    QString why;
    const QStringList files = Ft8Replay::filesFor(path, all, &why);
    if (files.isEmpty()) return refuse(why);
    if (txBusy() || (m_txCtl && m_txCtl->isEnabled())) return refuse(tr("Halt Tx first"));
    if (!m_model->startReplay(files, &why)) return refuse(why);
    return true;
}

// The model started or finished a replay: the slot clock says "Replay", and transmit is refused while it runs, so an
// old decode can never start a QSO.
void Ft8Window::onReplayChanged(bool on, const QString& text)
{
    m_qsoPanel->setReplaying(on);
    if (m_txCtl) m_txCtl->setBlocked(on ? tr("Replaying files") : QString());
    m_clock->setReplay(on ? (text.isEmpty() ? tr("Replay") : text) : QString());
    if (on) showWarning(text);
}

void Ft8Window::openReplayFile(bool all)
{
    const QString path = QFileDialog::getOpenFileName(this, tr("Open File"), Ft8Saver::saveDir(m_model->config().saving),
                                                      tr("WSJT Files (*.wav)"));
    if (path.isEmpty()) return;
    QString error;
    if (!replayFiles(path, all, &error)) showWarning(tr("Cannot replay: %1").arg(error));
}

void Ft8Window::openReplayFolder()
{
    const QString path = QFileDialog::getExistingDirectory(this, tr("Open Folder"), Ft8Saver::saveDir(m_model->config().saving));
    if (path.isEmpty()) return;
    QString error;
    if (!replayFiles(path, true, &error)) showWarning(tr("Cannot replay: %1").arg(error));
}

// ---- reporting ------------------------------------------------------------------

// The server sends a Status only when it differs from the last one, so this is called wherever it might.
void Ft8Window::sendUdpStatus()
{
    Ft8Udp::StatusFields s;
    if (SliceModel* slice = m_model->slice()) s.dialHz = quint64(std::llround(slice->frequency() * 1.0e6));
    s.mode = s.txMode = Ft8ModeInfo::name(m_model->mode());
    s.decoding = m_model->isDecoding();
    s.rxDf = quint32(std::max(m_model->config().decoder.rxOffsetHz, 0));
    s.txDf = quint32(std::max(m_qsoPanel->txOffset(), 0));
    s.dxCall = m_qsoPanel->sequencer().dxCall();
    s.dxGrid = m_qsoPanel->sequencer().dxGrid();
    if (m_txCtl) {
        s.txEnabled = m_txCtl->isEnabled();
        s.transmitting = m_txCtl->isTransmitting();
        s.txMessage = m_txCtl->currentMessage();
    }
    s.specialOp = hound() ? quint8(kFt8HoundId) : quint8(contest());
    s.deCall = m_model->myCall();
    s.deGrid = m_model->myGrid();
    m_udp->setStatus(s);
}

// 0 Band activity, 1 Rx Frequency, 2 both (mainwindow.cpp:667).
void Ft8Window::onUdpClear(int window)
{
    if (window == 0 || window == 2) eraseActivity();
    if (window == 1 || window == 2) eraseQso();
}

// A rule above all others (Ft8Highlighter) for the decodes that arrive; the rows shown that have the call are
// recolored too, as WSJT-X's highlight_callsign does (displaytext.cpp:822).
void Ft8Window::onUdpHighlight(const QString& call, const QColor& background, const QColor& foreground,
                               bool lastPeriodOnly)
{
    Ft8Highlighter::applyExternal(m_external, call, background, foreground, lastPeriodOnly, m_lastDecodeSlotMs);
    recolorCall(call, lastPeriodOnly);
}

// The rows of both lists whose message has the call as a word, or <call>. Every other row keeps its color.
void Ft8Window::recolorCall(const QString& call, bool lastPeriodOnly)
{
    if (call.trimmed().isEmpty()) return;
    for (QTableWidget* table : {m_activity, m_qso}) {
        for (int r = 0; r < table->rowCount(); ++r) {
            QTableWidgetItem* lead = table->item(r, 0);
            Ft8Decode d;
            if (!rowDecode(table, r, &d)) continue;
            if (lastPeriodOnly && d.slotStartMs != m_lastDecodeSlotMs) continue;
            if (!d.message.contains(call)) continue;   // most rows: a program may send dozens of these a period
            const QStringList words = d.message.split(QLatin1Char(' '), Qt::SkipEmptyParts);
            if (std::none_of(words.begin(), words.end(),
                             [&](const QString& w) { return w == call || Ft8Message::bareCall(w) == call; })) continue;
            if (!lead->data(kDrawnRole).isValid())
                lead->setData(kDrawnRole, QVariantList{lead->data(Qt::ForegroundRole), lead->font().bold()});
            const Ft8Highlight hl = highlightFor(d);
            if (hl.external) {
                applyHighlight(table, r, hl);
                continue;
            }
            // Cleared: the row as it was drawn, not as today's rules would draw it.
            const QVariantList drawn = lead->data(kDrawnRole).toList();
            for (int c = 0; c < table->columnCount(); ++c) {
                QTableWidgetItem* item = table->item(r, c);
                if (!item) continue;
                item->setData(Qt::ForegroundRole, drawn.value(0));
                QFont f = item->font();
                f.setBold(drawn.value(1).toBool());
                item->setFont(f);
            }
        }
    }
}

void Ft8Window::onUdpLocation(const QString& grid)
{
    m_model->setSessionGrid(grid);
    applyMyGrid();
    updatePskStation(m_lastBand);
    tick();
}

// replyToCQ (mainwindow.cpp:13279-13333): the decode the request names must be one of Band activity's rows. Then the
// window does what a double-click on that row does; whether it arms Tx is "Double-click on call sets Tx enable".
void Ft8Window::onUdpReply(const Ft8Udp::Request& r)
{
    Ft8Decode d;
    for (int row = m_activity->rowCount() - 1; row >= 0; --row) {
        if (!rowDecode(m_activity, row, &d) || !Ft8UdpServer::replyMatches(r, d)) continue;
        bringForward();
        m_qsoPanel->onUdpReply(seqDecode(d, true), Qt::KeyboardModifiers(quint32(r.replyModifiers) << 24));
        sendUdpStatus();
        return;
    }
    qCInfo(lcFt8) << "UDP Reply ignored, decode not found:" << r.replyMessage;
}

void Ft8Window::onUdpFreeText(const QString& text, bool send)
{
    m_qsoPanel->onUdpFreeText(text, send);
    QApplication::alert(this);
}

// remote_configure (mainwindow.cpp:15373-15455) as FT8 and FT4 have it.
void Ft8Window::onUdpConfigure(const Ft8Udp::Request& r)
{
    if (r.cfgMode == QLatin1String("FT8") || r.cfgMode == QLatin1String("FT4")) {
        switchMode(r.cfgMode);
    } else if (!r.cfgMode.isEmpty()) {
        qCInfo(lcFt8) << "UDP Configure: mode" << r.cfgMode << "is not available here, ignored";
    }
    if (r.cfgRxDf != Ft8Udp::kNotApplicable) onRxOffsetClicked(int(std::min<quint32>(r.cfgRxDf, 5000)));
    m_qsoPanel->onUdpConfigure(r.cfgDxCall, r.cfgDxGrid, r.cfgGenerateMessages);
    bringForward();
    sendUdpStatus();
}

// "Notify on accepted UDP request" and "Accepted UDP request restores window", for a Reply and a Configure
// (mainwindow.cpp:13303-13311, 15443-15453).
void Ft8Window::bringForward()
{
    const Ft8ToolConfig::Network& nw = m_model->config().network;
    if (nw.notify) {
        show();
        raise();
        activateWindow();
    }
    if (nw.restoreWindow && isMinimized()) {
        showNormal();
        raise();
    }
    QApplication::alert(this);
}

// WSJT-X's pskSetLocal: my call and grid, and the antenna in Station Information for the band.
void Ft8Window::updatePskStation(const QString& band)
{
    m_psk->setLocalStation(m_model->myCall(), m_model->myGrid(),
                           Ft8PskReporterSpotter::antennaForBand(m_model->config().frequencies.stations, band),
                           QStringLiteral("N/A (AetherSDR)"));
}

} // namespace AetherSDR

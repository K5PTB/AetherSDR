// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxWidgets.h"

#include "CanonIndicators.h"
#include "CanonScrollBarStyle.h"
#include "FramelessResizer.h"
#include "Ft8ConfigStyle.h"
#include "ModemChrome.h"
#include "models/Ft8FoxLog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTime>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QTimeZone>
#include <QVBoxLayout>

#include <cmath>

namespace AetherSDR {

namespace {

constexpr double kMilesPerKm = 0.621371;

void setUp(QTableWidget* t, const char* object, const QString& accessible, const QStringList& heads)
{
    t->setObjectName(QLatin1String(object));
    t->setAccessibleName(accessible);
    t->setColumnCount(int(heads.size()));
    t->setHorizontalHeaderLabels(heads);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setShowGrid(false);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    t->horizontalHeader()->setStretchLastSection(true);
    t->horizontalHeader()->setMinimumSectionSize(24);
}

// The rows as text; numbers to the right. The selected call stays selected.
void fill(QTableWidget* t, const QList<QStringList>& rows)
{
    const QTableWidgetItem* current = t->currentRow() >= 0 ? t->item(t->currentRow(), 0) : nullptr;
    const QString selected = current ? current->text() : QString();
    t->setRowCount(int(rows.size()));
    for (int r = 0; r < rows.size(); ++r) {
        for (int c = 0; c < rows.at(r).size(); ++c) {
            const QString& text = rows.at(r).at(c);
            bool number = false;
            text.toDouble(&number);
            auto* item = new QTableWidgetItem(text);
            item->setTextAlignment((number ? Qt::AlignRight : Qt::AlignLeft) | Qt::AlignVCenter);
            t->setItem(r, c, item);
        }
        if (!selected.isEmpty() && rows.at(r).first() == selected) t->selectRow(r);
    }
}

QString callAt(const QTableWidget* t, int row)
{
    const QTableWidgetItem* item = t->item(row, 0);
    return item ? item->text() : QString();
}

bool altHeld() { return QGuiApplication::keyboardModifiers().testFlag(Qt::AltModifier); }

} // namespace

Ft8FoxPage::Ft8FoxPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("ft8FoxPage"));
    const auto spin = [this](const char* object, const QString& prefix, int low, int high, const QString& tip) {
        auto* s = new QSpinBox(this);
        s->setObjectName(QLatin1String(object));
        s->setRange(low, high);
        s->setPrefix(prefix);
        s->setToolTip(tip);
        return s;
    };
    const auto check = [this](const char* object, const QString& text, const QString& tip) {
        auto* c = new QCheckBox(text, this);
        c->setObjectName(QLatin1String(object));
        c->setToolTip(tip);
        return c;
    };
    const auto combo = [this](const char* object, const QStringList& items, const QString& tip) {
        auto* c = new QComboBox(this);
        c->setObjectName(QLatin1String(object));
        c->addItems(items);
        c->setToolTip(tip);
        return c;
    };
    m_signals = spin("ft8FoxSignals", tr("Signals "), 1, 5, tr("How many Hounds one transmission may answer (WSJT-X's N Slots). They share your power."));
    m_list = spin("ft8FoxList", tr("List "), 5, 100, tr("How many callers the list shows (N List)."));
    m_sort = combo("ft8FoxSort", {tr("Random"), tr("Call"), tr("Grid"), tr("S/N (dB)"), tr("Distance"), tr("Age"), tr("Continent")},
                   tr("The order of the callers."));
    m_dupes = check("ft8FoxDupes", tr("Allow Dupes"), tr("On: a station already worked on this band is listed only while it is heard."));
    m_moreCqs = check("ft8FoxMoreCqs", tr("More CQs"), tr("Calls CQ now and then even while there are Hounds to answer."));
    QStringList cqs{QStringLiteral("CQ")};
    for (const char* to : {"AF", "AN", "AS", "EU", "NA", "OC", "SA", "0", "1", "2", "3", "4", "5", "6", "7", "8", "9"})
        cqs << QStringLiteral("CQ %1").arg(QLatin1String(to));
    m_cq = combo("ft8FoxCq", cqs, tr("The CQ. One to a continent or a call area lists only the callers from there."));
    m_sendText = check("ft8FoxSendText", tr("Send msg"), tr("Sends the text beside it in every transmission, as one of its signals."));
    m_text = new QLineEdit(this);
    m_text->setObjectName(QStringLiteral("ft8FoxText"));
    m_text->setMaxLength(13);
    m_text->setPlaceholderText(tr("Free text"));
    m_text->setToolTip(tr("13 characters at most."));
    auto* reset = new QPushButton(tr("Reset"), this);
    reset->setObjectName(QStringLiteral("ft8FoxReset"));
    reset->setAutoDefault(false);
    reset->setToolTip(tr("Forgets the callers, the queue and the QSOs in progress."));
    for (QWidget* w : std::initializer_list<QWidget*>{m_signals, m_list, m_sort, m_cq, m_text, reset}) w->setProperty("compact", true);
    m_queue = new QTableWidget(this);
    setUp(m_queue, "ft8FoxQueue", tr("Fox queue"), {tr("Queue"), tr("Report"), tr("Grid")});
    m_queue->setToolTip(tr("The Hounds to call next. Double-click removes one, with Alt it goes to the front."));
    m_progress = new QTableWidget(this);
    setUp(m_progress, "ft8FoxInProgress", tr("Fox QSOs in progress"), {tr("In progress"), tr("Calls")});
    m_progress->setToolTip(tr("The Hounds being worked, and how often each was called. Double-click gives one up."));

    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(3);
    QWidget* const controls[3][3] = {{m_signals, m_list, m_sort}, {m_dupes, m_moreCqs, m_cq}, {m_sendText, m_text, reset}};
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) grid->addWidget(controls[r][c], r, c);
    }
    grid->addWidget(m_queue, 3, 0, 1, 2);
    grid->addWidget(m_progress, 3, 2);
    grid->setRowStretch(3, 1);
    for (int c = 0; c < 3; ++c) grid->setColumnStretch(c, 1);

    const auto changed = [this] { if (!m_syncing) emit optionsChanged(); };
    for (QSpinBox* s : {m_signals, m_list}) connect(s, &QSpinBox::valueChanged, this, changed);
    for (QComboBox* c : {m_sort, m_cq}) connect(c, &QComboBox::currentIndexChanged, this, changed);
    for (QCheckBox* c : {m_dupes, m_moreCqs, m_sendText}) connect(c, &QCheckBox::toggled, this, changed);
    connect(m_text, &QLineEdit::editingFinished, this, changed);
    connect(reset, &QPushButton::clicked, this, &Ft8FoxPage::resetRequested);
    connect(m_queue, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { emit queueActivated(callAt(m_queue, row), altHeld()); });
    connect(m_progress, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { emit inProgressActivated(callAt(m_progress, row)); });
}

void Ft8FoxPage::setOptions(const Ft8ToolConfig::Fox& f)
{
    m_syncing = true;
    m_signals->setValue(f.maxSignals);
    m_list->setValue(f.maxCallers);
    m_sort->setCurrentIndex(f.sort);
    m_dupes->setChecked(f.workedOnlyNow);
    if (!m_text->hasFocus()) m_text->setText(f.text);
    m_syncing = false;
}

void Ft8FoxPage::collect(Ft8ToolConfig::Fox& f) const
{
    f.maxSignals = m_signals->value();
    f.maxCallers = m_list->value();
    f.sort = m_sort->currentIndex();
    f.workedOnlyNow = m_dupes->isChecked();
    f.text = m_text->text();
}

Ft8FoxSettings Ft8FoxPage::settings() const
{
    Ft8FoxSettings s;
    s.maxSignals = m_signals->value();
    s.maxCallers = m_list->value();
    s.sort = m_sort->currentIndex();
    s.workedOnlyNow = m_dupes->isChecked();
    s.moreCqs = m_moreCqs->isChecked();
    s.sendText = m_sendText->isChecked();
    s.text = m_text->text();
    s.cq = m_cq->currentText();
    return s;
}

void Ft8FoxPage::show(const Ft8FoxSequencer& fox)
{
    QList<QStringList> rows;
    for (const Ft8FoxQueued& q : fox.queue()) rows << QStringList{q.call, q.report, q.grid};
    fill(m_queue, rows);
    rows.clear();
    for (const QString& call : fox.inProgress()) {
        const int calls = fox.qso(call).calls;
        rows << QStringList{call, calls > Ft8FoxSequencer::kMaxCalls ? tr("%1, waiting").arg(Ft8FoxSequencer::kMaxCalls) : QString::number(calls)};
    }
    fill(m_progress, rows);
}

Ft8FoxCallers::Ft8FoxCallers(QWidget* parent)
    : QTableWidget(parent)
{
    setUp(this, "ft8FoxCallers", tr("FT8 stations calling"), {tr("Call"), tr("Grid"), tr("dB"), tr("Hz"), tr("Dist"), tr("Age"), tr("Cont")});
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) { emit activated(callAt(this, row), altHeld()); });
}

void Ft8FoxCallers::show(const QList<Ft8FoxCaller>& callers, bool miles)
{
    QList<QStringList> rows;
    for (const Ft8FoxCaller& c : callers) {
        rows << QStringList{c.call, c.grid, QString::number(c.snr), QString::number(c.hz),
                            c.distanceKm < 0 ? QString() : QString::number(std::lround(miles ? c.distanceKm * kMilesPerKm : c.distanceKm)),
                            QString::number(c.age), c.continent};
    }
    fill(this, rows);
}

void Ft8FoxCallers::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && rowCount() > 0) {   // 3835-3845
        emit activated(callAt(this, 0), false);
        return;
    }
    QTableWidget::keyPressEvent(event);
}

Ft8FoxLogWindow::Ft8FoxLogWindow(const Ft8FoxLog* log, QWidget* parent)
    : CanonWindow(QStringLiteral("Fox Log"), parent), m_log(log)
{
    setObjectName(QStringLiteral("Ft8FoxLogWindow"));
    theme::setContainer(this, QStringLiteral("canon/ft8"));
    setGeometryKey(QStringLiteral("Ft8FoxLogWindowGeometry"));
    setAttribute(Qt::WA_DeleteOnClose);
    FramelessResizer::install(this);
    setMinimumSize(520, 320);
    resize(620, 420);
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonSpinArrowRules() + canonIndicatorRules();
    });
    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Fox Log")));
    m_summary = new QLabel(this);
    m_summary->setObjectName(QStringLiteral("ft8FoxLogSummary"));
    m_summary->setWordWrap(true);
    layout->addWidget(m_summary);
    m_table = new QTableWidget(this);
    setUp(m_table, "ft8FoxLogTable", tr("Fox log"), {tr("Band"), tr("Date and time (UTC)"), tr("Call"), tr("Grid"), tr("Sent"), tr("Received")});
    m_table->setColumnWidth(1, 160);
    layout->addWidget(m_table, 1);
    auto* row = new QHBoxLayout;
    row->addStretch(1);
    auto* reset = new QPushButton(tr("Reset..."), this);
    reset->setObjectName(QStringLiteral("ft8FoxLogReset"));
    reset->setAutoDefault(false);
    row->addWidget(reset);
    layout->addLayout(row);
    connect(reset, &QPushButton::clicked, this, &Ft8FoxLogWindow::resetRequested);
}

void Ft8FoxLogWindow::refresh(const QDateTime& now, int callers, int inProgress)
{
    m_summary->setText(tr("Callers: %1. In progress: %2. QSOs: %3, %4 in the last hour. Per hour over the last 10: %5, over the last 100: %6.")
                           .arg(callers).arg(inProgress).arg(m_log->entries().size()).arg(m_log->lastHour(now))
                           .arg(m_log->rateOfLast(10, now)).arg(m_log->rateOfLast(100, now)));
    if (m_table->rowCount() == m_log->entries().size()) return;   // it only grows, or is emptied
    QList<QStringList> rows;
    for (const Ft8FoxLogEntry& e : m_log->entries()) {
        rows.prepend({e.band, QDateTime::fromSecsSinceEpoch(e.when, QTimeZone::UTC).toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
                      e.call, e.grid, e.sent, e.rcvd});
    }
    fill(m_table, rows);
}

} // namespace AetherSDR

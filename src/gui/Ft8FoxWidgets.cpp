// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxWidgets.h"

#include "core/TxKeyingMarker.h"

#include <QCheckBox>
#include <QComboBox>
#include <QGridLayout>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSpinBox>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

QTableWidget* makeList(const QStringList& heads, const char* object, QWidget* parent)
{
    auto* t = new QTableWidget(0, int(heads.size()), parent);
    t->setObjectName(QLatin1String(object));
    t->setHorizontalHeaderLabels(heads);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setSelectionMode(QAbstractItemView::SingleSelection);
    t->setShowGrid(false);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    t->horizontalHeader()->setStretchLastSection(true);
    t->horizontalHeader()->setMinimumSectionSize(24);
    return t;
}

void cell(QTableWidget* t, int row, int col, const QString& text, Qt::Alignment a = Qt::AlignLeft | Qt::AlignVCenter)
{
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(a);
    t->setItem(row, col, item);
}

const Qt::Alignment kRight = Qt::AlignRight | Qt::AlignVCenter;

} // namespace

// ---------------------------------------------------------------- the Fox tab

Ft8FoxPage::Ft8FoxPage(QWidget* parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("ft8FoxPage"));
    auto* grid = new QGridLayout(this);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(4);
    grid->setVerticalSpacing(3);

    m_slots = new QSpinBox(this);
    m_slots->setObjectName(QStringLiteral("ft8FoxSlots"));
    m_slots->setRange(1, Ft8ToolConfig::Fox::kMaxSlots);
    m_slots->setPrefix(tr("N Slots "));
    m_slots->setToolTip(tr("Maximum number of concurrent streams for Fox transmissions."));
    m_list = new QSpinBox(this);
    m_list->setObjectName(QStringLiteral("ft8FoxList"));
    m_list->setRange(Ft8ToolConfig::Fox::kMinList, Ft8ToolConfig::Fox::kMaxList);
    m_list->setPrefix(tr("N List "));
    m_list->setToolTip(tr("Maximum number of callsigns to be displayed in the list of stations calling."));
    m_sort = new QComboBox(this);
    m_sort->setObjectName(QStringLiteral("ft8FoxSort"));
    m_sort->addItems({tr("Random"), tr("Call"), tr("Grid"), tr("S/N (dB)"), tr("Distance"), tr("Age"), tr("Continent"),
                      tr("Score")});
    m_sort->setToolTip(tr("Select a desired sort order for callsigns in the list of stations calling. Score is a value "
                          "an outside program provides; there is none here, so it sorts by call."));
    m_dupes = new QCheckBox(tr("Allow Dupes"), this);
    m_dupes->setObjectName(QStringLiteral("ft8FoxDupes"));
    m_dupes->setToolTip(tr("With this on, a Hound already logged on this band is listed only while it is being heard now."));
    m_moreCqs = new QCheckBox(tr("More CQs"), this);
    m_moreCqs->setObjectName(QStringLiteral("ft8FoxMoreCqs"));
    m_moreCqs->setToolTip(tr("Include a CQ message along with other messages."));
    m_cq = new QComboBox(this);
    m_cq->setObjectName(QStringLiteral("ft8FoxCq"));
    m_cq->addItems({QStringLiteral("CQ"), QStringLiteral("CQ AF"), QStringLiteral("CQ AN"), QStringLiteral("CQ AS"),
                    QStringLiteral("CQ EU"), QStringLiteral("CQ NA"), QStringLiteral("CQ OC"), QStringLiteral("CQ SA"),
                    QStringLiteral("CQ 0"), QStringLiteral("CQ 1"), QStringLiteral("CQ 2"), QStringLiteral("CQ 3"),
                    QStringLiteral("CQ 4"), QStringLiteral("CQ 5"), QStringLiteral("CQ 6"), QStringLiteral("CQ 7"),
                    QStringLiteral("CQ 8"), QStringLiteral("CQ 9")});
    m_cq->setToolTip(tr("Select a specific CQ message. A directed CQ lists only the Hounds it is for."));
    m_sendMsg = new QCheckBox(tr("Send msg"), this);
    m_sendMsg->setObjectName(QStringLiteral("ft8FoxSendMsg"));
    m_sendMsg->setToolTip(tr("Transmit the free text message at the next opportunity."));
    m_freeText = new QLineEdit(this);
    m_freeText->setObjectName(QStringLiteral("ft8FoxFreeText"));
    m_freeText->setMaxLength(13);
    m_freeText->setPlaceholderText(tr("Free text (13)"));
    m_freeText->setToolTip(tr("The free text message, 13 characters."));
    m_reset = new QPushButton(tr("Reset"), this);
    m_reset->setObjectName(QStringLiteral("ft8FoxReset"));
    m_reset->setAutoDefault(false);
    m_reset->setToolTip(tr("Clear all queues."));
    m_reset->setProperty("compact", true);
    for (QWidget* w : std::initializer_list<QWidget*>{m_slots, m_list, m_sort, m_cq, m_freeText}) w->setProperty("compact", true);

    auto* qLabel = new QLabel(tr("Queue"), this);
    qLabel->setToolTip(tr("Hounds to be called. Double-click removes one; Alt+double-click puts it on top."));
    auto* pLabel = new QLabel(tr("In Progress"), this);
    pLabel->setToolTip(tr("Hounds being worked, with the number of times each was called. Double-click times one out."));
    m_queue = makeList({tr("Call"), tr("Rpt"), tr("Grid")}, "ft8FoxQueue", this);
    m_progress = makeList({tr("Call"), tr("Tx"), QString()}, "ft8FoxInProgress", this);
    m_queue->setAccessibleName(tr("Fox queue"));
    m_progress->setAccessibleName(tr("Fox in progress"));

    grid->addWidget(m_slots, 0, 0);
    grid->addWidget(m_list, 0, 1);
    grid->addWidget(m_sort, 0, 2);
    grid->addWidget(m_dupes, 1, 0);
    grid->addWidget(m_moreCqs, 1, 1);
    grid->addWidget(m_cq, 1, 2);
    grid->addWidget(m_sendMsg, 2, 0);
    grid->addWidget(m_freeText, 2, 1);
    grid->addWidget(m_reset, 2, 2);
    grid->addWidget(qLabel, 3, 0, 1, 2);
    grid->addWidget(pLabel, 3, 2);
    grid->addWidget(m_queue, 4, 0, 1, 2);
    grid->addWidget(m_progress, 4, 2);
    grid->setRowStretch(4, 1);
    grid->setColumnStretch(0, 1);
    grid->setColumnStretch(1, 1);
    grid->setColumnStretch(2, 1);

    const auto changed = [this] { if (m_syncing == 0) emit optionsChanged(); };
    connect(m_slots, &QSpinBox::valueChanged, this, changed);
    connect(m_list, &QSpinBox::valueChanged, this, changed);
    connect(m_sort, &QComboBox::currentIndexChanged, this, changed);
    connect(m_dupes, &QCheckBox::toggled, this, changed);
    connect(m_moreCqs, &QCheckBox::toggled, this, changed);
    connect(m_cq, &QComboBox::currentIndexChanged, this, changed);
    connect(m_sendMsg, &QCheckBox::toggled, this, changed);
    connect(m_freeText, &QLineEdit::editingFinished, this, changed);
    connect(m_reset, &QPushButton::clicked, this, &Ft8FoxPage::resetRequested);
    connect(m_queue, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* item = m_queue->item(row, 0)) {
            emit queueActivated(item->text(), QGuiApplication::keyboardModifiers().testFlag(Qt::AltModifier));
        }
    });
    connect(m_progress, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* item = m_progress->item(row, 0)) emit inProgressActivated(item->text());
    });
}

void Ft8FoxPage::setFox(const Ft8ToolConfig::Fox& f)
{
    ++m_syncing;
    m_slots->setValue(f.nSlots);
    m_list->setValue(f.nList);
    m_sort->setCurrentIndex(f.houndSort);
    m_dupes->setChecked(f.workDupes);
    if (!m_freeText->hasFocus()) m_freeText->setText(f.freeText);
    --m_syncing;
}

void Ft8FoxPage::collect(Ft8ToolConfig::Fox& f) const
{
    f.nSlots = m_slots->value();
    f.nList = m_list->value();
    f.houndSort = m_sort->currentIndex();
    f.workDupes = m_dupes->isChecked();
    f.freeText = m_freeText->text().trimmed().toUpper().left(13);
}

void Ft8FoxPage::setState(const Ft8FoxState& s, const QStringList& inProgressRows)
{
    Q_UNUSED(inProgressRows);
    m_queue->setRowCount(int(s.queue.size()));
    for (int i = 0; i < s.queue.size(); ++i) {
        cell(m_queue, i, 0, s.queue.at(i).call);
        cell(m_queue, i, 1, s.queue.at(i).rpt, kRight);
        cell(m_queue, i, 2, s.queue.at(i).grid);
    }
    m_progress->setRowCount(int(s.inProgress.size()));
    for (int i = 0; i < s.inProgress.size(); ++i) {
        const QString hc = s.inProgress.at(i);
        const int ncall = s.qso.contains(hc) ? s.qso.value(hc).ncall : 0;
        cell(m_progress, i, 0, hc);
        cell(m_progress, i, 1, QString::number(ncall), kRight);
        cell(m_progress, i, 2, ncall > Ft8FoxSequencer::kMaxStrikes ? tr("(rx)") : QString());     // 14698
    }
}

int Ft8FoxPage::nSlots() const { return m_slots->value(); }
bool Ft8FoxPage::moreCQs() const { return m_moreCqs->isChecked(); }
bool Ft8FoxPage::sendFreeText() const { return m_sendMsg->isChecked(); }
QString Ft8FoxPage::cq() const { return m_cq->currentText(); }
QString Ft8FoxPage::freeText() const { return m_freeText->text().trimmed().toUpper().left(13); }

// ---------------------------------------------------------------- the callers

Ft8FoxCallersTable::Ft8FoxCallersTable(QWidget* parent)
    : QTableWidget(0, 7, parent)
{
    setObjectName(QStringLiteral("ft8FoxCallers"));
    setHorizontalHeaderLabels({tr("Call"), tr("Grid"), tr("dB"), tr("Freq"), tr("Dist"), tr("Age"), tr("Cont")});
    setEditTriggers(QAbstractItemView::NoEditTriggers);
    setSelectionBehavior(QAbstractItemView::SelectRows);
    setSelectionMode(QAbstractItemView::SingleSelection);
    setShowGrid(false);
    verticalHeader()->setVisible(false);
    verticalHeader()->setDefaultSectionSize(20);
    horizontalHeader()->setStretchLastSection(true);
    horizontalHeader()->setMinimumSectionSize(24);
    setAccessibleName(tr("Fox stations calling"));
    connect(this, &QTableWidget::cellDoubleClicked, this, [this](int row, int) {
        if (QTableWidgetItem* item = this->item(row, 0))
            emit houndActivated(item->text(), QGuiApplication::keyboardModifiers().testFlag(Qt::AltModifier));
    });
}

void Ft8FoxCallersTable::setCallers(const QList<Ft8HoundCaller>& callers)
{
    const QString selected = currentRow() >= 0 && item(currentRow(), 0) ? item(currentRow(), 0)->text() : QString();
    setRowCount(int(callers.size()));
    for (int i = 0; i < callers.size(); ++i) {
        const Ft8HoundCaller& c = callers.at(i);
        cell(this, i, 0, c.call);
        cell(this, i, 1, c.grid.isEmpty() ? QStringLiteral("....") : c.grid);
        cell(this, i, 2, QString::number(c.snr), kRight);
        cell(this, i, 3, QString::number(c.freq), kRight);
        cell(this, i, 4, c.distKm >= 9999 ? QStringLiteral("-") : QString::number(c.distKm), kRight);
        cell(this, i, 5, QString::number(c.age), kRight);
        cell(this, i, 6, c.continent);
        if (c.call == selected) selectRow(i);
    }
}

// Return or Enter takes the top line, as WSJT-X's keyPressEvent does in Fox mode (3835-3845).
void Ft8FoxCallersTable::keyPressEvent(QKeyEvent* event)
{
    if ((event->key() == Qt::Key_Return || event->key() == Qt::Key_Enter) && rowCount() > 0 && item(0, 0)) {
        emit houndActivated(item(0, 0)->text(), false);
        return;
    }
    QTableWidget::keyPressEvent(event);
}

} // namespace AetherSDR

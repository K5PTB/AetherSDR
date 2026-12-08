#include "Ft8PocDialog.h"

#include "core/ThemeManager.h"
#include "models/Ft8Jt9PocModel.h"
#include "models/SliceModel.h"

#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QScrollBar>
#include <QStandardItemModel>
#include <QTableWidget>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

constexpr int kMaxRows = 3000;
enum Column { ColUtc, ColDb, ColDt, ColHz, ColMessage, ColCount };

QString hhmmss(int nutc)
{
    return QStringLiteral("%1:%2:%3")
        .arg(nutc / 10000, 2, 10, QChar('0'))
        .arg(nutc / 100 % 100, 2, 10, QChar('0'))
        .arg(nutc % 100, 2, 10, QChar('0'));
}

// Selection is deliberately left to the palette highlight (never the accent):
// see FavoritesPickerDialog.cpp and favorites_picker_selection_test.
constexpr const char* kStyle = R"(
QWidget { color: {{color.text.primary}}; background: {{color.background.0}}; }
QLabel#ft8Status { color: {{color.text.secondary}}; }
QLabel#ft8Output { color: {{color.text.label}}; font-size: 11px; }
QTableWidget {
    color: {{color.canon.inkSoft}};
    background: {{color.canon.nested}};
    border: 1px solid {{color.canon.line}};
    border-radius: 6px;
    gridline-color: {{color.canon.line}};
    font-family: "SF Mono", "Menlo", "Consolas", monospace;
    font-size: 13px;
}
QHeaderView::section {
    color: {{color.text.label}};
    background: {{color.canon.nested}};
    border: none;
    border-bottom: 1px solid {{color.canon.line}};
    padding: 4px 6px;
    font-size: 11px;
    font-weight: 700;
}
QTableCornerButton::section { background: {{color.canon.nested}}; border: none; }
QPushButton {
    background: {{color.canon.control}};
    border: 1px solid {{color.canon.lineHi}};
    border-radius: 4px;
    padding: 4px 14px;
}
QPushButton:hover { border-color: {{color.canon.cyan}}; }
QComboBox {
    background: {{color.canon.control}};
    border: 1px solid {{color.canon.lineHi}};
    border-radius: 4px;
    padding: 2px 8px;
}
)";

} // namespace

Ft8PocDialog::Ft8PocDialog(Ft8Jt9PocModel* model, QWidget* parent)
    : PersistentDialog(QStringLiteral("FT8/FT4"), QStringLiteral("Ft8PocDialogGeometry"), parent)
    , m_model(model)
{
    theme::setContainer(this, QStringLiteral("dialog/ft8Poc"));
    setMinimumSize(640, 420);
    ThemeManager::instance().applyStyleSheet(bodyWidget(), QString::fromLatin1(kStyle));

    auto* root = new QVBoxLayout(bodyWidget());
    root->setSpacing(6);

    auto* top = new QHBoxLayout;
    m_startBtn = new QPushButton(tr("Start"), bodyWidget());
    m_startBtn->setToolTip(tr("Decode the active slice with WSJT-X's jt9 (receive only)"));
    top->addWidget(m_startBtn);
    top->addSpacing(12);
    top->addWidget(new QLabel(tr("Mode"), bodyWidget()));
    m_mode = new QComboBox(bodyWidget());
    m_mode->addItems({QStringLiteral("FT8"), QStringLiteral("FT4")});
    if (auto* items = qobject_cast<QStandardItemModel*>(m_mode->model())) {
        items->item(1)->setEnabled(false);
        items->item(1)->setToolTip(tr("FT4 is not supported yet"));
    }
    top->addWidget(m_mode);
    top->addStretch();
    m_sliceLabel = new QLabel(bodyWidget());
    top->addWidget(m_sliceLabel);
    root->addLayout(top);

    m_status = new QLabel(tr("Stopped."), bodyWidget());
    m_status->setObjectName(QStringLiteral("ft8Status"));
    m_status->setWordWrap(true);
    root->addWidget(m_status);

    m_table = new QTableWidget(0, ColCount, bodyWidget());
    m_table->setHorizontalHeaderLabels({tr("UTC"), tr("dB"), tr("DT"), tr("Hz"), tr("Message")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setShowGrid(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->verticalHeader()->setDefaultSectionSize(20);
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::ResizeToContents);
    m_table->horizontalHeader()->setSectionResizeMode(ColMessage, QHeaderView::Stretch);
    root->addWidget(m_table, 1);

    auto* bottom = new QHBoxLayout;
    m_output = new QLabel(bodyWidget());
    m_output->setObjectName(QStringLiteral("ft8Output"));
    m_output->setTextInteractionFlags(Qt::TextSelectableByMouse);
    bottom->addWidget(m_output, 1);
    auto* clear = new QPushButton(tr("Clear"), bodyWidget());
    bottom->addWidget(clear);
    root->addLayout(bottom);

    connect(m_startBtn, &QPushButton::clicked, this, [this] {
        if (m_model->isRunning()) m_model->stop();
        else m_model->start();
    });
    connect(clear, &QPushButton::clicked, this, [this] {
        m_table->setRowCount(0);
        m_headers.clear();
    });
    connect(m_model, &Ft8Jt9PocModel::runningChanged, this, &Ft8PocDialog::onRunningChanged);
    connect(m_model, &Ft8Jt9PocModel::statusChanged, m_status, &QLabel::setText);
    connect(m_model, &Ft8Jt9PocModel::slotStarted, this, &Ft8PocDialog::onSlotStarted);
    connect(m_model, &Ft8Jt9PocModel::decoded, this, &Ft8PocDialog::onDecoded);
    connect(m_model, &Ft8Jt9PocModel::stageFinished, this, &Ft8PocDialog::onStageFinished);

    onRunningChanged(m_model->isRunning());
    refreshSlice();
}

void Ft8PocDialog::closeEvent(QCloseEvent* event)
{
    // Closing the window stops decoding: no jt9 runs unseen.
    m_model->stop();
    PersistentDialog::closeEvent(event);
}

void Ft8PocDialog::refreshSlice()
{
    SliceModel* s = m_model->slice();
    m_sliceLabel->setText(s ? tr("Slice %1 · %2 MHz · %3")
                                  .arg(s->letter())
                                  .arg(s->frequency(), 0, 'f', 3)
                                  .arg(s->mode())
                            : tr("No active slice"));
}

void Ft8PocDialog::onRunningChanged(bool running)
{
    m_startBtn->setText(running ? tr("Stop") : tr("Start"));
    m_mode->setEnabled(!running);
    m_output->setText(running ? tr("Logging to %1").arg(m_model->outputDir()) : QString());
}

void Ft8PocDialog::onSlotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding)
{
    Q_UNUSED(dialMhz);
    refreshSlice();
    if (!decoding) return;   // a skipped slot gets no header
    SlotHeader h;
    h.base = QStringLiteral("%1 · FT8 · %2").arg(hhmmss(slotUtc), band);
    h.row = addRow(m_table->rowCount(), {QStringLiteral("── %1 ──").arg(h.base)}, true, false);
    m_headers.insert(slotUtc, h);
}

void Ft8PocDialog::onDecoded(const Ft8PocDecode& d)
{
    const QString msg = d.ap.isEmpty() ? d.message : QStringLiteral("%1  %2").arg(d.message, d.ap);
    // Stage 50 finishes after the next slot has begun, so a decode goes
    // under its own slot's header, not at the bottom of the table.
    addRow(endOfSlot(d.slotUtc),
           {hhmmss(d.slotUtc),
            QStringLiteral("%1").arg(d.snr, 3, 10, QChar(' ')),
            QString::number(d.dt, 'f', 1),
            QString::number(d.hz),
            msg},
           false, d.message.startsWith(QStringLiteral("CQ ")));
}

void Ft8PocDialog::onStageFinished(int slotUtc, int stage, int decodes, double startS, double doneS)
{
    Q_UNUSED(startS);
    auto it = m_headers.find(slotUtc);
    if (it == m_headers.end() || it->row < 0 || it->row >= m_table->rowCount()) return;
    if (stage == 47 && decodes == 0) return;   // the subtraction-only stage
    const QString part = QStringLiteral("%1: %2 @ %3 s").arg(stage).arg(decodes).arg(doneS, 0, 'f', 1);
    it->stages = it->stages.isEmpty() ? part : it->stages + QStringLiteral(" · ") + part;
    if (QTableWidgetItem* item = m_table->item(it->row, 0))
        item->setText(QStringLiteral("── %1 ── %2").arg(it->base, it->stages));
}

int Ft8PocDialog::endOfSlot(int slotUtc) const
{
    // The row just past the slot's group: the next header below it, or the end.
    int end = m_table->rowCount();
    const auto it = m_headers.constFind(slotUtc);
    if (it == m_headers.constEnd()) return end;
    for (const SlotHeader& h : m_headers)
        if (h.row > it->row && h.row < end) end = h.row;
    return end;
}

int Ft8PocDialog::addRow(int row, const QStringList& cells, bool header, bool cq)
{
    QScrollBar* bar = m_table->verticalScrollBar();
    const bool atBottom = bar->value() >= bar->maximum() - 2;
    m_table->insertRow(row);
    for (SlotHeader& h : m_headers)
        if (h.row >= row) ++h.row;
    auto& tm = ThemeManager::instance();
    for (int c = 0; c < cells.size(); ++c) {
        auto* item = new QTableWidgetItem(cells[c]);
        if (header) {
            item->setForeground(tm.color(QStringLiteral("color.canon.cyan")));
        } else if (cq) {
            item->setForeground(tm.color(QStringLiteral("color.accent.success")));
        }
        if (c == ColDb || c == ColDt || c == ColHz) item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        m_table->setItem(row, c, item);
    }
    if (header) m_table->setSpan(row, 0, 1, ColCount);
    const int trimmed = trimRows();
    if (atBottom) m_table->scrollToBottom();
    return row - trimmed;
}

int Ft8PocDialog::trimRows()
{
    const int excess = m_table->rowCount() - kMaxRows;
    if (excess <= 0) return 0;
    for (int i = 0; i < excess; ++i) m_table->removeRow(0);
    for (auto it = m_headers.begin(); it != m_headers.end();) {
        it->row -= excess;
        if (it->row < 0) it = m_headers.erase(it);
        else ++it;
    }
    return excess;
}

} // namespace AetherSDR

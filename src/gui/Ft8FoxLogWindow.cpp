// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8FoxLogWindow.h"

#include "CanonIndicators.h"
#include "CanonScrollBarStyle.h"
#include "FramelessResizer.h"
#include "Ft8ConfigStyle.h"
#include "ModemChrome.h"
#include "models/Ft8FoxLog.h"

#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

void cell(QTableWidget* t, int row, int col, const QString& text)
{
    auto* item = new QTableWidgetItem(text);
    item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
    t->setItem(row, col, item);
}

QTableWidget* makeLogTable(const QStringList& heads, QWidget* parent)
{
    auto* t = new QTableWidget(0, int(heads.size()), parent);
    t->setObjectName(QStringLiteral("ft8FoxLogTable"));
    t->setHorizontalHeaderLabels(heads);
    t->setEditTriggers(QAbstractItemView::NoEditTriggers);
    t->setSelectionBehavior(QAbstractItemView::SelectRows);
    t->setShowGrid(false);
    t->verticalHeader()->setVisible(false);
    t->verticalHeader()->setDefaultSectionSize(20);
    t->horizontalHeader()->setStretchLastSection(true);
    return t;
}

} // namespace

// ---------------------------------------------------------------- the Fox log window

Ft8FoxLogWindow::Ft8FoxLogWindow(const Ft8FoxLog* log, QWidget* parent)
    : CanonWindow(QStringLiteral("Fox Log"), parent), m_log(log)
{
    setObjectName(QStringLiteral("Ft8FoxLogWindow"));
    theme::setContainer(this, QStringLiteral("canon/ft8Poc"));
    setGeometryKey(QStringLiteral("Ft8FoxLogWindowGeometry"));
    setAttribute(Qt::WA_DeleteOnClose);
    FramelessResizer::install(this);
    setMinimumSize(520, 320);
    resize(640, 420);
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonSpinArrowRules() + canonIndicatorRules();
    });
    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Fox Log")));
    auto* counts = new QHBoxLayout;
    m_callers = new QLabel(this);
    m_callers->setObjectName(QStringLiteral("ft8FoxLogCallers"));
    m_queued = new QLabel(this);
    m_queued->setObjectName(QStringLiteral("ft8FoxLogInProgress"));
    m_rate = new QLabel(this);
    m_rate->setObjectName(QStringLiteral("ft8FoxLogRate"));
    m_rate->setToolTip(tr("Last 10: average rate (QSOs/hour) for the last 10 QSOs. Last 100: for the last 100 QSOs. "
                          "Last 60m: QSOs in the last 60 minutes."));
    counts->addWidget(m_callers);
    counts->addWidget(m_queued);
    counts->addWidget(m_rate, 1);
    auto* exportBtn = new QPushButton(tr("Export ADIF..."), this);
    exportBtn->setObjectName(QStringLiteral("ft8FoxLogExport"));
    exportBtn->setAutoDefault(false);
    auto* resetBtn = new QPushButton(tr("Reset..."), this);
    resetBtn->setObjectName(QStringLiteral("ft8FoxLogReset"));
    resetBtn->setAutoDefault(false);
    counts->addWidget(exportBtn);
    counts->addWidget(resetBtn);
    layout->addLayout(counts);
    m_table = makeLogTable({tr("Band"), tr("Date & Time(UTC)"), tr("Call"), tr("Grid"), tr("Sent"), tr("Rcvd")}, this);
    layout->addWidget(m_table, 1);
    connect(exportBtn, &QPushButton::clicked, this, &Ft8FoxLogWindow::exportRequested);
    connect(resetBtn, &QPushButton::clicked, this, &Ft8FoxLogWindow::resetRequested);
    setCounts(0, 0);
    refresh(QDateTime::currentDateTimeUtc());
}

void Ft8FoxLogWindow::setCounts(int callers, int inProgress)
{
    m_callers->setText(tr("Callers: %1").arg(callers));
    m_queued->setText(tr("In progress: %1").arg(inProgress));
}

void Ft8FoxLogWindow::refresh(const QDateTime& now)
{
    const QList<Ft8FoxLogEntry>& e = m_log->entries();
    m_table->setRowCount(int(e.size()));
    for (int i = 0; i < e.size(); ++i) {                     // newest first
        const Ft8FoxLogEntry& q = e.at(e.size() - 1 - i);
        cell(m_table, i, 0, q.band);
        cell(m_table, i, 1, q.when.toUTC().toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")));
        cell(m_table, i, 2, q.call);
        cell(m_table, i, 3, q.grid);
        cell(m_table, i, 4, q.sent);
        cell(m_table, i, 5, q.rcvd);
    }
    m_rate->setText(tr("Rate: %1").arg(m_log->rate(now)));
}

int Ft8FoxLogWindow::rows() const { return m_table->rowCount(); }
QString Ft8FoxLogWindow::rateText() const { return m_rate->text(); }


} // namespace AetherSDR

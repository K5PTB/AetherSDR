// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8CabrilloWindow.h"

#include "CanonIndicators.h"
#include "CanonScrollBarStyle.h"
#include "FramelessResizer.h"
#include "Ft8ConfigStyle.h"
#include "ModemChrome.h"
#include "models/Ft8CabrilloLog.h"
#include "models/Ft8FrequencyList.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QTimeZone>
#include <QVBoxLayout>

#include <algorithm>

namespace AetherSDR {

namespace {

struct Field {
    const char* object;
    const char* label;
    QString Ft8ToolConfig::Contest::Cabrillo::* value;
    const char* sample;
};
using Header = Ft8ToolConfig::Contest::Cabrillo;
constexpr Field kFields[] = {
    {"ft8CbrLocation", "Location:", &Header::location, "SNJ"},
    {"ft8CbrContest", "Contest:", &Header::contest, "ARRL-RTTY"},
    {"ft8CbrCallsign", "Callsign:", &Header::callsign, ""},
    {"ft8CbrCatOperator", "Category-Operator:", &Header::categoryOperator, "SINGLE-OP"},
    {"ft8CbrCatTransmitter", "Category-Transmitter:", &Header::categoryTransmitter, "ONE"},
    {"ft8CbrCatPower", "Category-Power:", &Header::categoryPower, "LOW"},
    {"ft8CbrCatAssisted", "Category-Assisted:", &Header::categoryAssisted, "NON-ASSISTED"},
    {"ft8CbrCatBand", "Category-Band:", &Header::categoryBand, "ALL"},
    {"ft8CbrClaimed", "Claimed-Score:", &Header::claimedScore, ""},
    {"ft8CbrOperators", "Operators:", &Header::operators, ""},
    {"ft8CbrClub", "Club:", &Header::club, ""},
    {"ft8CbrName", "Name:", &Header::name, ""},
    {"ft8CbrAddress1", "Address:", &Header::address1, ""},
    {"ft8CbrAddress2", "Address:", &Header::address2, ""},
};

} // namespace

Ft8CabrilloWindow::Ft8CabrilloWindow(const Ft8CabrilloLog* log, QWidget* parent)
    : CanonWindow(QStringLiteral("Contest Log"), parent), m_log(log)
{
    setObjectName(QStringLiteral("Ft8CabrilloWindow"));
    theme::setContainer(this, QStringLiteral("canon/ft8"));
    setGeometryKey(QStringLiteral("Ft8CabrilloWindowGeometry"));
    setAttribute(Qt::WA_DeleteOnClose);
    FramelessResizer::install(this);
    setMinimumSize(520, 320);
    resize(680, 420);
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonSpinArrowRules() + canonIndicatorRules();
    });
    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Contest Log")));
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("ft8CabrilloCount"));
    layout->addWidget(m_count);
    m_table = new QTableWidget(0, 6, this);
    m_table->setObjectName(QStringLiteral("ft8CabrilloTable"));
    m_table->setHorizontalHeaderLabels({tr("Band"), tr("Freq (MHz)"), tr("Date and time (UTC)"), tr("Call"), tr("Sent"),
                                        tr("Received")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setShowGrid(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(m_table, 1);
    refresh();
}

void Ft8CabrilloWindow::refresh()
{
    QList<Ft8CabrilloQso> qsos = m_log->qsos();
    std::stable_sort(qsos.begin(), qsos.end(), [](const auto& a, const auto& b) { return a.when > b.when; });
    m_table->setRowCount(int(qsos.size()));
    for (int r = 0; r < qsos.size(); ++r) {
        const Ft8CabrilloQso& q = qsos.at(r);
        const QString band = Ft8FrequencyList::bandName(qint64(q.freqHz));
        const QStringList cells = {band, QString::number(double(q.freqHz) / 1.0e6, 'f', 3),
                                   QDateTime::fromSecsSinceEpoch(q.when, QTimeZone::UTC)
                                       .toString(QStringLiteral("yyyy-MM-dd hh:mm:ss")),
                                   q.call, q.sent, q.rcvd};
        for (int c = 0; c < cells.size(); ++c) m_table->setItem(r, c, new QTableWidgetItem(cells.at(c)));
    }
    m_count->setText(qsos.size() == 1 ? tr("1 QSO") : tr("%1 QSOs").arg(qsos.size()));
}

Ft8CabrilloExportDialog::Ft8CabrilloExportDialog(const Ft8ToolConfig::Contest::Cabrillo& h, QWidget* parent)
    : CanonWindow(QStringLiteral("Export Cabrillo"), parent)
{
    setObjectName(QStringLiteral("Ft8CabrilloExportDialog"));
    theme::setContainer(this, QStringLiteral("canon/ft8"));
    setGeometryKey(QStringLiteral("Ft8CabrilloExportDialogGeometry"));
    FramelessResizer::install(this);
    setMinimumSize(480, 480);
    resize(520, 540);
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonSpinArrowRules() + canonIndicatorRules();
    });
    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Export Cabrillo")));
    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(7);
    int row = 0;
    for (const Field& f : kFields) {
        auto* e = new QLineEdit(h.*f.value);
        e->setObjectName(QLatin1String(f.object));
        e->setPlaceholderText(QLatin1String(f.sample));   // as WSJT-X's form is drawn (ExportCabrillo.ui); not stored
        auto* label = new QLabel(QLatin1String(f.label));   // the file's own words: not translated
        label->setBuddy(e);
        grid->addWidget(label, row, 0);
        grid->addWidget(e, row, 1);
        m_fields.insert(QLatin1String(f.object), e);
        ++row;
    }
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
    layout->addStretch(1);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"));
    cancel->setObjectName(QStringLiteral("ft8CbrCancel"));
    cancel->setAutoDefault(false);
    auto* ok = new QPushButton(tr("OK"));
    ok->setObjectName(QStringLiteral("ft8CbrOk"));
    ok->setDefault(true);
    ok->setToolTip(tr("Choose the file to save the Cabrillo log in"));
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, &QDialog::accept);
}

Ft8ToolConfig::Contest::Cabrillo Ft8CabrilloExportDialog::header() const
{
    Ft8ToolConfig::Contest::Cabrillo h;
    for (const Field& f : kFields) h.*f.value = m_fields.value(QLatin1String(f.object))->text();
    return h;
}

} // namespace AetherSDR

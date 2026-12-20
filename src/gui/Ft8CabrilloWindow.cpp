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

Ft8CabrilloLogWindow::Ft8CabrilloLogWindow(const Ft8CabrilloLog* log, QWidget* parent)
    : CanonWindow(QStringLiteral("Cabrillo Log"), parent), m_log(log)
{
    setObjectName(QStringLiteral("Ft8CabrilloLogWindow"));
    theme::setContainer(this, QStringLiteral("canon/ft8Poc"));
    setGeometryKey(QStringLiteral("Ft8CabrilloLogWindowGeometry"));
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
    layout->addWidget(makeCanonHeader(tr("Contest Log")));
    m_count = new QLabel(this);
    m_count->setObjectName(QStringLiteral("ft8CabrilloCount"));
    layout->addWidget(m_count);
    m_table = new QTableWidget(0, 6, this);
    m_table->setObjectName(QStringLiteral("ft8CabrilloTable"));
    m_table->setHorizontalHeaderLabels({tr("Band"), tr("Freq(MHz)"), tr("Date & Time(UTC)"), tr("Call"), tr("Sent"),
                                        tr("Rcvd")});
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setShowGrid(false);
    m_table->verticalHeader()->setVisible(false);
    m_table->horizontalHeader()->setStretchLastSection(true);
    layout->addWidget(m_table, 1);
    refresh();
}

int Ft8CabrilloLogWindow::rows() const { return m_table->rowCount(); }

// The model of WSJT-X sorts by time, latest first (CabrilloLog.cpp:89-92).
void Ft8CabrilloLogWindow::refresh()
{
    QList<Ft8CabrilloQso> qsos = m_log ? m_log->qsos() : QList<Ft8CabrilloQso>();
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
    m_count->setText(tr("%1  QSOs").arg(qsos.size()));
}

Ft8CabrilloExportDialog::Ft8CabrilloExportDialog(const Ft8PocConfig::Contest::Cabrillo& h, QWidget* parent)
    : CanonWindow(QStringLiteral("Export Cabrillo"), parent)
{
    setObjectName(QStringLiteral("Ft8CabrilloExportDialog"));
    theme::setContainer(this, QStringLiteral("canon/ft8Poc"));
    setGeometryKey(QStringLiteral("Ft8CabrilloExportDialogGeometry"));
    setAttribute(Qt::WA_DeleteOnClose);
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
    auto field = [&](const char* object, const QString& label, const QString& value, const QString& hint) {
        auto* e = new QLineEdit(value);
        e->setObjectName(QLatin1String(object));
        e->setPlaceholderText(hint);
        grid->addWidget(new QLabel(label), row, 0);
        grid->addWidget(e, row, 1);
        ++row;
        return e;
    };
    // The placeholders are what WSJT-X's form is drawn with (ExportCabrillo.ui); they are not stored.
    m_location = field("ft8CbrLocation", tr("Location:"), h.location, QStringLiteral("SNJ"));
    m_contest = field("ft8CbrContest", tr("Contest:"), h.contest, QStringLiteral("ARRL-RTTY"));
    m_callsign = field("ft8CbrCallsign", tr("Callsign:"), h.callsign, QString());
    m_catOperator = field("ft8CbrCatOperator", tr("Category-Operator:"), h.categoryOperator, QStringLiteral("SINGLE-OP"));
    m_catTransmitter = field("ft8CbrCatTransmitter", tr("Category-Transmitter:"), h.categoryTransmitter, QStringLiteral("ONE"));
    m_catPower = field("ft8CbrCatPower", tr("Category-Power:"), h.categoryPower, QStringLiteral("LOW"));
    m_catAssisted = field("ft8CbrCatAssisted", tr("Category-Assisted:"), h.categoryAssisted, QStringLiteral("NON-ASSISTED"));
    m_catBand = field("ft8CbrCatBand", tr("Category-Band:"), h.categoryBand, QStringLiteral("ALL"));
    m_claimed = field("ft8CbrClaimed", tr("Claimed-Score:"), h.claimedScore, QString());
    m_operators = field("ft8CbrOperators", tr("Operators:"), h.operators, QString());
    m_club = field("ft8CbrClub", tr("Club:"), h.club, QString());
    m_name = field("ft8CbrName", tr("Name:"), h.name, QString());
    m_addr1 = field("ft8CbrAddress1", tr("Address:"), h.address1, QString());
    m_addr2 = field("ft8CbrAddress2", tr("Address:"), h.address2, QString());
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
    connect(ok, &QPushButton::clicked, this, [this] {
        emit exportRequested(header());
        QDialog::accept();
    });
}

Ft8PocConfig::Contest::Cabrillo Ft8CabrilloExportDialog::header() const
{
    Ft8PocConfig::Contest::Cabrillo h;
    h.location = m_location->text();
    h.contest = m_contest->text();
    h.callsign = m_callsign->text();
    h.categoryOperator = m_catOperator->text();
    h.categoryTransmitter = m_catTransmitter->text();
    h.categoryPower = m_catPower->text();
    h.categoryAssisted = m_catAssisted->text();
    h.categoryBand = m_catBand->text();
    h.claimedScore = m_claimed->text();
    h.operators = m_operators->text();
    h.club = m_club->text();
    h.name = m_name->text();
    h.address1 = m_addr1->text();
    h.address2 = m_addr2->text();
    return h;
}

} // namespace AetherSDR

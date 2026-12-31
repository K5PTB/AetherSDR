// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8ImportDialog.h"

#include "CanonIndicators.h"
#include "CanonScrollBarStyle.h"
#include "FramelessResizer.h"
#include "Ft8ConfigStyle.h"
#include "ModemChrome.h"

#include <QComboBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

constexpr int kIndexRole = Qt::UserRole;   // of a setting's row: its place in Scan::items

QTreeWidget* makeTree(const char* name, const QStringList& headers)
{
    auto* t = new QTreeWidget;
    t->setObjectName(QLatin1String(name));
    t->setHeaderLabels(headers);
    t->header()->setStretchLastSection(true);
    return t;
}

} // namespace

Ft8ImportDialog::Ft8ImportDialog(const Ft8ToolConfig& ours, bool keepsSecrets, const QString& path, QWidget* parent)
    : CanonWindow(QStringLiteral("Import from WSJT-X"), parent), m_ours(ours), m_keepsSecrets(keepsSecrets)
{
    setObjectName(QStringLiteral("Ft8ImportDialog"));
    theme::setContainer(this, QStringLiteral("canon/ft8"));
    setGeometryKey(QStringLiteral("Ft8ImportDialogGeometry"));
    FramelessResizer::install(this);
    setMinimumSize(640, 480);
    resize(860, 640);
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonIndicatorRules()
               + canonItemCheckRules(QStringLiteral("QTreeWidget")) + QStringLiteral(R"(
QTreeWidget#ft8ImportList, QTreeWidget#ft8ImportLeft {
    color: {{color.canon.inkSoft}};
    background: {{color.canon.nested}};
    border: 1px solid {{color.canon.line}};
    border-radius: 6px;
    outline: none;
}
QTreeWidget#ft8ImportList::item:selected, QTreeWidget#ft8ImportLeft::item:selected {
    color: {{color.canon.ink}};
    background: {{color.canon.control}};
}
)");
    });

    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Import from WSJT-X")));
    auto* hint = new QLabel(tr("These settings are not at WSJT-X's own default. The checked ones go into the settings window when "
                               "you press OK, and are kept when you press OK there. WSJT-X's file is only read."));
    hint->setObjectName(QStringLiteral("ft8CfgHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);

    m_path = new QLineEdit(QDir::toNativeSeparators(path));
    m_path->setObjectName(QStringLiteral("ft8ImportPath"));
    m_path->setReadOnly(true);
    auto* choose = new QPushButton(tr("Choose file..."));
    choose->setObjectName(QStringLiteral("ft8ImportChoose"));
    choose->setAutoDefault(false);
    m_configuration = new QComboBox;
    m_configuration->setObjectName(QStringLiteral("ft8ImportConfiguration"));
    m_configuration->setMinimumWidth(160);
    m_configuration->setToolTip(tr("WSJT-X's Configurations menu, the current one first"));
    auto* source = new QHBoxLayout;
    source->addWidget(new QLabel(tr("File:")));
    source->addWidget(m_path, 1);
    source->addWidget(choose);
    source->addSpacing(12);
    source->addWidget(new QLabel(tr("Configuration:")));
    source->addWidget(m_configuration);
    layout->addLayout(source);

    m_status = new QLabel;
    m_status->setObjectName(QStringLiteral("ft8CfgError"));
    m_status->setWordWrap(true);
    layout->addWidget(m_status);

    m_list = makeTree("ft8ImportList", {tr("Setting"), tr("In WSJT-X"), tr("Here now")});
    m_list->setColumnWidth(0, 430);
    m_list->setColumnWidth(1, 200);
    layout->addWidget(m_list, 3);

    auto* showLeft = new QPushButton(tr("Show what is not imported"));
    showLeft->setObjectName(QStringLiteral("ft8ImportShowLeft"));
    showLeft->setAutoDefault(false);
    showLeft->setCheckable(true);
    layout->addWidget(showLeft, 0, Qt::AlignLeft);
    m_left = makeTree("ft8ImportLeft", {tr("WSJT-X's name for it"), tr("Why not")});
    m_left->setRootIsDecorated(false);
    m_left->setColumnWidth(0, 330);
    m_left->hide();
    layout->addWidget(m_left, 2);

    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"));
    cancel->setObjectName(QStringLiteral("ft8ImportCancel"));
    cancel->setAutoDefault(false);
    m_ok = new QPushButton(tr("OK"));
    m_ok->setObjectName(QStringLiteral("ft8ImportOk"));
    m_ok->setDefault(true);
    buttons->addWidget(cancel);
    buttons->addWidget(m_ok);
    layout->addLayout(buttons);

    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_ok, &QPushButton::clicked, this, &QDialog::accept);
    connect(showLeft, &QPushButton::toggled, m_left, &QWidget::setVisible);
    connect(m_configuration, &QComboBox::activated, this, [this] { read(m_configuration->currentText()); });
    connect(choose, &QPushButton::clicked, this, [this] {
        const QString file = QFileDialog::getOpenFileName(this, tr("Choose a WSJT-X settings file"), QFileInfo(m_path->text()).path(),
                                                          tr("WSJT-X settings (*.ini);;All files (*)"));
        if (file.isEmpty()) return;
        m_path->setText(QDir::toNativeSeparators(file));
        read(QString());
    });
    read(QString());
}

void Ft8ImportDialog::read(const QString& configuration)
{
    m_scan = Ft8WsjtxImport::scan(QDir::fromNativeSeparators(m_path->text()), configuration, m_ours, m_keepsSecrets);
    m_configuration->clear();
    m_configuration->addItems(m_scan.configurations);
    m_configuration->setCurrentText(m_scan.configuration);
    m_configuration->setEnabled(m_scan.configurations.size() > 1);
    m_status->setText(!m_scan.error.isEmpty() ? m_scan.error
                      : m_scan.items.isEmpty() ? tr("Everything this tool has too is at WSJT-X's own default.") : QString());
    m_status->setVisible(!m_status->text().isEmpty());
    m_ok->setEnabled(!m_scan.items.isEmpty());

    m_list->clear();
    QTreeWidgetItem* page = nullptr;
    for (int n = 0; n < m_scan.items.size(); ++n) {
        const Ft8WsjtxImport::Item& item = m_scan.items[n];
        if (!page || page->text(0) != item.page) {
            page = new QTreeWidgetItem(m_list, {item.page});
            page->setFlags(Qt::ItemIsEnabled);
            QFont bold = page->font(0);
            bold.setBold(true);
            page->setFont(0, bold);
        }
        auto* row = new QTreeWidgetItem(page, {item.name, item.theirs, item.ours});
        row->setData(0, kIndexRole, n);
        row->setToolTip(0, item.key);
        for (int column : {1, 2}) row->setToolTip(column, row->text(column));
        if (item.apply) {
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable | Qt::ItemIsUserCheckable);
            row->setCheckState(0, item.checked ? Qt::Checked : Qt::Unchecked);
        } else {
            row->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
        }
        for (const QString& detail : item.details) {
            auto* line = new QTreeWidgetItem(row, {detail});
            line->setFlags(Qt::ItemIsEnabled);
            line->setFirstColumnSpanned(true);
        }
        page->setExpanded(true);
    }
    m_left->clear();
    for (const Ft8WsjtxImport::Left& l : std::as_const(m_scan.left)) new QTreeWidgetItem(m_left, {l.key, l.reason});
}

QList<Ft8WsjtxImport::Item> Ft8ImportDialog::chosen() const
{
    QList<Ft8WsjtxImport::Item> list;
    for (QTreeWidgetItemIterator it(m_list, QTreeWidgetItemIterator::Checked); *it; ++it)
        list.append(m_scan.items.at((*it)->data(0, kIndexRole).toInt()));
    return list;
}

} // namespace AetherSDR

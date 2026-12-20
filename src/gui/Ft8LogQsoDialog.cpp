// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8LogQsoDialog.h"

#include "CanonIndicators.h"
#include "CanonScrollBarStyle.h"
#include "FramelessResizer.h"
#include "Ft8ConfigStyle.h"
#include "ModemChrome.h"
#include "core/ThemeManager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateTimeEdit>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <QTimeZone>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

// logqso.cpp:26-48 (the names are WSJT-X's).
const QList<QPair<QString, QString>>& modes()
{
    static const QList<QPair<QString, QString>> m = {
        {QString(), QString()},
        {QStringLiteral("AS"), QObject::tr("Aircraft scatter")},
        {QStringLiteral("AUE"), QObject::tr("Aurora-E")},
        {QStringLiteral("AUR"), QObject::tr("Aurora")},
        {QStringLiteral("BS"), QObject::tr("Back scatter")},
        {QStringLiteral("ECH"), QObject::tr("Echolink")},
        {QStringLiteral("EME"), QObject::tr("Earth-moon-earth")},
        {QStringLiteral("ES"), QObject::tr("Sporadic E")},
        {QStringLiteral("F2"), QObject::tr("F2 Reflection")},
        {QStringLiteral("FAI"), QObject::tr("Field aligned irregularities")},
        {QStringLiteral("INTERNET"), QObject::tr("Internet-assisted")},
        {QStringLiteral("ION"), QObject::tr("Ionoscatter")},
        {QStringLiteral("IRL"), QObject::tr("IRLP")},
        {QStringLiteral("MS"), QObject::tr("Meteor scatter")},
        {QStringLiteral("RPT"), QObject::tr("Non-satellite repeater or transponder")},
        {QStringLiteral("RS"), QObject::tr("Rain scatter")},
        {QStringLiteral("SAT"), QObject::tr("Satellite")},
        {QStringLiteral("TEP"), QObject::tr("Trans-equatorial")},
        {QStringLiteral("TR"), QObject::tr("Tropospheric ducting")},
    };
    return m;
}

// logqso.cpp:51-71.
const QStringList& satModes()
{
    static const QStringList m = {QString(), "A", "B", "BS", "JA", "JD", "K", "KA", "KT", "L", "LS", "LU",
                                  "LX", "S", "SX", "T", "US", "UV", "VS", "VU"};
    return m;
}

QLineEdit* edit(const char* object, const QString& text)
{
    auto* e = new QLineEdit(text);
    e->setObjectName(QLatin1String(object));
    return e;
}

QCheckBox* retain(const char* object, bool on)
{
    auto* c = new QCheckBox(QObject::tr("Retain"));
    c->setObjectName(QLatin1String(object));
    c->setChecked(on);
    c->setToolTip(QObject::tr("Keep this value for the next QSO"));
    return c;
}

QDateTimeEdit* timeEdit(const char* object, const QDateTime& t)
{
    auto* e = new QDateTimeEdit;
    e->setObjectName(QLatin1String(object));
    e->setTimeZone(QTimeZone::UTC);
    e->setDisplayFormat(QStringLiteral("yyyy-MM-dd hh:mm:ss"));
    e->setDateTime(t.toUTC());
    return e;
}

} // namespace

const QList<QPair<QString, QString>>& Ft8LogQsoDialog::propModes() { return modes(); }

Ft8LogQsoDialog::Ft8LogQsoDialog(const Ft8LogQso& q, const Ft8PocConfig::Logging::Remember& r,
                                 const QString& logPath, QWidget* parent, const QString& notice)
    : CanonWindow(QStringLiteral("Log QSO"), parent), m_initial(q)
{
    setObjectName(QStringLiteral("Ft8LogQsoDialog"));
    theme::setContainer(this, QStringLiteral("canon/ft8Poc"));
    setGeometryKey(QStringLiteral("Ft8LogQsoDialogGeometry"));
    setAttribute(Qt::WA_DeleteOnClose);
    FramelessResizer::install(this);
    setMinimumSize(560, 520);
    resize(620, 640);   // every row at its natural height (ft8_log_qso_dialog_test)
    applyCanonSheet(bodyWidget(), [] {
        return ModemChrome::styleSheet(ModemChrome::Scale::Dialog, ModemChrome::Look::Canon)
               + ft8ConfigRules() + canonScrollBarRules() + canonSpinArrowRules() + canonIndicatorRules()
               // Compact fields (Paul, 2026-12-12: at the Dialog scale's padding 17 rows needed a window too tall to
               // show their text): the FT8 window's compact rows' padding.
               + QStringLiteral("QLineEdit, QComboBox, QDateTimeEdit { padding: 1px 6px; min-height: 0px; }");
    });

    auto* layout = new QVBoxLayout(bodyWidget());
    layout->setContentsMargins(22, 18, 22, 20);
    layout->setSpacing(10);
    layout->addWidget(makeCanonHeader(tr("Log QSO")));
    if (!notice.isEmpty()) {
        // A warning that stays on screen (a QSO made with simulated decodes, which is not logged for real).
        auto* warn = new QLabel(notice, this);
        warn->setObjectName(QStringLiteral("ft8LogNotice"));
        warn->setWordWrap(true);
        warn->setStyleSheet(QStringLiteral("color: %1; font-weight: bold;")
                                .arg(ThemeManager::instance().color(QStringLiteral("color.accent.warning")).name()));
        layout->addWidget(warn);
    }

    auto* grid = new QGridLayout;
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(4);
    int row = 0;
    auto addRow = [&](const QString& label, QWidget* field, QWidget* retainBox = nullptr) {
        grid->addWidget(new QLabel(label), row, 0);
        grid->addWidget(field, row, 1);
        if (retainBox) grid->addWidget(retainBox, row, 2);
        ++row;
    };

    m_call = edit("ft8LogCall", q.call);
    addRow(tr("Call"), m_call);
    m_grid = edit("ft8LogGrid", q.grid);
    // MaidenheadLocatorValidator: 4, 6 or 8 characters (an empty field is acceptable).
    m_grid->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^([A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2}([0-9]{2})?)?)?$")), m_grid));
    addRow(tr("Grid"), m_grid);
    m_mode = edit("ft8LogMode", q.mode);
    addRow(tr("Mode"), m_mode);
    m_sent = edit("ft8LogSent", q.rptSent);
    addRow(tr("Sent"), m_sent);
    m_rcvd = edit("ft8LogRcvd", q.rptRcvd);
    addRow(tr("Rcvd"), m_rcvd);
    m_start = timeEdit("ft8LogStart", q.on);
    addRow(tr("Start date and time (UTC)"), m_start);
    m_end = timeEdit("ft8LogEnd", q.off);
    addRow(tr("End date and time (UTC)"), m_end);
    m_band = edit("ft8LogBand", q.band);
    addRow(tr("Band"), m_band);
    m_freqRx = edit("ft8LogFreqRx", q.freqRx);
    m_saveFreqRx = retain("ft8LogSaveFreqRx", r.saveFreqRx);
    m_freqRx->setToolTip(tr("The Rx frequency, in MHz, when it differs from the Tx frequency (ADIF FREQ_RX)"));
    addRow(tr("Rx frequency (MHz)"), m_freqRx, m_saveFreqRx);
    m_name = edit("ft8LogName", q.name);
    addRow(tr("Name"), m_name);
    m_txPower = edit("ft8LogTxPower", q.txPower);
    m_saveTxPower = retain("ft8LogSaveTxPower", r.saveTxPower);
    addRow(tr("Tx power"), m_txPower, m_saveTxPower);
    m_comments = edit("ft8LogComments", q.comments);
    m_saveComments = retain("ft8LogSaveComments", r.saveComments);
    addRow(tr("Comments"), m_comments, m_saveComments);
    m_operator = edit("ft8LogOperator", q.operatorCall);
    addRow(tr("Operator"), m_operator);
    m_exchSent = edit("ft8LogExchSent", q.xSent);
    addRow(tr("Exch sent"), m_exchSent);
    m_exchRcvd = edit("ft8LogExchRcvd", q.xRcvd);
    addRow(tr("Exch rcvd"), m_exchRcvd);

    m_propMode = new QComboBox;
    m_propMode->setObjectName(QStringLiteral("ft8LogPropMode"));
    for (const auto& pm : modes()) m_propMode->addItem(pm.second, pm.first);
    m_propMode->setCurrentIndex(std::max(0, m_propMode->findData(q.propMode)));
    m_savePropMode = retain("ft8LogSavePropMode", r.savePropMode);
    addRow(tr("Propagation mode"), m_propMode, m_savePropMode);
    m_satellite = edit("ft8LogSatellite", q.satellite);
    m_saveSatellite = retain("ft8LogSaveSatellite", r.saveSatellite);
    addRow(tr("Satellite"), m_satellite, m_saveSatellite);
    m_satMode = new QComboBox;
    m_satMode->setObjectName(QStringLiteral("ft8LogSatMode"));
    for (const QString& sm : satModes()) m_satMode->addItem(sm, sm);
    m_satMode->setCurrentIndex(std::max(0, m_satMode->findData(q.satMode)));
    m_saveSatMode = retain("ft8LogSaveSatMode", r.saveSatMode);
    addRow(tr("Satellite mode"), m_satMode, m_saveSatMode);
    grid->setColumnStretch(1, 1);
    layout->addLayout(grid);
    connect(m_propMode, &QComboBox::currentIndexChanged, this, [this] { syncSatellite(); });
    syncSatellite();

    layout->addStretch(1);
    m_error = new QLabel;
    m_error->setObjectName(QStringLiteral("ft8LogError"));
    m_error->setWordWrap(true);
    layout->addWidget(m_error);
    auto* buttons = new QHBoxLayout;
    buttons->addStretch(1);
    auto* cancel = new QPushButton(tr("Cancel"));
    cancel->setObjectName(QStringLiteral("ft8LogCancel"));
    cancel->setAutoDefault(false);
    auto* ok = new QPushButton(tr("OK"));
    ok->setObjectName(QStringLiteral("ft8LogOk"));
    ok->setDefault(true);
    ok->setToolTip(tr("Appends the QSO to %1").arg(logPath));
    buttons->addWidget(cancel);
    buttons->addWidget(ok);
    layout->addLayout(buttons);
    connect(cancel, &QPushButton::clicked, this, &QDialog::reject);
    connect(ok, &QPushButton::clicked, this, &Ft8LogQsoDialog::accept);
}

// propModeChanged (logqso.cpp:511-526): the satellite fields are for the SAT propagation mode only.
void Ft8LogQsoDialog::syncSatellite()
{
    const bool sat = m_propMode->currentData().toString() == QLatin1String("SAT");
    if (!sat) {
        m_satellite->clear();
        m_satMode->setCurrentIndex(0);
    }
    for (QWidget* w : std::initializer_list<QWidget*>{m_satellite, m_saveSatellite, m_satMode, m_saveSatMode})
        w->setEnabled(sat);
}

Ft8LogQso Ft8LogQsoDialog::qso() const
{
    Ft8LogQso q = m_initial;
    q.call = m_call->text();
    q.grid = m_grid->text();
    q.mode = m_mode->text();
    q.rptSent = m_sent->text();
    q.rptRcvd = m_rcvd->text();
    q.on = m_start->dateTime().toUTC();
    q.off = m_end->dateTime().toUTC();
    q.band = m_band->text();
    q.name = m_name->text();
    q.txPower = m_txPower->text();
    q.comments = m_comments->text();
    q.operatorCall = m_operator->text();
    q.xSent = m_exchSent->text();
    q.xRcvd = m_exchRcvd->text();
    q.propMode = m_propMode->currentData().toString();
    // Satellite name and mode only with the propagation mode SAT (logqso.cpp:430-433).
    const bool sat = q.propMode == QLatin1String("SAT");
    q.satellite = sat ? m_satellite->text() : QString();
    q.satMode = sat ? m_satMode->currentData().toString() : QString();
    q.freqRx = m_freqRx->text();
    return q;
}

Ft8PocConfig::Logging::Remember Ft8LogQsoDialog::remember() const
{
    Ft8PocConfig::Logging::Remember r;
    r.saveTxPower = m_saveTxPower->isChecked();
    r.saveComments = m_saveComments->isChecked();
    r.savePropMode = m_savePropMode->isChecked();
    r.saveSatellite = m_saveSatellite->isChecked();
    r.saveSatMode = m_saveSatMode->isChecked();
    r.saveFreqRx = m_saveFreqRx->isChecked();
    Ft8Log::remember(r, qso());
    return r;
}

void Ft8LogQsoDialog::accept()
{
    // LogQSO::accept (logqso.cpp:379-426): an activity's rewrites, and the window stays open when the exchange
    // is missing.
    Ft8LogQso q = qso();
    QString why;
    if (!Ft8Contest::finalizeQso(q.specOp, q, &why)) {
        m_error->setText(why);
        return;
    }
    emit qsoAccepted(q, remember());
    QDialog::accept();
}

} // namespace AetherSDR

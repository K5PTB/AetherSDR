#include "X6200PairingPanel.h"

#include "CanonMessageBox.h"
#include "ScopedChildWidget.h"
#include "core/ThemeManager.h"
#include "core/backends/IRadioBackend.h"
#include "models/RadioModel.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpressionValidator>
#include <QVBoxLayout>

namespace AetherSDR {

namespace {

const QString kNamespace = QStringLiteral("x6200");

// Our own id range, clear of the other panels' (RadioSetupDialog, PureSignalApplet).
constexpr quint64 kRequestIdBase = 0x0600000000000000ull;

const char* kNoteStyle =
    "QLabel { color: {{color.canon.muted}}; font-size: 11px; background: transparent; border: none; }";
const char* kPairedStyle =
    "QLabel { color: {{color.canon.cyan}}; font-size: 11px; background: transparent; border: none; }";
const char* kButtonStyle = "QPushButton { font-size: 12px; font-weight: normal; padding: 5px 10px; }";
// The connection window's own field style (ConnectionPanel's editStyle).
const char* kCodeStyle =
    "QLineEdit { border: 1px solid {{color.canon.lineHi}}; border-radius: 4px; padding: 4px 6px; "
    "background: {{color.canon.control}}; color: {{color.canon.ink}}; }"
    "QLineEdit:focus { border-color: {{color.canon.aqua}}; }";

}  // namespace

X6200PairingPanel::X6200PairingPanel(RadioModel* model, QWidget* parent)
    : QWidget(parent)
    , m_model(model)
{
    setObjectName(QStringLiteral("connectionX6200Pairing"));
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 4, 0, 0);
    root->setSpacing(6);

    m_noteLabel = new QLabel(this);
    m_noteLabel->setObjectName(QStringLiteral("x6200PairingNote"));
    m_noteLabel->setWordWrap(true);
    m_noteLabel->setTextFormat(Qt::PlainText);
    root->addWidget(m_noteLabel);

    m_pairRow = new QWidget(this);
    auto* pairLayout = new QHBoxLayout(m_pairRow);
    pairLayout->setContentsMargins(0, 0, 0, 0);
    pairLayout->setSpacing(6);
    m_codeEdit = new QLineEdit(m_pairRow);
    m_codeEdit->setObjectName(QStringLiteral("x6200PairingCode"));
    m_codeEdit->setAccessibleName(tr("Pairing code"));
    m_codeEdit->setMaxLength(6);
    m_codeEdit->setPlaceholderText(tr("Code"));
    m_codeEdit->setFixedWidth(90);
    ThemeManager::instance().applyStyleSheet(m_codeEdit, kCodeStyle);
    m_codeEdit->setValidator(new QRegularExpressionValidator(
        QRegularExpression(QStringLiteral("^[0-9]{0,6}$")), m_codeEdit));
    pairLayout->addWidget(m_codeEdit);
    m_pairBtn = new QPushButton(tr("Pair"), m_pairRow);
    m_pairBtn->setObjectName(QStringLiteral("x6200PairingPair"));
    m_pairBtn->setAccessibleName(tr("Pair with the radio"));
    ThemeManager::instance().applyStyleSheet(m_pairBtn, kButtonStyle);
    pairLayout->addWidget(m_pairBtn, 1);
    root->addWidget(m_pairRow);

    m_unpairBtn = new QPushButton(tr("Unpair"), this);
    m_unpairBtn->setObjectName(QStringLiteral("x6200PairingUnpair"));
    m_unpairBtn->setAccessibleName(tr("Unpair from the radio"));
    ThemeManager::instance().applyStyleSheet(m_unpairBtn, kButtonStyle);
    root->addWidget(m_unpairBtn);

    m_messageLabel = new QLabel(this);
    m_messageLabel->setObjectName(QStringLiteral("x6200PairingMessage"));
    m_messageLabel->setAccessibleName(tr("Pairing message"));
    m_messageLabel->setWordWrap(true);
    m_messageLabel->setTextFormat(Qt::PlainText);
    root->addWidget(m_messageLabel);

    connect(m_pairBtn, &QPushButton::clicked, this, &X6200PairingPanel::pairClicked);
    connect(m_codeEdit, &QLineEdit::returnPressed, m_pairBtn, &QPushButton::click);
    connect(m_codeEdit, &QLineEdit::textChanged, this, [this] { updateState(); });
    connect(m_unpairBtn, &QPushButton::clicked, this, &X6200PairingPanel::confirmUnpair);
    if (m_model) {
        // A reconnect may have replaced the backend: bind again and ask for the state.
        connect(m_model, &RadioModel::connectionStateChanged, this, [this] { bindBackend(); });
    }

    showMessage(QString(), false);
    bindBackend();
}

void X6200PairingPanel::bindBackend()
{
    IRadioBackend* backend = m_model ? m_model->backend() : nullptr;
    if (backend != m_backend) {
        if (m_backend) { m_backend->disconnect(this); }
        m_pending.clear();
        m_codeShown = false;
        showMessage(QString(), false);
        m_backend = backend;
        if (backend) {
            const QPointer<IRadioBackend> source = backend;
            connect(backend, &IRadioBackend::extensionStatus, this,
                [this, source](const QString& ns, const QString& kind, const QVariantMap& fields) {
                    if (source && source == m_backend && ns == kNamespace && kind == QLatin1String("pairing")) {
                        applyStatus(fields);
                    }
                });
            connect(backend, &IRadioBackend::extensionResult, this,
                [this, source](quint64 id, const QVariant& value) {
                    if (!source || source != m_backend || !m_pending.contains(id)) { return; }
                    onResult(m_pending.take(id), value.toMap());
                });
            connect(backend, &IRadioBackend::extensionError, this,
                [this, source](quint64 id, const QString& reason) {
                    if (!source || source != m_backend || !m_pending.contains(id)) { return; }
                    onError(m_pending.take(id), reason);
                });
            connect(backend, &QObject::destroyed, this, [this] {
                m_pending.clear();
                applyStatus({});
            });
        }
    }
    const bool declared = m_model && m_model->backendDeclaresExtension(kNamespace);
    if (backend && declared && m_model->isConnected()) {
        send(QStringLiteral("status"));
    } else {
        applyStatus({});
    }
}

void X6200PairingPanel::send(const QString& verb, const QVariant& arg)
{
    if (!m_backend || !m_model) { return; }
    static quint64 next = kRequestIdBase;
    const quint64 id = ++next;
    m_pending.insert(id, verb);
    updateState();
    m_model->invokeBackendExtension(kNamespace, verb, id, arg);
}

void X6200PairingPanel::applyStatus(const QVariantMap& fields)
{
    m_connected = fields.value(QStringLiteral("connected")).toBool();
    const bool paired = m_connected && fields.value(QStringLiteral("paired")).toBool();
    if (paired != m_paired) {
        m_codeShown = false;
        m_codeEdit->clear();
    }
    m_paired = paired;
    updateState();
    emit pairingStateChanged(m_connected, m_paired);
}

void X6200PairingPanel::pairClicked()
{
    emit pairingStarted();
    showMessage(QString(), false);
    if (m_codeEdit->text().size() == 6) {
        send(QStringLiteral("pair.complete"), m_codeEdit->text());
    } else {
        send(QStringLiteral("pair.request"));
    }
}

void X6200PairingPanel::onResult(const QString& verb, const QVariantMap& result)
{
    if (verb == QLatin1String("pair.request")) {
        m_codeShown = true;
        showMessage(result.value(QStringLiteral("message")).toString(), false);
        m_codeEdit->setFocus();
    } else if (verb == QLatin1String("pair.complete")) {
        m_codeShown = false;
        m_codeEdit->clear();
        showMessage(result.value(QStringLiteral("persisted")).toBool()
                        ? QString()
                        : tr("The pairing is kept for this session only (no keychain)."), false);
        send(QStringLiteral("status"));
    } else if (verb == QLatin1String("unpair")) {
        showMessage(result.value(QStringLiteral("radioTold")).toBool()
                        ? tr("Unpaired. The radio has forgotten this computer.")
                        : tr("Unpaired on this computer. The radio had no pairing to forget."), false);
        send(QStringLiteral("status"));
    } else if (verb == QLatin1String("status")) {
        applyStatus(result);
    }
    updateState();
}

void X6200PairingPanel::onError(const QString& verb, const QString& reason)
{
    if (verb == QLatin1String("pair.complete")) {
        m_codeEdit->selectAll();
    }
    showMessage(reason, true);
    updateState();
}

void X6200PairingPanel::showMessage(const QString& text, bool error)
{
    m_messageLabel->setText(text);
    m_messageLabel->setVisible(!text.isEmpty());
    ThemeManager::instance().applyStyleSheet(m_messageLabel, error
        ? "QLabel { color: {{color.accent.danger}}; font-size: 11px; background: transparent; border: none; }"
        : kNoteStyle);
    emit layoutChanged();
}

void X6200PairingPanel::updateState()
{
    const bool idle = m_pending.isEmpty();
    if (m_paired) {
        m_noteLabel->setText(tr("Paired with the radio: AetherSDR controls it."));
        ThemeManager::instance().applyStyleSheet(m_noteLabel, kPairedStyle);
    } else {
        m_noteLabel->setText(m_codeShown
            ? tr("Type the 6-digit code the radio shows, then press Pair.")
            : tr("Pair with the connected X6200 to control it from AetherSDR. Press Pair, and the radio "
                 "shows a code to type here."));
        ThemeManager::instance().applyStyleSheet(m_noteLabel, kNoteStyle);
    }
    m_pairRow->setVisible(m_connected && !m_paired);
    m_unpairBtn->setVisible(m_connected && m_paired);
    m_noteLabel->setVisible(m_connected);
    m_codeEdit->setEnabled(idle);
    // An empty field asks for a code; six digits complete the pairing.
    const int digits = m_codeEdit->text().size();
    m_pairBtn->setEnabled(m_connected && idle && (digits == 0 || digits == 6));
    m_unpairBtn->setEnabled(idle);
    emit layoutChanged();
}

void X6200PairingPanel::confirmUnpair()
{
    ScopedChildWidget<CanonMessageBox> ask(tr("Unpair from the X6200?"),
        tr("The radio will forget this computer, and AetherSDR forgets its pairing."), this);
    ask.get()->setInformativeText(
        tr("AetherSDR then controls the radio over TCI only, without the Panel's controls, "
           "until you pair again."));
    // Return keeps the pairing; unpairing takes a click.
    ask.get()->setDefaultButton(ask.get()->addButton(tr("Cancel"), CanonMessageBox::Role::Reject));
    QPushButton* unpair = ask.get()->addButton(tr("Unpair"), CanonMessageBox::Role::Destructive);
    ask.get()->exec();
    if (ask && ask.get()->clickedButton() == unpair) {
        showMessage(QString(), false);
        send(QStringLiteral("unpair"));
    }
}

}  // namespace AetherSDR

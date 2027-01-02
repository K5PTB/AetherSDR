#include "RtlPanadapterDialog.h"

#include "core/RadioDiscovery.h"
#include "core/RtlIfOutputs.h"
#include "core/RtlPanSetup.h"
#include "core/ThemeManager.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace AetherSDR {

namespace {
// The combo's data of the entry that is not a USB dongle.
const QString kServer = QStringLiteral("rtl_tcp");
using Tap = rtl::RtlPanSetup::Tap;
}

RtlPanadapterDialog::RtlPanadapterDialog(const QString& radioModel, const QMap<QString, QString>& dongles,
                                         const QVariantMap& saved, QWidget* parent)
    : PersistentDialog(tr("RTL-SDR for the panadapter"), QStringLiteral("RtlPanadapterDialogGeometry"), parent)
{
    rtl::RtlPanSetup was = rtl::RtlPanSetup::fromMap(saved);
    const auto known = rtl::knownIfOutput(radioModel);
    if (known && was.ifHz <= 0.0) {
        was.ifHz = known->ifHz;
        was.inverted = known->inverted;
        was.flipAboveHz = known->flipAboveHz;
        if (known->sidebandOffsetHz != 0) {
            was.ifOffsetHz = {{QStringLiteral("USB"), known->sidebandOffsetHz},
                              {QStringLiteral("LSB"), -known->sidebandOffsetHz}};
        }
    }
    auto* root = new QVBoxLayout(bodyWidget());
    auto* intro = new QLabel(tr("Shows an RTL-SDR's spectrum for %1. Audio, tuning and transmit stay with the radio.")
                                 .arg(radioModel));
    intro->setWordWrap(true);
    root->addWidget(intro);

    auto* form = new QFormLayout;
    const auto add = [](QFormLayout* to, const QString& label, QWidget* field, const QString& help) {
        field->setAccessibleName(QString(label).remove(QLatin1Char(':')));
        field->setAccessibleDescription(help);
        field->setToolTip(help);
        to->addRow(label, field);
    };

    m_source = new QComboBox;
    for (auto it = dongles.cbegin(); it != dongles.cend(); ++it) {
        m_source->addItem(tr("USB: %1 (%2)").arg(it.value(), it.key()), it.key());
    }
    if (!was.serial.isEmpty() && !dongles.contains(was.serial)) {
        m_source->addItem(tr("USB: %1 (not plugged in)").arg(was.serial), was.serial);
    }
    m_source->addItem(tr("On the network (rtl_tcp)"), kServer);
    m_source->setCurrentIndex(std::max(0, m_source->findData(was.serial.isEmpty() && !was.host.isEmpty()
                                                                 ? kServer : was.serial)));
    add(form, tr("Receiver:"), m_source, tr("A dongle in this computer, or one that another computer shares with rtl_tcp"));

    m_address = new QLineEdit;
    m_address->setPlaceholderText(tr("Example: 192.168.1.40 or 192.168.1.40:1234"));
    if (!was.host.isEmpty()) {
        m_address->setText(was.port == RtlTcpEndpoint::kDefaultPort ? was.host
                               : QStringLiteral("%1:%2").arg(was.host).arg(was.port));
    }
    add(form, tr("Address:"), m_address,
        tr("The computer that runs rtl_tcp. rtl_tcp has no password: use it at home or over a VPN."));

    m_width = new QComboBox;
    for (const quint32 rate : RtlTcpEndpoint::kSampleRatesHz) {
        // 16 bits for each sample, whatever is on screen.
        m_width->addItem(tr("%1 kHz (%2 Mbit/s)").arg(qRound(rate * 2 * rtl::RtlPanSetup::kUsable / 1000.0))
                             .arg(rate * 16 / 1.0e6, 0, 'f', 0), rate);
    }
    const int width = m_width->findData(was.rateHz);
    m_width->setCurrentIndex(width >= 0 ? width : 1);
    add(form, tr("Widest view:"), m_width,
        tr("How much of the band can be shown. A wider view needs a faster network; over the internet take the narrowest."));

    m_gain = new QSpinBox;
    m_gain->setRange(0, 50);
    m_gain->setSuffix(tr(" dB"));
    m_gain->setValue(was.gainDb);
    add(form, tr("Gain:"), m_gain, tr("Less if strong signals appear where there are none. No effect below 24 MHz on a V3."));
    m_ppm = new QSpinBox;
    m_ppm->setRange(-200, 200);
    m_ppm->setSuffix(tr(" ppm"));
    m_ppm->setValue(was.ppm);
    add(form, tr("Frequency correction:"), m_ppm, tr("Moves the picture until a known signal is where it belongs"));

    m_hf = new QComboBox;
    m_hf->addItem(tr("Automatic"), static_cast<int>(rtl::RtlPanSetup::Hf::Automatic));
    m_hf->addItem(tr("Directly (V3)"), static_cast<int>(rtl::RtlPanSetup::Hf::Direct));
    m_hf->addItem(tr("Through the tuner (V4, V4 Lite)"), static_cast<int>(rtl::RtlPanSetup::Hf::Tuner));
    m_hf->setCurrentIndex(std::max(0, m_hf->findData(static_cast<int>(was.hf))));
    add(form, tr("Below 24 MHz:"), m_hf,
        tr("How the dongle receives HF. Choose it yourself if HF is silent: over the network a V4 Lite cannot be told "
           "from other dongles."));

    m_tap = new QComboBox;
    m_tap->addItem(tr("Its own antenna"), static_cast<int>(Tap::Antenna));
    m_tap->addItem(tr("This radio's antenna, through a directional coupler"), static_cast<int>(Tap::Coupler));
    m_tap->addItem(tr("This radio's IF output"), static_cast<int>(Tap::IfOutput));
    m_tap->setCurrentIndex(std::max(0, m_tap->findData(static_cast<int>(was.tap))));
    add(form, tr("Connected to:"), m_tap,
        tr("An antenna of its own, a coupler in this radio's antenna line, or a tap of its intermediate frequency"));
    root->addLayout(form);

    m_couplerPage = new QWidget;
    auto* couplerForm = new QFormLayout(m_couplerPage);
    couplerForm->setContentsMargins(0, 0, 0, 0);
    m_couplerLoss = new QDoubleSpinBox;
    m_couplerLoss->setDecimals(1);
    m_couplerLoss->setRange(0.0, 80.0);
    m_couplerLoss->setSuffix(tr(" dB"));
    m_couplerLoss->setValue(was.couplerLossDb);
    add(couplerForm, tr("Attenuation to the RTL-SDR:"), m_couplerLoss,
        tr("The coupler's coupling, and any attenuator after it. It is added to the levels on the panadapter."));
    root->addWidget(m_couplerPage);

    m_ifPage = new QWidget;
    auto* ifForm = new QFormLayout(m_ifPage);
    ifForm->setContentsMargins(0, 0, 0, 0);
    m_ifMhz = new QDoubleSpinBox;
    m_ifMhz->setDecimals(6);
    m_ifMhz->setRange(0.1, 1700.0);
    m_ifMhz->setSuffix(tr(" MHz"));
    m_ifMhz->setValue(was.ifHz > 0.0 ? was.ifHz / 1.0e6 : 10.7);
    add(ifForm, tr("IF frequency:"), m_ifMhz, tr("From the radio's manual or the instructions of the tap"));
    if (known) {
        auto* published = new QLabel((known->jack
            ? tr("The %1 has an IF output on its back, at %2 MHz. What is published about it is filled in below.")
            : tr("The %1 has its IF at %2 MHz but no output for it: a tap has to be fitted inside. What is published "
                 "about it is filled in below."))
                .arg(radioModel, QString::number(known->ifHz / 1.0e6)));
        published->setWordWrap(true);
        ifForm->addRow(QString(), published);
    }
    m_ifLevel = new QDoubleSpinBox;
    m_ifLevel->setDecimals(1);
    m_ifLevel->setRange(-80.0, 80.0);
    m_ifLevel->setSuffix(tr(" dB"));
    m_ifLevel->setValue(was.ifLevelDb);
    add(ifForm, tr("Level adjustment:"), m_ifLevel,
        tr("Added to the levels on the panadapter: more when the IF output is weaker than the antenna, less when it is stronger"));
    m_inverted = new QCheckBox(tr("The IF is reversed"));
    m_inverted->setToolTip(tr("Turn this on if signals move the wrong way when you tune"));
    m_inverted->setAccessibleDescription(m_inverted->toolTip());
    m_inverted->setChecked(was.inverted);
    ifForm->addRow(QString(), m_inverted);
    m_flipAbove = new QDoubleSpinBox;
    m_flipAbove->setDecimals(3);
    m_flipAbove->setRange(0.0, 3000.0);
    m_flipAbove->setSuffix(tr(" MHz"));
    m_flipAbove->setSpecialValueText(tr("Never"));
    m_flipAbove->setValue(was.flipAboveHz / 1.0e6);
    add(ifForm, tr("The other way round from:"), m_flipAbove,
        tr("Some radios reverse the IF on their highest bands only, or on all others: from this frequency up it is the "
           "opposite of the setting above"));
    const QList<QPair<QString, QString>> modes{{QStringLiteral("USB"), tr("Offset in USB:")},
                                               {QStringLiteral("LSB"), tr("Offset in LSB:")},
                                               {QStringLiteral("CW"), tr("Offset in CW:")},
                                               {QStringLiteral("CWL"), tr("Offset in CW reverse:")},
                                               {QStringLiteral("RTTY"), tr("Offset in RTTY:")},
                                               {QStringLiteral("AM"), tr("Offset in AM and FM:")}};
    for (const auto& [mode, label] : modes) {
        auto* offset = new QSpinBox;
        offset->setRange(-20000, 20000);
        offset->setSingleStep(10);
        offset->setSuffix(tr(" Hz"));
        offset->setValue(was.ifOffsetHz.value(mode));
        add(ifForm, label, offset, tr("How far above the dial the frequency lies that arrives in the middle of the IF. Often 1500 Hz in USB and "
                                 "-1500 Hz in LSB. Change it until a signal is drawn where you hear it."));
        m_offsets.insert(mode, offset);
    }
    root->addWidget(m_ifPage);

    m_note = new QLabel;
    m_note->setWordWrap(true);
    ThemeManager::instance().applyStyleSheet(m_note, QStringLiteral("QLabel { color: {{color.accent.warning}}; }"));
    root->addWidget(m_note);
    root->addStretch(1);

    auto* buttons = new QDialogButtonBox;
    m_show = buttons->addButton(tr("Show"), QDialogButtonBox::AcceptRole);
    buttons->addButton(QDialogButtonBox::Cancel);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        const QVariantMap chosenSetup = setup();
        if (!rtl::RtlPanSetup::fromMap(chosenSetup).valid()) { return; }
        emit chosen(chosenSetup);
        close();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QWidget::close);
    root->addWidget(buttons);

    connect(m_source, &QComboBox::currentIndexChanged, this, &RtlPanadapterDialog::refresh);
    connect(m_tap, &QComboBox::currentIndexChanged, this, &RtlPanadapterDialog::refresh);
    connect(m_couplerLoss, &QDoubleSpinBox::valueChanged, this, &RtlPanadapterDialog::refresh);
    connect(m_address, &QLineEdit::textChanged, this, &RtlPanadapterDialog::refresh);
    refresh();
}

void RtlPanadapterDialog::refresh()
{
    m_address->setEnabled(m_source->currentData().toString() == kServer);
    const Tap tap = static_cast<Tap>(m_tap->currentData().toInt());
    m_couplerPage->setVisible(tap == Tap::Coupler);
    m_ifPage->setVisible(tap == Tap::IfOutput);
    // Without the coupler's directivity: that is lost with a bad SWR, or with two plugs swapped.
    const double milliwatts = 100'000.0 * std::pow(10.0, -m_couplerLoss->value() / 10.0);
    m_note->setText(tap == Tap::Coupler
        ? tr("A coupler alone does not protect the dongle. Of 100 W, up to %1 mW can reach it, and about 10 mW can "
             "destroy it. Disconnect it while you transmit, with a transmit/receive switch. AetherSDR cannot do that. "
             "This connection has not been tested on a radio yet.")
              .arg(milliwatts, 0, 'f', milliwatts < 10.0 ? 1 : 0)
        : tap == Tap::IfOutput
        ? tr("Connect it only to an output made for a receiver. The transmitter's power must never reach the dongle. "
             "This connection has not been tested on a radio yet.")
        : tr("Keep its antenna well away from your transmitting antenna, or fit a receiver protector: a strong signal "
             "can destroy the dongle. At another place, over the network, it is safest."));
    m_show->setEnabled(rtl::RtlPanSetup::fromMap(setup()).valid());
}

QVariantMap RtlPanadapterDialog::setup() const
{
    rtl::RtlPanSetup s;
    const QString source = m_source->currentData().toString();
    if (source == kServer) {
        static const QRegularExpression address(QStringLiteral("^([A-Za-z0-9][A-Za-z0-9._-]*)(?::([0-9]{1,5}))?$"));
        const auto match = address.match(m_address->text().trimmed());
        s.host = match.captured(1);
        s.port = RtlTcpEndpoint::kDefaultPort;
        if (!match.captured(2).isEmpty()) {
            const int port = match.captured(2).toInt();
            s.port = port <= 65535 ? static_cast<quint16>(port) : 0;
        }
    } else {
        s.serial = source;
    }
    s.rateHz = m_width->currentData().toUInt();
    s.gainDb = m_gain->value();
    s.ppm = m_ppm->value();
    s.hf = static_cast<rtl::RtlPanSetup::Hf>(m_hf->currentData().toInt());
    s.tap = static_cast<Tap>(m_tap->currentData().toInt());
    s.couplerLossDb = m_couplerLoss->value();
    s.ifHz = m_ifMhz->value() * 1.0e6;
    s.ifLevelDb = m_ifLevel->value();
    s.inverted = m_inverted->isChecked();
    s.flipAboveHz = m_flipAbove->value() * 1.0e6;
    for (auto it = m_offsets.cbegin(); it != m_offsets.cend(); ++it) {
        if (it.value()->value() != 0) { s.ifOffsetHz.insert(it.key(), it.value()->value()); }
    }
    return s.toMap();
}

} // namespace AetherSDR

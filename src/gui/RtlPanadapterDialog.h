#pragma once

#include "PersistentDialog.h"

#include <QMap>
#include <QVariantMap>

class QComboBox;
class QCheckBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace AetherSDR {

// The RTL-SDR that gives a radio without a spectrum its panadapter: which dongle, and
// whether it is on an antenna of its own, on the radio's through a coupler, or on its IF output. Kept for each radio model.
class RtlPanadapterDialog : public PersistentDialog {
    Q_OBJECT

public:
    // dongles: the USB ones plugged in, serial to name. saved: rtl::RtlPanSetup as a map.
    RtlPanadapterDialog(const QString& radioModel, const QMap<QString, QString>& dongles,
                        const QVariantMap& saved, QWidget* parent = nullptr);

signals:
    void chosen(const QVariantMap& setup);

private:
    void refresh();
    [[nodiscard]] QVariantMap setup() const;

    QComboBox* m_source{nullptr};
    QLineEdit* m_address{nullptr};
    QComboBox* m_width{nullptr};
    QSpinBox* m_gain{nullptr};
    QSpinBox* m_ppm{nullptr};
    QComboBox* m_hf{nullptr};
    QComboBox* m_tap{nullptr};
    QWidget* m_couplerPage{nullptr};
    QDoubleSpinBox* m_couplerLoss{nullptr};
    QWidget* m_ifPage{nullptr};
    QDoubleSpinBox* m_ifMhz{nullptr};
    QDoubleSpinBox* m_ifLevel{nullptr};
    QCheckBox* m_inverted{nullptr};
    QDoubleSpinBox* m_flipAbove{nullptr};
    QMap<QString, QSpinBox*> m_offsets;
    QLabel* m_note{nullptr};
    QPushButton* m_show{nullptr};
};

} // namespace AetherSDR

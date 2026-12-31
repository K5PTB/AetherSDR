// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the Log QSO window (WSJT-X widgets/logqso.cpp and logqso.ui). It is not modal, as WSJT-X's is
// not: the band goes on while it is open. OK hands the QSO to the owner and closes only when that logged it.

#include "CanonWindow.h"
#include "models/Ft8Log.h"
#include "models/Ft8ToolConfig.h"

#include <functional>

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QLineEdit;

namespace AetherSDR {

class Ft8LogQsoDialog : public CanonWindow {
    Q_OBJECT
public:
    // Logs the QSO; returns why it could not, or an empty string.
    using LogFunction = std::function<QString(const Ft8LogQso&, const Ft8ToolConfig::Logging::Remember&)>;

    // `initial` is Ft8Log::initialQso's answer, `remember` the Retain boxes' state. `error` is shown from the start (a
    // QSO that could not be logged automatically).
    Ft8LogQsoDialog(const Ft8LogQso& initial, const Ft8ToolConfig::Logging::Remember& remember, LogFunction log,
                    const QString& error = QString(), QWidget* parent = nullptr);

    const Ft8LogQso& initial() const { return m_initial; }
    // What the fields hold now, and the Retain state to keep.
    Ft8LogQso qso() const;
    Ft8ToolConfig::Logging::Remember remember() const;

private:
    void accept() override;
    void syncSatellite();

    Ft8LogQso m_initial;
    LogFunction m_log;
    QLineEdit* m_call{nullptr};
    QLineEdit* m_grid{nullptr};
    QLineEdit* m_mode{nullptr};
    QLineEdit* m_sent{nullptr};
    QLineEdit* m_rcvd{nullptr};
    QLineEdit* m_xSent{nullptr};         // a contest QSO's exchanges; null outside a contest
    QLineEdit* m_xRcvd{nullptr};
    QDateTimeEdit* m_start{nullptr};
    QDateTimeEdit* m_end{nullptr};
    QLineEdit* m_band{nullptr};
    QLineEdit* m_name{nullptr};
    QLineEdit* m_txPower{nullptr};
    QLineEdit* m_comments{nullptr};
    QLineEdit* m_operator{nullptr};
    QLineEdit* m_freqRx{nullptr};
    QComboBox* m_propMode{nullptr};
    QLineEdit* m_satellite{nullptr};
    QComboBox* m_satMode{nullptr};
    QCheckBox* m_saveTxPower{nullptr};
    QCheckBox* m_saveComments{nullptr};
    QCheckBox* m_saveFreqRx{nullptr};
    QCheckBox* m_savePropMode{nullptr};
    QCheckBox* m_saveSatellite{nullptr};
    QCheckBox* m_saveSatMode{nullptr};
    QLabel* m_error{nullptr};
};

} // namespace AetherSDR

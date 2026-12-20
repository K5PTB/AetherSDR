// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), logging: the Log QSO dialog (WSJT-X widgets/logqso.cpp and
// logqso.ui). A short-lived CanonWindow styled like the settings window. It is not modal, as WSJT-X's is
// not: the QSO goes on while it is open. OK emits qsoAccepted() and the owner does the rest (the log file,
// UDP, uploads: Ft8QsoLogger); Cancel logs nothing.

#include "CanonWindow.h"
#include "models/Ft8Log.h"
#include "models/Ft8PocConfig.h"

class QCheckBox;
class QComboBox;
class QDateTimeEdit;
class QLabel;
class QLineEdit;

namespace AetherSDR {

class Ft8LogQsoDialog : public CanonWindow {
    Q_OBJECT
public:
    // `initial` is Ft8Log::initialQso's answer; `remember` holds the Retain boxes' state and values;
    // `logPath` is where OK appends the record (shown in the OK button's tooltip).
    Ft8LogQsoDialog(const Ft8LogQso& initial, const Ft8PocConfig::Logging::Remember& remember,
                    const QString& logPath, QWidget* parent = nullptr, const QString& notice = QString());

    // What the fields hold now, and the Retain state to store after OK.
    Ft8LogQso qso() const;
    Ft8PocConfig::Logging::Remember remember() const;

    // The ADIF propagation modes of the combo: id and name (logqso.cpp:26-48), the first is "none".
    static const QList<QPair<QString, QString>>& propModes();

signals:
    void qsoAccepted(const AetherSDR::Ft8LogQso& qso, const AetherSDR::Ft8PocConfig::Logging::Remember& remember);

private:
    void accept() override;
    void syncSatellite();

    Ft8LogQso m_initial;
    QLineEdit* m_call{nullptr};
    QLineEdit* m_grid{nullptr};
    QLineEdit* m_mode{nullptr};
    QLineEdit* m_sent{nullptr};
    QLineEdit* m_rcvd{nullptr};
    QDateTimeEdit* m_start{nullptr};
    QDateTimeEdit* m_end{nullptr};
    QLineEdit* m_band{nullptr};
    QLineEdit* m_name{nullptr};
    QLineEdit* m_txPower{nullptr};
    QCheckBox* m_saveTxPower{nullptr};
    QLineEdit* m_comments{nullptr};
    QCheckBox* m_saveComments{nullptr};
    QLineEdit* m_operator{nullptr};
    QLineEdit* m_exchSent{nullptr};
    QLineEdit* m_exchRcvd{nullptr};
    QComboBox* m_propMode{nullptr};
    QCheckBox* m_savePropMode{nullptr};
    QLineEdit* m_satellite{nullptr};
    QCheckBox* m_saveSatellite{nullptr};
    QComboBox* m_satMode{nullptr};
    QCheckBox* m_saveSatMode{nullptr};
    QLabel* m_error{nullptr};         // "Invalid QSO Data": an activity needs an exchange sent and received
    QLineEdit* m_freqRx{nullptr};
    QCheckBox* m_saveFreqRx{nullptr};
};

} // namespace AetherSDR

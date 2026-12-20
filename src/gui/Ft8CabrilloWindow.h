// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 14: the contest log window and the export dialog, WSJT-X 3.0.2's
// widgets/CabrilloLogWindow.* and widgets/ExportCabrillo.*, styled like the settings window. Reached from the
// FT8 window's File menu. The log itself is Ft8CabrilloLog; the window only shows it.

#include "CanonWindow.h"
#include "models/Ft8PocConfig.h"

class QLabel;
class QLineEdit;
class QTableWidget;

namespace AetherSDR {

class Ft8CabrilloLog;

// The "Cabrillo Log" window: Band, Freq(MHz), Date & Time(UTC), Call, Sent, Rcvd, newest first, and the QSO count.
class Ft8CabrilloLogWindow : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8CabrilloLogWindow(const Ft8CabrilloLog* log, QWidget* parent = nullptr);
    // Reads the log again (a QSO was added, or the log was reset).
    void refresh();
    int rows() const;

private:
    const Ft8CabrilloLog* m_log;
    QTableWidget* m_table{nullptr};
    QLabel* m_count{nullptr};
};

// The "Export Cabrillo" dialog: the header fields, OK to choose the file. Modal; the owner reads header() and
// asks for the file name (widgets/ExportCabrillo.cpp:77-85).
class Ft8CabrilloExportDialog : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8CabrilloExportDialog(const Ft8PocConfig::Contest::Cabrillo& header, QWidget* parent = nullptr);
    Ft8PocConfig::Contest::Cabrillo header() const;

signals:
    // OK: the fields as they are, to be remembered and exported.
    void exportRequested(const AetherSDR::Ft8PocConfig::Contest::Cabrillo& header);

private:
    QLineEdit* m_location{nullptr};
    QLineEdit* m_contest{nullptr};
    QLineEdit* m_callsign{nullptr};
    QLineEdit* m_catOperator{nullptr};
    QLineEdit* m_catTransmitter{nullptr};
    QLineEdit* m_catPower{nullptr};
    QLineEdit* m_catAssisted{nullptr};
    QLineEdit* m_catBand{nullptr};
    QLineEdit* m_claimed{nullptr};
    QLineEdit* m_operators{nullptr};
    QLineEdit* m_club{nullptr};
    QLineEdit* m_name{nullptr};
    QLineEdit* m_addr1{nullptr};
    QLineEdit* m_addr2{nullptr};
};

} // namespace AetherSDR

Q_DECLARE_METATYPE(AetherSDR::Ft8PocConfig::Contest::Cabrillo)

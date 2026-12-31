// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, logging: the contest log's window and the fields of its Cabrillo export (WSJT-X 3.0.2's
// widgets/CabrilloLogWindow.* and widgets/ExportCabrillo.*), both from the FT8 window's File menu.

#include "CanonWindow.h"
#include "models/Ft8ToolConfig.h"

#include <QHash>
#include <QString>

class QLabel;
class QLineEdit;
class QTableWidget;

namespace AetherSDR {

class Ft8CabrilloLog;

// The contest's QSOs, newest first. It only shows the log, which outlives it.
class Ft8CabrilloWindow : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8CabrilloWindow(const Ft8CabrilloLog* log, QWidget* parent = nullptr);
    void refresh();

private:
    const Ft8CabrilloLog* m_log;
    QTableWidget* m_table{nullptr};
    QLabel* m_count{nullptr};
};

// The header of a Cabrillo file. The owner runs it with exec() and asks for the file name.
class Ft8CabrilloExportDialog : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8CabrilloExportDialog(const Ft8ToolConfig::Contest::Cabrillo& header, QWidget* parent = nullptr);
    Ft8ToolConfig::Contest::Cabrillo header() const;

private:
    QHash<QString, QLineEdit*> m_fields;   // by object name
};

} // namespace AetherSDR

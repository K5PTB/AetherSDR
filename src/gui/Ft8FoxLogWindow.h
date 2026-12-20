// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 15: the Fox log window, WSJT-X 3.0.2's widgets/FoxLogWindow.*, styled like the
// settings window. Reached from the FT8 window's File menu. The log itself is Ft8FoxLog; the window shows it, the
// counts of callers and Hounds in progress, and the rates, and asks for the export and the reset.

#include "CanonWindow.h"

#include <QDateTime>

class QLabel;
class QTableWidget;

namespace AetherSDR {

class Ft8FoxLog;

class Ft8FoxLogWindow : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8FoxLogWindow(const Ft8FoxLog* log, QWidget* parent = nullptr);
    void refresh(const QDateTime& now);
    void setCounts(int callers, int inProgress);   // the Callers and In progress numbers of the header
    int rows() const;
    QString rateText() const;

signals:
    void exportRequested();
    void resetRequested();

private:
    const Ft8FoxLog* m_log;
    QTableWidget* m_table{nullptr};
    QLabel* m_callers{nullptr};
    QLabel* m_queued{nullptr};
    QLabel* m_rate{nullptr};
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 15: the Fox's widgets, WSJT-X 3.0.2's FT8 DXpedition mode as it looks in this
// tool. WSJT-X's Fox mode swaps the Tx 1-6 tab for the Fox tab and the Band Activity pane for "Stations calling
// DXpedition"; this tool does the same in its own panes:
//   Ft8FoxPage         takes the place of the Tx1..Tx6 column in the QSO panel (mainwindow.ui's Fox tab): the Hound
//                      queue, "In Progress", N Slots, N List, the sort order, Allow Dupes, Reset, More CQs, the CQ
//                      combo, Send msg and the free text.
//   Ft8FoxCallersTable takes the place of the Band activity table: Call, Grid, dB, Freq, Dist, Age, Cont of the
//                      Hounds calling (mainwindow.cpp:14573 houndCallers, the heading of :11023).
//   (the Fox log window, File menu, is Ft8FoxLogWindow.h)
// The queues themselves are Ft8FoxSequencer's; these only show them and say what the operator did.

#include "models/Ft8FoxSequencer.h"
#include "models/Ft8PocConfig.h"

#include <QTableWidget>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace AetherSDR {

class Ft8FoxPage : public QWidget {
    Q_OBJECT
public:
    explicit Ft8FoxPage(QWidget* parent = nullptr);
    void setFox(const Ft8PocConfig::Fox& fox);
    void collect(Ft8PocConfig::Fox& fox) const;
    // The queue and In Progress, as the sequencer has them.
    void setState(const Ft8FoxState& state, const QStringList& inProgressRows);
    int nSlots() const;
    bool moreCQs() const;
    bool sendFreeText() const;
    QString cq() const;                 // "CQ", "CQ NA", "CQ 3"
    QString freeText() const;
    QTableWidget* queueTable() const { return m_queue; }
    QTableWidget* inProgressTable() const { return m_progress; }
    QPushButton* resetButton() const { return m_reset; }

signals:
    void optionsChanged();                              // slots, list, sort, dupes, free text, More CQs, CQ, Send msg
    void resetRequested();
    // A double-click on the queue: delete the Hound, or with Alt put it on top (doubleClickOnFoxQueue).
    void queueActivated(const QString& call, bool top);
    // A double-click on In Progress: time the Hound out (doubleClickOnFoxInProgress).
    void inProgressActivated(const QString& call);

private:
    QSpinBox* m_slots{nullptr};
    QSpinBox* m_list{nullptr};
    QComboBox* m_sort{nullptr};
    QCheckBox* m_dupes{nullptr};
    QCheckBox* m_moreCqs{nullptr};
    QComboBox* m_cq{nullptr};
    QCheckBox* m_sendMsg{nullptr};
    QLineEdit* m_freeText{nullptr};
    QPushButton* m_reset{nullptr};
    QTableWidget* m_queue{nullptr};
    QTableWidget* m_progress{nullptr};
    int m_syncing = 0;
};

class Ft8FoxCallersTable : public QTableWidget {
    Q_OBJECT
public:
    explicit Ft8FoxCallersTable(QWidget* parent = nullptr);
    void setCallers(const QList<Ft8HoundCaller>& callers);

signals:
    // Double-click or Return: add the Hound to the queue (Alt: at the top, foxQueueTopCallCommand).
    void houndActivated(const QString& call, bool top);

protected:
    void keyPressEvent(QKeyEvent* event) override;
};

} // namespace AetherSDR

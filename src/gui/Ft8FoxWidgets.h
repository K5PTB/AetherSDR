// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool, transmit: what a Fox sees in place of Tx1 to Tx6 (WSJT-X's Fox tab) and of Band activity ("Stations calling
// DXpedition"), and its log window. The queues are Ft8FoxSequencer's; these show them and say what the operator did.

#include "CanonWindow.h"
#include "models/Ft8FoxSequencer.h"
#include "models/Ft8ToolConfig.h"

#include <QTableWidget>
#include <QWidget>

class QCheckBox;
class QComboBox;
class QDateTime;
class QLabel;
class QLineEdit;
class QPushButton;
class QSpinBox;

namespace AetherSDR {

class Ft8FoxLog;

class Ft8FoxPage : public QWidget {
    Q_OBJECT
public:
    explicit Ft8FoxPage(QWidget* parent = nullptr);
    // The kept options; and all of them, for the sequencer.
    void setOptions(const Ft8ToolConfig::Fox& fox);
    void collect(Ft8ToolConfig::Fox& fox) const;
    Ft8FoxSettings settings() const;
    void show(const Ft8FoxSequencer& fox);
    QTableWidget* queue() const { return m_queue; }
    QTableWidget* inProgress() const { return m_progress; }

signals:
    void optionsChanged();
    void resetRequested();
    void queueActivated(const QString& call, bool toFront);   // a double-click; with Alt: to the front
    void inProgressActivated(const QString& call);

private:
    QSpinBox* m_signals{nullptr};
    QSpinBox* m_list{nullptr};
    QComboBox* m_sort{nullptr};
    QCheckBox* m_dupes{nullptr};
    QCheckBox* m_moreCqs{nullptr};
    QComboBox* m_cq{nullptr};
    QCheckBox* m_sendText{nullptr};
    QLineEdit* m_text{nullptr};
    QTableWidget* m_queue{nullptr};
    QTableWidget* m_progress{nullptr};
    bool m_syncing = false;
};

class Ft8FoxCallers : public QTableWidget {
    Q_OBJECT
public:
    explicit Ft8FoxCallers(QWidget* parent = nullptr);
    void show(const QList<Ft8FoxCaller>& callers, bool miles);

signals:
    // A double-click, or Return for the top one: into the queue; with Alt to its front.
    void activated(const QString& call, bool first);

protected:
    void keyPressEvent(QKeyEvent* event) override;
};

class Ft8FoxLogWindow : public CanonWindow {
    Q_OBJECT
public:
    explicit Ft8FoxLogWindow(const Ft8FoxLog* log, QWidget* parent = nullptr);
    void refresh(const QDateTime& now, int callers, int inProgress);

signals:
    void resetRequested();

private:
    const Ft8FoxLog* m_log;
    QTableWidget* m_table{nullptr};
    QLabel* m_summary{nullptr};
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: the settings window's "Import from WSJT-X...": the settings of a WSJT-X.ini as a list to choose from
// (models/Ft8WsjtxImport). It changes nothing: its owner takes chosen() when it is accepted.

#include "CanonWindow.h"
#include "models/Ft8WsjtxImport.h"

class QComboBox;
class QLabel;
class QLineEdit;
class QPushButton;
class QTreeWidget;

namespace AetherSDR {

class Ft8ImportDialog : public CanonWindow {
    Q_OBJECT
public:
    // `ours` is what the settings window holds now. The file at `path` is read here.
    Ft8ImportDialog(const Ft8ToolConfig& ours, bool keepsSecrets, const QString& path, QWidget* parent = nullptr);

    // The checked settings.
    QList<Ft8WsjtxImport::Item> chosen() const;

private:
    void read(const QString& configuration);

    const Ft8ToolConfig m_ours;
    const bool m_keepsSecrets;
    Ft8WsjtxImport::Scan m_scan;
    QLineEdit* m_path{nullptr};
    QComboBox* m_configuration{nullptr};
    QLabel* m_status{nullptr};
    QTreeWidget* m_list{nullptr};
    QTreeWidget* m_left{nullptr};
    QPushButton* m_ok{nullptr};
};

} // namespace AetherSDR

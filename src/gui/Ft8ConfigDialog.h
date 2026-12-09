#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the FT8 tool's settings window, laid out
// like WSJT-X's (same pages, same labels) on the style guide's CanonWindow,
// with Radio Setup's search + navigation + page chrome. What works is enabled;
// the rest is shown at WSJT-X's defaults, disabled and marked "not yet".
// Edits a copy: config() is the input until OK, then the validated result.

#include "CanonWindow.h"
#include "models/Ft8PocConfig.h"

class QButtonGroup;
class QCheckBox;
class QLabel;
class QLineEdit;
class QSpinBox;
class QStackedWidget;
class QTreeWidget;
class QTreeWidgetItem;

namespace AetherSDR {

class Ft8ConfigDialog : public CanonWindow {
    Q_OBJECT
public:
    // An empty call or grid in `current` is prefilled from the radio (radioCall,
    // gpsGrid) and saved only if the operator presses OK.
    Ft8ConfigDialog(const Ft8PocConfig& current, const QString& radioCall,
                    const QString& gpsGrid, QWidget* parent = nullptr);

    // The input until OK has been accepted, then the edited, normalized result.
    Ft8PocConfig config() const { return m_result; }

private:
    void onOk();
    bool fail(QTreeWidgetItem* page, QLabel* error, const QString& text, QWidget* field);
    QWidget* buildStationPage(const QString& radioCall, const QString& gpsGrid);
    QWidget* buildDecoderPage();
    QWidget* buildWaterfallPage();
    QTreeWidgetItem* addPage(QTreeWidgetItem* category, const QString& name,
                             const QString& keywords, QWidget* content, bool notYet);

    Ft8PocConfig m_result;
    QTreeWidget* m_nav{nullptr};
    QLabel* m_pageTitle{nullptr};
    QStackedWidget* m_pages{nullptr};
    QTreeWidgetItem* m_firstMatch{nullptr};
    QTreeWidgetItem* m_stationPage{nullptr};
    QTreeWidgetItem* m_decoderPage{nullptr};
    QTreeWidgetItem* m_waterfallPage{nullptr};

    QLineEdit* m_myCall{nullptr};
    QLineEdit* m_myGrid{nullptr};
    QCheckBox* m_autoGrid{nullptr};
    QLabel* m_callError{nullptr};
    QLabel* m_gridError{nullptr};
    QButtonGroup* m_depth{nullptr};
    QCheckBox* m_enableAp{nullptr};
    QLineEdit* m_jt9Path{nullptr};
    QSpinBox* m_startHz{nullptr};
    QSpinBox* m_endHz{nullptr};
    QLabel* m_rangeError{nullptr};
};

} // namespace AetherSDR

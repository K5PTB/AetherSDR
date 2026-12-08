#pragma once
// FT8 PoC (local branch poc/ft8-jt9): Tools -> FT8/FT4. The first, minimal
// window: Start/Stop, mode, status, and the decodes grouped by slot. The
// OpenX6X00-style panels (waterfall, map, QSO pane, control strip) come later.

#include "PersistentDialog.h"

#include <QHash>

class QCloseEvent;
class QComboBox;
class QLabel;
class QPushButton;
class QTableWidget;

namespace AetherSDR {

class Ft8Jt9PocModel;
struct Ft8PocDecode;

class Ft8PocDialog : public PersistentDialog {
    Q_OBJECT
public:
    explicit Ft8PocDialog(Ft8Jt9PocModel* model, QWidget* parent = nullptr);

    void refreshSlice();

protected:
    void closeEvent(QCloseEvent* event) override;

private:
    void onRunningChanged(bool running);
    void onSlotStarted(int slotUtc, const QString& band, double dialMhz, bool decoding);
    void onDecoded(const Ft8PocDecode& decode);
    void onStageFinished(int slotUtc, int stage, int decodes, double startS, double doneS);
    int endOfSlot(int slotUtc) const;
    int addRow(int row, const QStringList& cells, bool header, bool cq);   // returns the row after trimming
    int trimRows();                                                        // returns rows removed

    Ft8Jt9PocModel* m_model{nullptr};
    QPushButton* m_startBtn{nullptr};
    QComboBox* m_mode{nullptr};
    QLabel* m_sliceLabel{nullptr};
    QLabel* m_status{nullptr};
    QLabel* m_output{nullptr};
    QTableWidget* m_table{nullptr};

    struct SlotHeader {
        int row = -1;
        QString base;       // "23:24:00 · FT8 · 20m"
        QString stages;     // "41: 35 @13.0 s · 50: +5 @15.7 s"
    };
    QHash<int, SlotHeader> m_headers;   // by slot hhmmss
};

} // namespace AetherSDR

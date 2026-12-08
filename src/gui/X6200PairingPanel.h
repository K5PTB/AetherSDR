#pragma once

#include <QHash>
#include <QPointer>
#include <QString>
#include <QVariantMap>
#include <QWidget>

class QLabel;
class QLineEdit;
class QPushButton;

namespace AetherSDR {

class IRadioBackend;
class RadioModel;

// The X6200's Panel pairing (docs/x6200-panel-controls.md section 7), on the
// connection panel's card for the connected radio. Not paired: a note, the code
// field and Pair. Pair with the field empty asks the radio to show a 6-digit
// code; Pair with the six digits completes the pairing. Paired: a note and
// Unpair. Pairing never transmits.
//
// Talks to the backend only through invokeExtension("x6200", ...) and its
// extensionResult / extensionError / extensionStatus signals, filtered by its own
// request ids; never sees or shows the token (the backend does not send it up).
// Shown by the connection panel only while an X6200 is the connected radio.
class X6200PairingPanel : public QWidget {
    Q_OBJECT

public:
    explicit X6200PairingPanel(RadioModel* model, QWidget* parent = nullptr);

    // What the last status said: connected to an X6200 that has accepted our pairing.
    [[nodiscard]] bool isPaired() const { return m_connected && m_paired; }

signals:
    // The panel's height changes with its state: the card refits.
    void layoutChanged();
    // Every status from the radio's backend (connected false when there is none).
    void pairingStateChanged(bool connected, bool paired);
    // The operator pressed Pair.
    void pairingStarted();

private:
    void bindBackend();
    void send(const QString& verb, const QVariant& arg = {});
    void applyStatus(const QVariantMap& fields);
    void onResult(const QString& verb, const QVariantMap& result);
    void onError(const QString& verb, const QString& reason);
    void showMessage(const QString& text, bool error);
    void updateState();
    void pairClicked();
    void confirmUnpair();

    QPointer<RadioModel> m_model;
    QPointer<IRadioBackend> m_backend;
    QHash<quint64, QString> m_pending;    // our request ids -> verb
    bool m_connected = false;
    bool m_paired = false;
    bool m_codeShown = false;             // the radio was asked to show a code

    QLabel* m_noteLabel{nullptr};
    QWidget* m_pairRow{nullptr};
    QLineEdit* m_codeEdit{nullptr};
    QPushButton* m_pairBtn{nullptr};
    QPushButton* m_unpairBtn{nullptr};
    QLabel* m_messageLabel{nullptr};
};

}  // namespace AetherSDR

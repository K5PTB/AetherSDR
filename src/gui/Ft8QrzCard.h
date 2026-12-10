#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the QRZ lookup card of the FT8 window, bottom right. It shows what
// AetherSDR's CallsignLookupService knows of the QSO partner: call, name, location, grid with distance and
// bearing, licence class, the photo and a link to the station's QRZ page. It is a view: the panel decides
// when a lookup is made and feeds the service's answers in, so a test feeds it directly and nothing here
// reaches the network. Without credentials or on a failure it shows one quiet line, never a dialog.

#include "core/CallsignInfo.h"

#include <QFrame>
#include <QJsonObject>
#include <QString>

class QLabel;

namespace AetherSDR {

class Ft8QrzCard : public QFrame {
    Q_OBJECT
public:
    enum class State { Empty, Looking, Info, Prefix, Failed, Simulated };

    explicit Ft8QrzCard(QWidget* parent = nullptr);

    State state() const { return m_state; }
    // The call the card is about (empty: nothing).
    QString call() const { return m_call; }

    void clear();
    void showLooking(const QString& call);
    // A call heard only in a simulated decode: no lookup is made, and the card says so.
    void showSimulated(const QString& call);
    void showInfo(const CallsignInfo& info, bool fromCache);
    void showFailed(const QString& call, const QString& message);
    void setPhoto(const QString& call, const QString& imagePath);

    // The bridge's `qrz` object: call, name, location, grid (never the e-mail).
    QJsonObject toJson() const;

    // The card's text as shown, for tests and the bridge.
    QString nameText() const;
    QString locationText() const;
    QString gridText() const;
    QString classText() const;
    QString noteText() const;
    QString linkText() const;
    bool hasPhoto() const;

private:
    void setNote(const QString& text);
    void setPlainRows(bool visible);

    State m_state = State::Empty;
    QString m_call;
    QString m_name;
    QString m_location;
    QString m_grid;
    QString m_class;
    QLabel* m_callLabel{nullptr};
    QLabel* m_nameLabel{nullptr};
    QLabel* m_locationLabel{nullptr};
    QLabel* m_gridLabel{nullptr};
    QLabel* m_classLabel{nullptr};
    QLabel* m_noteLabel{nullptr};
    QLabel* m_linkLabel{nullptr};
    QLabel* m_photoLabel{nullptr};
};

} // namespace AetherSDR

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the QRZ lookup card of the FT8 window, bottom right. It shows what
// AetherSDR's CallsignLookupService knows of the QSO partner: call, name, location, grid, license class
// and a link to the station's QRZ page. What the window itself knows fills the rest, with no QRZ record: the
// country and continent from cty.dat, the DX Grid box's grid, and at the bottom the azimuth and distance from My
// Grid to it (the panel works them out: setLocal). It is a view: the panel decides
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
    enum class State { Empty, Looking, Info, Prefix, Failed, Simulated, Local };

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
    // No lookup at all (none is wired): the call and what the window knows of it.
    void showLocal(const QString& call);
    // What the window knows, whatever the lookup says: "United States · NA", the DX Grid box's grid, and the
    // "Az 46° · 1402 km" line. The country line gives way to QRZ's address, and QRZ's grid to a grid in the box.
    void setLocal(const QString& country, const QString& grid, const QString& azimuthDistance);
    // The grid of the QRZ record (empty: none, or no record).
    QString qrzGrid() const { return m_state == State::Info ? m_grid : QString(); }

    // The bridge's `qrz` object: call, name, location, grid (never the e-mail).
    QJsonObject toJson() const;

    // The card's text as shown, for tests and the bridge.
    QString nameText() const;
    QString locationText() const;
    QString gridText() const;
    QString azimuthText() const;
    QString classText() const;
    QString noteText() const;
    QString linkText() const;

private:
    void setNote(const QString& text);
    void refreshRows();

    State m_state = State::Empty;
    QString m_call;
    QString m_name;
    QString m_location;
    QString m_grid;
    QString m_class;
    QString m_localLocation;   // country and continent, from cty.dat
    QString m_localGrid;       // the DX Grid box
    QString m_localAz;         // "Az 46° · 1402 km"
    QLabel* m_callLabel{nullptr};
    QLabel* m_nameLabel{nullptr};
    QLabel* m_locationLabel{nullptr};
    QLabel* m_gridLabel{nullptr};
    QLabel* m_classLabel{nullptr};
    QLabel* m_azLabel{nullptr};
    QLabel* m_noteLabel{nullptr};
    QLabel* m_linkLabel{nullptr};
};

} // namespace AetherSDR

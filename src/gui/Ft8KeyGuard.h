// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), transmit: in the FT8 window the app-wide Space (PTT hold) and T
// (MOX toggle) keys do nothing. MainWindow's application-level event filter keys PTT on Space for any
// window, whatever has focus except a text box, and T is the MOX toggle; neither may reach the radio
// from a window whose own Enable Tx and Tune are the ways to transmit.
//
// This is an application event filter installed AFTER MainWindow's (Qt runs the last installed first),
// so it sees the key first and MainWindow's filter never does. It consumes Space and T (press, release
// and the ShortcutOverride a QShortcut waits for) unless a text box has focus, where they are typing:
// MainWindow does nothing with them there either. Other windows are untouched. No Q_OBJECT: there are
// no signals or slots, so it needs no moc.

#include <QApplication>
#include <QComboBox>
#include <QEvent>
#include <QKeyEvent>
#include <QLineEdit>
#include <QObject>
#include <QPlainTextEdit>
#include <QPointer>
#include <QTextEdit>
#include <QAbstractSpinBox>
#include <QWidget>

namespace AetherSDR {

class Ft8KeyGuard : public QObject {
public:
    explicit Ft8KeyGuard(QWidget* window) : QObject(window), m_window(window) {}

    // A bare Space or T: the keys MainWindow binds to PTT hold and MOX toggle. (Alt+T is this window's
    // own Tune toggle, Shift+T is a different key.)
    static bool isGuardedKey(const QKeyEvent* e)
    {
        return (e->key() == Qt::Key_Space || e->key() == Qt::Key_T)
               && !(e->modifiers() & ~Qt::KeypadModifier);
    }

    // The same test as MainWindow's textEntryCaptured(): a box that takes text.
    static bool takesText(const QWidget* w)
    {
        if (!w) {
            return false;
        }
        if (const auto* combo = qobject_cast<const QComboBox*>(w)) {
            return combo->isEditable();
        }
        return qobject_cast<const QLineEdit*>(w) || qobject_cast<const QTextEdit*>(w)
               || qobject_cast<const QPlainTextEdit*>(w) || qobject_cast<const QAbstractSpinBox*>(w);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override
    {
        const QEvent::Type t = event->type();
        if (t != QEvent::KeyPress && t != QEvent::KeyRelease && t != QEvent::ShortcutOverride) {
            return false;
        }
        const auto* w = qobject_cast<const QWidget*>(watched);
        if (!m_window || !w || w->window() != m_window) {
            return false;
        }
        auto* key = static_cast<QKeyEvent*>(event);
        if (!isGuardedKey(key) || takesText(w) || takesText(QApplication::focusWidget())) {
            return false;
        }
        // An accepted ShortcutOverride tells Qt no shortcut takes the key; the press that follows is eaten
        // here too, so the focused button does not click on Space either.
        event->accept();
        return true;
    }

private:
    QPointer<QWidget> m_window;
};

} // namespace AetherSDR

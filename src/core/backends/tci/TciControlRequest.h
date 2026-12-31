#pragma once

#include <QObject>
#include <QTimer>

#include <functional>
#include <optional>
#include <utility>

namespace AetherSDR::tci {

// One control's outstanding request. A TCI server answers a setting with its own value, in
// its own time, and says nothing when it refuses, so a request is held until the server
// reports it or the settle time passes; then the caller shows the server's value again.
// A dragged control sends at most one command per window, the latest value last.
template <typename T>
class ControlRequest {
public:
    // send: false when nothing went out. unanswered: the request is over without the
    // server having taken it; timedOut is false when it could not even be sent.
    void init(QObject* owner, int windowMs, std::function<bool(const T&)> send,
              std::function<void(bool timedOut)> unanswered)
    {
        m_send = std::move(send);
        m_unanswered = std::move(unanswered);
        m_window.setSingleShot(true);
        m_window.setInterval(windowMs);
        m_settle.setSingleShot(true);
        QObject::connect(&m_window, &QTimer::timeout, owner, [this] {
            if (m_queued) { transmit(*std::exchange(m_queued, std::nullopt)); }
        });
        QObject::connect(&m_settle, &QTimer::timeout, owner, [this] { fail(true); });
    }

    void ask(const T& value, int settleMs)
    {
        m_asked = value;
        m_settle.start(settleMs);
        if (m_window.isActive()) {
            m_queued = value;
            return;
        }
        transmit(value);
    }

    [[nodiscard]] bool pending() const { return m_asked.has_value(); }
    [[nodiscard]] const std::optional<T>& asked() const { return m_asked; }
    // The server reports what was asked. A newer value still waiting for its window
    // keeps the request open.
    bool confirm()
    {
        if (!m_asked || m_queued) { return false; }
        m_asked.reset();
        m_settle.stop();
        return true;
    }
    // The server answered with another value. The request ends after `ms` instead of the
    // whole settle time, unless a newer value is asked for meanwhile.
    void settleWithin(int ms)
    {
        if (m_asked && !m_queued && m_settle.remainingTime() > ms) { m_settle.start(ms); }
    }
    void clear()
    {
        m_asked.reset();
        m_queued.reset();
        m_settle.stop();
        m_window.stop();
    }

private:
    void transmit(const T& value)
    {
        if (!m_send(value)) {
            fail(false);
            return;
        }
        m_window.start();
    }
    void fail(bool timedOut)
    {
        m_asked.reset();
        m_queued.reset();
        m_settle.stop();
        m_unanswered(timedOut);
    }

    std::function<bool(const T&)> m_send;
    std::function<void(bool)> m_unanswered;
    std::optional<T> m_asked;
    std::optional<T> m_queued;
    QTimer m_window;
    QTimer m_settle;
};

}  // namespace AetherSDR::tci

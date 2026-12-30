#include "gui/ControlAvailabilityRegistry.h"

#include "core/ThemeManager.h"
#include "models/RadioModel.h"

#include <QAction>
#include <QEvent>
#include <QSignalBlocker>
#include <QStringList>
#include <QVariant>

#include <functional>

namespace AetherSDR {

namespace {

// The doctrine's two treatments, read from the theme rather than hard-coded so
// a user theme can restate them. Both tokens ship in default-dark and
// default-light; see docs/style/theme-style-guide.md §"Three-state controls"
// for the measured contrast and the honest note about the light theme.
QString treatmentToken(ControlAvailability state)
{
    switch (state) {
        case ControlAvailability::Unavailable:
            return QStringLiteral("color.control.unavailable");
        case ControlAvailability::Inactive:
            return QStringLiteral("color.control.inactive");
        case ControlAvailability::Active:
            return {};
    }
    return {};
}

// The registry holds a text channel only while it shows text of its own there,
// as {own, shown} on the control, so a re-created registry finds it too. Text
// the owner wrote since the last apply is its own text (read via `ownOf` if
// given) and comes back on release. An empty `wanted` releases, so an empty
// reason cannot blank the own text.
template <typename Set>
void applyText(QObject* control, const char* key, const QString& current,
               const std::function<QString(const QString& own)>& wanted, Set set,
               const std::function<QString()>& ownOf = {})
{
    const QStringList hold = control->property(key).toStringList();
    const bool held = hold.size() == 2;
    const bool fromHold = held && current == hold.at(1);
    QString own = fromHold ? hold.at(0) : current;
    const QString want = wanted(own);
    if (!fromHold && ownOf && (held || !want.isEmpty())) {
        own = ownOf();
    }
    if (want.isEmpty()) {
        if (held) {
            set(own);
            control->setProperty(key, QVariant());
        }
        return;
    }
    if (current != want) {
        set(want);
    }
    const QStringList next{own, want};
    if (hold != next) {
        control->setProperty(key, next);
    }
}

// The inactive announcement is appended to the control's own description, so
// the state is announced without losing what the control is.
QString withInactivePhrase(const QString& own)
{
    const QString phrase = QObject::tr("Available, not currently active");
    const QString base = own.trimmed();
    if (base.isEmpty()) {
        return phrase;
    }
    const QChar last = base.back();
    const bool closed = last == u'.' || last == u'!' || last == u'?';
    return base + (closed ? QStringLiteral(" ") : QStringLiteral(". ")) + phrase;
}

class ActionChangeProbe final : public QObject {
public:
    bool changed() const { return m_changed; }

protected:
    bool eventFilter(QObject*, QEvent* event) override
    {
        if (event->type() == QEvent::ActionChanged) {
            m_changed = true;
            return true;
        }
        return false;
    }

private:
    bool m_changed = false;
};

// Clearing an explicit tooltip sends ActionChanged even when it matches the
// text-derived default. Suppress the probe's events and signals so consumers
// see only the registry's final text, including when signals were already blocked.
QString explicitToolTip(QAction* action)
{
    const QString shown = action->toolTip();
    const QSignalBlocker blocker(action);
    ActionChangeProbe probe;
    action->installEventFilter(&probe);
    action->setToolTip(QString());
    if (probe.changed()) {
        action->setToolTip(shown);
        return shown;
    }
    return QString();
}

constexpr char kToolTipHold[] = "aetherAvailabilityToolTip";
constexpr char kDescriptionHold[] = "aetherAvailabilityDescription";

}  // namespace

ControlAvailabilityRegistry::ControlAvailabilityRegistry(RadioModel& model, QObject* parent)
    : QObject(parent)
    , m_model(model)
{
    // ONE subscription for every registered control, which is the point: the
    // per-site lambdas this replaces had undefined ordering between them.
    connect(&m_model, &RadioModel::capabilitiesChanged, this,
            [this](bool connected, const RadioCapabilities& caps) {
                applyAll(connected, caps);
            });
}

ControlAvailabilityRegistry::~ControlAvailabilityRegistry()
{
    for (SavedState& saved : m_saved) {
        restoreSaved(saved);
    }
}

void ControlAvailabilityRegistry::registerRestriction(QWidget* widget, QString reason,
                                                     AvailabilityPredicate available, RestrictionReason reasonFor)
{
    if (!widget || !available) {
        return;
    }
    Entry entry;
    entry.widget = widget;
    entry.reason = std::move(reason);
    entry.available = std::move(available);
    entry.restrictionOnly = true;
    entry.reasonFor = std::move(reasonFor);
    m_entries.push_back(entry);
    applyOne(m_entries.last(), m_model.isConnected(), m_model.backendCapabilities());
}

void ControlAvailabilityRegistry::registerReceiveLock(QWidget* widget, QString controlName)
{
    if (!widget) {
        return;
    }
    const bool connected = m_model.isConnected();
    const RadioCapabilities caps = m_model.backendCapabilities();
    for (Entry& e : m_entries) {
        if (e.widget == widget && !e.restrictionOnly && !e.action) {
            e.lockName = std::move(controlName);
            applyOne(e, connected, caps);
            return;
        }
    }
    Entry entry;
    entry.widget = widget;
    entry.lockName = std::move(controlName);
    entry.available = [](bool, const RadioCapabilities&) { return true; };
    entry.restrictionOnly = true;
    m_entries.push_back(entry);
    applyOne(m_entries.last(), connected, caps);
}

void ControlAvailabilityRegistry::restoreSaved(SavedState& saved)
{
    if (QWidget* widget = saved.widget) {
        widget->setEnabled(saved.enabled);
        widget->setToolTip(saved.toolTip);
        widget->setAccessibleDescription(saved.description);
        ThemeManager::instance().setWidgetForegroundToken(widget, {});
    }
}

// Several restriction entries may share a widget. The widget is held while any
// of them restricts, its own state is saved once, on the first hold, and the
// receive lock's reason is the one shown.
void ControlAvailabilityRegistry::reconcileRestrictions(QWidget* widget)
{
    const Entry* shown = nullptr;
    for (const Entry& e : m_entries) {
        if (e.restrictionOnly && e.widget == widget && e.restricted
            && (!shown || (!e.lockName.isEmpty() && shown->lockName.isEmpty()))) {
            shown = &e;
        }
    }
    int savedAt = -1;
    for (int i = 0; i < m_saved.size(); ++i) {
        if (m_saved.at(i).widget == widget) {
            savedAt = i;
        }
    }
    if (!shown) {
        if (savedAt >= 0) {
            restoreSaved(m_saved[savedAt]);
            m_saved.removeAt(savedAt);
        }
        return;
    }
    if (savedAt < 0) {
        // Inherited parent disablement must not become a permanent explicit
        // disablement after the receive restriction lifts.
        m_saved.push_back({widget, !widget->testAttribute(Qt::WA_ForceDisabled),
                           widget->toolTip(), widget->accessibleDescription()});
    }
    widget->setEnabled(false);
    widget->setToolTip(shown->shownReason);
    widget->setAccessibleDescription(shown->shownReason);
    ThemeManager::instance().setWidgetForegroundToken(
        widget, treatmentToken(ControlAvailability::Unavailable));
}

void ControlAvailabilityRegistry::registerWidget(QWidget* widget,
                                                 QString reason,
                                                 AvailabilityPredicate available,
                                                 EngagedPredicate engaged,
                                                 bool availableWhenDisconnected)
{
    if (!widget || !available) {
        return;
    }
    Entry entry;
    entry.widget = widget;
    entry.availableWhenDisconnected = availableWhenDisconnected;
    entry.reason = std::move(reason);
    entry.available = std::move(available);
    entry.engaged = std::move(engaged);
    m_entries.push_back(entry);
    // APPLIED IMMEDIATELY. A widget built after the connect edge would otherwise
    // sit in its constructor's state until the next capabilitiesChanged, which
    // on a settled session may never come — the lazy-widget bug this replaces.
    applyOne(m_entries.last(), m_model.isConnected(), m_model.backendCapabilities());
}

void ControlAvailabilityRegistry::registerAction(QAction* action,
                                                 QString reason,
                                                 AvailabilityPredicate available,
                                                 EngagedPredicate engaged)
{
    if (!action || !available) {
        return;
    }
    Entry entry;
    entry.action = action;
    entry.reason = std::move(reason);
    entry.available = std::move(available);
    entry.engaged = std::move(engaged);
    m_entries.push_back(entry);
    applyOne(m_entries.last(), m_model.isConnected(), m_model.backendCapabilities());
}

void ControlAvailabilityRegistry::refreshEngaged()
{
    refreshWithCapabilities(m_model.backendCapabilities());
}

void ControlAvailabilityRegistry::refreshWithCapabilities(const RadioCapabilities& caps)
{
    applyAll(m_model.isConnected(), caps);
}

void ControlAvailabilityRegistry::applyAll(bool connected, const RadioCapabilities& caps)
{
    pruneDead();
    for (Entry& entry : m_entries) {
        applyOne(entry, connected, caps);
    }
}

void ControlAvailabilityRegistry::applyOne(Entry& entry,
                                           bool connected,
                                           const RadioCapabilities& caps)
{
    const QString lockReason = connected && !entry.lockName.isEmpty()
        && !caps.receiveControlsLockedReason.isEmpty()
        ? caps.receiveControlsLockedReason.arg(entry.lockName) : QString();
    // Preserve the historical disconnected treatment unless a control explicitly
    // requires a live receiver (for example observed broadcast-FM settings).
    const bool available = lockReason.isEmpty()
        && (connected ? entry.available(connected, caps) : entry.availableWhenDisconnected);
    const bool engaged = connected && available && entry.engaged && entry.engaged();
    entry.state = !available   ? ControlAvailability::Unavailable
                : engaged      ? ControlAvailability::Active
                               : ControlAvailability::Inactive;
    // The lock's sentence is the reason while it holds; otherwise the fixed one.
    const QString reason = lockReason.isEmpty() ? entry.reason : lockReason;

    if (entry.restrictionOnly) {
        // What this entry shows while it holds the widget: the lock's sentence, else
        // the reason computed from the capabilities, else the fixed one.
        const QString computed = entry.reasonFor ? entry.reasonFor(caps) : QString();
        entry.shownReason = !lockReason.isEmpty() ? lockReason
                          : !computed.isEmpty()   ? computed
                                                  : entry.reason;
        entry.restricted = !available;
        if (QWidget* widget = entry.widget) {
            reconcileRestrictions(widget);
        }
        return;
    }

    const bool unavailable = entry.state == ControlAvailability::Unavailable;
    const auto reasonOnly = [&](const QString&) {
        return unavailable ? reason : QString();
    };

    if (QWidget* w = entry.widget) {
        // ENABLED STATE, NOT VISIBILITY. The doctrine's whole point: the control
        // keeps its place in the layout so the operator can see the radio cannot
        // do this, rather than wondering where the control went.
        w->setEnabled(!unavailable);
        // The reason rides on BOTH channels: a tooltip is help text, not the
        // description a screen reader announces (#4896). Inactive is appended to
        // the widget's own description.
        applyText(w, kToolTipHold, w->toolTip(), reasonOnly,
                  [w](const QString& text) { w->setToolTip(text); });
        applyText(w, kDescriptionHold, w->accessibleDescription(),
            [&](const QString& own) {
                if (unavailable) {
                    return reason;
                }
                return entry.state == ControlAvailability::Inactive
                    ? withInactivePhrase(own) : QString();
            },
            [w](const QString& text) { w->setAccessibleDescription(text); });
        ThemeManager::instance().setWidgetForegroundToken(w, treatmentToken(entry.state));
    }
    if (QAction* a = entry.action) {
        a->setEnabled(!unavailable);
        // An action with no tooltip of its own is held as null and released to
        // follow its text, also when the text changed meanwhile.
        applyText(a, kToolTipHold, a->toolTip(), reasonOnly,
                  [a](const QString& text) { a->setToolTip(text); },
                  [a] { return explicitToolTip(a); });
        // QAction has no accessibleDescription; Qt exposes the status tip to
        // accessibility clients. Only the reason goes there: it also shows in
        // the status bar on hover, and describing every entry would flood it.
        applyText(a, kDescriptionHold, a->statusTip(), reasonOnly,
                  [a](const QString& text) { a->setStatusTip(text); });
    }
}

void ControlAvailabilityRegistry::pruneDead()
{
    m_entries.removeIf([](const Entry& e) {
        return e.widget.isNull() && e.action.isNull();
    });
    m_saved.removeIf([](const SavedState& s) { return s.widget.isNull(); });
}

ControlAvailability ControlAvailabilityRegistry::stateOf(const QWidget* widget) const
{
    for (const Entry& e : m_entries) {
        if (e.widget == widget) {
            return e.state;
        }
    }
    return ControlAvailability::Unavailable;
}

ControlAvailability ControlAvailabilityRegistry::stateOf(const QAction* action) const
{
    for (const Entry& e : m_entries) {
        if (e.action == action) {
            return e.state;
        }
    }
    return ControlAvailability::Unavailable;
}

}  // namespace AetherSDR

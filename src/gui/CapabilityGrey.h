#pragma once

// Grey a control the connected radio does not offer, with the reason on both the
// tooltip and the accessible description (three-state doctrine: dimmed, never
// hidden). For widgets that have no ControlAvailabilityRegistry. The widget's
// own enabled state and texts are saved on the first grey and restored when it
// lifts, so a control the radio does offer is exactly as it was. Idempotent.

#include <QPushButton>
#include <QString>
#include <QWidget>

namespace AetherSDR {

inline void setCapabilityGrey(QWidget* widget, bool grey, const QString& reason)
{
    if (!widget) {
        return;
    }
    const bool greyed = widget->property("capabilityGrey").toBool();
    if (grey) {
        if (!greyed) {
            widget->setProperty("capabilityGreyEnabled", widget->isEnabled());
            widget->setProperty("capabilityGreyTip", widget->toolTip());
            widget->setProperty("capabilityGreyDescription", widget->accessibleDescription());
            widget->setProperty("capabilityGrey", true);
        }
        widget->setEnabled(false);
        widget->setToolTip(reason);
        widget->setAccessibleDescription(reason);
    } else if (greyed) {
        widget->setProperty("capabilityGrey", false);
        widget->setToolTip(widget->property("capabilityGreyTip").toString());
        widget->setAccessibleDescription(widget->property("capabilityGreyDescription").toString());
        widget->setEnabled(widget->property("capabilityGreyEnabled").toBool());
    }
}

}  // namespace AetherSDR

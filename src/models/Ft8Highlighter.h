#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the one classifier behind the Colors
// page. A decoded message, the band and the worked-before indexes go in; the
// colours of its highlight come out, to be used by the decode tables, the map
// markers and the waterfall labels alike.
//
// It follows WSJT-X v3.0.2 (widgets/displaytext.cpp appendWorkedB4(),
// displayDecodedText() and set_colours()):
//  - only CQ / CQDX / QRZ messages, and 73 / RR73 messages when "Highlight also
//    messages with 73 or RR73" is on, get the worked-before, LoTW and CQ rules;
//    and those rules only apply while "Show DXCC entity and worked before
//    status" is on (the Decode Lists page), as in WSJT-X;
//  - the colours are composed in priority order: the foreground comes from the
//    highest-priority matching rule that has one, the background likewise, so a
//    LoTW rule with only a foreground tints the text of a CQ row;
//  - a message to my call then takes the "My Call" rule, one that mentions my
//    call elsewhere the "Transmitted message" rule, over those colours.

#include "models/Ft8PocConfig.h"

#include <QDate>
#include <QString>

namespace AetherSDR {

class CtyDatParser;
class DxccWorkedStatus;
class Ft8LotwUsers;

struct Ft8HighlightContext {
    QString myCall;                          // as typed (a compound call is matched by its base call too)
    QString band;                            // "20m"; empty: any band
    QString modeGroup = QStringLiteral("DATA");   // what FT8 is in the log's terms
    const DxccWorkedStatus* worked = nullptr;     // null: an empty log, everything is new
    const CtyDatParser* cty = nullptr;       // null: no entity is known, so none is new
    const Ft8LotwUsers* lotw = nullptr;
    bool workedBeforeRules = true;           // Decode Lists "Show DXCC entity and worked before status"
    QDate today = QDate::currentDate();
};

struct Ft8Highlight {
    bool matched = false;     // some enabled rule applied
    QString key;              // the highest-priority rule that applied (Ft8PocConfig::Highlight::ruleKeys())
    int priority = -1;        // its index in the rule list; -1 when unmatched
    QString foreground;       // "#rrggbb", empty: unset
    QString background;       // "#rrggbb", empty: unset

    // The colour for a map marker or a waterfall label: the background, or the
    // foreground when there is none; empty when nothing applied.
    QString markerColor() const { return !background.isEmpty() ? background : foreground; }
};

class Ft8Highlighter {
public:
    static Ft8Highlight classify(const QString& message, const Ft8PocConfig::Highlight& cfg,
                                 const Ft8HighlightContext& ctx);

    // WSJT-X's "Include extra WAE entities" off: those entities show under the
    // DXCC entity they belong to (displaytext.cpp, the countryName.replace calls).
    static QString countryName(const QString& entity, bool includeWae);
};

} // namespace AetherSDR

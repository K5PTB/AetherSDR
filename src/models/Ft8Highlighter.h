// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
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
//  - not in WSJT-X: with Highlight::allFromStation on, those worked-before and LoTW rules judge
//    the SENDER of any message (not a hashed <...> one), not only of those; the grid rules
//    still need a grid in the message and "CQ in message" stays CQ-only (Ft8Alerts reuses
//    matchedKeys, so alerts follow the same eligibility);
//  - unlike WSJT-X there is no composition of a foreground and a background:
//    each rule has ONE colour and the first enabled matching rule, in priority
//    order, decides alone (a waterfall label and a map marker can show only one);
//  - the Filters page's highlight items (worked before on band, worked today,
//    the Ignore List, Territory 1-4, Whitelist entries) are rules BEFORE those
//    16 by default and apply to any message, by its sender
//    (Ft8DecodeFilter::highlightKeys); WSJT-X applies its menu highlights after
//    decode highlighting, so they win;
//  - a HighlightCallsign request from a UDP server (Ft8UdpServer) is a rule of its own, above all
//    the others, as in WSJT-X (displaytext.cpp highlight_callsign: it recolours the text after
//    the decode's own colours): a callsign or grid among the message's words gets the request's
//    colour, the background if it sent one, else the foreground (one colour, no pair), the latest
//    request for a word winning; a "last period only" request applies to that period's decodes;
//  - a message to my call matches the "My Call" rule, one that mentions my call
//    elsewhere the "Transmitted message" rule, judged by the rule order like
//    the rest: no exception, so an enabled "worked before" beats My Call (Paul,
//    2026-12-09).

#include "models/Ft8PocConfig.h"

#include <QColor>
#include <QDate>
#include <QSet>
#include <QString>

namespace AetherSDR {

class CtyDatParser;
class DxccWorkedStatus;
class Ft8LotwUsers;

// One HighlightCallsign request, reduced to the one colour this tool draws.
struct Ft8ExternalHighlight {
    QString word;             // a callsign or grid, as sent
    QString color;            // "#rrggbb"
    bool lastPeriodOnly = false;
    qint64 slotStartMs = 0;   // lastPeriodOnly: the slot whose decodes it applies to
    bool operator==(const Ft8ExternalHighlight&) const = default;
};

struct Ft8HighlightContext {
    QString myCall;                          // as typed (a compound call is matched by its base call too)
    QString band;                            // "20m"; empty: any band
    // The mode "Highlight by Mode" compares with the log's (WSJT-X: the current mode, FT8 or FT4, against each
    // logged QSO's MODE / SUBMODE, logbook.cpp:35, WorkedBefore.cpp:340).
    QString modeGroup = QStringLiteral("FT8");
    const DxccWorkedStatus* worked = nullptr;     // null: an empty log, everything is new
    const CtyDatParser* cty = nullptr;       // null: no entity is known, so none is new
    const Ft8LotwUsers* lotw = nullptr;
    const Ft8PocConfig::Filters* filters = nullptr;   // the Filters menu's highlight rules; null: none apply
    bool workedBeforeRules = true;           // Decode Lists "Show DXCC entity and worked before status"
    QDate today = QDate::currentDate();
    const QList<Ft8ExternalHighlight>* external = nullptr;   // null: none
    qint64 slotStartMs = 0;                  // the decode's slot, for a last-period-only request
};

struct Ft8Highlight {
    bool matched = false;     // some enabled rule applied
    QString key;              // the highest-priority rule that applied (Ft8PocConfig::Highlight::ruleKeys())
    int priority = -1;        // its index in the rule list; -1 when unmatched; kExternalPriority for a UDP request
    QString color;            // the winning rule's "#rrggbb"; empty when unmatched
    bool external = false;    // a UDP request decided: key is kExternalKey, priority kExternalPriority
};

class Ft8Highlighter {
public:
    // A UDP request outranks every rule, so it sorts before index 0.
    static constexpr int kExternalPriority = -2;
    static inline const QString kExternalKey = QStringLiteral("external");
    static constexpr int kMaxExternal = 200;   // WSJT-X suggests no more than about a hundred

    // Applies one HighlightCallsign request to the list (DisplayText::highlight_callsign): an
    // empty word, " " or "0" is ignored; "CLEARALL!" empties the list; both colours invalid
    // removes the word's entry; otherwise the word's entry is replaced (the background colour if
    // valid, else the foreground). `slotStartMs` is the latest period, for a last-period-only
    // request; such entries of older periods are dropped as they can never match again.
    static void applyExternal(QList<Ft8ExternalHighlight>& list, const QString& word,
                              const QColor& background, const QColor& foreground, bool lastPeriodOnly,
                              qint64 slotStartMs);

    static Ft8Highlight classify(const QString& message, const Ft8PocConfig::Highlight& cfg,
                                 const Ft8HighlightContext& ctx);

    // Every rule key that applies to the message (Ft8PocConfig::Highlight::ruleKeys()), whether
    // or not its rule is enabled: classify() picks among them, and the alerts (Ft8Alerts) have
    // their own switches. A UDP HighlightCallsign request is not a key.
    static QSet<QString> matchedKeys(const QString& message, const Ft8PocConfig::Highlight& cfg,
                                     const Ft8HighlightContext& ctx);

    // WSJT-X's "Include extra WAE entities" off: those entities show under the
    // DXCC entity they belong to (displaytext.cpp, the countryName.replace calls).
    // The colour as drawn on `background`: when its WCAG contrast ratio is below
    // kMinContrast the HSL lightness moves away from the background (keeping hue
    // and saturation) until it reaches it, or as far as it can go. A colour that
    // already reads is returned unchanged.
    static constexpr double kMinContrast = 3.0;
    static QColor readable(const QColor& color, const QColor& background);
    static double contrastRatio(const QColor& a, const QColor& b);

    static QString countryName(const QString& entity, bool includeWae);
};

} // namespace AetherSDR

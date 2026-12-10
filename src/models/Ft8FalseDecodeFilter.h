#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the "Reduce false decodes" rules, written
// to WSJT-X v3.0.2's behaviour (mainwindow.cpp, FDR steps 1 and 2, and the
// ALLCALL7.TXT check), for the single-threaded decoder with no special operating
// activity. Pure: it judges one line of jt9's output as printed, e.g.
//   "235615 -17  0.3 1844 ~  CQ N0ASN DM79"
// Dropped decodes are only hidden from the display; the tsv log keeps them.

#include "Ft8Mode.h"

#include <QString>

namespace AetherSDR {

class Ft8FalseDecodeFilter {
public:
    // The callsign database WSJT-X ships as ALLCALL7.TXT, as one text (WSJT-X
    // searches it as a substring). Empty means not available: the SNR < -20
    // callsign check is then skipped, the other rules still apply.
    void setAllCall(const QString& text) { m_allCall = text; }
    bool hasAllCall() const { return !m_allCall.isEmpty(); }

    // ALLCALL7.TXT sits next to the jt9 program in use.
    static QString allCallPathFor(const QString& jt9Path);
    // Reads that file, once per path (a missing file is logged once, not per
    // decode). Returns hasAllCall().
    bool loadAllCallFor(const QString& jt9Path);

    // True when the decode should not be shown. WSJT-X applies FDR step 1 with
    // no special operating activity whatever the menu says (mainwindow.cpp
    // ~6188); "Reduce false decodes" adds step 2 and the ALLCALL7 check, both
    // for FT8 only (m_mode=="FT8" in their conditions): FT4 gets step 1 alone.
    bool shouldDrop(const QString& line, bool reduceFalseDecodes, Ft8Mode mode = Ft8Mode::Ft8) const;

private:
    QString m_allCall;
    QString m_loadedFor;   // the jt9 path whose directory was last tried
    bool m_tried = false;
};

} // namespace AetherSDR

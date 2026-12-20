// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9), item 14: the Special Operating Activities that use FT8 / FT4 messages and
// the rules around them, from WSJT-X 3.0.2: NA VHF, EU VHF, ARRL Field Day, FT Roundup messages (WSJT-X's "RTTY"),
// WW Digi and ARRL Digi. Item 15 adds Fox and Hound (the FT8 DXpedition mode, regular, not SuperFox): they are
// activities here but not contests (isContest()). SuperFox and Q65 Pileup are not activities here. Pure: no
// widgets, no settings, no files.
//
//   the activity ids        Configuration.hpp:318 (the ids are WSJT-X's, so a stored value is portable)
//   the indicator's names   mainwindow.cpp:11111-11118, 15310-15317 ("labDXped")
//   Tx1 elided, serial box  mainwindow.cpp:8238-8253, 10793-10799
//   nexp_decode             mainwindow.cpp:5492-5496
//   the exchange at log     mainwindow.cpp:10556-10590 (on_logQSOButton_clicked)
//   LogQSO::accept         logqso.cpp:379-426 (the grid / report rewrites and the validation)
//   the comments text      logqso.cpp:296-345
//   the exchange boxes     Configuration.cpp:227-293 (validators), 4732-4750 (editingFinished)

#include "models/Ft8PocConfig.h"

#include <QString>

namespace AetherSDR {

struct Ft8LogQso;

// WSJT-X's SpecialOperatingActivity ids (NONE, NA_VHF, EU_VHF, FIELD_DAY, RTTY, WW_DIGI, FOX, HOUND,
// ARRL_DIGI, Q65_PILEUP), the ones this tool has.
enum class Ft8SpecOp { None = 0, NaVhf = 1, EuVhf = 2, FieldDay = 3, Rtty = 4, WwDigi = 5, Fox = 6, Hound = 7, ArrlDigi = 8 };

namespace Ft8Contest {

// Configuration::special_op_id (Configuration.cpp:1636): the activity, None while the group box is off. An id
// that is not an activity here (Q65 Pileup, anything unknown) is None.
Ft8SpecOp activity(const Ft8PocConfig::Contest& c);
Ft8SpecOp fromId(int id);
inline int id(Ft8SpecOp op) { return int(op); }
// The ids of the contests, in the settings page's order (NA VHF, EU VHF, Field Day, FT Roundup, WW Digi, ARRL Digi).
const QList<Ft8SpecOp>& all();

// "m_specOp != NONE && != FOX && != HOUND" (mainwindow.cpp:10556, 10670; logqso.cpp:297, 407): one of the contests,
// which have an exchange, a serial box, a contest log and a "CQ <word>".
bool isContest(Ft8SpecOp op);
inline bool isFoxHound(Ft8SpecOp op) { return op == Ft8SpecOp::Fox || op == Ft8SpecOp::Hound; }
// Fox and Hound are FT8 only (mainwindow.cpp:3674-3678, 10282-10286: "available only in FT8 mode"): in FT4 the
// activity is None. Every other activity is as it was.
Ft8SpecOp forMode(Ft8SpecOp op, bool ft4);

// The indicator's text: "NA VHF", "EU VHF", "Field Day", "FT RU", "WW Digi", "ARRL Digi", "Fox", "Hound"
// (mainwindow.cpp:11051-11088); empty for None.
QString indicatorText(Ft8SpecOp op);
// The settings page's own wording ("FT Roundup messages", "ARRL Field Day", ...).
QString pageName(Ft8SpecOp op);
// logqso.cpp:306-338: "NA VHF Contest", "EU VHF Contest", "WW Digi Contest", "ARRL Field Day",
// "FT Roundup messages", "ARRL Digi Contest".
QString commentName(Ft8SpecOp op);
// genCQMsg's word after CQ (mainwindow.cpp:9514-9519): TEST, TEST, FD, RU, WW, TEST.
QString cqWord(Ft8SpecOp op);

// jt9's nexp_decode (mainwindow.cpp:5492-5496): NA VHF, WW Digi and ARRL Digi all 1 (a 4-character grid
// exchange), EU VHF 2, Field Day 3, FT Roundup 4, Fox 6, Hound 7; plus 32 for "Single decode".
int nexpDecode(Ft8SpecOp op, bool singleDecode);

// set_mode (mainwindow.cpp:8238-8253): every contest but EU VHF starts a QSO with Tx2.
bool startsWithTx2(Ft8SpecOp op);
// The serial number box is shown for EU VHF, and for FT Roundup when its exchange is "DX" or "#" (:10793-10799).
bool usesSerial(Ft8SpecOp op, const QString& rttyExchange);

// The exchange boxes. Qt's regular expression validators accept only a full match, case-insensitively.
bool validFieldDayExchange(const QString& text);
bool validRttyExchange(const QString& text);
// on_Field_Day_Exchange_editingFinished: upper case, and a space after the class letter (A-H).
QString normalizeFieldDayExchange(const QString& text);

// What on_logQSOButton_clicked works out from the QSO before the Log QSO dialog starts: the exchange sent and
// received, the reports and the DX grid, per activity (:10556-10590).
struct LogFields {
    QString xSent;
    QString xRcvd;
    QString rptSent;
    QString rptRcvd;
    QString hisGrid;       // the grid the dialog starts with (EU VHF takes it from the exchange)
};
// `hisGrid` is the DX Grid box ("...." counts as none); `myGrid` the station's grid as typed (6 characters for
// EU VHF); `zz00` is Logging's "Fill missing grids with ZZ00".
LogFields logFields(Ft8SpecOp op, const QString& myGrid, const QString& hisGrid, const QString& xSent,
                    const QString& xRcvd, const QString& rptSent, const QString& rptRcvd, bool zz00);

// LogQSO::accept's rewrites and validation (logqso.cpp:379-426), applied to the QSO the dialog holds: NA VHF
// and WW Digi log the exchange grid; FT Roundup takes the reports from the exchanges; every activity needs an
// exchange sent and received. False, with the reason, when the QSO must not be accepted.
bool finalizeQso(Ft8SpecOp op, Ft8LogQso& q, QString* error);

// logqso.cpp:296-345: what the dialog's comments start with for the activity. `current` is what the dialog
// would otherwise hold; it is returned unchanged unless the setting and the conditions say otherwise.
QString commentsFor(Ft8SpecOp op, const Ft8PocConfig::Contest& c, const Ft8PocConfig::Logging& l,
                    const QString& current);

} // namespace Ft8Contest
} // namespace AetherSDR

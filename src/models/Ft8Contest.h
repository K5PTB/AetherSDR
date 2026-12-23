// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8/FT4 tool: the contests of WSJT-X 3.0.2's Special Operating Activity that use FT8 and FT4 messages, and the rules
// around them. Pure: no widgets, no settings, no files.
//   the ids                Configuration.hpp:318 (WSJT-X's own, so a stored value is portable)
//   the short names        mainwindow.cpp:11111-11118
//   Tx1, the serial box    mainwindow.cpp:8238-8253, 10793-10799
//   nexp_decode            mainwindow.cpp:5492-5496
//   the exchange to log    mainwindow.cpp:10556-10590, logqso.cpp:379-426
//   the comments           logqso.cpp:296-349
//   the exchange boxes     Configuration.cpp:227-293, 4732-4750
// Fox and Hound (ft8FoxHound) are activities of that list too, and no contests: no exchange, no contest log. Q65 Pileup
// (not our mode) and SuperFox are not here.

#include "models/Ft8Mode.h"
#include "models/Ft8ToolConfig.h"

#include <QList>
#include <QString>

namespace AetherSDR {

struct Ft8LogQso;

// WSJT-X's SpecialOperatingActivity: the contests. Fox and Hound are below, 9 is Q65 Pileup.
enum class Ft8SpecOp { None = 0, NaVhf = 1, EuVhf = 2, FieldDay = 3, Rtty = 4, WwDigi = 5, ArrlDigi = 8 };

// FT8's DXpedition mode, with WSJT-X's ids. It is FT8's only (mainwindow.cpp:3674-3678): in FT4 it is off.
enum class Ft8FoxHound { None = 0, Fox = 6, Hound = 7 };
Ft8FoxHound ft8FoxHound(const Ft8ToolConfig::Contest& c, Ft8Mode mode);

namespace Ft8Contest {

// Configuration::special_op_id (Configuration.cpp:1636). None too for an id that is not here.
Ft8SpecOp activity(const Ft8ToolConfig::Contest& c);
Ft8SpecOp fromId(int id);
// In the settings page's order.
const QList<Ft8SpecOp>& all();

QString shortName(Ft8SpecOp op);     // "Field Day", "FT RU": the header's chip
QString pageName(Ft8SpecOp op);      // "ARRL Field Day", "FT Roundup messages": the settings page
QString commentName(Ft8SpecOp op);   // logqso.cpp:306-338
QString cqWord(Ft8SpecOp op);        // genCQMsg's word after CQ (mainwindow.cpp:9514-9519)

// jt9's nexp_decode: which exchange it tries first when a message is weak.
int nexpDecode(Ft8SpecOp op);
// Every contest but EU VHF starts a QSO with Tx2.
bool startsWithTx2(Ft8SpecOp op);
// EU VHF, and FT Roundup when the exchange is "DX" or "#".
bool usesSerial(Ft8SpecOp op, const QString& rttyExchange);
// The highest number the exchange can carry: 11 bits in EU VHF's message; WSJT-X's box ends at 4095.
int maxSerial(Ft8SpecOp op);

bool validFieldDayExchange(const QString& text);
bool validRttyExchange(const QString& text);
// Upper case, and a space after the class letter (on_Field_Day_Exchange_editingFinished).
QString normalizeFieldDayExchange(const QString& text);

// The exchange, the reports and the grid to log. `hisGrid` is the DX Grid, `zz00` "Fill missing grids with ZZ00".
struct LogFields {
    QString xSent;
    QString xRcvd;
    QString rptSent;
    QString rptRcvd;
    QString hisGrid;
};
LogFields logFields(Ft8SpecOp op, const QString& myGrid, const QString& hisGrid, const QString& xSent,
                    const QString& xRcvd, const QString& rptSent, const QString& rptRcvd, bool zz00);

// LogQSO::accept's changes to a contest QSO before it is logged. (The contest log refuses one without both exchanges.)
void finalizeQso(Ft8LogQso& q);

// What the comments start with ("Special operating activity to comments"); `current` when that doesn't apply.
QString commentsFor(Ft8SpecOp op, const Ft8ToolConfig::Contest& c, const Ft8ToolConfig::Logging& l, const QString& current);

} // namespace Ft8Contest
} // namespace AetherSDR

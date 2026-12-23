// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Log.h"

#include "models/Ft8QsoSequencer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace AetherSDR::Ft8Log {

namespace {

QString field(const char* name, const QString& v)
{
    return QStringLiteral(" <%1:%2>%3").arg(QLatin1String(name)).arg(v.size()).arg(v);
}

QStringList words(const QString& s)
{
    return s.split(QLatin1Char(' '), Qt::SkipEmptyParts);
}

} // namespace

Action decide(const Ft8ToolConfig::Logging& l, Ft8SpecOp op)
{
    // logqso.cpp:352-358: Fox always logs by itself ("allowed to be a robot"), whatever the Logging page says
    // (foxTxSequencer calls on_logQSOButton_clicked directly, 14871); a contest does when Auto Log is on.
    if (op == Ft8SpecOp::Fox) return Action::Auto;
    if (!l.promptToLog && !l.autoLog) return Action::None;
    if (l.autoLog && (Ft8Contest::isContest(op) || !l.contestingOnly)) return Action::Auto;
    return Action::Prompt;
}

// logbook.cpp:77-183 (the fields are written from line 86 to 181 in this order). Lengths are in characters and the text goes out as Latin-1, as WSJT-X's does.
QByteArray qsoToAdif(const Ft8LogQso& q)
{
    QString t = QStringLiteral("<call:%1>%2").arg(q.call.size()).arg(q.call);
    t += field("gridsquare", q.grid);
    if (q.mode != QLatin1String("FT4") && q.mode != QLatin1String("FST4") && q.mode != QLatin1String("Q65"))
        t += field("mode", q.mode);
    else
        t += QStringLiteral(" <mode:4>MFSK <submode:%1>%2").arg(q.mode.size()).arg(q.mode);
    t += field("rst_sent", q.rptSent);
    t += field("rst_rcvd", q.rptRcvd);
    t += QStringLiteral(" <qso_date:8>") + q.on.date().toString(QStringLiteral("yyyyMMdd"));
    t += QStringLiteral(" <time_on:6>") + q.on.time().toString(QStringLiteral("hhmmss"));
    t += QStringLiteral(" <qso_date_off:8>") + q.off.date().toString(QStringLiteral("yyyyMMdd"));
    t += QStringLiteral(" <time_off:6>") + q.off.time().toString(QStringLiteral("hhmmss"));
    t += field("band", q.band);
    t += field("freq", QString::number(double(q.dialHz) / 1.e6, 'f', 6));
    t += field("station_callsign", q.myCall);
    if (!q.myGrid.isEmpty()) t += field("my_gridsquare", q.myGrid);
    if (!q.txPower.isEmpty()) t += field("tx_pwr", q.txPower);
    if (!q.comments.isEmpty()) t += field("comment", q.comments);
    if (!q.name.isEmpty()) t += field("name", q.name);
    if (!q.operatorCall.isEmpty()) t += field("operator", q.operatorCall);
    if (!q.propMode.isEmpty()) t += field("prop_mode", q.propMode);
    if (!q.satellite.isEmpty()) t += field("sat_name", q.satellite);
    if (!q.satMode.isEmpty()) t += field("sat_mode", q.satMode);
    if (!q.freqRx.isEmpty()) t += field("freq_rx", q.freqRx);
    if (!q.xSent.isEmpty()) {
        const QStringList w = words(q.xSent);
        if (w.size() > 1) {
            if (w.back().toUInt()) {
                t += QStringLiteral(" <stx:%1>%2").arg(w.back().size()).arg(w.back());
            } else if (w.front().toUInt() && w.front().size() > 3) {
                const QString sn = w.front().mid(2);
                t += QStringLiteral(" <stx:%1>%2").arg(sn.size()).arg(sn);
            }
        }
    }
    if (!q.xRcvd.isEmpty()) {
        const QStringList w = words(q.xRcvd);
        if (w.size() == 2) {
            if (w.at(1).toUInt())
                t += QStringLiteral(" <srx:%1>%2").arg(w.at(1).size()).arg(w.at(1));
            else if (w.at(0).toUInt() && w.at(0).size() > 3)
                t += QStringLiteral(" <srx:%1>%2").arg(w.at(0).mid(2).size()).arg(w.at(0).mid(2));
            else if (q.specOp == Ft8SpecOp::FieldDay)
                // DX is included as an ARRL_SECT value although it is not in the ADIF enumeration, as N1MM does
                t += QStringLiteral(" <contest_id:14>ARRL-FIELD-DAY <SRX_STRING:%1>%2 <class:%3>%4 <arrl_sect:%5>%6")
                         .arg(q.xRcvd.size()).arg(q.xRcvd).arg(w.at(0).size()).arg(w.at(0)).arg(w.at(1).size()).arg(w.at(1));
            else if (q.specOp == Ft8SpecOp::Rtty)
                t += QStringLiteral(" <state:%1>%2").arg(w.at(1).size()).arg(w.at(1));
        }
    }
    return t.toLatin1();
}

QByteArray loggedAdifText(const QByteArray& record)
{
    return QByteArray("\n<adif_ver:5>3.1.0\n<programid:9>AetherSDR\n<EOH>\n") + record + " <EOR>";
}

QByteArray fileHeader(const QDateTime& created, const QString& version)
{
    const QString ts = created.toUTC().toString(QStringLiteral("yyyyMMdd HHmmss"));
    return QStringLiteral("ADIF Export\n<adif_ver:5>3.1.1\n<created_timestamp:15>%1\n<programid:9>AetherSDR\n"
                          "<programversion:%2>%3\n<eoh>\n")
        .arg(ts).arg(version.size()).arg(version).toLatin1();
}

bool appendToLog(const QString& path, const QByteArray& record, const QDateTime& now, const QString& version,
                 QString* error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::Text | QIODevice::Append)) {
        if (error) *error = file.errorString();
        return false;
    }
    QByteArray out;
    if (file.size() == 0) out += fileHeader(now, version);
    out += record + " <eor>\n";
    if (file.write(out) != out.size()) {
        if (error) *error = file.errorString();
        return false;
    }
    return true;
}

QString logFileName() { return QStringLiteral("wsjtx_log.adi"); }
QString logFilePath(const QString& dir) { return QDir(dir).absoluteFilePath(logFileName()); }
QString testLogFileName() { return QStringLiteral("SIMULATED_TEST_QSOS_NOT_REAL.adi"); }
QString testLogFilePath(const QString& dir) { return QDir(dir).absoluteFilePath(testLogFileName()); }

// logqso.cpp:214-345 (call/grid 229-235, power 237, Rx freq 245, comments 253-262 and the activity's name
// 296-349, mode 270, operator 280).
Ft8LogQso initialQso(const Ft8QsoComplete& c, const QString& modeIn, quint64 dialHz, const QString& band,
                     const QString& myCall, const QString& myGrid, const Ft8ToolConfig::Logging& l,
                     const Ft8ToolConfig::Contest& contest)
{
    Ft8LogQso q;
    q.call = c.dxCall;
    q.grid = l.log4DigitGrids ? c.dxGrid.left(4) : c.dxGrid;
    if (c.dxGrid.isEmpty() && l.zz00) q.grid = QStringLiteral("ZZ00");
    const Ft8ToolConfig::Logging::Remember& r = l.remember;
    q.txPower = r.saveTxPower ? r.txPower : QString();
    q.freqRx = r.saveFreqRx ? r.freqRx : QString();
    q.comments = r.saveComments ? r.comments : QString();
    QString mode = modeIn;
    if (l.reportInComments) {
        QString t = mode;
        if (!c.rptSent.isEmpty()) t += QStringLiteral("  Sent: ") + c.rptSent;
        if (!c.rptRcvd.isEmpty()) t += QStringLiteral("  Rcvd: ") + c.rptRcvd;
        q.comments = t;
    }
    const Ft8SpecOp op = Ft8Contest::forMode(Ft8Contest::activity(contest), modeIn == QLatin1String("FT4"));
    q.comments = Ft8Contest::commentsFor(op, contest, l, q.comments);
    q.specOp = op;
    q.xSent = c.xSent;
    q.xRcvd = c.xRcvd;
    if (l.logAsRtty && mode.startsWith(QLatin1String("JT9"))) mode = QStringLiteral("RTTY");
    q.mode = mode;
    q.rptSent = c.rptSent;
    q.rptRcvd = c.rptRcvd;
    q.on = c.on;
    q.off = c.off;
    q.dialHz = dialHz;
    q.myCall = myCall;
    q.myGrid = myGrid;
    q.band = band;
    q.operatorCall = l.opCall;
    q.propMode = r.savePropMode ? r.propMode : QString();
    if (r.saveSatellite) q.satellite = r.satellite;
    if (r.saveSatMode) q.satMode = r.satMode;
    if (q.propMode != QLatin1String("SAT")) { q.satellite.clear(); q.satMode.clear(); }   // accept(), :412-417
    return q;
}

// storeSettings (logqso.cpp:190-212); the satellite fields are cleared unless the propagation mode is SAT (:430): the values are kept always, the flags say whether they are used.
void remember(Ft8ToolConfig::Logging::Remember& r, const Ft8LogQso& q)
{
    r.txPower = q.txPower;
    r.freqRx = q.freqRx;
    r.comments = r.saveComments ? q.comments : QString();
    r.propMode = q.propMode;
    r.satellite = q.satellite;
    r.satMode = q.satMode;
}

} // namespace AetherSDR::Ft8Log

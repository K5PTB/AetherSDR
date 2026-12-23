// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Log.h"

#include "models/Ft8QsoSequencer.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

namespace AetherSDR::Ft8Log {

namespace {

QString field(const char* name, const QString& v)
{
    return QStringLiteral(" <%1:%2>%3").arg(QLatin1String(name)).arg(v.size()).arg(v);
}

QByteArray fileHeader(const QDateTime& created, const QString& version)
{
    return QStringLiteral("ADIF Export\n<adif_ver:5>3.1.1\n<created_timestamp:15>%1\n<programid:9>AetherSDR\n"
                          "<programversion:%2>%3\n<eoh>\n")
        .arg(created.toUTC().toString(QStringLiteral("yyyyMMdd HHmmss"))).arg(version.size()).arg(version).toLatin1();
}

} // namespace

Action decide(const Ft8ToolConfig::Logging& l, Ft8SpecOp contest)
{
    if (!l.promptToLog && !l.autoLog) return Action::None;
    return l.autoLog && (contest != Ft8SpecOp::None || !l.contestingOnly) ? Action::Auto : Action::Prompt;
}

QByteArray qsoToAdif(const Ft8LogQso& q)
{
    const auto date = [](const QDateTime& t) { return t.toUTC().toString(QStringLiteral("yyyyMMdd")); };
    const auto time = [](const QDateTime& t) { return t.toUTC().toString(QStringLiteral("HHmmss")); };
    QString t = QStringLiteral("<call:%1>%2").arg(q.call.size()).arg(q.call);
    t += field("gridsquare", q.grid);
    if (q.mode == QLatin1String("FT4")) {
        t += field("mode", QStringLiteral("MFSK")) + field("submode", q.mode);
    } else {
        t += field("mode", q.mode);
    }
    t += field("rst_sent", q.rptSent);
    t += field("rst_rcvd", q.rptRcvd);
    t += field("qso_date", date(q.on)) + field("time_on", time(q.on));
    t += field("qso_date_off", date(q.off)) + field("time_off", time(q.off));
    t += field("band", q.band);
    t += field("freq", QString::number(double(q.freqHz) / 1.0e6, 'f', 6));
    t += field("station_callsign", q.myCall);
    const std::pair<const char*, const QString*> optional[] = {
        {"my_gridsquare", &q.myGrid}, {"tx_pwr", &q.txPower},       {"comment", &q.comments},
        {"name", &q.name},            {"operator", &q.operatorCall}, {"prop_mode", &q.propMode},
        {"sat_name", &q.satellite},   {"sat_mode", &q.satMode},      {"freq_rx", &q.freqRx},
    };
    for (const auto& [name, value] : optional) {
        if (!value->isEmpty()) t += field(name, *value);
    }
    // logbook.cpp:119-181. The serial number is the last word ("579 0012"), or follows the report ("570012 JO65AB").
    const auto serial = [](const QStringList& w) {
        if (w.size() < 2) return QString();
        if (w.last().toUInt() > 0) return w.last();
        return w.first().toUInt() > 0 && w.first().size() > 3 ? w.first().mid(2) : QString();
    };
    const QStringList sent = q.xSent.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    const QStringList rcvd = q.xRcvd.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (const QString n = serial(sent); !n.isEmpty()) t += field("stx", n);
    if (const QString n = serial(rcvd); !n.isEmpty()) {
        t += field("srx", n);
    } else if (rcvd.size() == 2 && q.contest == Ft8SpecOp::FieldDay) {
        t += field("contest_id", QStringLiteral("ARRL-FIELD-DAY")) + field("SRX_STRING", q.xRcvd)
             + field("class", rcvd.first()) + field("arrl_sect", rcvd.last());
    } else if (rcvd.size() == 2 && q.contest == Ft8SpecOp::Rtty) {
        t += field("state", rcvd.last());
    }
    return t.toLatin1();
}

QByteArray loggedAdifText(const QByteArray& record)
{
    return QByteArray("\n<adif_ver:5>3.1.0\n<programid:9>AetherSDR\n<EOH>\n") + record + " <EOR>";
}

bool appendToLog(const QString& path, const QByteArray& record, const QDateTime& now, const QString& version,
                 QString* error)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile file(path);
    if (!file.open(QIODevice::ReadWrite | QIODevice::Text | QIODevice::Append)) {
        *error = file.errorString();
        return false;
    }
    QByteArray out;
    if (file.size() == 0) {
        out = fileHeader(now, version);
    } else if (file.seek(file.size() - 1) && file.read(1) != "\n") {
        out = "\n";   // another program's file, its last record without a line end
    }
    out += record + " <eor>\n";
    // A full disk can show only when the buffer is written out.
    if (file.write(out) != out.size() || !file.flush()) {
        *error = file.errorString();
        return false;
    }
    return true;
}

QString logFilePath(const QString& dir) { return QDir(dir).absoluteFilePath(QStringLiteral("wsjtx_log.adi")); }

Ft8LogQso initialQso(const Ft8QsoComplete& c, const QString& mode, quint64 freqHz, const QString& band,
                     const QString& myCall, const QString& myGrid, const Ft8ToolConfig::Logging& l,
                     const Ft8ToolConfig::Contest& contest)
{
    const Ft8ToolConfig::Logging::Remember& r = l.remember;
    Ft8LogQso q;
    q.call = c.dxCall;
    q.grid = l.log4DigitGrids ? c.dxGrid.left(4) : c.dxGrid;
    if (c.dxGrid.isEmpty() && l.zz00) q.grid = QStringLiteral("ZZ00");
    q.mode = mode;
    q.rptSent = c.rptSent;
    q.rptRcvd = c.rptRcvd;
    q.on = c.on;
    q.off = c.off;
    q.band = band;
    q.freqHz = freqHz;
    q.myCall = myCall;
    q.myGrid = myGrid;
    q.operatorCall = l.opCall;
    if (r.saveTxPower) q.txPower = r.txPower;
    if (r.saveFreqRx) q.freqRx = r.freqRx;
    if (r.saveComments) q.comments = r.comments;
    if (l.reportInComments) {
        q.comments = mode;
        if (!c.rptSent.isEmpty()) q.comments += QStringLiteral("  Sent: ") + c.rptSent;
        if (!c.rptRcvd.isEmpty()) q.comments += QStringLiteral("  Rcvd: ") + c.rptRcvd;
    }
    q.contest = Ft8Contest::activity(contest);
    q.xSent = c.xSent;
    q.xRcvd = c.xRcvd;
    q.comments = Ft8Contest::commentsFor(q.contest, contest, l, q.comments);
    if (r.savePropMode) q.propMode = r.propMode;
    if (q.propMode == QLatin1String("SAT")) {
        if (r.saveSatellite) q.satellite = r.satellite;
        if (r.saveSatMode) q.satMode = r.satMode;
    }
    return q;
}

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

// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8UdpMessages.h"

#include <QDataStream>
#include <QIODevice>
#include <QTime>
#include <QRegularExpression>

namespace AetherSDR::Ft8Udp {

namespace {

// A string field. An empty QString would serialize as a *null* byte array (length 0xffffffff),
// which every WSJT-X reader accepts but a hand-written one may not; an empty field is sent as
// length 0 instead.
QByteArray utf8(const QString& s)
{
    const QByteArray a = s.toUtf8();
    return a.isNull() ? QByteArray("") : a;
}

// The header every message starts with (NetworkMessage::Builder).
void header(QDataStream& ds, Type type, const QString& id, quint32 schema)
{
    ds.setByteOrder(QDataStream::BigEndian);
    ds.setVersion(QDataStream::Qt_5_4);   // schema 2 (Qt 5.2) and 3 write these fields alike
    ds << kMagic << schema << quint32(type) << utf8(id);
}

} // namespace

QByteArray heartbeat(const QString& id, quint32 schema, const QString& version, const QString& revision)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, Heartbeat, id, schema);
    ds << kMaxSchema << utf8(version) << utf8(revision);   // the maximum schema we accept
    return out;
}

QByteArray status(const QString& id, quint32 schema, const StatusFields& s)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, Status, id, schema);
    ds << s.dialHz << utf8(s.mode) << utf8(s.dxCall) << utf8(s.report) << utf8(s.txMode)
       << s.txEnabled << s.transmitting << s.decoding << s.rxDf << s.txDf << utf8(s.deCall)
       << utf8(s.deGrid) << utf8(s.dxGrid) << s.txWatchdog << utf8(s.subMode) << s.fastMode
       << s.specialOp << s.frequencyTolerance << s.trPeriod << utf8(s.configurationName)
       << utf8(s.txMessage);
    return out;
}

QByteArray decode(const QString& id, quint32 schema, const DecodeFields& d)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, Decode, id, schema);
    ds.setFloatingPointPrecision(QDataStream::DoublePrecision);
    ds << d.isNew << d.timeMs << d.snr << d.deltaTime << d.deltaFreq << utf8(d.mode)
       << utf8(d.message) << d.lowConfidence << d.offAir;
    return out;
}

QByteArray clear(const QString& id, quint32 schema)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, Clear, id, schema);   // the Window byte is for a server's request only
    return out;
}

QByteArray close(const QString& id, quint32 schema)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, Close, id, schema);
    return out;
}

// The order of MessageClient::qso_logged's stream (MessageClient.cpp:658-663).
QByteArray qsoLogged(const QString& id, quint32 schema, const QsoLoggedFields& q)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, QsoLogged, id, schema);
    ds << q.timeOff << utf8(q.dxCall) << utf8(q.dxGrid) << q.txFrequencyHz << utf8(q.mode)
       << utf8(q.reportSent) << utf8(q.reportReceived) << utf8(q.txPower) << utf8(q.comments)
       << utf8(q.name) << q.timeOn << utf8(q.operatorCall) << utf8(q.myCall) << utf8(q.myGrid)
       << utf8(q.exchangeSent) << utf8(q.exchangeReceived) << utf8(q.propMode) << utf8(q.satellite)
       << utf8(q.satMode) << utf8(q.freqRx);
    return out;
}

QByteArray loggedAdif(const QString& id, quint32 schema, const QByteArray& text)
{
    QByteArray out;
    QDataStream ds(&out, QIODevice::WriteOnly);
    header(ds, LoggedAdif, id, schema);
    ds << text;
    return out;
}

bool parse(const QByteArray& datagram, Request* out)
{
    QDataStream ds(datagram);
    ds.setByteOrder(QDataStream::BigEndian);
    quint32 magic = 0, schema = 0, type = 0;
    QByteArray id;
    ds >> magic >> schema >> type >> id;
    if (ds.status() != QDataStream::Ok || magic != kMagic || schema > kMaxSchema) return false;
    ds.setVersion(QDataStream::Qt_5_4);

    Request r;
    r.schema = schema;
    r.rawType = type;
    r.type = type < MaximumType ? Type(type) : MaximumType;
    r.id = QString::fromUtf8(id);
    switch (r.type) {
    case Clear:
        ds >> r.clearWindow;
        break;
    case Location: {
        QByteArray location;
        ds >> location;
        r.location = QString::fromUtf8(location);
        break;
    }
    case HighlightCallsign: {
        QByteArray call;
        ds >> call >> r.background >> r.foreground >> r.lastPeriodOnly;
        r.call = QString::fromUtf8(call);
        break;
    }
    case Reply: {
        QTime time;
        QByteArray mode, message;
        ds >> time >> r.replySnr >> r.replyDeltaTime >> r.replyDeltaFreq >> mode >> message
           >> r.replyLowConfidence >> r.replyModifiers;
        r.replyTimeMs = time.isValid() ? quint32(time.msecsSinceStartOfDay()) : 0;
        r.replyMode = QString::fromUtf8(mode);
        r.replyMessage = QString::fromUtf8(message);
        break;
    }
    case HaltTx:
        ds >> r.haltAutoOnly;
        break;
    case FreeText: {
        QByteArray text;
        ds >> text >> r.freeTextSend;
        r.freeText = QString::fromUtf8(text);
        break;
    }
    case Configure: {
        // The frequency tolerance, sub-mode, fast mode and T/R period have no meaning in FT8 and FT4.
        QByteArray mode, submode, dxCall, dxGrid;
        quint32 tolerance = 0, trPeriod = 0;
        bool fastMode = false;
        ds >> mode >> tolerance >> submode >> fastMode >> trPeriod >> r.cfgRxDf >> dxCall >> dxGrid
           >> r.cfgGenerateMessages;
        r.cfgMode = QString::fromUtf8(mode);
        r.cfgDxCall = QString::fromUtf8(dxCall);
        r.cfgDxGrid = QString::fromUtf8(dxGrid);
        break;
    }
    default:
        break;
    }
    *out = r;
    return true;
}

Disposition dispositionOf(Type type)
{
    switch (type) {
    case Replay: case Clear: case HighlightCallsign: case Location:
    case Reply: case HaltTx: case FreeText: case Configure:
        return Disposition::Accept;
    case Close: case SwitchConfiguration: case AnnotationInfo:
        return Disposition::Refuse;
    default:
        return Disposition::Ignore;
    }
}

QString typeName(quint32 rawType)
{
    static const char* const names[] = {
        "Heartbeat", "Status", "Decode", "Clear", "Reply", "QSO Logged", "Close", "Replay", "Halt Tx",
        "Free Text", "WSPR Decode", "Location", "Logged ADIF", "Highlight Callsign", "Switch Configuration",
        "Configure", "Annotation Info"};
    return rawType < MaximumType ? QString::fromLatin1(names[rawType]) : QStringLiteral("type %1").arg(rawType);
}

QString validLocation(const QString& location)
{
    QString grid = location.trimmed();
    if (grid.size() > 6) {
        if (!grid.toUpper().startsWith(QLatin1String("GRID:"))) return {};
        grid = grid.mid(5).trimmed();
    }
    static const QRegularExpression re(QStringLiteral("^[A-Ra-r]{2}[0-9]{2}([A-Xa-x]{2})?$"));
    if (!re.match(grid).hasMatch()) return {};
    return grid.toUpper();   // the config keeps grids upper case
}

} // namespace AetherSDR::Ft8Udp

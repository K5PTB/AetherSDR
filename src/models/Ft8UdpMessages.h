// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#pragma once
// FT8 PoC (local branch poc/ft8-jt9): the WSJT-X UDP message layouts, as bytes and nothing else
// (no sockets), so a test can pin each message against ~/wsjtx/Network/NetworkMessage.hpp.
// Big-endian QDataStream, Qt 5.4 format (schema 3, or 2 until a server negotiates up), strings as
// length-prefixed UTF-8 byte arrays. We write the messages a client sends (Heartbeat, Status, Decode,
// Clear, Close, QSO Logged, Logged ADIF) and read the requests a server may send back.

#include <QByteArray>
#include <QColor>
#include <QDateTime>
#include <QString>

namespace AetherSDR::Ft8Udp {

constexpr quint32 kMagic = 0xadbccbda;
constexpr quint32 kMaxSchema = 3;          // NetworkMessage::Builder::schema_number
constexpr quint32 kFirstSchema = 2;        // used until a server's message says more (never 1: broken)
constexpr int kHeartbeatSeconds = 15;      // NetworkMessage::pulse
constexpr quint32 kNotApplicable = 0xffffffffu;   // Status's frequency tolerance / T/R period

// NetworkMessage::Type, in WSJT-X's order.
enum Type : quint32 {
    Heartbeat = 0, Status = 1, Decode = 2, Clear = 3, Reply = 4, QsoLogged = 5, Close = 6, Replay = 7,
    HaltTx = 8, FreeText = 9, WsprDecode = 10, Location = 11, LoggedAdif = 12, HighlightCallsign = 13,
    SwitchConfiguration = 14, Configure = 15, AnnotationInfo = 16,
    MaximumType = 17,   // not a message: anything from here on is unknown
};

struct StatusFields {
    quint64 dialHz = 0;
    QString mode = QStringLiteral("FT8");
    QString dxCall;
    QString report;
    QString txMode = QStringLiteral("FT8");
    bool txEnabled = false;
    bool transmitting = false;
    bool decoding = false;
    quint32 rxDf = 0;
    quint32 txDf = 0;
    QString deCall;
    QString deGrid;
    QString dxGrid;
    bool txWatchdog = false;
    QString subMode;
    bool fastMode = false;
    quint8 specialOp = 0;
    quint32 frequencyTolerance = kNotApplicable;
    quint32 trPeriod = kNotApplicable;
    QString configurationName = QStringLiteral("Default");
    QString txMessage;
    bool operator==(const StatusFields&) const = default;
};

struct DecodeFields {
    bool isNew = true;
    quint32 timeMs = 0;       // milliseconds since midnight UTC (a QTime)
    qint32 snr = 0;
    double deltaTime = 0;     // a float on the sender's side, sent as a double
    quint32 deltaFreq = 0;    // Hz
    QString mode = QStringLiteral("~");
    QString message;
    bool lowConfidence = false;
    bool offAir = false;
};

// QSO Logged (NetworkMessage.hpp:296, and MessageClient::qso_logged, which also sends the satellite name,
// the satellite mode and the Rx frequency after the propagation mode).
struct QsoLoggedFields {
    QDateTime timeOff;        // UTC
    QString dxCall;
    QString dxGrid;
    quint64 txFrequencyHz = 0;   // the dial plus the Tx offset, as WSJT-X logs it
    QString mode;
    QString reportSent;
    QString reportReceived;
    QString txPower;
    QString comments;
    QString name;
    QDateTime timeOn;         // UTC
    QString operatorCall;
    QString myCall;
    QString myGrid;
    QString exchangeSent;
    QString exchangeReceived;
    QString propMode;
    QString satellite;
    QString satMode;
    QString freqRx;
};

// Messages we send. `schema` is the one in use (kFirstSchema until negotiated).
QByteArray heartbeat(const QString& id, quint32 schema, const QString& version, const QString& revision);
QByteArray status(const QString& id, quint32 schema, const StatusFields& s);
QByteArray decode(const QString& id, quint32 schema, const DecodeFields& d);
QByteArray clear(const QString& id, quint32 schema);   // "all prior Decode messages are discarded"
QByteArray close(const QString& id, quint32 schema);
QByteArray qsoLogged(const QString& id, quint32 schema, const QsoLoggedFields& q);
// `text` is the whole ADIF text (Ft8Log::loggedAdifText).
QByteArray loggedAdif(const QString& id, quint32 schema, const QByteArray& text);

// A datagram we received. The fields below belong to the types that name them and stay
// empty for the rest.
struct Request {
    quint32 schema = 0;
    quint32 rawType = 0;
    Type type = MaximumType;    // MaximumType: a type from the future
    QString id;
    quint8 clearWindow = 0;     // Clear: 0 Band Activity, 1 Rx Frequency, 2 both
    QString call;               // HighlightCallsign
    QColor background;          // HighlightCallsign: both invalid means "cancel"
    QColor foreground;
    bool lastPeriodOnly = false;
    QString location;           // Location
    // Reply: the decode it names, as the Decode message sent it.
    quint32 replyTimeMs = 0;
    qint32 replySnr = 0;
    double replyDeltaTime = 0;
    quint32 replyDeltaFreq = 0;
    QString replyMode;
    QString replyMessage;
    bool replyLowConfidence = false;
    quint8 replyModifiers = 0;  // Qt's keyboard-modifier byte: Shift 0x02, Ctrl 0x04, Alt 0x08
    // HaltTx
    bool haltAutoOnly = false;
    // FreeText
    QString freeText;
    bool freeTextSend = false;  // a field missing from the datagram reads as false (QDataStream), as in WSJT-X
    // Configure: a quint32 field left at kNotApplicable and an empty string mean "no change"
    QString cfgMode;
    quint32 cfgFrequencyTolerance = kNotApplicable;
    QString cfgSubmode;
    bool cfgFastMode = false;
    quint32 cfgTrPeriod = kNotApplicable;
    quint32 cfgRxDf = kNotApplicable;
    QString cfgDxCall;
    QString cfgDxGrid;
    bool cfgGenerateMessages = false;
};

// False when the datagram is not a WSJT-X message at all (magic), has a schema newer than
// ours, or is cut off before its type and id. A request cut off inside its own fields is
// still returned, with those fields as WSJT-X's reader leaves them (empty or zero).
bool parse(const QByteArray& datagram, Request* out);

// What the tool does with a request.
enum class Disposition {
    Accept,    // Replay, Clear, HighlightCallsign, Location, Reply, HaltTx, FreeText, Configure
    Refuse,    // would close the program or switch configurations: Close, SwitchConfiguration,
               // and AnnotationInfo (Fox mode only)
    Ignore,    // not a request (Heartbeat, or a message only a client sends) or an unknown type
};
Disposition dispositionOf(Type type);
QString typeName(quint32 rawType);

// WSJT-X MainWindow::locationChange (mainwindow.cpp:13346): a 4 or 6 character Maidenhead grid, or
// "GRID:" and one, upper-cased as the config keeps grids. Empty when it is neither.
QString validLocation(const QString& location);

} // namespace AetherSDR::Ft8Udp

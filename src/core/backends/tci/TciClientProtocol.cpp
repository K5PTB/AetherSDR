#include "core/backends/tci/TciClientProtocol.h"

#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <utility>

namespace AetherSDR::tci {

namespace {

constexpr qsizetype kHeaderBytes = sizeof(TciAudioHeader);
constexpr int kMaxFilterHz = 999999;
constexpr int kMaxOffsetHz = 99999;

quint32 field(QByteArrayView frame, int index)
{
    return qFromLittleEndian<quint32>(frame.constData() + index * 4);
}

QString onOff(bool on) { return on ? QStringLiteral("true") : QStringLiteral("false"); }

QString offsetName(Offset which)
{
    return which == Offset::Rit ? QStringLiteral("rit") : QStringLiteral("xit");
}

struct ModeName {
    const char* tci;
    const char* neutral;
};
constexpr std::array<ModeName, 13> kModes{{{"lsb", "LSB"}, {"usb", "USB"}, {"digl", "DIGL"}, {"digu", "DIGU"},
                                           {"cw", "CW"}, {"cwr", "CWL"}, {"am", "AM"}, {"sam", "SAM"},
                                           {"dsb", "DSB"}, {"fm", "FM"}, {"nfm", "NFM"}, {"wfm", "WFM"},
                                           {"rtty", "RTTY"}}};

bool isCw(const QString& mode) { return mode == QLatin1String("CW") || mode == QLatin1String("CWL"); }

bool isTwoSided(const QString& mode)
{
    static const QStringList modes{QStringLiteral("AM"), QStringLiteral("SAM"), QStringLiteral("DSB"),
                                   QStringLiteral("FM"), QStringLiteral("NFM"), QStringLiteral("WFM")};
    return modes.contains(mode);
}

// All of the filter on one side of the slice's frequency.
bool isOneSided(FilterEdges e) { return e.lowHz >= 0 || e.highHz <= 0; }

}  // namespace

std::vector<Command> parseCommands(const QString& text)
{
    std::vector<Command> out;
    if (text.size() > kMaxTextBytes || text.toUtf8().size() > kMaxTextBytes) { return out; }
    for (const QString& raw : text.split(QLatin1Char(';'))) {
        const QString line = raw.trimmed();
        if (line.isEmpty()) { continue; }
        Command c;
        const qsizetype colon = line.indexOf(QLatin1Char(':'));
        c.name = (colon < 0 ? line : line.left(colon)).trimmed().toLower();
        if (colon >= 0) {
            for (const QString& a : line.mid(colon + 1).split(QLatin1Char(','))) { c.args << a.trimmed(); }
        }
        if (!c.name.isEmpty()) { out.push_back(std::move(c)); }
    }
    return out;
}

std::optional<qint64> argInt(const Command& c, int i)
{
    if (i < 0 || i >= c.args.size()) { return std::nullopt; }
    bool ok = false;
    const qint64 v = c.args[i].toLongLong(&ok);
    return ok ? std::optional<qint64>(v) : std::nullopt;
}

std::optional<double> argDouble(const Command& c, int i)
{
    if (i < 0 || i >= c.args.size()) { return std::nullopt; }
    bool ok = false;
    const double v = c.args[i].toDouble(&ok);
    return ok && std::isfinite(v) ? std::optional<double>(v) : std::nullopt;
}

std::optional<bool> argBool(const Command& c, int i)
{
    if (i < 0 || i >= c.args.size()) { return std::nullopt; }
    const QString v = c.args[i].toLower();
    if (v == QLatin1String("true") || v == QLatin1String("1")) { return true; }
    if (v == QLatin1String("false") || v == QLatin1String("0")) { return false; }
    return std::nullopt;
}

QStringList audioFormatCommands()
{
    return {QStringLiteral("audio_samplerate:24000;"), QStringLiteral("audio_stream_sample_type:float32;"),
            QStringLiteral("audio_stream_channels:1;")};
}

QString audioStartCommand(int receiver) { return QStringLiteral("audio_start:%1;").arg(receiver); }
QString audioStopCommand(int receiver) { return QStringLiteral("audio_stop:%1;").arg(receiver); }

QString rxSensorsCommand(int intervalMs)
{
    return QStringLiteral("rx_sensors_enable:true,%1;").arg(std::clamp(intervalMs, 30, 1000));
}

QString txSensorsCommand(int intervalMs)
{
    return QStringLiteral("tx_sensors_enable:true,%1;").arg(std::clamp(intervalMs, 30, 1000));
}

std::optional<QString> vfoCommand(int receiver, qint64 hz)
{
    if (hz < 0 || hz > 99999999999LL) { return std::nullopt; }
    return QStringLiteral("vfo:%1,0,%2;").arg(receiver).arg(hz);
}

std::optional<QString> modulationCommand(int receiver, const QString& name)
{
    const QString text = QStringLiteral("modulation:%1,%2;").arg(receiver).arg(name);
    return isAllowedText(text) ? std::optional<QString>(text) : std::nullopt;
}

std::optional<QString> filterCommand(int receiver, int lowHz, int highHz)
{
    if (lowHz >= highHz || lowHz < -kMaxFilterHz || highHz > kMaxFilterHz) { return std::nullopt; }
    return QStringLiteral("rx_filter_band:%1,%2,%3;").arg(receiver).arg(lowHz).arg(highHz);
}

std::optional<QString> agcCommand(int receiver, const QString& word)
{
    const QString text = QStringLiteral("agc_mode:%1,%2;").arg(receiver).arg(word);
    return isAllowedText(text) ? std::optional<QString>(text) : std::nullopt;
}

QString noiseCommandName(NoiseControl which)
{
    switch (which) {
    case NoiseControl::Nb: return QStringLiteral("rx_nb_enable");
    case NoiseControl::Nr: return QStringLiteral("rx_nr_enable");
    case NoiseControl::Anf: return QStringLiteral("rx_anf_enable");
    case NoiseControl::Notch: return QStringLiteral("rx_nf_enable");
    }
    return {};
}

QString noiseCommand(NoiseControl which, int receiver, bool on)
{
    return QStringLiteral("%1:%2,%3;").arg(noiseCommandName(which)).arg(receiver).arg(onOff(on));
}

QString offsetEnableCommand(Offset which, int receiver, bool on)
{
    return QStringLiteral("%1_enable:%2,%3;").arg(offsetName(which)).arg(receiver).arg(onOff(on));
}

std::optional<QString> offsetCommand(Offset which, int receiver, int hz)
{
    if (hz < -kMaxOffsetHz || hz > kMaxOffsetHz) { return std::nullopt; }
    return QStringLiteral("%1_offset:%2,%3;").arg(offsetName(which)).arg(receiver).arg(hz);
}

std::optional<QString> driveCommand(int receiver, int percent)
{
    if (percent < 0 || percent > 100) { return std::nullopt; }
    return QStringLiteral("drive:%1,%2;").arg(receiver).arg(percent);
}

QString lockCommand(int receiver, bool on) { return QStringLiteral("lock:%1,%2;").arg(receiver).arg(onOff(on)); }

QString squelchCommand(int receiver, bool on)
{
    return QStringLiteral("sql_enable:%1,%2;").arg(receiver).arg(onOff(on));
}

std::optional<QString> squelchLevelCommand(int receiver, int db)
{
    if (db < kSquelchMinDb || db > 0) { return std::nullopt; }
    return QStringLiteral("sql_level:%1,%2;").arg(receiver).arg(db);
}

std::optional<QString> volumeCommand(int db)
{
    if (db < kVolumeMinDb || db > 0) { return std::nullopt; }
    return QStringLiteral("volume:%1;").arg(db);
}

QString muteCommand(bool on) { return QStringLiteral("mute:%1;").arg(onOff(on)); }

std::optional<QString> tuneDriveCommand(int receiver, int percent)
{
    if (percent < 0 || percent > 100) { return std::nullopt; }
    return QStringLiteral("tune_drive:%1,%2;").arg(receiver).arg(percent);
}

QString tuneCommand(int receiver, bool on) { return QStringLiteral("tune:%1,%2;").arg(receiver).arg(onOff(on)); }

QString keyCommand(int receiver, bool withAudio)
{
    return withAudio ? QStringLiteral("trx:%1,true,tci;").arg(receiver)
                     : QStringLiteral("trx:%1,true;").arg(receiver);
}

QString unkeyCommand(int receiver) { return QStringLiteral("trx:%1,false;").arg(receiver); }

CwText cwMacrosCommand(int receiver, const QString& text)
{
    // '<', '>' and '|' are TCI's own marks for speed and joined letters: not text.
    static const QString keyable = QStringLiteral("!\"$'()+,-./:;=?@_&");
    if (text.size() > kCwTextMax) {
        return {std::nullopt, QStringLiteral("CW text over TCI is limited to %1 characters a message").arg(kCwTextMax)};
    }
    QString wire;
    wire.reserve(text.size());
    bool keys = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        const char16_t u = ch.unicode();
        if (u == u' ') {
            wire.append(ch);
            continue;
        }
        const bool letterOrDigit = (u >= u'A' && u <= u'Z') || (u >= u'a' && u <= u'z') || (u >= u'0' && u <= u'9');
        if (!letterOrDigit && !keyable.contains(ch)) {
            return {std::nullopt, QStringLiteral("the character at position %1 has no Morse code").arg(i + 1)};
        }
        keys = true;
        wire.append(u == u':' ? QChar(u'^') : u == u',' ? QChar(u'~') : u == u';' ? QChar(u'*') : ch);
    }
    if (!keys) { return {std::nullopt, QStringLiteral("message is empty")}; }
    return {QStringLiteral("cw_macros:%1,%2;").arg(receiver).arg(wire), {}};
}

QString cwMacrosStopCommand() { return QStringLiteral("cw_macros_stop;"); }

bool isAllowedText(const QString& text)
{
    // \A..\z: `$` would also accept a trailing newline.
    static const QRegularExpression allowed(QStringLiteral(
        "\\A(?:audio_samplerate:24000|audio_stream_sample_type:float32|audio_stream_channels:1"
        "|audio_(?:start|stop):[0-9]"
        "|[rt]x_sensors_enable:true,[0-9]{2,4}"
        "|vfo:[0-9],0,[0-9]{1,11}"
        "|modulation:[0-9],[A-Za-z0-9_-]{1,16}"
        "|rx_filter_band:[0-9],-?[0-9]{1,6},-?[0-9]{1,6}"
        "|agc_mode:[0-9],(?:normal|fast|off)"
        "|rx_(?:nb|nr|anf|nf)_enable:[0-9],(?:true|false)"
        "|[rx]it_enable:[0-9],(?:true|false)"
        "|[rx]it_offset:[0-9],-?[0-9]{1,5}"
        "|(?:tune_)?drive:[0-9],(?:[0-9]|[1-9][0-9]|100)"
        "|(?:lock|sql_enable|tune):[0-9],(?:true|false)"
        "|sql_level:[0-9],(?:0|-(?:[1-9][0-9]?|1[0-3][0-9]|140))"
        "|volume:(?:0|-(?:[1-9]|[1-5][0-9]|60))"
        "|mute:(?:true|false)"
        "|trx:[0-9],(?:true|true,tci|false)"
        "|cw_macros:[0-9],[A-Za-z0-9 !\"$'()+\\-./=?@_&^~*]{1,250}"
        "|cw_macros_stop);\\z"));
    return allowed.match(text).hasMatch();
}

std::optional<AudioFrame> parseAudio(QByteArrayView frame)
{
    if (frame.size() < kHeaderBytes) { return std::nullopt; }
    const quint32 receiver = field(frame, 0);
    const quint32 length = field(frame, 5);
    const quint32 channels = field(frame, 7);
    if (receiver > 9 || field(frame, 2) != kFormatFloat32 || channels < 1 || channels > 2
        || length > kMaxAudioSamples || length % channels != 0) {
        return std::nullopt;
    }
    // Checked before anything is allocated from the peer's length.
    if (frame.size() - kHeaderBytes != static_cast<qsizetype>(length) * 4) { return std::nullopt; }
    AudioFrame out;
    out.receiver = static_cast<int>(receiver);
    out.sampleRate = field(frame, 1);
    out.type = field(frame, 6);
    out.mono.resize(length / channels);
    const char* p = frame.constData() + kHeaderBytes;
    for (float& sample : out.mono) {
        float sum = 0.0f;
        for (quint32 c = 0; c < channels; ++c, p += 4) { sum += qFromLittleEndian<float>(p); }
        if (!std::isfinite(sum)) { return std::nullopt; }
        sample = sum / static_cast<float>(channels);
    }
    return out;
}

std::optional<TxRequest> parseTxChrono(QByteArrayView frame)
{
    if (frame.size() != kHeaderBytes) { return std::nullopt; }
    const quint32 receiver = field(frame, 0);
    const quint32 length = field(frame, 5);
    const quint32 channels = field(frame, 7);
    if (field(frame, 6) != kTypeTxChrono || receiver > 9 || field(frame, 1) != kSampleRateHz
        || field(frame, 2) != kFormatFloat32 || channels < 1 || channels > 2 || length < 1
        || length > kMaxTxSamples || length % channels != 0) {
        return std::nullopt;
    }
    return TxRequest{static_cast<int>(receiver), static_cast<int>(length / channels), static_cast<int>(channels)};
}

QByteArray encodeHeader(const TciAudioHeader& header)
{
    const std::array<quint32, 9> fields{header.receiver, header.sampleRate, header.format, header.codec, header.crc,
                                        header.length, header.type, header.channels, header.count};
    QByteArray out(kHeaderBytes, '\0');
    for (std::size_t i = 0; i < fields.size(); ++i) { qToLittleEndian<quint32>(fields[i], out.data() + i * 4); }
    return out;
}

std::optional<QByteArray> encodeTxAudio(int receiver, const std::vector<float>& mono, int channels)
{
    if (receiver < 0 || receiver > 9 || channels < 1 || channels > 2 || mono.empty()
        || mono.size() * static_cast<std::size_t>(channels) > kMaxTxSamples) {
        return std::nullopt;
    }
    TciAudioHeader h{};
    h.receiver = static_cast<quint32>(receiver);
    h.sampleRate = kSampleRateHz;
    h.format = kFormatFloat32;
    h.length = static_cast<quint32>(mono.size()) * static_cast<quint32>(channels);
    h.type = kTypeTxAudio;
    h.channels = static_cast<quint32>(channels);
    QByteArray out = encodeHeader(h);
    out.resize(kHeaderBytes + static_cast<qsizetype>(h.length) * 4);
    char* p = out.data() + kHeaderBytes;
    for (const float raw : mono) {
        const float s = std::isfinite(raw) ? std::clamp(raw, -1.0f, 1.0f) : 0.0f;
        for (int c = 0; c < channels; ++c, p += 4) { qToLittleEndian<float>(s, p); }
    }
    return out;
}

std::optional<QString> neutralMode(const QString& tciName)
{
    const QString name = tciName.toLower();
    for (const ModeName& m : kModes) {
        if (name == QLatin1String(m.tci)) { return QString::fromLatin1(m.neutral); }
    }
    return std::nullopt;
}

std::optional<QString> tciModeFor(const QString& mode, const QStringList& serverModes)
{
    for (const QString& name : serverModes) {
        if (neutralMode(name) == mode) { return name; }
    }
    return std::nullopt;
}

std::optional<QString> neutralAgc(const QString& word)
{
    const QString w = word.toLower();
    if (w == QLatin1String("normal") || w == QLatin1String("auto")) { return QStringLiteral("med"); }
    if (w == QLatin1String("fast") || w == QLatin1String("slow") || w == QLatin1String("off")) { return w; }
    return std::nullopt;
}

std::optional<QString> agcWordFor(const QString& neutral)
{
    if (neutral == QLatin1String("med")) { return QStringLiteral("normal"); }
    if (neutral == QLatin1String("fast") || neutral == QLatin1String("off")) { return neutral; }
    return std::nullopt;
}

FilterEdges sliceFilter(const QString& mode, FilterEdges server)
{
    if (!isOneSided(server)) { return server; }
    if (isCw(mode)) {
        const int width = server.highHz - server.lowHz;
        return {-(width / 2), width - width / 2};
    }
    if (isTwoSided(mode)) {
        const int edge = std::max(std::abs(server.lowHz), std::abs(server.highHz));
        return {-edge, edge};
    }
    return server;
}

std::optional<FilterEdges> serverFilter(const QString& mode, FilterEdges slice, FilterEdges reported)
{
    if (slice.lowHz >= slice.highHz) { return std::nullopt; }
    FilterEdges out = slice;
    const bool below = reported.highHz <= 0 && reported.lowHz < 0;
    if (isOneSided(reported) && isCw(mode)) {
        // Worked out above zero, then put back on the server's side.
        const int centre = std::abs(reported.lowHz + reported.highHz) / 2;
        const int width = slice.highHz - slice.lowHz;
        out.lowHz = centre - width / 2;
        out.highHz = out.lowHz + width;
        // As wide as its side allows, still about the same tone.
        if (out.lowHz < 0) { out = {0, 2 * centre}; }
        if (below) { out = {-out.highHz, -out.lowHz}; }
    } else if (isOneSided(reported) && isTwoSided(mode)) {
        const int edge = std::max(std::abs(slice.lowHz), std::abs(slice.highHz));
        const int inner = std::min(std::abs(reported.lowHz), std::abs(reported.highHz));
        out = {inner < edge ? inner : 0, edge};
        if (below) { out = {-out.highHz, -out.lowHz}; }
    }
    if (out.lowHz >= out.highHz || out.lowHz < -kMaxFilterHz || out.highHz > kMaxFilterHz) { return std::nullopt; }
    return out;
}

}  // namespace AetherSDR::tci

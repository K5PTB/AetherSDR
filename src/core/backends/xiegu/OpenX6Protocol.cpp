#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QCryptographicHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonValue>
#include <QRegularExpression>
#include <QtEndian>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <limits>

namespace AetherSDR::xiegu {

namespace {

// A JSON number holding an integer in [lo, hi]. A bool, a string or a fraction is
// not one: the wrong type is a malformed state, never silently coerced.
std::optional<qint64> jsonInt(const QJsonValue& v, qint64 lo, qint64 hi)
{
    if (!v.isDouble()) { return std::nullopt; }
    const double d = v.toDouble();
    if (!std::isfinite(d) || d != std::floor(d) || d < static_cast<double>(lo)
        || d > static_cast<double>(hi)) {
        return std::nullopt;
    }
    return static_cast<qint64>(d);
}

// The radio sends switches as 0/1; a JSON boolean is accepted as well.
std::optional<bool> jsonFlag(const QJsonValue& v)
{
    if (v.isBool()) { return v.toBool(); }
    if (const auto n = jsonInt(v, 0, 1)) { return *n != 0; }
    return std::nullopt;
}

// Reads `key` into `out` when present. Returns false for a present but malformed
// value; an absent key leaves the default.
bool readInt(const QJsonObject& o, const char* key, qint64 lo, qint64 hi, int& out)
{
    const auto it = o.constFind(QLatin1String(key));
    if (it == o.constEnd()) { return true; }
    const auto n = jsonInt(*it, lo, hi);
    if (!n) { return false; }
    out = static_cast<int>(*n);
    return true;
}

bool readFlag(const QJsonObject& o, const char* key, bool& out)
{
    const auto it = o.constFind(QLatin1String(key));
    if (it == o.constEnd()) { return true; }
    const auto f = jsonFlag(*it);
    if (!f) { return false; }
    out = *f;
    return true;
}

bool parseFiniteDouble(QByteArrayView text, double& out)
{
    bool ok = false;
    const double d = QByteArray(text).toDouble(&ok);   // C locale, never the user's
    if (!ok || !std::isfinite(d)) { return false; }
    out = d;
    return true;
}

bool startsWith(QByteArrayView line, QByteArrayView word)
{
    return line.startsWith(word)
        && (line.size() == word.size() || line.at(word.size()) == ' ');
}

QString restAfter(QByteArrayView line, QByteArrayView word)
{
    return line.size() > word.size()
        ? QString::fromUtf8(line.sliced(word.size() + 1)).trimmed() : QString();
}

quint32 readLe32(const char* p)
{
    quint32 v;
    std::memcpy(&v, p, sizeof v);
    return qFromLittleEndian(v);
}

void writeLe32(char* p, quint32 v)
{
    v = qToLittleEndian(v);
    std::memcpy(p, &v, sizeof v);
}

// Index = the radio's mode number (src/radio_types.h).
constexpr const char* kNeutralModes[10] = {
    "LSB", "DIGL", "USB", "DIGU", "CW", "CWL", "AM", "FM", "SAM", "WFM"};
constexpr const char* kNeutralAgc[4] = {"off", "slow", "fast", "med"};

}  // namespace

std::optional<PanelState> parsePanelState(QByteArrayView json)
{
    if (json.size() > kMaxStateJsonBytes || json.isEmpty()) { return std::nullopt; }
    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(QByteArray(json), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) { return std::nullopt; }
    const QJsonObject o = doc.object();

    PanelState s;
    for (const char* key : {"freq", "mode", "flo", "fhi", "zoom", "pre", "tx"}) {
        if (!o.contains(QLatin1String(key))) { return std::nullopt; }
    }
    // 2^32 - 1: the spectrum header carries the centre as a u32.
    const auto freq = jsonInt(o.value(QLatin1String("freq")), 0, 4294967295LL);
    if (!freq) { return std::nullopt; }
    s.freq = *freq;

    if (!readInt(o, "mode", 0, 9, s.mode)
        || !readInt(o, "flo", -100000, 100000, s.flo)
        || !readInt(o, "fhi", -100000, 100000, s.fhi)
        || !readInt(o, "kt", 0, 5000, s.kt)
        || !readInt(o, "agc", 0, 3, s.agc)
        || !readInt(o, "sql", 0, 1000, s.sql)
        || !readInt(o, "rfg", 0, 1000, s.rfg)
        || !readInt(o, "vol", 0, 1000, s.vol)
        || !readInt(o, "step", 0, 10000000, s.step)
        || !readInt(o, "zoom", 1, 8, s.zoom)
        || !readInt(o, "vfo", 0, 15, s.vfo)
        || !readInt(o, "bat", -1, 1000, s.bat)
        || !readInt(o, "tune_s", 0, 100000, s.tuneS)) {
        return std::nullopt;
    }
    if (!readFlag(o, "pre", s.pre) || !readFlag(o, "att", s.att)
        || !readFlag(o, "nb", s.nb) || !readFlag(o, "nr", s.nr)
        || !readFlag(o, "atu", s.atu) || !readFlag(o, "tx", s.tx)
        || !readFlag(o, "lock", s.lock) || !readFlag(o, "tune", s.tune)
        || !readFlag(o, "ulock", s.ulock) || !readFlag(o, "cwrise", s.cwrise)) {
        return std::nullopt;
    }
    if (const auto it = o.constFind(QLatin1String("pwr")); it != o.constEnd()) {
        if (!it->isDouble()) { return std::nullopt; }
        const double w = it->toDouble();
        if (!std::isfinite(w) || w < 0.0 || w > 1000.0) { return std::nullopt; }
        s.pwr = w;
    }
    if (const auto it = o.constFind(QLatin1String("app")); it != o.constEnd()) {
        if (!it->isString() || it->toString().size() > 64) { return std::nullopt; }
        s.app = it->toString();
    }
    return s;
}

PanelLine classifyPanelLine(QByteArrayView line)
{
    PanelLine out;
    if (line.size() > kMaxPanelLineBytes) { return out; }
    if (startsWith(line, "hello")) {
        // "hello <version...> <boot>": the version can contain spaces, the boot
        // value is the last token.
        const QByteArrayView body = line.size() > 6 ? line.sliced(6) : QByteArrayView();
        const qsizetype sp = body.lastIndexOf(' ');
        if (sp <= 0 || sp + 1 >= body.size()) { return out; }
        out.kind = PanelLineKind::Hello;
        out.version = QString::fromUtf8(body.first(sp)).trimmed();
        out.boot = QString::fromUtf8(body.sliced(sp + 1)).trimmed();
        return out;
    }
    if (startsWith(line, "role")) {
        out.kind = PanelLineKind::Role;
        out.text = restAfter(line, "role");
        return out;
    }
    if (startsWith(line, "ctl")) {
        out.kind = PanelLineKind::Ctl;
        out.text = restAfter(line, "ctl");
        return out;
    }
    const auto numberLine = [&](QByteArrayView word, PanelLineKind kind) {
        if (!startsWith(line, word) || line.size() <= word.size() + 1) { return false; }
        bool ok = false;
        const int n = QByteArray(line.sliced(word.size() + 1)).trimmed().toInt(&ok);
        if (!ok || n < 0) { return false; }
        out.kind = kind;
        out.number = n;
        return true;
    };
    if (numberLine("modes", PanelLineKind::Modes)
        || numberLine("volmax", PanelLineKind::VolMax)
        || numberLine("pwrmax", PanelLineKind::PwrMax)) {
        return out;
    }
    if (startsWith(line, "state")) {
        if (line.size() <= 6) { return out; }
        auto state = parsePanelState(line.sliced(6));
        if (!state) { return out; }
        out.kind = PanelLineKind::State;
        out.state = std::move(state);
        return out;
    }
    if (startsWith(line, "m")) {
        double dbm = 0.0;
        if (line.size() > 2 && parseFiniteDouble(QByteArrayView(line.sliced(2)).trimmed(), dbm)) {
            out.kind = PanelLineKind::SMeter;
            out.dbm = dbm;
        }
        return out;
    }
    if (startsWith(line, "t")) {
        const QList<QByteArray> parts = QByteArray(line.sliced(std::min<qsizetype>(2, line.size())))
                                            .simplified().split(' ');
        double w = 0.0, swr = 0.0, alc = 0.0;
        if (parts.size() == 3 && parseFiniteDouble(parts[0], w)
            && parseFiniteDouble(parts[1], swr) && parseFiniteDouble(parts[2], alc)) {
            out.kind = PanelLineKind::TxMeters;
            out.watts = w;
            out.swr = swr;
            out.alc = alc;
        }
        return out;
    }
    if (startsWith(line, "tx")) {
        const QByteArray v = QByteArray(line.size() > 3 ? line.sliced(3) : QByteArrayView()).trimmed();
        if (v == "0" || v == "1") {
            out.kind = PanelLineKind::TxState;
            out.tx = v == "1";
        }
        return out;
    }
    if (startsWith(line, "pong")) {
        out.kind = PanelLineKind::Pong;
        bool ok = false;
        const quint64 seq = QByteArray(line.sliced(std::min<qsizetype>(4, line.size()))).trimmed().toULongLong(&ok);
        if (ok) { out.pongSeq = seq; }
        return out;
    }
    if (startsWith(line, "err")) {
        out.kind = PanelLineKind::Err;
        out.text = restAfter(line, "err");
        return out;
    }
    if (startsWith(line, "paired")) {
        out.kind = PanelLineKind::Paired;
        out.text = restAfter(line, "paired");
        return out;
    }
    if (startsWith(line, "pairing")) {
        out.kind = PanelLineKind::PairingShown;
        out.text = restAfter(line, "pairing");
        return out;
    }
    return out;
}

std::optional<SpectrumFrame> parseSpectrumFrame(QByteArrayView frame)
{
    constexpr qsizetype kHeader = 16;
    if (frame.size() < kHeader) { return std::nullopt; }
    const char* p = frame.constData();
    quint16 mark, n;
    std::memcpy(&mark, p, 2);
    std::memcpy(&n, p + 2, 2);
    mark = qFromLittleEndian(mark);
    n = qFromLittleEndian(n);
    if (mark != 0xFFFF || n < 1 || n > kMaxSpectrumBins) { return std::nullopt; }
    if (frame.size() != kHeader + static_cast<qsizetype>(n)) { return std::nullopt; }
    SpectrumFrame out;
    out.centreHz = readLe32(p + 4);
    out.widthHz = readLe32(p + 8);
    out.seq = readLe32(p + 12);
    if (out.widthHz == 0) { return std::nullopt; }
    out.bins.resize(n);
    std::memcpy(out.bins.data(), p + kHeader, n);
    return out;
}

std::vector<float> spectrumToDbm(const SpectrumFrame& frame, int zoom, bool preampOn)
{
    const double lift = 3.0 * std::log2(static_cast<double>(std::clamp(zoom, 1, 8)));
    const double offset = lift + (preampOn ? kPreampGainDb : 0.0);
    std::vector<float> dbm;
    dbm.reserve(static_cast<std::size_t>(frame.bins.size()));
    for (const qint8 bin : frame.bins) {
        dbm.push_back(static_cast<float>(static_cast<double>(bin) - offset));
    }
    return dbm;
}

std::optional<TciAudioFrame> parseTciAudio(QByteArrayView frame)
{
    if (frame.size() < static_cast<qsizetype>(kTciAudioHeaderBytes)) { return std::nullopt; }
    const char* p = frame.constData();
    TciAudioFrame out;
    TciAudioHeader& h = out.header;
    h.receiver = readLe32(p);
    h.sampleRate = readLe32(p + 4);
    h.format = readLe32(p + 8);
    h.codec = readLe32(p + 12);
    h.crc = readLe32(p + 16);
    h.length = readLe32(p + 20);
    h.type = readLe32(p + 24);
    h.channels = readLe32(p + 28);
    if (h.type > 3 || h.format != kTciFormatFloat32 || h.channels != 1
        || h.length > kMaxTciAudioSamples) {
        return std::nullopt;
    }
    // Checked before anything is allocated from the peer's length.
    const qsizetype payload = frame.size() - static_cast<qsizetype>(kTciAudioHeaderBytes);
    if (payload != static_cast<qsizetype>(h.length) * 4) { return std::nullopt; }
    out.samples.resize(h.length);
    if (h.length > 0) {
        std::memcpy(out.samples.data(), p + kTciAudioHeaderBytes, static_cast<std::size_t>(payload));
    }
    // memcpy of little-endian float32 is exact on every supported (little-endian) host.
    for (const float s : out.samples) {
        if (!std::isfinite(s)) { return std::nullopt; }
    }
    return out;
}

QByteArray encodeTciAudioHeader(const TciAudioHeader& header)
{
    QByteArray out(static_cast<qsizetype>(kTciAudioHeaderBytes), '\0');
    char* p = out.data();
    writeLe32(p, header.receiver);
    writeLe32(p + 4, header.sampleRate);
    writeLe32(p + 8, header.format);
    writeLe32(p + 12, header.codec);
    writeLe32(p + 16, header.crc);
    writeLe32(p + 20, header.length);
    writeLe32(p + 24, header.type);
    writeLe32(p + 28, header.channels);
    return out;
}

std::vector<TciCommand> parseTciText(const QString& frame)
{
    std::vector<TciCommand> out;
    if (frame.toUtf8().size() > kMaxTciTextBytes) { return out; }
    for (const QString& raw : frame.split(QLatin1Char(';'))) {
        const QString text = raw.trimmed();
        if (text.isEmpty()) { continue; }
        TciCommand c;
        const qsizetype colon = text.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            c.name = text;
        } else {
            c.name = text.left(colon).trimmed();
            const QString args = text.mid(colon + 1);
            for (const QString& a : args.split(QLatin1Char(','))) { c.args << a.trimmed(); }
        }
        if (!c.name.isEmpty()) { out.push_back(std::move(c)); }
    }
    return out;
}

QString tciAudioSampleRateCommand() { return QStringLiteral("audio_samplerate:24000;"); }
QString tciAudioSampleTypeCommand() { return QStringLiteral("audio_stream_sample_type:float32;"); }
QString tciAudioChannelsCommand() { return QStringLiteral("audio_stream_channels:1;"); }
QString tciAudioStartCommand() { return QStringLiteral("audio_start:0;"); }
QString tciAudioStopCommand() { return QStringLiteral("audio_stop:0;"); }

namespace {
constexpr const char* kTciModulation[10] = {
    "lsb", "digl", "usb", "digu", "cw", "cwr", "am", "nfm", "sam", "wfm"};
constexpr const char* kTciAgc[4] = {"off", "slow", "fast", "auto"};
}  // namespace

std::optional<QString> tciVfoCommand(qint64 hz)
{
    if (hz < 0 || hz > 9999999999LL) { return std::nullopt; }
    return QStringLiteral("vfo:0,0,%1;").arg(hz);
}

std::optional<QString> tciModulationCommand(int radioMode)
{
    if (radioMode < 0 || radioMode > 9) { return std::nullopt; }
    return QStringLiteral("modulation:0,%1;").arg(QLatin1String(kTciModulation[radioMode]));
}

std::optional<QString> tciFilterCommand(int loHz, int hiHz)
{
    if (loHz < 0 || hiHz > 999999 || loHz >= hiHz) { return std::nullopt; }
    return QStringLiteral("rx_filter_band:0,%1,%2;").arg(loHz).arg(hiHz);
}

std::optional<QString> tciAgcCommand(int radioAgc)
{
    if (radioAgc < 0 || radioAgc > 3) { return std::nullopt; }
    return QStringLiteral("agc_mode:0,%1;").arg(QLatin1String(kTciAgc[radioAgc]));
}

std::optional<QString> tciRitOffsetCommand(int hz)
{
    if (hz < -kX6200RitMaxHz || hz > kX6200RitMaxHz) { return std::nullopt; }
    return QStringLiteral("rit_offset:0,%1;").arg(hz);
}

QString tciTrxStartCommand() { return QStringLiteral("trx:0,true,tci;"); }
QString tciTrxStopCommand() { return QStringLiteral("trx:0,false;"); }

TciCwText tciCwMacrosCommand(const QString& text)
{
    static const QString keyable = QStringLiteral("!\"$',-./:;=?@_");
    if (text.size() > kX6200CwTextMax) {
        return {std::nullopt, QStringLiteral("X6200 CW text is limited to %1 characters a message")
                                  .arg(kX6200CwTextMax)};
    }
    QString wire;
    wire.reserve(text.size());
    bool keys = false;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const QChar ch = text.at(i);
        const char16_t u = ch.unicode();
        const bool letterOrDigit = (u >= u'A' && u <= u'Z') || (u >= u'a' && u <= u'z')
            || (u >= u'0' && u <= u'9');
        if (u == u' ') {
            wire.append(ch);
            continue;
        }
        if (!letterOrDigit && !keyable.contains(ch)) {
            return {std::nullopt,
                    QStringLiteral("the X6200 cannot key the character at position %1").arg(i + 1)};
        }
        keys = true;
        wire.append(u == u':' ? QChar(u'^') : u == u',' ? QChar(u'~') : u == u';' ? QChar(u'*') : ch);
    }
    if (!keys) { return {std::nullopt, QStringLiteral("message is empty")}; }
    return {QStringLiteral("cw_macros:0,%1;").arg(wire), {}};
}

QString tciCwMacrosStopCommand() { return QStringLiteral("cw_macros_stop;"); }

std::optional<QString> tciDriveCommand(int percent)
{
    if (percent < 0 || percent > 100) { return std::nullopt; }
    return QStringLiteral("drive:0,%1;").arg(percent);
}

int driveForWatts(double watts)
{
    if (!std::isfinite(watts)) { return 0; }
    const double d = std::round((watts - kX6200PowerMinW) * 100.0 / (kX6200PowerMaxW - kX6200PowerMinW));
    return static_cast<int>(std::clamp(d, 0.0, 100.0));
}

double wattsForDrive(int percent)
{
    return kX6200PowerMinW + std::clamp(percent, 0, 100) * (kX6200PowerMaxW - kX6200PowerMinW) / 100.0;
}

std::optional<quint32> parseTciChrono(QByteArrayView frame)
{
    if (frame.size() != static_cast<qsizetype>(kTciAudioHeaderBytes)) { return std::nullopt; }
    const char* p = frame.constData();
    const quint32 rate = readLe32(p + 4);
    const quint32 format = readLe32(p + 8);
    const quint32 length = readLe32(p + 20);
    const quint32 type = readLe32(p + 24);
    const quint32 channels = readLe32(p + 28);
    if (type != kTciTypeTxChrono || format != kTciFormatFloat32 || channels != 1 || rate != 24000
        || length < 1 || length > kMaxTciTxSamples) {
        return std::nullopt;
    }
    return length;
}

std::optional<QByteArray> encodeTciTxAudio(const std::vector<float>& mono)
{
    if (mono.empty() || mono.size() > kMaxTciTxSamples) { return std::nullopt; }
    TciAudioHeader h;
    h.receiver = 0;
    h.sampleRate = 24000;
    h.format = kTciFormatFloat32;
    h.length = static_cast<quint32>(mono.size());
    h.type = kTciTypeTxAudio;
    h.channels = 1;
    QByteArray out = encodeTciAudioHeader(h);
    out.resize(out.size() + static_cast<qsizetype>(mono.size()) * 4);
    char* p = out.data() + kTciAudioHeaderBytes;
    for (const float raw : mono) {
        const float s = std::isfinite(raw) ? std::clamp(raw, -1.0f, 1.0f) : 0.0f;
        std::memcpy(p, &s, 4);   // little-endian float32 on every supported host
        p += 4;
    }
    return out;
}

std::optional<bool> parseTciTrxReply(const QString& text)
{
    std::optional<bool> out;
    for (const TciCommand& c : parseTciText(text)) {
        if (c.name.compare(QLatin1String("trx"), Qt::CaseInsensitive) != 0 || c.args.size() < 2
            || c.args[0] != QLatin1String("0")) {
            continue;
        }
        if (c.args[1].compare(QLatin1String("true"), Qt::CaseInsensitive) == 0) {
            out = true;
        } else if (c.args[1].compare(QLatin1String("false"), Qt::CaseInsensitive) == 0) {
            out = false;
        }
    }
    return out;
}

bool parseTciCwMacrosEmpty(const QString& text)
{
    for (const TciCommand& c : parseTciText(text)) {
        if (c.name.compare(QLatin1String("cw_macros_empty"), Qt::CaseInsensitive) == 0
            && c.args.size() == 1 && c.args[0] == QLatin1String("0")) {
            return true;
        }
    }
    return false;
}

std::optional<int> parseTciCwSpeed(const QString& text)
{
    std::optional<int> out;
    for (const TciCommand& c : parseTciText(text)) {
        if ((c.name.compare(QLatin1String("cw_macros_speed"), Qt::CaseInsensitive) != 0
             && c.name.compare(QLatin1String("cw_keyer_speed"), Qt::CaseInsensitive) != 0)
            || c.args.isEmpty() || c.args.size() > 2
            || (c.args.size() == 2 && c.args[0] != QLatin1String("0"))) {
            continue;
        }
        bool ok = false;
        const int wpm = c.args.last().toInt(&ok);
        if (ok && wpm >= 5 && wpm <= 100) { out = wpm; }
    }
    return out;
}

std::optional<int> parseTciRitOffset(const QString& text)
{
    std::optional<int> out;
    for (const TciCommand& c : parseTciText(text)) {
        if (c.name.compare(QLatin1String("rit_offset"), Qt::CaseInsensitive) != 0 || c.args.size() < 2
            || c.args[0] != QLatin1String("0")) {
            continue;
        }
        bool ok = false;
        const int hz = c.args[1].toInt(&ok);
        if (ok && hz >= -kX6200RitMaxHz && hz <= kX6200RitMaxHz) { out = hz; }
    }
    return out;
}

namespace {

std::optional<PanelRole> roleFromWord(const QString& word)
{
    if (word == QLatin1String("view")) { return PanelRole::View; }
    if (word == QLatin1String("operate")) { return PanelRole::Operate; }
    if (word == QLatin1String("admin")) { return PanelRole::Admin; }
    return std::nullopt;
}

std::optional<bool> bitFromWord(const QString& word)
{
    if (word == QLatin1String("0")) { return false; }
    if (word == QLatin1String("1")) { return true; }
    return std::nullopt;
}

}  // namespace

std::optional<PanelRoleLine> parsePanelRole(const QString& text)
{
    const QStringList w = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (w.size() < 3) { return std::nullopt; }
    const auto role = roleFromWord(w[0]);
    const auto tx = bitFromWord(w[1]);
    if (!role || !tx) { return std::nullopt; }
    return PanelRoleLine{*role, *tx, w.mid(2).join(QLatin1Char(' '))};
}

std::optional<PanelControl> parsePanelCtl(const QString& text)
{
    const QStringList w = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (w.size() < 2) { return std::nullopt; }
    const auto mine = bitFromWord(w.last());
    if (!mine) { return std::nullopt; }
    PanelControl c;
    c.mine = *mine;
    if (w[0] == QLatin1String("browser")) {
        if (w.size() < 3) { return std::nullopt; }
        c.holder = PanelControlHolder::Browser;
        c.name = w.mid(1, w.size() - 2).join(QLatin1Char(' '));
        return c;
    }
    if (w.size() != 2 || c.mine) { return std::nullopt; }   // only a browser holder can be ours
    if (w[0] == QLatin1String("none")) { c.holder = PanelControlHolder::None; }
    else if (w[0] == QLatin1String("local")) { c.holder = PanelControlHolder::Local; }
    else if (w[0] == QLatin1String("tci")) { c.holder = PanelControlHolder::Tci; }
    else { return std::nullopt; }
    return c;
}

bool validPanelToken(const QString& token)
{
    static const QRegularExpression re(QStringLiteral("\\A[0-9a-f]{32}\\z"));
    return re.match(token).hasMatch();
}

std::optional<PanelPaired> parsePanelPaired(const QString& text)
{
    const QStringList w = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (w.size() != 3 || !validPanelToken(w[0])) { return std::nullopt; }
    const auto role = roleFromWord(w[1]);
    const auto tx = bitFromWord(w[2]);
    if (!role || !tx) { return std::nullopt; }
    return PanelPaired{w[0], *role, *tx};
}

QString panelSessionName(const QString& wanted)
{
    QString out;
    for (const QChar ch : wanted) {
        const char16_t u = ch.unicode();
        const bool ascii = u < 0x80;
        if (ascii && (std::isalnum(static_cast<unsigned char>(u)) || QStringLiteral(" -_./'").contains(ch))) {
            out.append(ch);
        }
        if (out.size() == 24) { break; }
    }
    while (out.endsWith(QLatin1Char(' '))) { out.chop(1); }
    while (out.startsWith(QLatin1Char(' '))) { out.remove(0, 1); }
    return out.isEmpty() ? QStringLiteral("AetherSDR") : out;
}

std::optional<QString> panelAuthCommand(const QString& token)
{
    if (!validPanelToken(token)) { return std::nullopt; }
    return QStringLiteral("auth ") + token;
}

QString panelPairRequestCommand() { return QStringLiteral("pair?"); }

std::optional<QString> panelPairCommand(const QString& code, const QString& name)
{
    static const QRegularExpression six(QStringLiteral("\\A[0-9]{6}\\z"));
    if (!six.match(code).hasMatch()) { return std::nullopt; }
    return QStringLiteral("pair %1 %2").arg(code, panelSessionName(name));
}

QString panelUnpairCommand() { return QStringLiteral("unpair"); }
QString panelControlTakeCommand() { return QStringLiteral("control take"); }

std::optional<QString> panelSetFreqCommand(qint64 hz)
{
    if (hz <= 0 || hz > 9999999999LL) { return std::nullopt; }
    return QStringLiteral("set freq %1").arg(hz);
}

std::optional<QString> panelSetModeCommand(int radioMode)
{
    if (radioMode < 0 || radioMode > 9) { return std::nullopt; }
    return QStringLiteral("set mode %1").arg(radioMode);
}

std::optional<QString> panelSetFilterCommand(int loHz, int hiHz)
{
    if (loHz < 0 || hiHz <= loHz || hiHz > 999999) { return std::nullopt; }
    return QStringLiteral("set filter %1 %2").arg(loHz).arg(hiHz);
}

std::optional<QString> panelSetAgcCommand(int radioAgc)
{
    if (radioAgc < 0 || radioAgc > 3) { return std::nullopt; }
    return QStringLiteral("set agc %1").arg(radioAgc);
}

std::optional<QString> panelSetLockCommand(bool locked)
{
    return QStringLiteral("set lock %1").arg(locked ? 1 : 0);
}

int panelRxValue(PanelRxControl control, const PanelState& state)
{
    switch (control) {
    case PanelRxControl::RfGain: return state.rfg;
    case PanelRxControl::Preamp: return state.pre ? 1 : 0;
    case PanelRxControl::Attenuator: return state.att ? 1 : 0;
    case PanelRxControl::NoiseBlanker: return state.nb ? 1 : 0;
    case PanelRxControl::NoiseReduction: return state.nr ? 1 : 0;
    case PanelRxControl::Squelch: return state.sql;
    }
    return 0;
}

int panelRxMaximum(PanelRxControl control)
{
    return control == PanelRxControl::RfGain || control == PanelRxControl::Squelch ? 100 : 1;
}

std::optional<QString> panelSetRxCommand(PanelRxControl control, int value)
{
    if (value < 0 || value > panelRxMaximum(control)) { return std::nullopt; }
    const char* name = nullptr;
    switch (control) {
    case PanelRxControl::RfGain: name = "rfg"; break;
    case PanelRxControl::Preamp: name = "pre"; break;
    case PanelRxControl::Attenuator: name = "att"; break;
    case PanelRxControl::NoiseBlanker: name = "nb"; break;
    case PanelRxControl::NoiseReduction: name = "nr"; break;
    case PanelRxControl::Squelch: name = "sql"; break;
    }
    if (!name) { return std::nullopt; }
    return QStringLiteral("set %1 %2").arg(QLatin1String(name)).arg(value);
}

std::optional<QString> panelSetPowerCommand(int tenths)
{
    if (tenths < 1 || tenths > 80) { return std::nullopt; }
    return QStringLiteral("set pwr %1").arg(tenths);
}

std::optional<QString> panelTuneCommand(bool on, quint32 press)
{
    if (!on) { return QStringLiteral("tune 0"); }
    if (press == 0) { return std::nullopt; }
    return QStringLiteral("tune 1 %1").arg(press);
}

QString panelSetAtuCommand(bool inLine)
{
    return inLine ? QStringLiteral("set atu 1") : QStringLiteral("set atu 0");
}

std::optional<QString> panelSetZoomCommand(int zoom)
{
    if (zoom != 1 && zoom != 2 && zoom != 4 && zoom != 8) { return std::nullopt; }
    return QStringLiteral("set zoom %1").arg(zoom);
}

double x6200RadioSpanHz(int zoom, bool raw)
{
    const int z = std::clamp(zoom, 1, 8);
    if (raw) {
        int dec = 0;
        for (int v = z; v > 1; v >>= 1) { ++dec; }
        return 192000.0 / static_cast<double>(1 << std::min(dec, 2));
    }
    return 100000.0 / static_cast<double>(z);
}

int x6200ZoomForView(double viewHz, bool raw)
{
    if (!std::isfinite(viewHz) || viewHz <= 0.0) { return 1; }
    int best = 1;
    for (const int z : {1, 2, 4, 8}) {
        if (raw && z == 8) { break; }
        if (x6200RadioSpanHz(z, raw) >= viewHz * 1.25) { best = z; }
    }
    return best;
}

double x6200ClampViewCentreHz(double wantedHz, double dialHz, double viewHz, double radioSpanHz)
{
    if (!std::isfinite(wantedHz) || !std::isfinite(dialHz) || !std::isfinite(viewHz)
        || !std::isfinite(radioSpanHz) || viewHz >= radioSpanHz) {
        return dialHz;
    }
    const double room = (radioSpanHz - viewHz) / 2.0;
    return std::clamp(wantedHz, dialHz - room, dialHz + room);
}

std::vector<float> cropSpectrumToView(const std::vector<float>& bins, double centreHz, double spanHz,
                                      double viewCentreHz, double viewHz, float floorDbm)
{
    if (bins.empty() || !std::isfinite(centreHz) || !std::isfinite(spanHz) || !std::isfinite(viewCentreHz)
        || !std::isfinite(viewHz) || spanHz <= 0.0 || viewHz <= 0.0) {
        return {};
    }
    const double width = spanHz / static_cast<double>(bins.size());
    const double count = std::clamp(std::round(viewHz / width), 1.0, 4096.0);
    const auto m = static_cast<std::size_t>(count);
    const double lo = centreHz - spanHz / 2.0;
    const double first = viewCentreHz - viewHz / 2.0;
    const double step = viewHz / count;
    std::vector<float> out(m, floorDbm);
    for (std::size_t j = 0; j < m; ++j) {
        const double f = first + (static_cast<double>(j) + 0.5) * step;
        const double k = std::floor((f - lo) / width);
        if (k >= 0.0 && k < static_cast<double>(bins.size())) {
            out[j] = bins[static_cast<std::size_t>(k)];
        }
    }
    return out;
}

QString panelAtuKeyCommand(bool down)
{
    return down ? QStringLiteral("key ATU 1") : QStringLiteral("key ATU 0");
}

QString x6200CredentialId(const QString& host, quint16 panelPort)
{
    const QString key = QStringLiteral("x6200|%1|%2").arg(host.trimmed().toLower()).arg(panelPort);
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Sha256).toHex());
}

std::optional<RawSpectrumFrame> parseRawSpectrumFrame(QByteArrayView frame)
{
    constexpr qsizetype kHeader = 20;
    if (frame.size() < kHeader) { return std::nullopt; }
    const auto* p = reinterpret_cast<const uchar*>(frame.constData());
    const auto u16 = [p](qsizetype o) { return quint16(p[o] | (p[o + 1] << 8)); };
    const auto u32 = [p](qsizetype o) {
        return quint32(p[o]) | (quint32(p[o + 1]) << 8) | (quint32(p[o + 2]) << 16) | (quint32(p[o + 3]) << 24);
    };
    if (u16(0) != kRawSpectrumMark) { return std::nullopt; }
    const quint16 n = u16(2);
    if (n < 1 || n > 4096 || frame.size() != kHeader + 2 * qsizetype(n)) { return std::nullopt; }
    RawSpectrumFrame out;
    out.centreHz = u32(4);
    out.spanHz = u32(8);
    out.seq = u32(12);
    out.kind = p[16];
    out.flags = p[17];
    out.zoom = p[18];
    if (out.spanHz == 0 || (out.kind != kRawKindBaseDbm && out.kind != kRawKindIqDb)) { return std::nullopt; }
    out.db.resize(n);
    for (quint16 i = 0; i < n; ++i) {
        const auto v = qint16(u16(kHeader + 2 * qsizetype(i)));
        out.db[i] = v == std::numeric_limits<qint16>::min() ? std::numeric_limits<float>::quiet_NaN()
                                                             : float(v) / 10.0f;
    }
    return out;
}

QString panelPsdQueryCommand() { return QStringLiteral("psd?"); }

std::optional<QString> neutralModeForRadio(int radioMode)
{
    if (radioMode < 0 || radioMode > 9) { return std::nullopt; }
    return QString::fromLatin1(kNeutralModes[radioMode]);
}

std::optional<int> radioModeForNeutral(const QString& neutralMode)
{
    const QString u = neutralMode.trimmed().toUpper();
    for (int i = 0; i < 10; ++i) {
        if (u == QLatin1String(kNeutralModes[i])) { return i; }
    }
    // Spellings other AetherSDR sources use for modes the radio has.
    if (u == QLatin1String("NFM")) { return 7; }
    if (u == QLatin1String("CWU")) { return 4; }
    if (u == QLatin1String("CWR")) { return 5; }
    return std::nullopt;
}

QStringList neutralModeList()
{
    QStringList list;
    for (const char* m : kNeutralModes) { list << QString::fromLatin1(m); }
    return list;
}

QStringList neutralReceiveOnlyModes() { return {QStringLiteral("WFM")}; }

std::optional<QString> neutralAgcForRadio(int radioAgc)
{
    if (radioAgc < 0 || radioAgc > 3) { return std::nullopt; }
    return QString::fromLatin1(kNeutralAgc[radioAgc]);
}

std::optional<int> radioAgcForNeutral(const QString& neutralAgc)
{
    const QString l = neutralAgc.trimmed().toLower();
    for (int i = 0; i < 4; ++i) {
        if (l == QLatin1String(kNeutralAgc[i])) { return i; }
    }
    if (l == QLatin1String("auto")) { return 3; }
    return std::nullopt;
}

FilterEdges sliceFilterEdges(int radioMode, int flo, int fhi)
{
    // The radio orders the edges itself, but this is a boundary: do not trust it.
    const int lo = std::min(std::abs(flo), std::abs(fhi));
    const int hi = std::max(std::abs(flo), std::abs(fhi));
    switch (radioMode) {
    case 0:   // LSB
    case 1:   // DIGL
        return {-hi, -lo};
    case 2:   // USB
    case 3:   // DIGU
        return {lo, hi};
    case 4:   // CW
    case 5:   // CW-R
        // CW is symmetric about the tone and the slice frequency already is the
        // tone (CivCodec.cpp: "CW is symmetric about the PITCH"), for CW-R too:
        // the Icom neutral "CWL" is centred as well.
        return {-(hi - lo) / 2, (hi - lo) / 2};
    default:  // AM, NFM, SAM, WFM straddle the carrier; the edges are audio edges
        return {-hi, hi};
    }
}

std::optional<RadioFilter> radioFilterForSlice(int radioMode, int lowHz, int highHz,
                                               int keyTone, int currentFlo)
{
    constexpr int kMaxFilterHz = 20000;
    // Widen before any arithmetic: these come from the UI, not from a parser.
    const qint64 lo = lowHz, hi = highHz;
    qint64 flo = 0, fhi = 0;
    switch (radioMode) {
    case 0:   // LSB
    case 1:   // DIGL: the slice edges are negative, the radio's are their magnitudes
        flo = std::llabs(hi);
        fhi = std::llabs(lo);
        break;
    case 2:   // USB
    case 3:   // DIGU
        flo = lo;
        fhi = hi;
        break;
    case 4:   // CW
    case 5:   // CW-R: the slice is symmetric about the dial, the radio's edges about the tone
        flo = std::max<qint64>(0, keyTone - (hi - lo) / 2);
        fhi = keyTone + (hi - lo) / 2;
        break;
    case 6:   // AM
    case 7:   // NFM
    case 8:   // SAM
    case 9:   // WFM: audio edges; the low edge is the radio's, not ours to move
        flo = currentFlo;
        fhi = std::max(std::llabs(lo), std::llabs(hi));
        break;
    default:
        return std::nullopt;
    }
    if (flo < 0 || fhi <= flo || fhi > kMaxFilterHz) { return std::nullopt; }
    return RadioFilter{static_cast<int>(flo), static_cast<int>(fhi)};
}

}  // namespace AetherSDR::xiegu

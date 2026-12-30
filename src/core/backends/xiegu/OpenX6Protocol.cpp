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

// Index = the radio's mode number (src/radio_types.h).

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

}  // namespace AetherSDR::xiegu

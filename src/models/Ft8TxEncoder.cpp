// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8TxEncoder.h"

#include "Ft4Encode.h"
#include "Ft8Pack77.h"

#include <QDir>
#include <QFileInfo>
#include <QLoggingCategory>
#include <QProcess>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>

namespace AetherSDR {

Q_LOGGING_CATEGORY(lcFt8Enc, "aether.ft8ft4", QtInfoMsg)

namespace {

constexpr int kToolTimeoutMs = 5000;
constexpr int kMaxMessageChars = 37;      // genft4 / ft8code message buffer

// ft8code prints the table with fixed columns:
//   " 1. " + message (37) + " " + decoded (37) + Err flag + i3.n3 + type name
constexpr int kDecodedColumn = 42;
constexpr int kDecodedWidth = 37;

Ft8TxEncoding refuse(const QString& why)
{
    Ft8TxEncoding e;
    e.error = why;
    return e;
}

} // namespace

QString Ft8TxEncoder::normalize(const QString& message)
{
    return message.toUpper().simplified();
}

Ft8TxEncoding Ft8TxEncoder::parseToolOutput(const QString& mode, const QString& requested,
                                            const QString& output)
{
    const bool ft8 = mode == "FT8";
    if (!ft8 && mode != "FT4") return refuse(QStringLiteral("unknown mode %1").arg(mode));
    const QString want = normalize(requested);
    const QStringList lines = output.split('\n');

    // The result row follows the dashed rule under the table header.
    int row = -1;
    for (int i = 0; i + 1 < lines.size(); ++i) {
        if (lines[i].startsWith(QLatin1String("-----"))) { row = i + 1; break; }
    }
    if (row < 0) return refuse(QStringLiteral("cannot read the %1 encoder output").arg(mode));
    const QString line = lines[row];
    if (line.size() < kDecodedColumn)
        return refuse(QStringLiteral("cannot read the %1 encoder output").arg(mode));
    const QString decoded =
        normalize(line.mid(kDecodedColumn, kDecodedWidth));
    const QString rest = line.mid(kDecodedColumn + kDecodedWidth);
    static const QRegularExpression typeRe(R"(^\s*\*?\s*(\d+)\.(\d*)\s+(.*)$)");
    const QRegularExpressionMatch m = typeRe.match(rest);
    if (!m.hasMatch())
        return refuse(QStringLiteral("cannot read the %1 message type").arg(mode));

    if (decoded != want) {
        return refuse(QStringLiteral("cannot send \"%1\" as written: %2 would send \"%3\"")
                          .arg(want, mode, decoded));
    }

    const int i3 = m.captured(1).toInt();
    const int n3 = m.captured(2).isEmpty() ? -1 : m.captured(2).toInt();

    // "Source-encoded message, 77 bits:" then one line of 77 digits (FT4 needs it; FT8 keeps it for the comparison).
    std::vector<int> bits;
    bool bitsFound = false, bitsBadChar = false;
    for (int i = 0; i + 1 < lines.size(); ++i) {
        if (!lines[i].startsWith(QLatin1String("Source-encoded message"))) continue;
        bitsFound = true;
        for (const QChar c : lines[i + 1]) {
            if (c.isSpace()) continue;
            if (c != QLatin1Char('0') && c != QLatin1Char('1')) { bitsBadChar = true; break; }
            bits.push_back(c.digitValue());
        }
        break;
    }
    const bool bitsBad = bitsBadChar || int(bits.size()) != kFt4MessageBits;

    std::vector<int> tones;
    if (ft8) {
        // "Channel symbols (79 tones):", a header row, then the tone digits.
        int sym = -1;
        for (int i = 0; i < lines.size(); ++i) {
            if (lines[i].startsWith(QLatin1String("Channel symbols"))) { sym = i; break; }
        }
        if (sym < 0 || sym + 2 >= lines.size())
            return refuse(QStringLiteral("the %1 encoder printed no tones").arg(mode));
        for (const QChar c : lines[sym + 2]) {
            if (c.isSpace()) continue;
            if (c < QLatin1Char('0') || c > QLatin1Char('7'))
                return refuse(QStringLiteral("unreadable %1 tone line").arg(mode));
            tones.push_back(c.digitValue());
        }
        if (tones.size() != 79) {
            return refuse(QStringLiteral("the %1 encoder printed %2 tones, expected 79")
                              .arg(mode).arg(tones.size()));
        }
        if (bitsBad) bits.clear();   // FT8 never needed them
    } else {
        if (!bitsFound) return refuse(QStringLiteral("the FT8 encoder printed no message bits"));
        if (bitsBadChar) return refuse(QStringLiteral("unreadable message bit line"));
        if (bitsBad) {
            return refuse(QStringLiteral("the FT8 encoder printed %1 message bits, expected 77").arg(bits.size()));
        }
        // pack77 stores i3 in bits 74-76 and, for i3 0, n3 in bits 71-73.
        const int bitsI3 = bits[74] * 4 + bits[75] * 2 + bits[76];
        const int bitsN3 = bits[71] * 4 + bits[72] * 2 + bits[73];
        if (bitsI3 != i3 || (i3 == 0 && bitsN3 != n3))
            return refuse(QStringLiteral("the message bits disagree with the message type"));
        tones = ft4Tones(bits);
        if (tones.size() != 103) return refuse(QStringLiteral("FT4 tone generation failed"));
    }
    const int maxTone = ft8 ? 7 : 3;
    for (int t : tones)
        if (t > maxTone) return refuse(QStringLiteral("a %1 tone is out of range").arg(mode));

    Ft8TxEncoding e;
    e.ok = true;
    e.tones = std::move(tones);
    e.bits = std::move(bits);
    e.message = decoded;
    e.i3 = i3;
    e.n3 = n3;
    e.typeName = m.captured(3).trimmed();
    return e;
}

namespace {

// The checks every backend makes before it packs anything: the mode, and a message that is not empty, not too long,
// printable ASCII, and never an argument the tool would take for an option. Empty error: msg is ready.
QString precheck(const QString& mode, const QString& message, QString* msg)
{
    if (mode != "FT8" && mode != "FT4") return QStringLiteral("unknown mode %1").arg(mode);
    *msg = Ft8TxEncoder::normalize(message);
    if (msg->isEmpty()) return QStringLiteral("empty message");
    if (msg->size() > kMaxMessageChars) return QStringLiteral("message too long");
    for (const QChar c : *msg)
        if (c.unicode() < 0x20 || c.unicode() > 0x7e)
            return QStringLiteral("message has characters FT8 cannot send");
    if (msg->startsWith(QLatin1Char('-'))) return QStringLiteral("a message cannot start with \"-\"");
    return {};
}

Ft8TxEncoding runFt8code(const QString& mode, const QString& msg, const QString& toolDir)
{
    const QString tool = QDir(toolDir).filePath(Ft8TxEncoder::toolFileName());
    const QFileInfo info(tool);
    if (!info.isFile() || !info.isExecutable())
        return refuse(QStringLiteral("%1 not found in %2").arg(info.fileName(), toolDir));

    QTemporaryDir work;   // ft8code writes nothing, but never run it in the user's folder
    QProcess p;
    if (work.isValid()) p.setWorkingDirectory(work.path());
    p.start(tool, {msg});
    if (!p.waitForStarted(kToolTimeoutMs))
        return refuse(QStringLiteral("cannot start %1").arg(info.fileName()));
    if (!p.waitForFinished(kToolTimeoutMs)) {
        p.kill();
        p.waitForFinished(1000);
        return refuse(QStringLiteral("%1 timed out").arg(info.fileName()));
    }
    if (p.exitStatus() != QProcess::NormalExit || p.exitCode() != 0)
        return refuse(QStringLiteral("%1 failed").arg(info.fileName()));
    return Ft8TxEncoder::parseToolOutput(mode, msg, QString::fromLatin1(p.readAllStandardOutput()));
}

// The in-process backend on a message that has passed precheck(). The refusals are ft8code's own: the echo must be
// the request after normalization.
Ft8TxEncoding runInternal(const QString& mode, const QString& msg)
{
    const bool ft8 = mode == "FT8";
    const Ft8Pack77Result r = ft8Pack77(msg.toStdString());
    if (r.undefined) {
        return refuse(QStringLiteral("cannot pack \"%1\": WSJT-X's packer is not well defined for it").arg(msg));
    }
    const QString decoded = Ft8TxEncoder::normalize(QString::fromStdString(r.echo));
    if (decoded != msg) {
        return refuse(QStringLiteral("cannot send \"%1\" as written: %2 would send \"%3\"")
                          .arg(msg, mode, decoded));
    }
    Ft8TxEncoding e;
    e.bits = r.bits;
    e.tones = ft8 ? r.tones : ft4Tones(r.bits);
    if (int(e.tones.size()) != (ft8 ? 79 : 103)) return refuse(QStringLiteral("%1 tone generation failed").arg(mode));
    e.ok = true;
    e.message = decoded;
    e.i3 = r.i3;
    e.n3 = r.i3 == 0 ? r.n3 : -1;   // ft8code prints n3 for i3 0 only
    e.typeName = QString::fromStdString(ft8Pack77TypeName(r.i3, r.n3));
    return e;
}

} // namespace

QString Ft8TxEncoder::differences(const Ft8TxEncoding& a, const Ft8TxEncoding& b)
{
    QStringList d;
    if (!a.bits.empty() && !b.bits.empty() && a.bits != b.bits) d << QStringLiteral("bits");
    if (a.tones != b.tones) d << QStringLiteral("tones");
    if (a.i3 != b.i3 || a.n3 != b.n3) d << QStringLiteral("i3.n3");
    if (a.typeName != b.typeName) d << QStringLiteral("type name");
    if (a.message != b.message) d << QStringLiteral("echo");
    return d.join(QLatin1String(", "));
}

Ft8EncoderBackend Ft8TxEncoder::backendFromName(const QString& name)
{
    if (name == QLatin1String("internal")) return Ft8EncoderBackend::Internal;
    if (name == QLatin1String("both")) return Ft8EncoderBackend::Both;
    return Ft8EncoderBackend::Ft8code;
}

QString Ft8TxEncoder::toolFileName()
{
#ifdef Q_OS_WIN
    return QStringLiteral("ft8code.exe");
#else
    return QStringLiteral("ft8code");
#endif
}

QString Ft8TxEncoder::backendName(Ft8EncoderBackend backend)
{
    switch (backend) {
    case Ft8EncoderBackend::Internal: return QStringLiteral("internal");
    case Ft8EncoderBackend::Both: return QStringLiteral("both");
    case Ft8EncoderBackend::Ft8code: break;
    }
    return QStringLiteral("ft8code");
}

Ft8TxEncoding Ft8TxEncoder::encodeInternal(const QString& mode, const QString& message)
{
    QString msg;
    const QString err = precheck(mode, message, &msg);
    if (!err.isEmpty()) return refuse(err);
    return runInternal(mode, msg);
}

Ft8TxEncoding Ft8TxEncoder::encode(const QString& mode, const QString& message,
                                   const QString& toolDir, Ft8EncoderBackend backend)
{
    QString msg;
    const QString err = precheck(mode, message, &msg);
    if (!err.isEmpty()) return refuse(err);
    if (backend == Ft8EncoderBackend::Internal) return runInternal(mode, msg);
    const Ft8TxEncoding ref = runFt8code(mode, msg, toolDir);
    if (backend == Ft8EncoderBackend::Ft8code) return ref;

    // Both: ft8code is the reference, so its refusal stands; then the two must agree on everything.
    if (!ref.ok) return ref;
    const Ft8TxEncoding mine = runInternal(mode, msg);
    if (!mine.ok) {
        qCWarning(lcFt8Enc) << "encoder comparison:" << msg << mode << "the in-process encoder refused ("
                            << mine.error << ") where ft8code did not";
        return refuse(QStringLiteral("the in-process encoder refused \"%1\" where ft8code did not: %2")
                          .arg(msg, mine.error));
    }
    if (ref.bits.empty()) {
        return refuse(QStringLiteral("ft8code printed no message bits to compare with"));
    }
    const QString diff = differences(mine, ref);
    if (!diff.isEmpty()) {
        qCWarning(lcFt8Enc) << "encoder comparison:" << msg << mode << "in-process and ft8code differ in" << diff
                            << "in-process echo" << mine.message << "ft8code echo" << ref.message;
        return refuse(QStringLiteral("the in-process encoder and ft8code disagree on \"%1\" (%2)").arg(msg, diff));
    }
    return ref;
}

} // namespace AetherSDR

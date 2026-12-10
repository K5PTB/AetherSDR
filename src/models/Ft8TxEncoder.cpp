#include "Ft8TxEncoder.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStringList>
#include <QTemporaryDir>

namespace AetherSDR {

namespace {

constexpr int kToolTimeoutMs = 5000;
constexpr int kMaxMessageChars = 37;      // genft4 / ft8code message buffer

// ft8code / ft4code print the table with fixed columns:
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

QString Ft8TxEncoder::normalise(const QString& message)
{
    return message.toUpper().simplified();
}

Ft8TxEncoding Ft8TxEncoder::parseToolOutput(const QString& mode, const QString& requested,
                                            const QString& output)
{
    const bool ft8 = mode == "FT8";
    if (!ft8 && mode != "FT4") return refuse(QStringLiteral("unknown mode %1").arg(mode));
    const int channelSymbols = ft8 ? 79 : 105;
    const QString want = normalise(requested);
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
        normalise(line.mid(kDecodedColumn, kDecodedWidth));
    const QString rest = line.mid(kDecodedColumn + kDecodedWidth);
    static const QRegularExpression typeRe(R"(^\s*\*?\s*(\d+)\.(\d*)\s+(.*)$)");
    const QRegularExpressionMatch m = typeRe.match(rest);
    if (!m.hasMatch())
        return refuse(QStringLiteral("cannot read the %1 message type").arg(mode));

    if (decoded != want) {
        return refuse(QStringLiteral("cannot send \"%1\" as written: %2 would send \"%3\"")
                          .arg(want, mode, decoded));
    }

    // "Channel symbols (N tones):", a header row, then the tone digits.
    int sym = -1;
    for (int i = 0; i < lines.size(); ++i) {
        if (lines[i].startsWith(QLatin1String("Channel symbols"))) { sym = i; break; }
    }
    if (sym < 0 || sym + 2 >= lines.size())
        return refuse(QStringLiteral("the %1 encoder printed no tones").arg(mode));
    std::vector<int> tones;
    for (const QChar c : lines[sym + 2]) {
        if (c.isSpace()) continue;
        if (c < QLatin1Char('0') || c > QLatin1Char('7'))
            return refuse(QStringLiteral("unreadable %1 tone line").arg(mode));
        tones.push_back(c.digitValue());
    }
    if (int(tones.size()) != channelSymbols) {
        return refuse(QStringLiteral("the %1 encoder printed %2 tones, expected %3")
                          .arg(mode).arg(tones.size()).arg(channelSymbols));
    }
    if (!ft8) {
        if (tones.front() != 0 || tones.back() != 0)
            return refuse(QStringLiteral("FT4 ramp symbols are not zero"));
        tones.erase(tones.begin());
        tones.pop_back();
    }
    const int maxTone = ft8 ? 7 : 3;
    for (int t : tones)
        if (t > maxTone) return refuse(QStringLiteral("a %1 tone is out of range").arg(mode));

    Ft8TxEncoding e;
    e.ok = true;
    e.tones = std::move(tones);
    e.message = decoded;
    e.i3 = m.captured(1).toInt();
    e.n3 = m.captured(2).isEmpty() ? -1 : m.captured(2).toInt();
    e.typeName = m.captured(3).trimmed();
    return e;
}

Ft8TxEncoding Ft8TxEncoder::encode(const QString& mode, const QString& message,
                                   const QString& toolDir)
{
    if (mode != "FT8" && mode != "FT4")
        return refuse(QStringLiteral("unknown mode %1").arg(mode));
    const QString msg = normalise(message);
    if (msg.isEmpty()) return refuse(QStringLiteral("empty message"));
    if (msg.size() > kMaxMessageChars) return refuse(QStringLiteral("message too long"));
    // Printable ASCII only, and never an argument the tool would take for an option.
    for (const QChar c : msg)
        if (c.unicode() < 0x20 || c.unicode() > 0x7e)
            return refuse(QStringLiteral("message has characters FT8 cannot send"));
    if (msg.startsWith(QLatin1Char('-')))
        return refuse(QStringLiteral("a message cannot start with \"-\""));

    const QString tool = QDir(toolDir).filePath(mode == "FT8" ? "ft8code" : "ft4code");
    const QFileInfo info(tool);
    if (!info.isFile() || !info.isExecutable())
        return refuse(QStringLiteral("%1 not found in %2").arg(info.fileName(), toolDir));

    QTemporaryDir work;   // the tools write nothing, but never run them in the user's folder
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
    return parseToolOutput(mode, msg, QString::fromLatin1(p.readAllStandardOutput()));
}

} // namespace AetherSDR

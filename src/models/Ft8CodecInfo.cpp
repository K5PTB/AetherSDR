// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8CodecInfo.h"

#include <QDateTime>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QMutex>
#include <QProcess>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QtEndian>

namespace AetherSDR {

namespace {

struct Kept {
    QDateTime modified;
    qint64 size = 0;
    Ft8CodecInfo info;
};

QMutex g_mutex;
QHash<QString, Kept>& kept()
{
    static QHash<QString, Kept> h;
    return h;
}

bool lookUp(const QFileInfo& file, Ft8CodecInfo* out)
{
    QMutexLocker lock(&g_mutex);
    const auto it = kept().constFind(file.absoluteFilePath());
    if (it == kept().constEnd() || it->modified != file.lastModified() || it->size != file.size()) return false;
    *out = it->info;
    return true;
}

QByteArray frame(char type, const char* body, qsizetype size)
{
    QByteArray f(5, Qt::Uninitialized);
    f[0] = type;
    qToLittleEndian(quint32(size), f.data() + 1);
    f.append(body, size);
    return f;
}

// The program's whole output; empty when it didn't end in time.
QByteArray outputOf(const QString& program, const QStringList& args, const QString& dir, const QByteArray& input)
{
    QProcess p;
    p.setWorkingDirectory(dir);
    p.setStandardErrorFile(QProcess::nullDevice());
    p.start(program, args);
    if (!p.waitForStarted(1000)) return {};
    p.write(input);
    p.closeWriteChannel();
    if (p.waitForFinished(3000)) return p.readAllStandardOutput();
    p.kill();
    p.waitForFinished(1000);
    return {};
}

} // namespace

bool ft8IsJt9(const QString& program)
{
    return program.isEmpty() || QFileInfo(program).fileName().contains(QLatin1String("jt9"), Qt::CaseInsensitive);
}

QByteArray Ft8CodecFrame::header() { return QByteArray("WSJT\x00\x01\x0c\x00", 8); }

QByteArray Ft8CodecFrame::audio(const qint16* samples, int count)
{
    QByteArray body(qsizetype(count) * 2, Qt::Uninitialized);
    qToLittleEndian<qint16>(samples, count, body.data());
    return frame(1, body.constData(), body.size());
}

QByteArray Ft8CodecFrame::control(const QJsonObject& message)
{
    const QByteArray body = QJsonDocument(message).toJson(QJsonDocument::Compact);
    return frame(2, body.constData(), body.size());
}

Ft8CodecInfo Ft8CodecInfo::fromReady(const QJsonObject& ready)
{
    Ft8CodecInfo i;
    if (ready.value(QLatin1String("t")).toString() != QLatin1String("ready")
        || ready.value(QLatin1String("protocol")).toInt() != 1)
        return i;
    const QString other = ready.value(QLatin1String("decoder")).toString();
    i.name = other.isEmpty() ? QStringLiteral("wsjt-codec") : other;
    i.release = ready.value(QLatin1String("version")).toString();
    for (const QJsonValue& m : ready.value(QLatin1String("modes")).toArray()) i.modes.append(m.toString());
    i.streams = other.isEmpty() || ready.value(QLatin1String("live_audio")).toBool();
    i.multithread = other.isEmpty() || ready.value(QLatin1String("multithreaded_ft8")).toBool();
    return i;
}

Ft8CodecInfo Ft8CodecInfo::known(const QString& program)
{
    Ft8CodecInfo i;
    lookUp(QFileInfo(program), &i);
    return i;
}

Ft8CodecInfo Ft8CodecInfo::detect(const QString& program)
{
    const QFileInfo file(program);
    if (!file.isFile() || !file.isExecutable()) return {};
    Ft8CodecInfo i;
    if (lookUp(file, &i)) return i;

    const QTemporaryDir dir;   // its working files
    const QString path = file.absoluteFilePath();
    const QByteArray said = outputOf(path, {QStringLiteral("-a"), dir.path()}, dir.path(), Ft8CodecFrame::header());
    for (const QByteArray& line : said.split('\n')) {
        i = fromReady(QJsonDocument::fromJson(line.trimmed()).object());
        if (i.valid()) break;
    }
    if (i.name == QLatin1String("wsjt-codec") && i.release.isEmpty()) {
        static const QRegularExpression re(QStringLiteral(R"(^wsjt-codec\s+(\S+))"));
        i.release = re.match(QString::fromUtf8(outputOf(path, {QStringLiteral("-v")}, dir.path(), {}))).captured(1);
    }
    QMutexLocker lock(&g_mutex);
    kept().insert(path, {file.lastModified(), file.size(), i});
    return i;
}

} // namespace AetherSDR

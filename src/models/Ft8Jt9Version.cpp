// FT8/FT4 tool. Derived from WSJT-X (GPL-3.0); WSJT-X and its modes are Copyright (C)
// 2001-2026 by Joseph Taylor, K1JT, and other members of the WSJT Development Group.
// WSJT-X's full copyright notice: src/models/Ft8WsjtxCredit.h.
#include "Ft8Jt9Version.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QMutex>
#include <QMutexLocker>
#include <QProcess>
#include <QRegularExpression>
#include <QTimer>

#include <utility>

namespace AetherSDR {

namespace {

constexpr int kVersionToolTimeoutMs = 3000;

struct Known {
    Ft8Jt9Version version;
    QString       stamp;           // of the files it was read from: an upgrade in place is read afresh
    bool          fixed = false;   // set by a test, for a path that need not exist
};

QMutex g_cacheMutex;
QHash<QString, Known>& cache()
{
    static QHash<QString, Known> c;
    return c;
}

QString keyFor(const QString& jt9Path) { return QFileInfo(jt9Path).absoluteFilePath(); }

// wsjtx_app_version, beside jt9; empty: there is none.
QString versionTool(const QString& jt9Path)
{
#ifdef Q_OS_WIN
    const QString tool = QFileInfo(jt9Path).absoluteDir().filePath(QStringLiteral("wsjtx_app_version.exe"));
#else
    const QString tool = QFileInfo(jt9Path).absoluteDir().filePath(QStringLiteral("wsjtx_app_version"));
#endif
    return QFileInfo(tool).isExecutable() ? tool : QString();
}

QString stampOf(const QString& jt9Path)
{
    QString stamp;
    for (const QString& path : {jt9Path, versionTool(jt9Path)}) {
        const QFileInfo f(path);
        if (!path.isEmpty()) stamp += QStringLiteral("%1/%2 ").arg(f.lastModified().toMSecsSinceEpoch()).arg(f.size());
    }
    return stamp;
}

void remember(const QString& jt9Path, const Ft8Jt9Version& v)
{
    QMutexLocker lock(&g_cacheMutex);
    cache().insert(keyFor(jt9Path), {v, stampOf(jt9Path), false});
}

Ft8Jt9Version answerOf(QProcess& tool)
{
    if (tool.exitStatus() != QProcess::NormalExit || tool.exitCode() != 0) return {};
    return Ft8Jt9Version::parseText(QString::fromLocal8Bit(tool.readAllStandardOutput()));
}

} // namespace

QString Ft8Jt9Version::supportedText()
{
    return QStringLiteral("3.0.0, 3.0.1, 3.0.2 and 3.2.0");
}

QString Ft8Jt9Version::text() const
{
    if (!valid()) return {};
    const QString number = QStringLiteral("%1.%2.%3").arg(major).arg(minor).arg(patch);
    return rc > 0 ? number + QStringLiteral("-rc%1").arg(rc) : number;
}

bool Ft8Jt9Version::atLeast(int maj, int min, int pat) const
{
    if (!valid()) return false;
    if (major != maj) return major > maj;
    if (minor != min) return minor > min;
    return patch >= pat;
}

Ft8Jt9Version Ft8Jt9Version::parseText(const QString& text)
{
    static const QRegularExpression re(R"((?<![\d.])(\d+)\.(\d+)\.(\d+)(?:-rc(\d+))?)");
    const QRegularExpressionMatch m = re.match(text);
    if (!m.hasMatch()) return {};
    return {m.captured(1).toInt(), m.captured(2).toInt(), m.captured(3).toInt(), m.captured(4).toInt()};
}

Ft8Jt9Version Ft8Jt9Version::parseInfoPlist(const QString& xml)
{
    for (const char* key : {"CFBundleShortVersionString", "CFBundleVersion"}) {
        const QRegularExpression re(QStringLiteral("<key>%1</key>\\s*<string>([^<]*)</string>")
                                        .arg(QLatin1String(key)));
        const QRegularExpressionMatch m = re.match(xml);
        if (m.hasMatch()) {
            const Ft8Jt9Version v = parseText(m.captured(1));
            if (v.valid()) return v;
        }
    }
    return {};
}

namespace {

// The sources that need no program: the release as written in files beside jt9.
Ft8Jt9Version fromFiles(const QString& jt9Path)
{
    const QDir dir = QFileInfo(jt9Path).absoluteDir();

    // The bundle's Info.plist: <app>/Contents/MacOS/jt9 -> <app>/Contents/Info.plist.
    QDir contents = dir;
    if (contents.dirName() == QLatin1String("MacOS") && contents.cdUp()) {
        QFile plist(contents.filePath(QStringLiteral("Info.plist")));
        if (plist.open(QIODevice::ReadOnly)) {
            const Ft8Jt9Version v = Ft8Jt9Version::parseInfoPlist(QString::fromUtf8(plist.read(256 * 1024)));
            if (v.valid()) return v;
        }
    }

    // A WSJT-X build tree: jt9 built in place (e.g. ~/wsjtx/build-jt9, a jt9-only build that
    // makes no wsjtx_app_version) sits beside the build's CMakeCache.txt, which records the
    // project version as CMAKE_PROJECT_VERSION:STATIC=3.0.2.0. Only accepted when the same cache
    // names the WSJT-X project, so another program's cache is never read as WSJT-X's.
    QFile cache(dir.filePath(QStringLiteral("CMakeCache.txt")));
    if (cache.open(QIODevice::ReadOnly)) {
        const QString text = QString::fromUtf8(cache.read(512 * 1024));
        static const QRegularExpression proj(QStringLiteral(R"(^CMAKE_PROJECT_NAME:STATIC=wsjtx\s*$)"),
                                             QRegularExpression::MultilineOption
                                                 | QRegularExpression::CaseInsensitiveOption);
        static const QRegularExpression ver(QStringLiteral(R"(^CMAKE_PROJECT_VERSION:STATIC=(\S+)\s*$)"),
                                            QRegularExpression::MultilineOption);
        const auto m = ver.match(text);
        if (proj.match(text).hasMatch() && m.hasMatch()) {
            const Ft8Jt9Version v = Ft8Jt9Version::parseText(m.captured(1));
            if (v.valid()) return v;
        }
    }
    return {};
}

} // namespace

std::optional<Ft8Jt9Version> Ft8Jt9Version::known(const QString& jt9Path)
{
    const QString key = keyFor(jt9Path);
    QMutexLocker lock(&g_cacheMutex);
    const auto it = cache().constFind(key);
    if (it == cache().constEnd()) return std::nullopt;
    if (!it->fixed && it->stamp != stampOf(key)) return std::nullopt;
    return it->version;
}

void Ft8Jt9Version::detectAsync(const QString& jt9Path, QObject* context, std::function<void(const Ft8Jt9Version&)> done)
{
    const auto later = [context, done = std::move(done)](const Ft8Jt9Version& v) {
        QTimer::singleShot(0, context, [done, v] { done(v); });
    };
    if (const auto v = known(jt9Path)) return later(*v);
    // A missing jt9 is not remembered: it may be installed while the window is open.
    if (!QFileInfo(jt9Path).isFile()) return later({});
    const QString tool = versionTool(jt9Path);
    if (tool.isEmpty()) {
        const Ft8Jt9Version v = fromFiles(jt9Path);
        remember(jt9Path, v);
        return later(v);
    }
    // The process belongs to `context`: gone with it, unanswered.
    auto* p = new QProcess(context);
    const auto finish = [p, jt9Path, later](Ft8Jt9Version v, bool answered) {
        p->disconnect();
        if (p->state() == QProcess::NotRunning) {
            p->deleteLater();
        } else {   // too slow: deleted once it has gone, so that nothing waits for it
            QObject::connect(p, &QProcess::finished, p, &QObject::deleteLater);
            p->kill();
        }
        if (!v.valid()) v = fromFiles(jt9Path);
        if (v.valid() || answered) remember(jt9Path, v);   // no answer in time: asked again the next time
        later(v);
    };
    QObject::connect(p, &QProcess::finished, p, [p, finish] { finish(answerOf(*p), true); });
    QObject::connect(p, &QProcess::errorOccurred, p, [finish](QProcess::ProcessError e) {
        if (e == QProcess::FailedToStart) finish({}, false);
    });
    QTimer::singleShot(kVersionToolTimeoutMs, p, [p, finish] {
        if (p->state() != QProcess::NotRunning) finish({}, false);
    });
    p->start(tool, {QStringLiteral("-v")});
}

Ft8Jt9Version Ft8Jt9Version::detect(const QString& jt9Path)
{
    if (const auto v = known(jt9Path)) return *v;
    if (!QFileInfo(jt9Path).isFile()) return {};
    Ft8Jt9Version v;
    if (const QString tool = versionTool(jt9Path); !tool.isEmpty()) {
        QProcess p;
        p.start(tool, {QStringLiteral("-v")});
        if (p.waitForFinished(kVersionToolTimeoutMs)) v = answerOf(p);
    }
    if (!v.valid()) v = fromFiles(jt9Path);
    if (v.valid()) remember(jt9Path, v);
    return v;
}

void Ft8Jt9Version::setCachedForTest(const QString& jt9Path, const Ft8Jt9Version& v)
{
    QMutexLocker lock(&g_cacheMutex);
    cache().insert(keyFor(jt9Path), {v, {}, true});
}

void Ft8Jt9Version::clearCache()
{
    QMutexLocker lock(&g_cacheMutex);
    cache().clear();
}

QStringList ft8DefaultJt9Candidates()
{
#if defined(Q_OS_MACOS)
    return {QStringLiteral("/Applications/wsjtx.app/Contents/MacOS/jt9")};
#elif defined(Q_OS_WIN)
    // %ProgramFiles%\wsjtx\bin, and the WSJT-X installer's own default root
    // C:\WSJT (cmake/Modules/CMakeCPackOptions.cmake.in, CPACK_NSIS_INSTALL_ROOT).
    QStringList out;
    const QString pf = qEnvironmentVariable("ProgramFiles");
    if (!pf.isEmpty()) out << QDir::toNativeSeparators(pf + QStringLiteral("/wsjtx/bin/jt9.exe"));
    out << QStringLiteral("C:\\WSJT\\wsjtx\\bin\\jt9.exe");
    return out;
#else
    return {QStringLiteral("/usr/bin/jt9"), QStringLiteral("/usr/local/bin/jt9")};
#endif
}

QString ft8PickJt9(const QStringList& candidates)
{
    for (const QString& c : candidates) {
        const QFileInfo fi(c);
        if (fi.isFile() && fi.isExecutable()) return c;
    }
    return candidates.isEmpty() ? QString() : candidates.first();
}

QString ft8WsjtxDataDir(const QString& jt9Path)
{
    const QFileInfo jt9(jt9Path);
    // A link to jt9 leads to the real one: the data is beside that.
    for (const QString& bin : {jt9.absolutePath(), QFileInfo(jt9.canonicalFilePath()).absolutePath()}) {
        for (const char* sub : {"", "/../Resources/wsjtx", "/../share/wsjtx"}) {
            const QString dir = QDir::cleanPath(bin + QLatin1String(sub));
            if (QFileInfo(dir + QStringLiteral("/ALLCALL7.TXT")).isFile()) return dir;
        }
    }
    return jt9.absolutePath();
}

} // namespace AetherSDR

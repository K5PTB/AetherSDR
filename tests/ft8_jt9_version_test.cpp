// FT8/FT4 tool: which WSJT-X release a jt9 came from (Ft8Jt9Version), the multithreaded decoder's
// gate on it (the model's half is in ft8_automation_test), and the stock install locations. Every source is a fixture: a throwaway folder
// with a fake wsjtx_app_version script and a fake .app bundle. The real WSJT-X is never run.
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8Jt9Version.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QString>
#include <QTemporaryDir>

#include <cstdio>

using namespace AetherSDR;

namespace {
int failures = 0;
void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

bool writeFile(const QString& path, const QByteArray& body, bool executable = false)
{
    QDir().mkpath(QFileInfo(path).absolutePath());
    QFile f(path);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(body);
    f.close();
    if (executable)
        f.setPermissions(f.permissions() | QFileDevice::ExeOwner | QFileDevice::ExeUser);
    return true;
}

QByteArray plist(const char* shortVersion, const char* bundleVersion)
{
    QByteArray x = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n<plist version=\"1.0\">\n<dict>\n"
                   "    <key>CFBundleName</key>\n    <string>wsjtx</string>\n";
    if (shortVersion)
        x += QByteArray("    <key>CFBundleShortVersionString</key>\n    <string>") + shortVersion + "</string>\n";
    if (bundleVersion)
        x += QByteArray("    <key>CFBundleVersion</key>\n    <string>") + bundleVersion + "</string>\n";
    return x + "</dict>\n</plist>\n";
}

QString fakeAppVersion(const QString& dir, const char* output, int exitCode = 0)
{
    const QString tool = dir + "/wsjtx_app_version";
    writeFile(tool, QByteArray("#!/bin/sh\necho '") + output + "'\nexit " + QByteArray::number(exitCode) + "\n", true);
    return tool;
}
} // namespace

// Read anew, whatever is remembered.
Ft8Jt9Version fresh(const QString& jt9)
{
    Ft8Jt9Version::clearCache();
    return Ft8Jt9Version::detect(jt9);
}

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    using V = Ft8Jt9Version;

    // The text sources: what wsjtx_app_version -v prints and what a plist holds.
    check(V::parseText("WSJT-X 3.0.0") == V{3, 0, 0}, "parse: wsjtx_app_version output 3.0.0");
    check(V::parseText("WSJT-X 3.0.2\n") == V{3, 0, 2}, "parse: 3.0.2 with a newline");
    check(V::parseText("v3.0.2-devel") == V{3, 0, 2}, "parse: v3.0.2-devel counts as 3.0.2");
    check(V::parseText("WSJT-X 3.1.0-rc1 r7a2c") == V{3, 1, 0, 1}, "parse: 3.1.0-rc1");
    check(V::parseText("WSJT-X 3.2.0-rc1") == V{3, 2, 0, 1} && V::parseText("WSJT-X 3.2.0") == V{3, 2, 0},
          "parse: 3.2.0-rc1 keeps its -rc1");
    check(V{3, 2, 0, 1}.text() == QLatin1String("3.2.0-rc1") && V{3, 0, 2}.text() == QLatin1String("3.0.2"), "text: with its -rc1");
    check(!V::parseText("").valid() && !V::parseText("WSJT-X").valid() && !V::parseText("3.0").valid(),
          "parse: no version, or two numbers, is unknown");
    check(V::parseInfoPlist(plist("v3.0.2", "3.0.2")) == V{3, 0, 2}, "plist: CFBundleShortVersionString v3.0.2");
    check(V::parseInfoPlist(plist(nullptr, "3.0.0")) == V{3, 0, 0}, "plist: CFBundleVersion when there is no short string");
    check(V::parseInfoPlist(plist("garbage", "3.0.0")) == V{3, 0, 0}, "plist: an unreadable short string falls back");
    check(!V::parseInfoPlist("<plist/>").valid() && !V::parseInfoPlist(plist(nullptr, nullptr)).valid(),
          "plist: no version key is unknown");

    // The gate.
    check(!V{3, 0, 0}.supportsMultithread(), "gate: 3.0.0 is off");
    check(!V{3, 0, 1}.supportsMultithread(), "gate: 3.0.1 is off");
    check(V{3, 0, 2}.supportsMultithread(), "gate: 3.0.2 is on");
    check(V{3, 1, 0}.supportsMultithread() && V{4, 0, 0}.supportsMultithread() && !V{2, 9, 9}.supportsMultithread(),
          "gate: ordered by major, minor, patch");
    check(!V{}.supportsMultithread(), "gate: unknown is off");
    // RFC #8044 condition 1: only the releases checked are run.
    check(V{3, 0, 0}.supported() && V{3, 0, 1}.supported() && V{3, 0, 2}.supported(), "supported: 3.0.0, 3.0.1, 3.0.2");
    check(V{3, 2, 0, 1}.supported() && V{3, 2, 0, 2}.supported() && V{3, 2, 0}.supported() && V{3, 2, 0, 1}.supportsMultithread(),
          "supported: 3.2.0, its release candidates too, multithreaded too");
    check(!V{3, 2, 1}.supported() && !V{3, 3, 0, 1}.supported(), "not supported: 3.2.1, 3.3.0-rc1");
    check(V{3, 2, 0, 1}.hasGenerationIpc() && !V{3, 0, 2}.hasGenerationIpc() && !V{}.hasGenerationIpc(),
          "control words: 3.2's from 3.2.0-rc1, 3.0's before it");
    check(!V{2, 7, 0}.supported() && !V{3, 0, 3}.supported() && !V{3, 1, 0}.supported() && !V{3, 3, 0}.supported()
              && !V{4, 0, 0}.supported() && !V{}.supported(),
          "not supported: 2.7.0 (a Linux distribution's), 3.0.3, 3.1.0, 3.3.0, 4.0.0, unknown");
    check(V::supportedText() == QLatin1String("3.0.0, 3.0.1, 3.0.2 and 3.2.0"), "supported: the text the messages use");

    // Detection from fixtures.
    QTemporaryDir tmp;
    check(tmp.isValid(), "fixture folder");
    const QString root = tmp.path();
    V::clearCache();
#ifndef Q_OS_WIN
    // The fake wsjtx_app_version is a shell script; on Windows the tool must be a real
    // wsjtx_app_version.exe, which a test cannot write, so these run on macOS and Linux only.
    {
        const QString jt9 = root + "/tool/jt9";
        writeFile(jt9, "x", true);
        fakeAppVersion(root + "/tool", "WSJT-X 3.0.2");
        check(V::detect(jt9) == V{3, 0, 2}, "detect: wsjtx_app_version beside jt9");
        // Cached per path: changing the tool afterwards does not change the answer...
        fakeAppVersion(root + "/tool", "WSJT-X 3.0.0");
        check(V::detect(jt9) == V{3, 0, 0}, "detect: an upgrade in place is read afresh");
        // ...until the cache is cleared.
        V::clearCache();
        check(V::detect(jt9) == V{3, 0, 0}, "detect: re-read after the cache is cleared");
    }
#else
    std::printf("SKIP: wsjtx_app_version cannot be faked on Windows: detect-through-the-tool not run\n");
#endif
    {
        const QString jt9 = root + "/Fake.app/Contents/MacOS/jt9";
        writeFile(jt9, "x", true);
        writeFile(root + "/Fake.app/Contents/Info.plist", plist("v3.0.0", "3.0.0"));
        check(fresh(jt9) == V{3, 0, 0}, "detect: Info.plist of the app bundle");
        // The tool, when present, wins over the plist.
#ifndef Q_OS_WIN
        fakeAppVersion(root + "/Fake.app/Contents/MacOS", "WSJT-X 3.0.2");
        check(fresh(jt9) == V{3, 0, 2}, "detect: wsjtx_app_version wins over Info.plist");
#endif
        // A tool that fails or prints nothing falls through to the plist.
        fakeAppVersion(root + "/Fake.app/Contents/MacOS", "oops", 1);
        check(fresh(jt9) == V{3, 0, 0}, "detect: a failing tool falls back to Info.plist");
        fakeAppVersion(root + "/Fake.app/Contents/MacOS", "no version here");
        check(fresh(jt9) == V{3, 0, 0}, "detect: unreadable tool output falls back to Info.plist");
    }
    {
        const QString jt9 = root + "/bare/jt9";
        writeFile(jt9, "x", true);
        check(!fresh(jt9).valid(), "detect: a lone jt9 is unknown");
        check(!V::detect(root + "/missing/jt9").valid(), "detect: a missing jt9 is unknown");
        writeFile(root + "/notapp/MacOS/jt9", "x", true);   // right folder name, no Contents/Info.plist
        check(!fresh(root + "/notapp/MacOS/jt9").valid(), "detect: MacOS folder without a plist is unknown");
    }
    // A WSJT-X build tree (a jt9-only build has no wsjtx_app_version): the CMakeCache beside jt9.
    {
        const QString jt9 = root + "/build-jt9/jt9";
        writeFile(jt9, "x", true);
        writeFile(root + "/build-jt9/CMakeCache.txt",
                  "# This is the CMakeCache file.\nCMAKE_PROJECT_NAME:STATIC=wsjtx\n"
                  "CMAKE_PROJECT_VERSION:STATIC=3.0.2.0\nCMAKE_PROJECT_VERSION_MAJOR:STATIC=3\n");
        check(fresh(jt9) == V{3, 0, 2}, "detect: a WSJT-X build tree's CMakeCache gives 3.0.2");
        const QString other = root + "/otherproj/jt9";
        writeFile(other, "x", true);
        writeFile(root + "/otherproj/CMakeCache.txt",
                  "CMAKE_PROJECT_NAME:STATIC=somethingelse\nCMAKE_PROJECT_VERSION:STATIC=9.9.9\n");
        check(!fresh(other).valid(), "detect: another project's CMakeCache is not read as WSJT-X's");
    }

    // Stock install locations.
    {
        const QStringList c = ft8DefaultJt9Candidates();
        check(!c.isEmpty(), "install paths: at least one candidate");
#if defined(Q_OS_MACOS)
        check(c.first() == "/Applications/wsjtx.app/Contents/MacOS/jt9", "install paths: macOS /Applications/wsjtx.app");
#elif defined(Q_OS_LINUX)
        check(c == QStringList({"/usr/bin/jt9", "/usr/local/bin/jt9"}), "install paths: Linux /usr/bin, /usr/local/bin");
#endif
        // Windows counts a file as executable by its extension, so the candidates are jt9.exe there.
#ifdef Q_OS_WIN
        const QString exe = QStringLiteral(".exe");
#else
        const QString exe;
#endif
        const QString a = root + "/pick/a/jt9" + exe, b = root + "/pick/b/jt9" + exe;
        check(ft8PickJt9({a, b}) == a, "pick: nothing installed gives the first candidate");
        writeFile(b, "x", true);
        check(ft8PickJt9({a, b}) == b, "pick: the first that exists");
        writeFile(a, "x", true);
        check(ft8PickJt9({a, b}) == a, "pick: the first of two that exist");
        // Present but not executable (on Windows: no .exe; elsewhere: no execute permission).
        writeFile(root + "/pick/c/jt9", "x", false);
        check(ft8PickJt9({root + "/pick/c/jt9", b}) == b, "pick: a non-executable file is skipped");
        check(ft8PickJt9({}).isEmpty(), "pick: no candidates");
        check(!Ft8ReceiveModel::defaultJt9Path().isEmpty(), "the model's default jt9 path is never empty");
    }

    // The data WSJT-X ships beside the program or in its resources (ALLCALL7.TXT).
    {
        const auto in = [&](const QString& jt9, const QString& data) {
            writeFile(root + jt9, "x", true);
            if (!data.isEmpty()) writeFile(root + data + "/ALLCALL7.TXT", "K1ABC,\n", false);
            return ft8WsjtxDataDir(root + jt9);
        };
        const QString top = QDir(root).absolutePath();
        check(in("/d1/Contents/MacOS/jt9", "/d1/Contents/Resources/wsjtx") == top + "/d1/Contents/Resources/wsjtx", "data: macOS, 3.0.2 and later");
        check(in("/d2/Contents/MacOS/jt9", "/d2/Contents/MacOS") == top + "/d2/Contents/MacOS", "data: macOS, 3.0.0");
        check(in("/d3/bin/jt9", "/d3/share/wsjtx") == top + "/d3/share/wsjtx", "data: Linux and Windows");
        check(in("/d4/bin/jt9", QString()) == top + "/d4/bin", "data: none found gives jt9's folder");
    }

    std::printf("%s\n", failures ? "FAILED" : "all passed");
    return failures ? 1 : 0;
}

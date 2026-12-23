// FT8/FT4 logging: the uploads to Cloudlog / Wavelog and eQSL, and their secrets. The services are an HTTP server on
// 127.0.0.1 and the keychain is in memory: no real service is contacted and the real keychain is never touched.
#include "Ft8FakeServices.h"
#include "models/Ft8Log.h"
#include "models/Ft8LogSecrets.h"
#include "models/Ft8LogUploads.h"
#include "models/Ft8ToolConfig.h"

#include <QCoreApplication>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTimeZone>
#include <QUrlQuery>

#include <cstdio>

using namespace AetherSDR;
using Ft8Fake::settle;
using Ft8Fake::waitFor;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) { ++failures; }
}

const QString kPassword = QStringLiteral("pw&1+2");

Ft8LogQso qso(const char* call = "K1ABC")
{
    Ft8LogQso q;
    q.call = QString::fromLatin1(call);
    q.grid = QStringLiteral("FN42");
    q.mode = QStringLiteral("FT8");
    q.rptSent = QStringLiteral("-05");
    q.rptRcvd = QStringLiteral("-10");
    q.on = QDateTime(QDate(2026, 12, 10), QTime(15, 23, 45), QTimeZone::UTC);
    q.off = q.on.addSecs(45);
    q.band = QStringLiteral("20m");
    q.freqHz = 14075500;
    q.comments = QStringLiteral("a \"quoted\" word");
    return q;
}

struct Rig {
    Ft8Fake::HttpServer cloud, eqsl;
    std::shared_ptr<Ft8Fake::MemoryStore> store{std::make_shared<Ft8Fake::MemoryStore>()};
    Ft8LogSecrets secrets{store};
    Ft8LogUploads uploads;
    Ft8ToolConfig::Logging cfg;
    QStringList failed, done;
    Rig()
    {
        store->values = {{QString::fromLatin1(Ft8LogSecrets::kCloudlogKey), QStringLiteral("cl-key-123")},
                         {QString::fromLatin1(Ft8LogSecrets::kEqslKey), kPassword}};
        eqsl.response = "Result: 1 out of 1 records added";
        uploads.setSecrets(&secrets);
        uploads.setEqslUrl(QUrl(eqsl.url() + QStringLiteral("/qslcard/importADIF.cfm")));
        cfg.cloudlogUrl = cloud.url();
        cfg.cloudlogStationId = 7;
        cfg.eqslUser = QStringLiteral("W5XYZ");
        cfg.eqslNick = QStringLiteral("Home");
        QObject::connect(&uploads, &Ft8LogUploads::failed, [this](const QString& t) { failed << t; });
        QObject::connect(&uploads, &Ft8LogUploads::uploaded, [this](const QString& s) { done << s; });
    }
    void send(bool toCloud, bool toEqsl, const Ft8LogQso& q = qso())
    {
        cfg.cloudlog = toCloud;
        cfg.eqsl = toEqsl;
        uploads.setConfig(cfg);
        uploads.upload(q, Ft8Log::qsoToAdif(q));
    }
    bool toldNothingSecret() const
    {
        const QString all = failed.join(QLatin1Char('\n'));
        return !failed.isEmpty() && !all.contains(kPassword) && !all.contains(QLatin1String("pw")) && !all.contains(QLatin1String("cl-key"))
               && !all.contains(QLatin1String("http"));
    }
};

void whatIsSent()
{
    Rig r;
    r.send(false, false);
    settle(100);
    check(r.cloud.requests.isEmpty() && r.eqsl.requests.isEmpty() && r.store->operations.isEmpty(),
          "with both off nothing is sent, and the keychain is not even read");

    r.send(true, false);
    check(waitFor([&] { return r.done.size() == 1; }) && r.eqsl.requests.isEmpty(), "Cloudlog alone gets the QSO");
    const Ft8Fake::Request c = r.cloud.requests.value(0);
    const QJsonObject body = QJsonDocument::fromJson(c.body).object();
    check(c.method == "POST" && c.target == "/index.php/api/qso" && c.headers.value("content-type") == "application/json"
              && c.headers.value("user-agent").startsWith("AetherSDR"),
          "Cloudlog: POST {url}/index.php/api/qso, JSON (Cloudlog.cpp:57-62)");
    check(body.value("key").toString() == QLatin1String("cl-key-123") && body.value("station_profile_id").toString() == QLatin1String("7")
              && body.value("type").toString() == QLatin1String("adif")
              && body.value("string").toString() == QString::fromLatin1(Ft8Log::qsoToAdif(qso()) + "<eor>"),
          "...with the key, the station and the record, quotes and all (:50-55)");

    r.send(false, true);
    check(waitFor([&] { return r.done.size() == 2; }) && r.cloud.requests.size() == 1, "eQSL alone gets the next");
    const Ft8Fake::Request e = r.eqsl.requests.value(0);
    const QUrlQuery query(QUrl::fromEncoded(e.target).query(QUrl::FullyEncoded));
    check(e.method == "GET" && e.target.startsWith("/qslcard/importADIF.cfm?ADIFdata=")
              && query.queryItemValue(QStringLiteral("ADIFdata"), QUrl::FullyDecoded)
                     == QLatin1String("<ADIF_VER:5>2.1.9<EQSL_USER:5>W5XYZ<EQSL_PSWD:6>pw&1+2<PROGRAMID:9>AetherSDR<EOH>"
                                      "<APP_EQSL_QTH_NICKNAME:4>Home<CALL:5>K1ABC<MODE:3>FT8<QSO_DATE:8>20261210<TIME_ON:4>1523"
                                      "<RST_SENT:3>-05<BAND:3>20m<QSLMSG:15>a \"quoted\" word<EOR>"),
          "eQSL: the record of eqsl.cpp:39-56, and '&' and '+' in the password survive");
    check(!e.target.contains('+'), "...because they are escaped");
    check(QUrl(QString::fromLatin1(Ft8LogUploads::kEqslUrl)).scheme() == QLatin1String("https"), "the real eQSL is asked over HTTPS");
    check(r.store->operations.size() == 2, "the keychain was read once");
}

// Two QSOs close together: WSJT-X cancels the first upload (eqsl.cpp:40-43).
void twoAtOnce()
{
    Rig r;
    r.send(true, true, qso("K1ABC"));
    r.send(true, true, qso("N5OTH"));
    check(waitFor([&] { return r.done.size() == 4; }) && r.eqsl.requests.size() == 2 && r.cloud.requests.size() == 2 && r.failed.isEmpty(),
          "two QSOs in a row both arrive at both services");
}

void failuresAreTold()
{
    {
        Rig r;
        r.eqsl.response = "<HTML>\nError: No match on eQSL_User/eQSL_Pswd<BR>\n";
        r.send(false, true);
        check(waitFor([&] { return !r.failed.isEmpty(); }) && r.failed.first().contains(QLatin1String("No match"))
                  && r.failed.first().startsWith(QLatin1String("K1ABC is in your log")),
              "eQSL's refusal is told, with the call");
    }
    {
        Rig r;
        r.cloud.status = 401;
        r.cloud.response = "{\"status\":\"failed\",\"reason\":\"wrong station id\"}";
        r.send(true, false);
        check(waitFor([&] { return !r.failed.isEmpty(); }) && r.failed.first().contains(QLatin1String("wrong station id")),
              "Cloudlog's reason is told (Cloudlog.cpp:140-146)");
    }
    {
        Rig r;
        r.cloud.status = r.eqsl.status = 500;
        r.cloud.response = r.eqsl.response = "oops";
        r.send(true, true);
        check(waitFor([&] { return r.failed.size() == 2; }) && r.failed.first().contains(QLatin1String("500")) && r.toldNothingSecret(),
              "a server error is told, without the address, the key or the password");
    }
    {
        Rig r;
        {
            Ft8Fake::HttpServer gone;
            r.uploads.setEqslUrl(QUrl(gone.url()));
        }
        r.send(false, true);
        check(waitFor([&] { return !r.failed.isEmpty(); }) && r.failed.first().contains(QLatin1String("refused")) && r.toldNothingSecret(),
              "so is a server that is not there");
    }
    {
        Rig r;
        r.eqsl.silent = true;
        r.uploads.setTimeoutMs(300);
        r.send(false, true);
        check(waitFor([&] { return !r.failed.isEmpty(); }) && r.failed.first().contains(QLatin1String("no answer")) && r.toldNothingSecret(),
              "so is one that never answers");
    }
    {
        Rig r;
        r.store->values.clear();
        r.send(true, true);
        check(waitFor([&] { return r.failed.size() == 2; }) && r.cloud.requests.isEmpty() && r.eqsl.requests.isEmpty(),
              "without a key or a password nothing is sent, and that is told");
    }
}

void testButton()
{
    Ft8Fake::HttpServer server;
    Ft8LogUploads uploads;
    QObject here;
    const auto ask = [&](const QString& url, const QString& key) {
        QString text;
        bool ok = false;
        uploads.testCloudlog(url, key, &here, [&](bool o, const QString& t) { ok = o; text = t; });
        waitFor([&] { return !text.isEmpty(); });
        return std::pair{ok, text};
    };
    server.response = "<auth><status>Valid</status><rights>rw</rights></auth>";
    check(ask(server.url() + QStringLiteral("/index.php/api/qso/"), QStringLiteral("KEY/1")).first
              && server.requests.value(0).target == "/index.php/api/auth/KEY%2F1",
          "Test API Key: GET {url}/index.php/api/auth/{key}, from the address as people paste it (Cloudlog.cpp:101-122)");
    server.response = "<auth><status>Valid</status><rights>r</rights></auth>";
    auto a = ask(server.url(), QStringLiteral("K"));
    check(!a.first && a.second.contains(QLatin1String("read-only")), "a key that can't add QSOs is read-only");
    server.response = "<auth><status>Invalid</status></auth>";
    a = ask(server.url(), QStringLiteral("K"));
    check(!a.first && a.second.contains(QLatin1String("invalid")), "a wrong key is invalid");
    server.status = 404;
    server.response = "nothing here";
    a = ask(server.url(), QStringLiteral("SEKRET"));
    check(!a.first && a.second.contains(QLatin1String("404")) && !a.second.contains(QLatin1String("SEKRET")),
          "a server that is no Cloudlog is not called a wrong key, and the key is not shown");
    const qsizetype asked = server.requests.size();
    check(!ask(QStringLiteral("log.example.org"), QStringLiteral("K")).first && server.requests.size() == asked, "an address without https:// is not tried");
    check(Ft8LogUploads::validAddress(QStringLiteral("https://log.example.org/wavelog/")) && Ft8LogUploads::validAddress(QStringLiteral("http://192.168.1.5:8080"))
              && !Ft8LogUploads::validAddress(QStringLiteral("ftp://x.org")) && !Ft8LogUploads::validAddress(QString()),
          "http and https addresses only");
}

void secretsAreKeptApart()
{
    auto store = std::make_shared<Ft8Fake::MemoryStore>();
    Ft8LogSecrets secrets{store};
    secrets.setCloudlogApiKey(QStringLiteral("SEKRET-KEY-123"));
    secrets.setEqslPassword(QStringLiteral("pa$$w0rd-XYZ"));
    check(store->values.value(QString::fromLatin1(Ft8LogSecrets::kCloudlogKey)) == QLatin1String("SEKRET-KEY-123")
              && store->values.value(QString::fromLatin1(Ft8LogSecrets::kEqslKey)) == QLatin1String("pa$$w0rd-XYZ"),
          "the secrets go to the keychain");
    secrets.setEqslPassword(QString());
    check(!store->values.contains(QString::fromLatin1(Ft8LogSecrets::kEqslKey)), "an empty one deletes its entry");
    Ft8LogSecrets again{store};
    int loads = 0;
    QObject here;
    again.whenLoaded(&here, [&] { ++loads; });
    again.whenLoaded(&here, [&] { ++loads; });
    check(waitFor([&] { return loads == 2; }) && again.cloudlogApiKey() == QLatin1String("SEKRET-KEY-123") && again.eqslPassword().isEmpty(),
          "...and come back from it");
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    whatIsSent();
    twoAtOnce();
    failuresAreTold();
    testButton();
    secretsAreKeptApart();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

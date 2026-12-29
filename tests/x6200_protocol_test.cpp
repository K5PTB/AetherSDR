// OpenX6X00 codecs (src/core/backends/xiegu/OpenX6Protocol.h): the Panel state
// JSON and text lines, the spectrum frame, the TCI audio frame and text, and the
// mode/AGC/filter vocabulary. Pure bytes in, values out; no sockets.
#include "core/backends/xiegu/OpenX6Protocol.h"

#include <QRegularExpression>
#include <QtEndian>
#include <QtTest>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>

using namespace AetherSDR::xiegu;

namespace {

// Captured from Paul's radio, 2026-12-07.
const QByteArray kRealState =
    "{\"freq\":7074000,\"mode\":3,\"flo\":100,\"fhi\":2900,\"kt\":700,\"agc\":3,\"pre\":0,\"att\":0,\"nb\":0,\"nr\":0,"
    "\"sql\":0,\"rfg\":63,\"vol\":0,\"pwr\":5.0,\"step\":500,\"zoom\":4,\"vfo\":0,\"atu\":1,\"bat\":-1,\"tx\":0,"
    "\"lock\":1,\"tune\":0,\"tune_s\":15,\"ulock\":0,\"cwrise\":1,\"app\":\"FT8\"}";

QByteArray stateWith(const QByteArray& from, const QByteArray& to)
{
    QByteArray s = kRealState;
    s.replace(from, to);
    return s;
}

void le32(QByteArray& b, qsizetype at, quint32 v)
{
    v = qToLittleEndian(v);
    std::memcpy(b.data() + at, &v, 4);
}

QByteArray spectrumFrame(int n, quint32 width = 25000, quint16 mark = 0xFFFF, int bodyBytes = -1)
{
    QByteArray b(16 + (bodyBytes < 0 ? n : bodyBytes), '\0');
    const quint16 m = qToLittleEndian(mark);
    const quint16 nn = qToLittleEndian(static_cast<quint16>(n));
    std::memcpy(b.data(), &m, 2);
    std::memcpy(b.data() + 2, &nn, 2);
    le32(b, 4, 7074000);
    le32(b, 8, width);
    le32(b, 12, 42);
    for (int i = 0; i < n && i < b.size() - 16; ++i) { b[16 + i] = static_cast<char>(i - 100); }
    return b;
}

}  // namespace


namespace {
// A raw spectrum frame as the modified firmware lays it out (src/remote_psd.h there).
QByteArray rawFrame(quint16 n, quint32 centre, quint32 span, quint8 kind, quint8 flags, qint16 value, quint16 mark = 0xFFFC)
{
    QByteArray b(20 + 2 * n, '\0');
    auto* p = reinterpret_cast<uchar*>(b.data());
    qToLittleEndian<quint16>(mark, p);
    qToLittleEndian<quint16>(n, p + 2);
    qToLittleEndian<quint32>(centre, p + 4);
    qToLittleEndian<quint32>(span, p + 8);
    qToLittleEndian<quint32>(7, p + 12);
    p[16] = kind;
    p[17] = flags;
    p[18] = 4;
    for (int i = 0; i < n; ++i) { qToLittleEndian<qint16>(value, p + 20 + 2 * i); }
    return b;
}
}  // namespace

class X6200ProtocolTest : public QObject {
    Q_OBJECT

private slots:
    void realStateParses()
    {
        const auto s = parsePanelState(kRealState);
        QVERIFY(s.has_value());
        QCOMPARE(s->freq, qint64(7074000));
        QCOMPARE(s->mode, 3);
        QCOMPARE(s->flo, 100);
        QCOMPARE(s->fhi, 2900);
        QCOMPARE(s->kt, 700);
        QCOMPARE(s->agc, 3);
        QVERIFY(!s->pre);
        QVERIFY(!s->nr);
        QCOMPARE(s->rfg, 63);
        QCOMPARE(s->pwr, 5.0);
        QCOMPARE(s->step, 500);
        QCOMPARE(s->zoom, 4);
        QVERIFY(s->atu);
        QCOMPARE(s->bat, -1);
        QVERIFY(!s->tx);
        QVERIFY(s->lock);
        QCOMPARE(s->tuneS, 15);
        QVERIFY(s->cwrise);
        QCOMPARE(s->app, QStringLiteral("FT8"));
    }

    void stateRejectsMalformed()
    {
        QVERIFY(!parsePanelState(stateWith("\"freq\":7074000,", "")).has_value());      // missing required
        QVERIFY(!parsePanelState(stateWith("\"zoom\":4,", "")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"tx\":0,", "")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"freq\":7074000", "\"freq\":\"7074000\"")).has_value());  // wrong type
        QVERIFY(!parsePanelState(stateWith("\"mode\":3", "\"mode\":10")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"mode\":3", "\"mode\":-1")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"zoom\":4", "\"zoom\":0")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"zoom\":4", "\"zoom\":9")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"agc\":3", "\"agc\":4")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"mode\":3", "\"mode\":3.5")).has_value());
        QVERIFY(!parsePanelState(stateWith("\"app\":\"FT8\"", "\"app\":7")).has_value());
        QVERIFY(!parsePanelState(QByteArray("[1,2,3]")).has_value());                   // not an object
        QVERIFY(!parsePanelState(QByteArray("\"state\"")).has_value());
        QVERIFY(!parsePanelState(QByteArray("{not json")).has_value());
        QVERIFY(!parsePanelState(QByteArray()).has_value());
        QByteArray huge = kRealState;
        huge.chop(1);
        huge += ",\"pad\":\"" + QByteArray(5000, 'x') + "\"}";
        QVERIFY(huge.size() > 4096);
        QVERIFY(!parsePanelState(huge).has_value());                                   // oversize
    }

    void stateDefaultsOptionalFields()
    {
        const auto s = parsePanelState(
            "{\"freq\":14074000,\"mode\":2,\"flo\":300,\"fhi\":2700,\"zoom\":1,\"pre\":1,\"tx\":0}");
        QVERIFY(s.has_value());
        QVERIFY(s->pre);
        QCOMPARE(s->kt, 700);
        QCOMPARE(s->bat, -1);
        QVERIFY(s->app.isEmpty());
    }

    void spectrumParses()
    {
        const auto f = parseSpectrumFrame(spectrumFrame(1024));
        QVERIFY(f.has_value());
        QCOMPARE(f->centreHz, quint32(7074000));
        QCOMPARE(f->widthHz, quint32(25000));
        QCOMPARE(f->seq, quint32(42));
        QCOMPARE(f->bins.size(), qsizetype(1024));
        QCOMPARE(int(f->bins[0]), -100);
        QCOMPARE(int(f->bins[100]), 0);
    }

    void spectrumRejectsMalformed()
    {
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024, 25000, 0xFFFE)).has_value());   // wrong mark
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024, 25000, 0xFFFF, 1000)).has_value()); // n mismatch (short)
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024, 25000, 0xFFFF, 1030)).has_value()); // n mismatch (long)
        QVERIFY(!parseSpectrumFrame(spectrumFrame(0)).has_value());
        QVERIFY(!parseSpectrumFrame(spectrumFrame(4097)).has_value());
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024, 0)).has_value());               // width 0
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024).left(15)).has_value());         // truncated header
        QVERIFY(!parseSpectrumFrame(spectrumFrame(1024).left(600)).has_value());        // truncated body
        QVERIFY(!parseSpectrumFrame(QByteArray()).has_value());
        QVERIFY(parseSpectrumFrame(spectrumFrame(4096)).has_value());                   // the cap itself
        QVERIFY(parseSpectrumFrame(spectrumFrame(1)).has_value());
    }

    void spectrumToDbmCorrections()
    {
        SpectrumFrame f;
        f.centreHz = 7074000;
        f.widthHz = 25000;
        f.bins = {-120, 0, 10};
        auto off = spectrumToDbm(f, 4, false);
        QCOMPARE(off.size(), std::size_t(3));
        QCOMPARE(off[0], -126.0f);                       // -120 - 3*log2(4)
        QCOMPARE(off[1], -6.0f);
        auto on = spectrumToDbm(f, 4, true);
        QVERIFY(std::abs(on[0] - (-126.0f - 9.2f)) < 1e-4f);
        auto z1 = spectrumToDbm(f, 1, false);
        QCOMPARE(z1[0], -120.0f);                        // no lift at zoom 1
        auto z8 = spectrumToDbm(f, 8, false);
        QCOMPARE(z8[0], -129.0f);
    }

    void lineClassification()
    {
        auto hello = classifyPanelLine("hello OpenX6X00 - v0.3.14 1560037428");
        QCOMPARE(hello.kind, PanelLineKind::Hello);
        QCOMPARE(hello.version, QStringLiteral("OpenX6X00 - v0.3.14"));
        QCOMPARE(hello.boot, QStringLiteral("1560037428"));

        QCOMPARE(classifyPanelLine("hello OnlyOneToken").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("role view 0 -").kind, PanelLineKind::Role);
        QCOMPARE(classifyPanelLine("ctl none 0").kind, PanelLineKind::Ctl);
        QCOMPARE(classifyPanelLine("ctl none 0").text, QStringLiteral("none 0"));

        auto modes = classifyPanelLine("modes 10");
        QCOMPARE(modes.kind, PanelLineKind::Modes);
        QCOMPARE(modes.number, 10);
        QCOMPARE(classifyPanelLine("volmax 100").number, 100);
        QCOMPARE(classifyPanelLine("pwrmax 80").kind, PanelLineKind::PwrMax);
        QCOMPARE(classifyPanelLine("modes ten").kind, PanelLineKind::Other);

        auto m = classifyPanelLine("m -115.8");
        QCOMPARE(m.kind, PanelLineKind::SMeter);
        QCOMPARE(m.dbm, -115.8);
        QCOMPARE(classifyPanelLine("m nan").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("m inf").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("m abc").kind, PanelLineKind::Other);

        auto t = classifyPanelLine("t 0.6 1.00 0.0");
        QCOMPARE(t.kind, PanelLineKind::TxMeters);
        QCOMPARE(t.watts, 0.6);
        QCOMPARE(t.swr, 1.0);
        QCOMPARE(t.alc, 0.0);
        QCOMPARE(classifyPanelLine("t 0.6 1.00").kind, PanelLineKind::Other);

        QCOMPARE(classifyPanelLine("tx 1").kind, PanelLineKind::TxState);
        QVERIFY(classifyPanelLine("tx 1").tx);
        QVERIFY(!classifyPanelLine("tx 0").tx);
        QCOMPARE(classifyPanelLine("tx 2").kind, PanelLineKind::Other);

        QCOMPARE(classifyPanelLine("pong 7").kind, PanelLineKind::Pong);
        // The ping's number comes back, for its round trip; none, or not a number, is 0.
        QCOMPARE(classifyPanelLine("pong 7").pongSeq, quint64(7));
        QCOMPARE(classifyPanelLine("pong 18446744073709551615").pongSeq, quint64(18446744073709551615ULL));
        QCOMPARE(classifyPanelLine("pong").pongSeq, quint64(0));
        QCOMPARE(classifyPanelLine("pong x").pongSeq, quint64(0));
        auto err = classifyPanelLine("err unknown setting foo");
        QCOMPARE(err.kind, PanelLineKind::Err);
        QCOMPARE(err.text, QStringLiteral("unknown setting foo"));

        auto st = classifyPanelLine("state " + kRealState);
        QCOMPARE(st.kind, PanelLineKind::State);
        QVERIFY(st.state.has_value());
        QCOMPARE(st.state->freq, qint64(7074000));
        QCOMPARE(classifyPanelLine("state {bad").kind, PanelLineKind::Other);

        QCOMPARE(classifyPanelLine("garbage in").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("spots [1,2]").kind, PanelLineKind::Other);
        QCOMPARE(classifyPanelLine("modesx 3").kind, PanelLineKind::Other);
        // A line over 64 KiB is ignored even when it would otherwise parse.
        QByteArray big = "err " + QByteArray(70000, 'x');
        QCOMPARE(classifyPanelLine(big).kind, PanelLineKind::Other);
    }

    // ---- Panel pairing and control (v2) ----

    void panelRoleParses()
    {
        const auto op = parsePanelRole(QStringLiteral("operate 1 AetherSDR my mac"));
        QVERIFY(op.has_value());
        QCOMPARE(op->role, PanelRole::Operate);
        QVERIFY(op->tx);
        QCOMPARE(op->name, QStringLiteral("AetherSDR my mac"));
        const auto view = parsePanelRole(QStringLiteral("view 0 -"));
        QVERIFY(view.has_value());
        QCOMPARE(view->role, PanelRole::View);
        QVERIFY(!view->tx);
        QCOMPARE(view->name, QStringLiteral("-"));
        QCOMPARE(parsePanelRole(QStringLiteral("admin 1 x"))->role, PanelRole::Admin);
        QVERIFY(!parsePanelRole(QStringLiteral("root 1 x")).has_value());
        QVERIFY(!parsePanelRole(QStringLiteral("operate 2 x")).has_value());
        QVERIFY(!parsePanelRole(QStringLiteral("operate yes x")).has_value());
        QVERIFY(!parsePanelRole(QStringLiteral("operate 1")).has_value());
        QVERIFY(!parsePanelRole(QStringLiteral("operate")).has_value());
        QVERIFY(!parsePanelRole(QString()).has_value());
    }

    void panelCtlParses()
    {
        QCOMPARE(parsePanelCtl(QStringLiteral("none 0"))->holder, PanelControlHolder::None);
        QCOMPARE(parsePanelCtl(QStringLiteral("local 0"))->holder, PanelControlHolder::Local);
        QCOMPARE(parsePanelCtl(QStringLiteral("tci 0"))->holder, PanelControlHolder::Tci);
        QVERIFY(!parsePanelCtl(QStringLiteral("none 0"))->mine);
        const auto b = parsePanelCtl(QStringLiteral("browser Paul iPad 1"));
        QVERIFY(b.has_value());
        QCOMPARE(b->holder, PanelControlHolder::Browser);
        QCOMPARE(b->name, QStringLiteral("Paul iPad"));
        QVERIFY(b->mine);
        const auto other = parsePanelCtl(QStringLiteral("browser X 0"));
        QVERIFY(other.has_value());
        QVERIFY(!other->mine);
        QCOMPARE(other->name, QStringLiteral("X"));
        QVERIFY(!parsePanelCtl(QStringLiteral("local 1")).has_value());   // only a browser can be ours
        QVERIFY(!parsePanelCtl(QStringLiteral("browser 1")).has_value());
        QVERIFY(!parsePanelCtl(QStringLiteral("garbage")).has_value());
        QVERIFY(!parsePanelCtl(QStringLiteral("garbage 0")).has_value());
        QVERIFY(!parsePanelCtl(QStringLiteral("none 7")).has_value());
        QVERIFY(!parsePanelCtl(QString()).has_value());
    }

    void panelPairedParses()
    {
        const QString token = QStringLiteral("0123456789abcdef0123456789abcdef");
        const auto p = parsePanelPaired(token + QStringLiteral(" operate 1"));
        QVERIFY(p.has_value());
        QCOMPARE(p->token, token);
        QCOMPARE(p->role, PanelRole::Operate);
        QVERIFY(p->tx);
        QVERIFY(!parsePanelPaired(token.toUpper() + QStringLiteral(" operate 1")).has_value());
        QVERIFY(!parsePanelPaired(token.left(31) + QStringLiteral(" operate 1")).has_value());
        QVERIFY(!parsePanelPaired(token + QLatin1Char('a') + QStringLiteral(" operate 1")).has_value());
        QVERIFY(!parsePanelPaired(token + QStringLiteral(" boss 1")).has_value());
        QVERIFY(!parsePanelPaired(token + QStringLiteral(" operate 3")).has_value());
        QVERIFY(!parsePanelPaired(token + QStringLiteral(" operate 1 extra")).has_value());
        QVERIFY(!parsePanelPaired(token + QStringLiteral(" operate")).has_value());
    }

    void panelTokenAndName()
    {
        QVERIFY(validPanelToken(QStringLiteral("0123456789abcdef0123456789abcdef")));
        QVERIFY(!validPanelToken(QStringLiteral("0123456789ABCDEF0123456789ABCDEF")));
        QVERIFY(!validPanelToken(QStringLiteral("0123456789abcdef0123456789abcdeg")));
        QVERIFY(!validPanelToken(QStringLiteral("0123456789abcdef0123456789abcdef\n")));
        QVERIFY(!validPanelToken(QString()));

        QCOMPARE(panelSessionName(QStringLiteral("AetherSDR my-mac_1.local")), QStringLiteral("AetherSDR my-mac_1.local"));
        QCOMPARE(panelSessionName(QStringLiteral("Pauål;<b>\"x\"")), QStringLiteral("Paulbx"));   // non-ASCII and specials go
        QCOMPARE(panelSessionName(QStringLiteral("  padded  ")), QStringLiteral("padded"));
        QCOMPARE(panelSessionName(QString(40, QLatin1Char('a'))).size(), 24);
        QCOMPARE(panelSessionName(QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaa   b")), QStringLiteral("aaaaaaaaaaaaaaaaaaaaaaa"));
        QCOMPARE(panelSessionName(QString()), QStringLiteral("AetherSDR"));
        QCOMPARE(panelSessionName(QStringLiteral("éè;;")), QStringLiteral("AetherSDR"));
        QCOMPARE(panelSessionName(QStringLiteral("   ")), QStringLiteral("AetherSDR"));
    }

    void panelCommandBuilders()
    {
        const QString token = QStringLiteral("0123456789abcdef0123456789abcdef");
        QCOMPARE(panelAuthCommand(token).value(), QStringLiteral("auth ") + token);
        QVERIFY(!panelAuthCommand(token.toUpper()).has_value());
        QVERIFY(!panelAuthCommand(token.left(31)).has_value());
        QVERIFY(!panelAuthCommand(QString()).has_value());
        QCOMPARE(panelPairRequestCommand(), QStringLiteral("pair?"));
        QCOMPARE(panelUnpairCommand(), QStringLiteral("unpair"));
        QCOMPARE(panelControlTakeCommand(), QStringLiteral("control take"));

        QCOMPARE(panelPairCommand(QStringLiteral("123456"), QStringLiteral("AetherSDR mac")).value(),
                 QStringLiteral("pair 123456 AetherSDR mac"));
        for (const char* bad : {"12345", "1234567", "12a456", " 123456", "123456 ", "", "12345\n"}) {
            QVERIFY2(!panelPairCommand(QString::fromLatin1(bad), QStringLiteral("x")).has_value(), bad);
        }
    }

    void credentialId()
    {
        const QString id = x6200CredentialId(QStringLiteral("192.168.1.9"), 50002);
        QCOMPARE(id.size(), 64);
        QVERIFY(QRegularExpression(QStringLiteral("\\A[0-9a-f]{64}\\z")).match(id).hasMatch());
        QCOMPARE(x6200CredentialId(QStringLiteral("  Radio.Local "), 50002),
                 x6200CredentialId(QStringLiteral("radio.local"), 50002));
        QVERIFY(x6200CredentialId(QStringLiteral("192.168.1.9"), 50003) != id);
        QVERIFY(x6200CredentialId(QStringLiteral("192.168.1.10"), 50002) != id);
    }


    void rawSpectrumFrames()
    {
        auto f = parseRawSpectrumFrame(rawFrame(512, 7074000, 48000, kRawKindBaseDbm, 0, -1005));
        QVERIFY(f.has_value());
        QCOMPARE(f->centreHz, quint32(7074000));
        QCOMPARE(f->spanHz, quint32(48000));
        QCOMPARE(f->seq, quint32(7));
        QCOMPARE(f->kind, kRawKindBaseDbm);
        QCOMPARE(f->zoom, quint8(4));
        QCOMPARE(f->db.size(), std::size_t(512));
        QCOMPARE(f->db.front(), -100.5f);
        // No data reads as NaN; the settling flag is carried.
        f = parseRawSpectrumFrame(rawFrame(4, 1, 1, kRawKindIqDb, kRawFlagSettling, std::numeric_limits<qint16>::min()));
        QVERIFY(f && std::isnan(f->db[0]) && (f->flags & kRawFlagSettling));
        // Malformed: wrong mark, size off by one, no bins, too many, zero span, unknown kind.
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4, 1, 1, 1, 0, 0, 0xFFFF)));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4, 1, 1, 1, 0, 0).chopped(1)));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4, 1, 1, 1, 0, 0) + QByteArray(1, '\0')));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(0, 1, 1, 1, 0, 0)));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4097, 1, 1, 1, 0, 0)));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4, 1, 0, 1, 0, 0)));
        QVERIFY(!parseRawSpectrumFrame(rawFrame(4, 1, 1, 3, 0, 0)));
        QVERIFY(!parseRawSpectrumFrame(QByteArray(19, '\0')));
    }

    void rawSpectrumQuestion()
    {
        QCOMPARE(panelPsdQueryCommand(), QStringLiteral("psd?"));
        auto e = classifyPanelLine("err unknown command psd?");
        QCOMPARE(e.kind, PanelLineKind::Err);
        QCOMPARE(e.text, QStringLiteral("unknown command psd?"));
        QCOMPARE(classifyPanelLine("err psd: busy").text, QStringLiteral("psd: busy"));
    }

    void pairingLineKinds()
    {
        const auto paired = classifyPanelLine("paired 0123456789abcdef0123456789abcdef operate 1");
        QCOMPARE(paired.kind, PanelLineKind::Paired);
        QCOMPARE(paired.text, QStringLiteral("0123456789abcdef0123456789abcdef operate 1"));
        QCOMPARE(classifyPanelLine("pairing code shown on the radio for 2 min").kind, PanelLineKind::PairingShown);
    }
};

QTEST_APPLESS_MAIN(X6200ProtocolTest)
#include "x6200_protocol_test.moc"

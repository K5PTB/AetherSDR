// The TCI client's codec (src/core/backends/tci/TciClientProtocol): pure text and bytes in,
// values out. What is sent is exactly TCI 2.1; what is received is bounded before use.
#include "core/backends/tci/TciClientProtocol.h"
#include "gui/TciServerAddress.h"

#include <QtTest>

#include <cmath>
#include <limits>

using namespace AetherSDR;
using namespace AetherSDR::tci;

namespace {

QByteArray audio(quint32 length, quint32 format = 3, quint32 channels = 1, quint32 type = 1,
                 qsizetype payloadFloats = -1, float value = 0.25f, quint32 rate = 24000, quint32 receiver = 0)
{
    TciAudioHeader h{};
    h.receiver = receiver;
    h.sampleRate = rate;
    h.format = format;
    h.length = length;
    h.type = type;
    h.channels = channels;
    QByteArray b = encodeHeader(h);
    const qsizetype n = payloadFloats < 0 ? static_cast<qsizetype>(length) : payloadFloats;
    for (qsizetype i = 0; i < n; ++i) { b.append(reinterpret_cast<const char*>(&value), 4); }
    return b;
}

}  // namespace

class TciClientProtocolTest : public QObject {
    Q_OBJECT

private slots:
    void textSplitting()
    {
        const auto c = parseCommands(QStringLiteral(" VFO:0, 0,7074000 ; modulation:0,digu;;ready ;a:b:c;"));
        QCOMPARE(c.size(), std::size_t{4});
        QCOMPARE(c[0].name, QStringLiteral("vfo"));
        QCOMPARE(c[0].args, (QStringList{"0", "0", "7074000"}));
        QCOMPARE(argInt(c[0], 2).value(), qint64{7074000});
        QCOMPARE(c[2].name, QStringLiteral("ready"));
        QVERIFY(c[2].args.isEmpty());
        QCOMPARE(c[3].args, QStringList{"b:c"});
        QVERIFY(parseCommands(QString()).empty());
        QVERIFY(parseCommands(QStringLiteral(";;; ;")).empty());
        QVERIFY(parseCommands(QString(70000, QLatin1Char('a'))).empty());
    }

    void argumentsAreCheckedNotGuessed()
    {
        const auto c = parseCommands(QStringLiteral("x:12,-3.5,TRUE,0,maybe,,nan;")).front();
        QCOMPARE(argInt(c, 0).value(), qint64{12});
        QVERIFY(!argInt(c, 1));
        QCOMPARE(argDouble(c, 1).value(), -3.5);
        QCOMPARE(argBool(c, 2).value(), true);
        QCOMPARE(argBool(c, 3).value(), false);
        for (const int i : {4, 5, 7, -1}) {
            QVERIFY(!argInt(c, i));
            QVERIFY(!argBool(c, i));
        }
        QVERIFY(!argDouble(c, 6));
    }

    void commandsAreTheSpecsAndBounded()
    {
        QCOMPARE(audioFormatCommands(), (QStringList{"audio_samplerate:24000;", "audio_stream_sample_type:float32;",
                                                    "audio_stream_channels:1;"}));
        QCOMPARE(vfoCommand(0, 7080000).value(), QStringLiteral("vfo:0,0,7080000;"));
        QVERIFY(!vfoCommand(0, -1));
        QCOMPARE(modulationCommand(0, QStringLiteral("digu")).value(), QStringLiteral("modulation:0,digu;"));
        QVERIFY(!modulationCommand(0, QStringLiteral("usb;trx:0,true")));
        QVERIFY(!modulationCommand(0, QString()));
        QCOMPARE(filterCommand(0, -2700, -300).value(), QStringLiteral("rx_filter_band:0,-2700,-300;"));
        QVERIFY(!filterCommand(0, 300, 300));
        QVERIFY(!filterCommand(0, 300, 1000000));
        QCOMPARE(agcCommand(0, QStringLiteral("normal")).value(), QStringLiteral("agc_mode:0,normal;"));
        QVERIFY(!agcCommand(0, QStringLiteral("auto")));           // not TCI 2.1's
        QCOMPARE(offsetCommand(Offset::Rit, 0, -120).value(), QStringLiteral("rit_offset:0,-120;"));
        QCOMPARE(offsetEnableCommand(Offset::Xit, 0, true), QStringLiteral("xit_enable:0,true;"));
        QVERIFY(!offsetCommand(Offset::Xit, 0, 100000));
        QCOMPARE(noiseCommand(NoiseControl::Nb, 0, true), QStringLiteral("rx_nb_enable:0,true;"));
        QCOMPARE(noiseCommand(NoiseControl::Notch, 0, false), QStringLiteral("rx_nf_enable:0,false;"));
        for (const auto which : {NoiseControl::Nb, NoiseControl::Nr, NoiseControl::Anf, NoiseControl::Notch}) {
            QVERIFY(isAllowedText(noiseCommand(which, 0, true)));
        }
        QVERIFY(!isAllowedText(QStringLiteral("rx_nb_param:0,1,2;")));
        QVERIFY(!isAllowedText(QStringLiteral("rx_nb_enable:0,true;trx:0,true;")));
        QCOMPARE(driveCommand(0, 100).value(), QStringLiteral("drive:0,100;"));
        QVERIFY(!driveCommand(0, 101));
        QVERIFY(!driveCommand(0, -1));
        QCOMPARE(keyCommand(0, true), QStringLiteral("trx:0,true,tci;"));
        QCOMPARE(keyCommand(0, false), QStringLiteral("trx:0,true;"));
        QCOMPARE(unkeyCommand(0), QStringLiteral("trx:0,false;"));
    }

    void onlyBuiltTextsAreAllowed()
    {
        QStringList built = audioFormatCommands();
        built << audioStartCommand(0) << audioStopCommand(0) << rxSensorsCommand(100) << txSensorsCommand(5000)
              << *vfoCommand(0, 0) << *filterCommand(0, -999999, 999999) << *offsetCommand(Offset::Rit, 0, -99999)
              << offsetEnableCommand(Offset::Rit, 0, false) << *driveCommand(0, 7) << keyCommand(0, true)
              << keyCommand(0, false) << unkeyCommand(0) << *cwMacrosCommand(0, QStringLiteral("CQ, DE")).command
              << cwMacrosStopCommand() << lockCommand(0, true) << squelchCommand(0, false) << *squelchLevelCommand(0, -140)
              << *squelchLevelCommand(0, 0) << *squelchLevelCommand(0, -7) << *volumeCommand(-60) << *volumeCommand(0)
              << muteCommand(true) << muteCommand(false) << *tuneDriveCommand(0, 100) << tuneCommand(0, true) << tuneCommand(0, false);
        QVERIFY(!squelchLevelCommand(0, -141) && !squelchLevelCommand(0, 1) && !volumeCommand(-61) && !volumeCommand(1));
        QVERIFY(!tuneDriveCommand(0, 101) && !tuneDriveCommand(0, -1));
        for (const QString& t : built) { QVERIFY2(isAllowedText(t), qPrintable(t)); }
        for (const char* t : {"tune:0,true,1;", "tune:0;", "trx:0,true,mic;", "trx:0,true;\n", "vfo:0,0,1;trx:0,true;", "cw_msg:0,a,b,c;",
                              "tune_drive:0,101;", "sql_level:0,-141;", "sql_level:0,5;", "volume:-61;", "volume:0,0;",
                              "vfo:0,1,14205000;", "mute:0,true;", "mute;", "drive:0,101;", "", "trx:0,true"}) {
            QVERIFY2(!isAllowedText(QString::fromLatin1(t)), t);
        }
    }

    // Commands of TCI 2.1 that would key, move the transmitter or stop the radio in a way
    // the backend does not handle. Adding one to the whitelist has to be a decision.
    void forbiddenCommandsStayForbidden()
    {
        for (const char* t : {"split_enable:0,true;", "split_enable:0,false;", "keyer:0,true;", "keyer:0,true,20;",
                              "cw_msg:0,CQ,K5PTB,TEST;", "cw_terminal:true;", "tx_enable:0,true;", "start;", "stop;",
                              "dds:0,14205000;", "iq_start:0;", "line_out_start:0;"}) {
            QVERIFY2(!isAllowedText(QString::fromLatin1(t)), t);
        }
    }

    void cwText()
    {
        QCOMPARE(cwMacrosCommand(0, QStringLiteral("DE K5PTB, 5:9; AR+")).command.value(),
                 QStringLiteral("cw_macros:0,DE K5PTB~ 5^9* AR+;"));
        QVERIFY(!cwMacrosCommand(0, QStringLiteral("  ")).command);
        QCOMPARE(cwMacrosCommand(0, QStringLiteral("AB<")).rejection,
                 QStringLiteral("the character at position 3 has no Morse code"));
        QVERIFY(!cwMacrosCommand(0, QString::fromUtf8("é")).command);
        QVERIFY(cwMacrosCommand(0, QString(kCwTextMax, u'E')).command);
        QVERIFY(!cwMacrosCommand(0, QString(kCwTextMax + 1, u'E')).command);
    }

    void audioFrames()
    {
        const auto a = parseAudio(audio(1024));
        QVERIFY(a && a->type == kTypeRxAudio && a->sampleRate == 24000);
        QCOMPARE(a->mono.size(), std::size_t{1024});
        QCOMPARE(a->mono.front(), 0.25f);
        // Stereo: `length` counts both channels, and the result is their mean.
        QByteArray stereo = audio(4, 3, 2);
        const float left = 1.0f;
        std::memcpy(stereo.data() + 64, &left, 4);
        const auto s = parseAudio(stereo);
        QVERIFY(s);
        QCOMPARE(s->mono.size(), std::size_t{2});
        QCOMPARE(s->mono.front(), 0.625f);

        QVERIFY(!parseAudio(audio(1024, 3, 1, 1, 1000)));        // payload shorter than its length
        QVERIFY(!parseAudio(audio(1024, 3, 1, 1, 1100)));
        QVERIFY(!parseAudio(audio(1024, 0)));                    // int16
        QVERIFY(!parseAudio(audio(1024, 3, 0)));
        QVERIFY(!parseAudio(audio(1024, 3, 3)));
        QVERIFY(!parseAudio(audio(3, 3, 2)));                    // half a stereo sample
        QVERIFY(!parseAudio(audio(kMaxAudioSamples + 1)));
        QVERIFY(parseAudio(audio(kMaxAudioSamples)));
        QVERIFY(!parseAudio(audio(16, 3, 1, 1, -1, std::nanf(""))));
        QVERIFY(!parseAudio(audio(16).left(63)));
        QVERIFY(!parseAudio(QByteArray()));
    }

    void transmitRequests()
    {
        const auto ask = [](quint32 length, quint32 channels = 1, quint32 type = 3, quint32 rate = 24000) {
            return audio(length, 3, channels, type, 0, 0.0f, rate);
        };
        const auto r = parseTxChrono(ask(512));
        QVERIFY(r && r->frames == 512 && r->channels == 1 && r->receiver == 0);
        const auto stereo = parseTxChrono(ask(512, 2));
        QVERIFY(stereo && stereo->frames == 256 && stereo->channels == 2);
        QVERIFY(!parseTxChrono(ask(512) + QByteArray(4, '\0')));
        QVERIFY(!parseTxChrono(ask(512).left(63)));
        QVERIFY(!parseTxChrono(ask(512, 1, 2)));
        QVERIFY(!parseTxChrono(ask(512, 1, 3, 48000)));
        QVERIFY(!parseTxChrono(ask(0)));
        QVERIFY(!parseTxChrono(ask(kMaxTxSamples + 1)));

        const float inf = std::numeric_limits<float>::infinity();
        const auto frame = encodeTxAudio(0, {std::nanf(""), inf, -7.0f, 0.5f}, 2);
        QVERIFY(frame);
        QCOMPARE(frame->size(), qsizetype(64 + 8 * 4));
        const auto back = parseAudio(*frame);
        QVERIFY(back && back->type == kTypeTxAudio);
        QCOMPARE(back->mono, (std::vector<float>{0.0f, 0.0f, -1.0f, 0.5f}));
        QVERIFY(!encodeTxAudio(0, {}, 1));
        QVERIFY(!encodeTxAudio(0, std::vector<float>(kMaxTxSamples + 1), 1));
    }

    void modes()
    {
        QCOMPARE(neutralMode(QStringLiteral("CWR")).value(), QStringLiteral("CWL"));
        QCOMPARE(neutralMode(QStringLiteral("nfm")).value(), QStringLiteral("NFM"));
        QVERIFY(!neutralMode(QStringLiteral("rttyr")));
        // The server's own spelling goes back to it, and only what it lists.
        const QStringList server{QStringLiteral("LSB"), QStringLiteral("USB"), QStringLiteral("nfm")};
        QCOMPARE(tciModeFor(QStringLiteral("USB"), server).value(), QStringLiteral("USB"));
        QVERIFY(!tciModeFor(QStringLiteral("CW"), server));
        QVERIFY(!tciModeFor(QStringLiteral("FM"), server));
    }

    void agcWords()
    {
        QCOMPARE(neutralAgc(QStringLiteral("normal")).value(), QStringLiteral("med"));
        QCOMPARE(neutralAgc(QStringLiteral("auto")).value(), QStringLiteral("med"));
        QCOMPARE(neutralAgc(QStringLiteral("slow")).value(), QStringLiteral("slow"));
        QVERIFY(!neutralAgc(QStringLiteral("long")));
        QCOMPARE(agcWordFor(QStringLiteral("med")).value(), QStringLiteral("normal"));
        QVERIFY(!agcWordFor(QStringLiteral("slow")));
    }

    // The two servers measured on 2026-12-27 describe the same filters differently.
    void filterForms_data()
    {
        QTest::addColumn<QString>("mode");
        QTest::addColumn<int>("serverLow");
        QTest::addColumn<int>("serverHigh");
        QTest::addColumn<int>("sliceLow");
        QTest::addColumn<int>("sliceHigh");
        QTest::newRow("usb") << "USB" << 300 << 2700 << 300 << 2700;
        QTest::newRow("lsb") << "LSB" << -2700 << -300 << -2700 << -300;
        QTest::newRow("cw tcid") << "CW" << -400 << 400 << -400 << 400;
        QTest::newRow("cw openx") << "CW" << 300 << 1100 << -400 << 400;
        QTest::newRow("cwr openx") << "CWL" << -1100 << -300 << -400 << 400;
        QTest::newRow("am tcid") << "AM" << -2000 << 2000 << -2000 << 2000;
        QTest::newRow("am openx") << "AM" << 0 << 4000 << -4000 << 4000;
        QTest::newRow("fm openx") << "NFM" << 0 << 8000 << -8000 << 8000;
    }
    void filterForms()
    {
        QFETCH(QString, mode);
        QFETCH(int, serverLow);
        QFETCH(int, serverHigh);
        QFETCH(int, sliceLow);
        QFETCH(int, sliceHigh);
        const FilterEdges server{serverLow, serverHigh};
        const FilterEdges slice = sliceFilter(mode, server);
        QCOMPARE(slice, (FilterEdges{sliceLow, sliceHigh}));
        QCOMPARE(serverFilter(mode, slice, server).value(), server);       // and back, unchanged
    }

    void filterRequestsKeepTheServersForm()
    {
        const FilterEdges openxCw{300, 1100}, openxCwr{-1100, -300}, openxAm{0, 4000};
        QCOMPARE(serverFilter("CW", {-250, 250}, openxCw).value(), (FilterEdges{450, 950}));
        QCOMPARE(serverFilter("CWL", {-250, 250}, openxCwr).value(), (FilterEdges{-950, -450}));
        // Wider than the tone allows on one side: as wide as it goes about the same tone.
        QCOMPARE(serverFilter("CW", {-1000, 1000}, openxCw).value(), (FilterEdges{0, 1400}));
        QCOMPARE(serverFilter("AM", {-3000, 3000}, openxAm).value(), (FilterEdges{0, 3000}));
        QCOMPARE(serverFilter("CW", {-250, 250}, {-400, 400}).value(), (FilterEdges{-250, 250}));
        QVERIFY(!serverFilter("USB", {2700, 300}, {300, 2700}));
        QVERIFY(!serverFilter("USB", {300, 1000000}, {300, 2700}));
    }

    void serverAddresses()
    {
        const auto a = TciServerAddress::parse(QStringLiteral(" 192.168.1.40:50002 "));
        QVERIFY(a && a->host == QLatin1String("192.168.1.40") && a->port == 50002);
        const auto b = TciServerAddress::parse(QStringLiteral("x6200.local"));
        QVERIFY(b && b->host == QLatin1String("x6200.local") && b->port == 50001);
        const auto c = TciServerAddress::parse(QStringLiteral("ws://[fd7a::1]:40001/"));
        QVERIFY(c && c->host == QLatin1String("fd7a::1") && c->port == 40001);
        for (const char* bad : {"", "  ", "host:99999", "host:port", "http://host", "user@host", "a b"}) {
            QVERIFY2(!TciServerAddress::parse(QString::fromLatin1(bad)), bad);
        }
    }
};

QTEST_GUILESS_MAIN(TciClientProtocolTest)
#include "tci_client_protocol_test.moc"

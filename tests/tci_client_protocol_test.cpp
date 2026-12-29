// The TCI client's codec (src/core/backends/tci/TciClientProtocol): pure text and bytes in,
// values out. What is sent is exactly TCI 2.1; what is received is bounded before use.
#include "core/backends/tci/TciClientProtocol.h"

#include <QtTest>

#include <cmath>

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
    QByteArray b(reinterpret_cast<const char*>(&h), sizeof(h));
    const qsizetype n = payloadFloats < 0 ? static_cast<qsizetype>(length) : payloadFloats;
    for (qsizetype i = 0; i < n; ++i) { b.append(reinterpret_cast<const char*>(&value), 4); }
    return b;
}

}  // namespace

class TciClientProtocolTest : public QObject {
    Q_OBJECT

private slots:
    void onlyBuiltTextsAreAllowed()
    {
        QStringList built = audioFormatCommands();
        built << audioStartCommand(0) << audioStopCommand(0) << rxSensorsCommand(100)
              << *vfoCommand(0, 0) << *filterCommand(0, -999999, 999999) << *offsetCommand(Offset::Rit, 0, -99999)
              << offsetEnableCommand(Offset::Rit, 0, false) << lockCommand(0, true) << squelchCommand(0, false)
              << *squelchLevelCommand(0, -140) << *squelchLevelCommand(0, 0) << *squelchLevelCommand(0, -7)
              << *volumeCommand(-60) << *volumeCommand(0) << muteCommand(true) << muteCommand(false);
        QVERIFY(!squelchLevelCommand(0, -141) && !squelchLevelCommand(0, 1) && !volumeCommand(-61) && !volumeCommand(1));
        for (const QString& t : built) { QVERIFY2(isAllowedText(t), qPrintable(t)); }
        for (const char* t : {"vfo:0,0,1;\n", "vfo:0,0,1;trx:0,true;", "sql_level:0,-141;", "sql_level:0,5;", "volume:-61;",
                              "volume:0,0;", "vfo:0,1,14205000;", "mute:0,true;", "mute;", "", "vfo:0,0,1"}) {
            QVERIFY2(!isAllowedText(QString::fromLatin1(t)), t);
        }
    }

    // This client only receives: nothing that keys a transmitter, stops one, sets its power
    // or moves it may go out. Adding one to the whitelist has to be a decision.
    void forbiddenCommandsStayForbidden()
    {
        for (const char* t : {"trx:0,true;", "trx:0,true,tci;", "trx:0,false;", "tune:0,true;", "tune:0,false;",
                              "drive:0,10;", "tune_drive:0,10;", "cw_macros:0,CQ;", "cw_macros_stop;",
                              "split_enable:0,true;", "split_enable:0,false;", "keyer:0,true;", "keyer:0,true,20;",
                              "cw_msg:0,CQ,K5PTB,TEST;", "cw_terminal:true;", "tx_enable:0,true;", "start;", "stop;",
                              "dds:0,14205000;", "iq_start:0;", "line_out_start:0;"}) {
            QVERIFY2(!isAllowedText(QString::fromLatin1(t)), t);
        }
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
};

QTEST_GUILESS_MAIN(TciClientProtocolTest)
#include "tci_client_protocol_test.moc"

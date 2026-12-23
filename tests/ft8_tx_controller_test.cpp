// FT8/FT4 transmit: the engine that keys (models/Ft8TxController), through the production
// RadioModel, FlexBackend, TxCoordinator and the real operation-fenced command writer
// (FlexCommandSession). NOTHING reaches a radio: the connection has no socket, its transport is
// a recorder, and the AudioEngine opens no device. Every claim about keying is read off the
// "xmit" commands that survived the production fence, in the order and at the (injected) time they
// were written, never off the controller's own opinion of what it did.
#include "FlexCommandTestSupport.h"
#include "FlexSliceStatusTestSupport.h"
#include "TestSettingsProfile.h"
#include "TxTestAuthority.h"
#include "core/AudioEngine.h"
#include "core/Ft8TxGenerator.h"
#include "core/WsprBeacon.h"
#include "core/backends/TransmitDelta.h"
#include "core/backends/flex/FlexBackend.h"
#include "core/backends/flex/RadioConnection.h"
#include "models/Ft8TxController.h"
#include "models/Ft8TxTiming.h"
#include "models/RadioModel.h"
#include "models/SliceModel.h"
#include "models/TransmitModel.h"
#include "models/TxController.h"
#include "models/TxTimeoutGuard.h"

#include <complex>
#include <numbers>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QDateTime>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <vector>

namespace AetherSDR {
class TxOperationIntegrationTestAccess {
public:
    static void identity(RadioConnection& connection, std::function<void(quint32, const QString&)> sink)
    {
        connection.m_handle.store(0x12345678);
        connection.m_commandSinkForTest = std::move(sink);
        connection.m_state.store(ConnectionState::Connected);
    }
};
class TxTimeoutTestAccess {
public:
    static void setClock(RadioModel& radio, qint64* now) { radio.m_txTimeout.setClock([now] { return *now; }); }
    static void hold(RadioModel& radio, const TxCoordinator::Request& request) { radio.noteTxTimeoutHold(request); }
    static void tick(RadioModel& radio) { radio.onTxTimeoutTick(); }
};
} // namespace AetherSDR

using namespace AetherSDR;

namespace {

constexpr quint32 kStream = 0x4a000001;
constexpr double kDialMhz = 14.074;
const QString kTooLong = QStringLiteral("THIS TEXT DOES NOT FIT");
int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) ++failures;
}

qint64 utcMs(int h, int mi, int s, int ms = 0)
{
    return QDateTime(QDate(2026, 12, 10), QTime(h, mi, s, ms), QTimeZone::utc()).toMSecsSinceEpoch();
}

struct Wire {
    qint64 at;
    QString command;
};

struct Fixture {
    RadioModel model;
    AudioEngine audio;
    FlexBackend* backend{nullptr};
    qint64 clock{utcMs(15, 0, 0)};
    std::vector<Wire> wire;                 // every command the production writer let through
    struct DaxWrite { QString command; FlexBackend::CommandReply reply; };
    std::vector<DaxWrite> daxWrites;        // stream ownership writes, answered by the test
    QString message{QStringLiteral("CQ K1ABC FN42")};
    std::unique_ptr<Ft8TxController> ctl;
    // what the controller told its owner
    int enabledOn = 0, enabledOff = 0, started = 0, finishedOk = 0, finishedCut = 0;
    QStringList stops;
    QString lastStop() const { return stops.isEmpty() ? QString() : stops.last(); }
    Ft8TxController::StopKind lastKind{};
    SliceModel* slice{nullptr};

    explicit Fixture(Ft8Mode mode = Ft8Mode::Ft8, bool txFirst = true)
    {
        model.rebuildBackendForTest(QStringLiteral("flex"));
        backend = static_cast<FlexBackend*>(model.backend());
        RadioConnection* connection = backend->connection();
        QMetaObject::invokeMethod(connection, [connection, this] {
            TxOperationIntegrationTestAccess::identity(*connection, [this](quint32, const QString& command) {
                wire.push_back({clock, command});
            });
        }, Qt::BlockingQueuedConnection);
        // The production writer: every TX command goes through FlexCommandSession, which re-checks
        // the operation's fence at the moment of the write (the final-writer permit). The recorder
        // behind it is the connection's transport.
        FlexCommandTestAccess::bindSynchronous(model, *backend);
        backend->setTxCommandSinkForTest([this](const QString& command, const TxCoordinator::Command& fence) {
            return FlexCommandTestAccess::tx(model, command, fence);
        });
        backend->setDaxTxCommandSinkForTest([this](const QString& command, FlexBackend::CommandReply reply,
                                                   const DaxTxRequestGuard&) {
            daxWrites.push_back({command, std::move(reply)});
            return true;
        });
        QObject::connect(&model, &RadioModel::daxTxAudioRouteChanged, &audio, &AudioEngine::setDaxTxAudioRoute);
        applyFlexSliceStatus(model, 0, {{QStringLiteral("in_use"), QStringLiteral("1")},
            {QStringLiteral("client_handle"), QStringLiteral("0x12345678")},
            {QStringLiteral("tx"), QStringLiteral("1")}, {QStringLiteral("mode"), QStringLiteral("DIGU")},
            {QStringLiteral("RF_frequency"), QString::number(kDialMhz, 'f', 6)}});
        slice = model.slice(0);
        stream(false);

        ctl = std::make_unique<Ft8TxController>(&model, &audio);
        Ft8TxController::Settings s;
        s.mode = mode;
        s.myCall = QStringLiteral("K1ABC");
        s.txFreqHz = 1500;
        s.txFirst = txFirst;
        ctl->setSettings(s);
        ctl->setSlice(slice);
        ctl->setClock([this] { return clock; });
        ctl->setMessageProvider([this] { return message; });
        QObject::connect(ctl.get(), &Ft8TxController::enabledChanged, [this](bool on) { (on ? enabledOn : enabledOff)++; });
        QObject::connect(ctl.get(), &Ft8TxController::overStarted, [this](const QString&, qint64) { ++started; });
        QObject::connect(ctl.get(), &Ft8TxController::overFinished, [this](const QString&, bool ok) { (ok ? finishedOk : finishedCut)++; });
        QObject::connect(ctl.get(), &Ft8TxController::stopped, [this](const QString& why, Ft8TxController::StopKind kind) {
            stops << why;
            lastKind = kind;
        });
    }

    ~Fixture()
    {
        ctl.reset();
        QObject::disconnect(&model, nullptr, &audio, nullptr);
    }

    void stream(bool tx)
    {
        model.handleStatusForTest(QStringLiteral("stream 0x%1").arg(kStream, 0, 16),
            {{QStringLiteral("client_handle"), QStringLiteral("0x12345678")},
             {QStringLiteral("tx"), tx ? QStringLiteral("1") : QStringLiteral("0")},
             {QStringLiteral("type"), QStringLiteral("dax_tx")}});
    }
    void streamRemoved() { model.handleStatusForTest(QStringLiteral("stream 0x%1 removed").arg(kStream, 0, 16), {}); }
    // The radio accepting the ownership request and then reporting the stream selected.
    void grantStream()
    {
        for (DaxWrite& w : daxWrites) {
            if (w.reply) { auto r = std::move(w.reply); w.reply = nullptr; r(0, QString()); }
        }
        stream(true);
    }
    void at(qint64 ms) { clock = ms; ctl->tick(); }
    // The key edges that reached the writer, in order. A repeated unkey is collapsed to one: after
    // an over the RadioModel's own retire path re-sends the stop for the operation (the same on the
    // WSPR route, and idempotent). A repeated KEY-UP is never collapsed: that would be a double key.
    QStringList xmits() const
    {
        QStringList out;
        for (const Wire& w : wire) {
            if (!w.command.startsWith(QLatin1String("xmit "))) continue;
            if (w.command == QLatin1String("xmit 0") && !out.isEmpty() && out.last() == w.command) continue;
            out << w.command;
        }
        return out;
    }
    int ups() const { return int(xmits().count(QStringLiteral("xmit 1"))); }
    int downs() const { return int(xmits().count(QStringLiteral("xmit 0"))); }
    QString lastXmit() const { const QStringList x = xmits(); return x.isEmpty() ? QString() : x.last(); }
    // The time of the index'th edge in xmits(): the first of a collapsed run of unkeys.
    qint64 xmitTime(int index) const
    {
        int n = -1;
        QString previous;
        for (const Wire& w : wire) {
            if (!w.command.startsWith(QLatin1String("xmit "))) continue;
            if (w.command == QLatin1String("xmit 0") && previous == w.command) continue;
            previous = w.command;
            if (++n == index) return w.at;
        }
        return -1;
    }
    bool wireHas(const QString& needle) const
    {
        return std::any_of(wire.begin(), wire.end(), [&](const Wire& w) { return w.command.contains(needle); });
    }
    Ft8TxGenerator* gen() { return audio.ft8TxGenerator(); }
    // Pull the generator as the pump would, `frames` mono frames.
    void pull(int64_t frames)
    {
        std::vector<float> buf(size_t(std::min<int64_t>(frames, 8192)));
        int64_t left = frames;
        while (left > 0) {
            const int n = int(std::min<int64_t>(left, int64_t(buf.size())));
            gen()->process(buf.data(), n, 1);
            left -= n;
        }
    }
    // The radio answering a release: every write answered, the stream no longer selected.
    void settleRelease()
    {
        for (DaxWrite& w : daxWrites) {
            if (w.reply) { auto r = std::move(w.reply); w.reply = nullptr; r(0, QString()); }
        }
        stream(false);
    }
    // Enable Tx from a state with the stream not yet granted, then grant it, as the radio would.
    bool enableAndGrant()
    {
        const bool armed = ctl->enableTx();
        if (armed) grantStream();
        return armed;
    }
    // The interlock status a Flex sends when this client's key goes up or down.
    void radioEchoKeyed(bool on)
    {
        model.handleStatusForTest(QStringLiteral("interlock"),
            {{QStringLiteral("state"), on ? QStringLiteral("TRANSMITTING") : QStringLiteral("READY")},
             {QStringLiteral("tx_client_handle"), on ? QStringLiteral("0x12345678") : QStringLiteral("0x00000000")}});
        model.transmitModel().setTransmitting(on);
    }
};

// ---------------------------------------------------------------------------------------------

void refusalsKeyNothing()
{
    {   // no callsign: never the radio's
        Fixture f;
        f.model.handleStatusForTest(QStringLiteral("radio"), {{QStringLiteral("callsign"), QStringLiteral("W9RADIO")}});
        check(f.model.callsign() == QLatin1String("W9RADIO"), "fixture: the radio has a callsign of its own");
        Ft8TxController::Settings s = f.ctl->settings();
        s.myCall.clear();
        f.ctl->setSettings(s);
        check(!f.ctl->enableTx(), "Enable Tx is refused with an empty My Call");
        check(f.ctl->statusText().contains(QLatin1String("callsign")) && !f.ctl->isEnabled(),
              "...and says why, and is not enabled");
        check(f.xmits().isEmpty() && !f.model.hasGeneratedTxStream() && f.daxWrites.empty(),
              "...and took no stream, sent no key, even though the radio has a callsign");
        s.myCall = QStringLiteral("NOCALL ");      // a space inside is not a call
        f.ctl->setSettings(s);
        check(!f.ctl->enableTx(), "a My Call with a space is refused");
        s.myCall = QStringLiteral("HELLO");        // no digit beside a letter
        f.ctl->setSettings(s);
        check(!f.ctl->enableTx(), "a My Call that is not a callsign is refused");
        check(!f.ctl->tune(true), "Tune is refused without a callsign too");
        check(f.xmits().isEmpty() && f.daxWrites.empty(), "nothing was keyed or taken");
    }
    {   // the radio's callsign is not used even when My Call is set differently
        Fixture f;
        f.model.handleStatusForTest(QStringLiteral("radio"), {{QStringLiteral("callsign"), QStringLiteral("W9RADIO")}});
        check(f.ctl->settings().myCall == QLatin1String("K1ABC"), "the controller carries the operator's call");
    }
    {   // the FT8 slice is not the TX slice
        Fixture f;
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("tx"), QStringLiteral("0")}});
        applyFlexSliceStatus(f.model, 1, {{QStringLiteral("in_use"), QStringLiteral("1")},
            {QStringLiteral("client_handle"), QStringLiteral("0x12345678")},
            {QStringLiteral("tx"), QStringLiteral("1")}, {QStringLiteral("mode"), QStringLiteral("DIGU")},
            {QStringLiteral("RF_frequency"), QStringLiteral("7.074000")}});
        check(f.model.txSlice() != f.slice, "fixture: the TX slice moved to slice 1");
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("TX slice")),
              "refused when the FT8 slice is not the TX slice");
        check(f.xmits().isEmpty() && f.daxWrites.empty(), "...with nothing taken or keyed");
    }
    {   // no message
        Fixture f;
        f.message.clear();
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("message")), "refused with no message to send");
    }
    {   // a message the encoder will not pack
        Fixture f;
        f.message = kTooLong;
        check(!f.ctl->enableTx() && f.ctl->statusText() == Ft8TxEncoder::encode(Ft8Mode::Ft8, kTooLong).error
                  && !f.ctl->statusText().isEmpty(),
              "refused, with the encoder's reason, when the message cannot be encoded");
        check(f.xmits().isEmpty(), "...nothing keyed");
    }
    {   // time-outs shorter than one over
        Fixture f;
        TransmitDelta d;
        d.interlockTimeout = 10000;
        f.model.applyBackendTransmitDeltaForTest(d);
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("Radio TX timeout")),
              "refused when the radio's time-out (10 s) is shorter than one over");
        d.interlockTimeout = 15000;
        f.model.applyBackendTransmitDeltaForTest(d);
        check(f.ctl->enableTx(), "...and allowed at 15 s, the least that covers an FT8 over");
        f.ctl->halt();
    }
    {   // FT4's minimum is 7 s
        Fixture f(Ft8Mode::Ft4);
        TransmitDelta d;
        d.interlockTimeout = 6000;
        f.model.applyBackendTransmitDeltaForTest(d);
        check(!f.ctl->enableTx(), "FT4: 6 s is too short");
        d.interlockTimeout = 7000;
        f.model.applyBackendTransmitDeltaForTest(d);
        check(f.ctl->enableTx(), "FT4: 7 s is enough");
    }
    {   // transmitter busy
        Fixture f;
        f.radioEchoKeyed(true);
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("in use")), "refused while the transmitter is in use");
    }
    {   // locked slice
        Fixture f;
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("lock"), QStringLiteral("1")}});
        check(f.slice->isLocked(), "fixture: slice locked");
        check(!f.ctl->enableTx(), "refused with a locked TX slice");
    }
}

// ---------------------------------------------------------------------------------------------

void happyPathOvers()
{
    Fixture f;                           // FT8, Tx even/1st
    const qint64 t0 = utcMs(15, 0, 0);
    f.clock = t0 + 16000;                // inside an odd (receive) slot
    check(f.enableAndGrant(), "Enable Tx arms in a receive slot");
    check(f.ctl->isEnabled() && f.ctl->state() == Ft8TxController::State::Armed && f.enabledOn == 1, "armed, owner told once");
    check(f.model.hasGeneratedTxStream(), "the route is held from the arm");
    check(!f.wireHas(QStringLiteral("filter_low")), "the operator's TX filter is left alone until the key");
    check(f.xmits().isEmpty(), "arming keys nothing");

    f.at(t0 + 16100);
    f.at(t0 + 29999);
    check(f.xmits().isEmpty() && f.ctl->statusText().contains(QLatin1String("starts in")),
          "nothing is sent before the Tx slot begins");

    f.at(t0 + 30000);
    check(f.xmits() == QStringList{QStringLiteral("xmit 1")} && f.xmitTime(0) == t0 + 30000,
          "PTT goes up at the start of the Tx slot, once");
    check(f.ctl->state() == Ft8TxController::State::Transmitting && f.started == 1, "transmitting, owner told");
    check(f.gen()->isActive() && f.gen()->framesDone() == 0, "the generator is running its pre-roll");
    f.radioEchoKeyed(true);
    f.pull(12000);                       // 500 ms at 24 kHz: the pre-roll (Tx delay 200 ms inside it)
    check(f.gen()->framesDone() == 0, "the audio is still silent at 500 ms minus a sample");
    f.pull(1);
    check(f.gen()->framesDone() == 1, "the first message sample is exactly at 500 ms (Modulator.cpp:75-96)");

    // the audio runs to its end at 13.14 s; PTT stays 200 ms longer
    f.pull(303360 - 2);
    f.at(t0 + 30000 + 13140 - 1);
    check(f.xmits().size() == 1 && !f.gen()->isComplete(), "PTT is not dropped while the audio is not finished");
    f.pull(1);
    check(f.gen()->isComplete(), "the message is complete after 12.64 s of audio");
    f.at(t0 + 30000 + 13140);            // observes completion
    f.at(t0 + 30000 + 13140 + 199);
    check(f.xmits().size() == 1, "PTT holds for the 200 ms tail after the audio ends");
    f.at(t0 + 30000 + 13140 + 200);
    check(f.xmits() == QStringList({QStringLiteral("xmit 1"), QStringLiteral("xmit 0")}), "then PTT drops");
    check(f.xmitTime(1) == t0 + 30000 + 13140 + 200, "...at the end of the tail");
    check(f.finishedOk == 1 && f.finishedCut == 0, "owner told the over completed");
    check(f.ctl->isEnabled() && f.ctl->state() == Ft8TxController::State::Armed && f.model.hasGeneratedTxStream(),
          "Enable Tx stays on and the route is kept between overs");
    check(!f.gen()->isActive(), "the generator is stopped after the over");
    f.radioEchoKeyed(false);

    // The next receive slot and the one after: only the second Tx slot keys again
    f.at(t0 + 45000);
    f.at(t0 + 59999);
    check(f.xmits().size() == 2, "no key in the receive slot");
    f.at(t0 + 60000);
    check(f.xmits().size() == 3 && f.lastXmit() == QLatin1String("xmit 1") && f.started == 2,
          "the next Tx slot keys a second over, derived from the same operator action");
    f.radioEchoKeyed(true);

    // Halt, mid-over
    f.at(t0 + 62000);
    f.ctl->halt();
    check(f.xmits().size() == 4 && f.lastXmit() == QLatin1String("xmit 0") && f.xmitTime(3) == t0 + 62000,
          "Halt drops PTT at once, mid-over");
    check(!f.gen()->isActive(), "...and the audio stops");
    check(!f.ctl->isEnabled() && f.enabledOff == 1 && f.finishedCut == 1 && !f.model.hasGeneratedTxStream(),
          "...disables Enable Tx, releases the route, and tells the owner the over was cut");
    check(f.lastKind == Ft8TxController::StopKind::Halt, "...as a Halt");
    f.radioEchoKeyed(false);
    f.at(t0 + 90000);
    f.at(t0 + 120000);
    check(f.xmits().size() == 4, "and nothing is ever keyed again without a new Enable Tx");
}


// With no DAX TX stream yet (a PC without DAX), Enable Tx takes the
// stream for its own request, and that must not retire the request: it was "Transmit request was blocked" on the first
// Enable Tx after every launch, and after every release of the stream.
void armsWithoutAStream()
{
    Fixture f;
    f.streamRemoved();
    f.clock = utcMs(15, 0, 16);
    check(f.ctl->enableTx() && f.ctl->isEnabled() && f.stops.isEmpty(),
          "no DAX TX stream yet: Enable Tx arms, and asking for the stream does not stop it");
    check(f.wireHas(QStringLiteral("stream create type=dax_tx")), "...the stream is asked for");
    f.ctl->halt();
}

// After a session the stream is handed back, so the next Enable Tx selects it again,
// and the radio confirms the selection only on its 5 s status cycle. A status 4 s after the request must still count;
// at the old 3 s the selection expired and the request closed ("original TX request is no longer valid").
void reselectWaitsForTheStatusCycle()
{
    Fixture f;
    const qint64 t0 = utcMs(15, 0, 0);
    f.clock = t0 + 16000;
    check(f.enableAndGrant(), "reselect: first Enable Tx armed");
    f.ctl->disableTx();
    f.settleRelease();
    f.clock = t0 + 20000;
    check(f.ctl->enableTx(), "reselect: Enable Tx again");
    for (auto& w : f.daxWrites) {   // the radio accepts the selection at once...
        if (w.reply) { auto r = std::move(w.reply); w.reply = nullptr; r(0, QString()); }
    }
    QElapsedTimer t;                     // ...and its status comes 4 s later (real time: the guard is a real timer)
    t.start();
    const qint64 base = f.clock;
    while (t.elapsed() < 4000) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 50);
        f.at(base + t.elapsed());
    }
    f.stream(true);
    f.at(base + t.elapsed());
    check(f.ctl->isEnabled() && f.stops == QStringList{QStringLiteral("Tx disabled")},
          "reselect: a status 4 s after the request still confirms it; Tx stays armed");
    f.ctl->halt();
}

// WSJT-X's m_restart: a new message during an over replaces the old one at the same point in the
// slot, on the same key, and is reported as an over; the over still ends when the old one would have.
void restartMidOver()
{
    Fixture f;                           // FT8, Tx even/1st
    const qint64 t0 = utcMs(15, 0, 0);
    QStringList startedWith;
    QObject::connect(f.ctl.get(), &Ft8TxController::overStarted,
                     [&](const QString& m, qint64) { startedWith << m; });
    f.message = QStringLiteral("CQ K1ABC FN42");
    f.clock = t0 + 16000;
    check(f.enableAndGrant(), "restart: armed");
    check(!f.ctl->restartOver(), "restart: armed, nothing on the air: nothing to restart");
    f.at(t0 + 30000);
    f.radioEchoKeyed(true);
    f.pull(12000 + 12000);               // the lead-in and 0.5 s of the message
    const uint64_t first = f.gen()->generation();
    f.clock = t0 + 31000;
    check(!f.ctl->restartOver() && f.gen()->generation() == first && f.started == 1,
          "restart: the same message is not restarted");
    f.message = QStringLiteral("W9XYZ K1ABC -10");
    check(f.ctl->restartOver(), "restart: a new message during the over restarts it");
    check(f.xmits() == QStringList{QStringLiteral("xmit 1")}, "...on the same key: PTT neither dropped nor keyed again");
    check(f.gen()->generation() != first && f.started == 2 && startedWith.value(1) == QLatin1String("W9XYZ K1ABC -10"),
          "...with the new message, reported as an over");
    f.pull(1);
    check(f.gen()->framesDone() == 12000 + 1, "...taking over 0.5 s into the message, where the old one was");
    f.pull(303360 - 12001 - 1);
    f.at(t0 + 30000 + 13140 - 1);
    check(!f.gen()->isComplete() && f.xmits().size() == 1, "...and running to the old message's end");
    f.pull(1);
    f.at(t0 + 30000 + 13140);
    f.at(t0 + 30000 + 13140 + 200);
    check(f.xmits() == QStringList({QStringLiteral("xmit 1"), QStringLiteral("xmit 0")})
              && f.xmitTime(1) == t0 + 30000 + 13140 + 200 && f.finishedOk == 1,
          "...where PTT drops once, at the old time");
    f.radioEchoKeyed(false);

    // In the lead-in: the new message starts at its nominal time.
    f.at(t0 + 60000);
    f.radioEchoKeyed(true);
    f.pull(2400);                        // 100 ms of the 500 ms lead-in
    f.message = QStringLiteral("W9XYZ K1ABC RR73");
    f.clock = t0 + 60100;
    check(f.ctl->restartOver(), "restart: in the lead-in");
    f.pull(9600);
    check(f.gen()->framesDone() == 0, "...the rest of the lead-in is silence");
    f.pull(1);
    check(f.gen()->framesDone() == 1, "...and the new message starts at 500 ms");
    // After the audio has ended (the tail): nothing to restart.
    f.pull(303360);
    f.at(t0 + 60000 + 13140);
    f.message = QStringLiteral("W9XYZ K1ABC 73");
    const int startedBefore = f.started;
    check(!f.ctl->restartOver() && f.started == startedBefore, "restart: not once the audio has ended");
    f.at(t0 + 60000 + 13140 + 200);
    check(f.downs() == 2 && f.ups() == 2, "two overs, two keys, two unkeys");
    f.radioEchoKeyed(false);
    f.ctl->halt();
}

// VOX (a second thing that can key the transmitter) is off for the session, by the radio's declared VOX control
// (RFC #8044 condition 5: a capability, not a family check), and back as it was after Halt.
void speechChainBorrowed()
{
    Fixture f;
    const qint64 t0 = utcMs(15, 0, 0);
    f.clock = t0 + 16000;
    f.model.transmitModel().setVoxEnable(true);
    check(f.model.transmitModel().voxEnable() && f.model.backendCapabilities().voxControl.has_value(),
          "(VOX is on, and the radio declares VOX control)");
    // The FT8 band selector's transverter check (MainWindow_DigitalModes) asks for the radio's band stack the same way.
    check(f.model.backendCapabilities().radioBandStack.has_value(), "a Flex declares its own band stack (radioBandStack)");
    const auto count = [&](const char* needle) {
        return int(std::count_if(f.wire.begin(), f.wire.end(),
                                 [&](const auto& w) { return w.command.contains(QLatin1String(needle)); }));
    };
    const int onBefore = count("vox_enable=1");
    check(f.enableAndGrant(), "speech chain: armed");
    f.at(t0 + 30000);
    check(count("vox_enable=0") == 1 && !f.model.transmitModel().voxEnable(), "speech chain: VOX is turned off at the key");
    f.radioEchoKeyed(true);
    f.ctl->halt();
    f.radioEchoKeyed(false);
    f.at(t0 + 31000);
    check(count("vox_enable=1") == onBefore + 1 && f.model.transmitModel().voxEnable(),
          "speech chain: ...and back on after Halt");
}

void oddSlotsAndFt4()
{
    {   // Tx even/1st off: the odd slots
        Fixture f(Ft8Mode::Ft8, false);
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 100;               // in an even (receive) slot
        check(f.enableAndGrant(), "armed");
        f.at(t0 + 14999);
        check(f.xmits().isEmpty(), "no key in the even slot");
        f.at(t0 + 15000);
        check(f.xmits() == QStringList{QStringLiteral("xmit 1")}, "keys in the odd slot");
    }
    {   // FT4: 7.5 s slots, even/1st: :00, :15
        Fixture f(Ft8Mode::Ft4);
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 8000;
        check(f.enableAndGrant(), "FT4 armed");
        f.at(t0 + 14999);
        check(f.xmits().isEmpty(), "FT4: :07.5-:15 is a receive slot");
        f.at(t0 + 15000);
        check(f.xmits().size() == 1, "FT4: keys at :15");
        f.radioEchoKeyed(true);
        f.pull(300 * 24 + 1);             // audio starts at 300 ms
        check(f.gen()->framesDone() == 1, "FT4: the audio starts 300 ms into the slot");
        f.pull(120960 - 1);
        check(f.gen()->isComplete(), "FT4: 5.04 s of audio");
        f.at(t0 + 15000 + 300 + 5040 + 10);
        f.at(t0 + 15000 + 300 + 5040 + 210);
        check(f.xmits().size() == 2 && f.xmitTime(1) == t0 + 15000 + 300 + 5040 + 210, "FT4: PTT drops 200 ms after the audio");
        f.radioEchoKeyed(false);
        // the over is done at 5.55 s, inside the 75% window (5.625 s): it must NOT key again in that slot
        f.at(t0 + 15000 + 5560);
        f.at(t0 + 15000 + 5600);
        check(f.xmits().size() == 2, "FT4: the slot already keyed is not keyed again inside its 75% window");
        f.at(t0 + 30000);
        check(f.xmits().size() == 3, "FT4: the next Tx slot is :30");
    }
    {   // the computer's clock set back 6 s just after an over: the slot is not sent twice
        Fixture f;
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
        f.pull(12000 + 303360);
        f.at(t0 + 43140);
        f.at(t0 + 43340);
        f.radioEchoKeyed(false);
        f.at(t0 + 37400);
        f.at(t0 + 38000);
        check(f.ups() == 1 && f.ctl->isEnabled(), "a clock set back into a slot already sent does not key it again");
        f.ctl->halt();
    }
}

void lateStarts()
{
    {   // Enable Tx a little into the Tx slot: PTT now, the head is dropped (Modulator m_ic)
        Fixture f;
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 3000;
        f.enableAndGrant();
        f.at(t0 + 3050);
        check(f.xmits().size() == 1 && f.xmitTime(0) == t0 + 3050, "a start 3 s into the slot keys at once");
        f.radioEchoKeyed(true);
        // skip = 3050 + 200 - 500 = 2750 ms = 66000 frames; pre-roll = the Tx delay, 200 ms
        f.pull(4800);
        check(f.gen()->framesDone() == 66000, "the Tx delay (200 ms) is silence: the message has not moved off its skip");
        f.pull(1);
        check(f.gen()->framesDone() == 66000 + 1, "then the message from 2.75 s in: the head dropped as WSJT-X's m_ic");
        // the audio still ends where the slot says
        const qint64 remainingFrames = 303360 - 66000 - 1;
        f.pull(remainingFrames);
        check(f.gen()->isComplete(), "the late over completes at the slot's own end");
    }
    {   // 75%: too late, nothing keyed; the slot is a miss
        Fixture f;
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 11300;
        f.enableAndGrant();
        f.at(t0 + 11300);
        check(f.xmits().isEmpty(), "past 75% of the slot nothing is started");
        f.at(t0 + 11249 + 1000);
        check(f.xmits().isEmpty() && f.ctl->isEnabled(), "...and Enable Tx stays on for the next slot");
        f.at(t0 + 30000);
        check(f.xmits().size() == 1, "which keys normally");
    }
    {   // 74.9%: a start is made
        Fixture f;
        const qint64 t0 = utcMs(15, 0, 0);
        f.clock = t0 + 11000;
        f.enableAndGrant();
        f.at(t0 + 11249);
        check(f.xmits().size() == 1, "at 74.99% of the slot a start is made");
    }
}

void gatesAtTheSlot()
{
    const qint64 t0 = utcMs(15, 0, 0);
    {   // the stream never becomes ready: two missed slots stop transmit
        Fixture f;
        f.clock = t0 + 16000;
        check(f.ctl->enableTx(), "armed without the stream granted yet");
        f.at(t0 + 30000);
        f.at(t0 + 41000);
        f.at(t0 + 45000);                        // the window (75%) has closed: that slot is missed
        check(f.xmits().isEmpty() && f.ctl->isEnabled(), "no key without a TX audio stream (the first missed slot)");
        f.at(t0 + 60000);
        f.at(t0 + 75000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.stops.size() == 1
                  && f.lastStop().contains(QLatin1String("not ready")),
              "two missed slots stop transmit, saying the stream was not ready");
    }
    {   // the stream arrives inside the slot's window: a late start
        Fixture f;
        f.clock = t0 + 16000;
        f.ctl->enableTx();
        f.at(t0 + 30000);
        check(f.xmits().isEmpty(), "waiting for the stream");
        f.at(t0 + 31000);
        f.grantStream();
        f.at(t0 + 32000);
        check(f.xmits().size() == 1 && f.xmitTime(0) == t0 + 32000, "the stream arriving mid-window gives a late start");
    }
    {   // another producer holds the transmitter at the slot: wait; after two slots stop
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.radioEchoKeyed(true);                  // somebody else is on the air
        f.at(t0 + 30000);
        f.at(t0 + 41000);
        f.at(t0 + 45000);
        check(f.xmits().isEmpty() && f.ctl->isEnabled(), "a busy transmitter is waited out, never keyed over");
        f.at(t0 + 60000);
        f.at(t0 + 75000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("in use")),
              "two busy slots stop transmit");
    }
    {   // the busy transmitter clears inside the window: keys late
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.radioEchoKeyed(true);
        f.at(t0 + 30000);
        f.radioEchoKeyed(false);
        f.at(t0 + 30500);
        check(f.xmits().size() == 1, "the transmitter freeing up inside the window gives a late start");
    }
    {   // a time-out shortened between the arm and the slot: refused at the key, no key sent
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        TransmitDelta d;
        d.interlockTimeout = 9000;
        f.model.applyBackendTransmitDeltaForTest(d);
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("Radio TX timeout")),
              "a radio time-out shortened after arming is caught at the slot, with no key");
    }
    {   // the dial moved
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("RF_frequency"), QStringLiteral("14.075000")}});
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("moved")),
              "a dial that moved under an armed session is never papered over: no key");
    }
    {   // the TX slice went away / is locked
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("lock"), QStringLiteral("1")}});
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled(), "a locked slice at the slot stops transmit");
    }
    {   // the message is gone at the slot
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.message.clear();
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("message")),
              "no message at the slot: nothing sent, transmit disabled (mainwindow.cpp:7803)");
    }
    {   // the encoder fails at the slot
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.message = kTooLong;
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled(), "a message that will not encode is never sent, and transmit stops");
    }
    {   // the message changes at the last moment: the new one is sent
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 29950);
        f.message = QStringLiteral("K1ABC W1AW R-10");
        f.at(t0 + 30000);
        check(f.ctl->currentMessage() == QLatin1String("K1ABC W1AW R-10"), "what is sent is the message as it stands at the key");
    }
}

// A retune the FT8 window itself made keeps Enable Tx (WSJT-X band_changed,
// mainwindow.cpp:12090-12100), a blind QSY disables it, and a dial move nobody announced still stops it.
void windowRetunes()
{
    const qint64 t0 = utcMs(15, 0, 0);
    const auto slice7 = [](Fixture& f) {
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("RF_frequency"), QStringLiteral("14.075000")}});
        (void)f;
    };
    {   // a small QSY inside the new waterfall: the session is re-anchored and keys on the new dial
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        const double oldMhz = kDialMhz;
        slice7(f);
        check(f.ctl->windowRetuned(oldMhz, 14.075, 100, 3000), "a QSY that keeps the Tx signal in view keeps Enable Tx");
        check(f.ctl->isEnabled(), "...still enabled");
        f.at(t0 + 30000);
        check(f.ups() == 1 && f.ctl->isEnabled() && f.stops.isEmpty() && f.xmitTime(0) == t0 + 30000,
              "...and keys at the next slot on the new dial");
        f.at(t0 + 30000 + 13000);
        f.ctl->halt();
    }
    {   // the same move, announced to the engine in the other order (the anchor first)
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        check(f.ctl->windowRetuned(kDialMhz, 14.075, 100, 3000), "re-anchored before the radio echoes the dial");
        slice7(f);
        f.at(t0 + 30000);
        check(f.ups() == 1 && f.stops.isEmpty(), "keys all the same");
        f.ctl->halt();
    }
    {   // a dial move the window did not make: never announced, still stops at the key
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        slice7(f);
        f.at(t0 + 30000);
        check(f.xmits().isEmpty() && !f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("moved")),
              "an outside dial move still stops the session with no key");
    }
    {   // a blind QSY: the old Tx signal (dial + 1500 Hz) is outside the new waterfall
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("RF_frequency"), QStringLiteral("7.074000")}});
        check(!f.ctl->windowRetuned(kDialMhz, 7.074, 100, 3000), "a blind QSY does not keep the session");
        check(!f.ctl->isEnabled() && f.lastKind == Ft8TxController::StopKind::Halt && f.enabledOff == 1,
              "...it halts and disables Tx");
        f.at(t0 + 30000);
        check(f.xmits().isEmpty(), "...and nothing is keyed");
        check(f.ctl->windowRetuned(7.074, 7.074, 100, 3000), "with nothing armed a retune is simply fine");
    }
    {   // the Tx offset decides: 1500 Hz is outside the window of a retune 2 kHz up, 300 Hz is not
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        check(!f.ctl->windowRetuned(14.074, 14.076, 100, 3000), "a QSY 2 kHz up leaves a 1500 Hz Tx offset below the waterfall");
        Fixture g;
        g.clock = t0 + 16000;
        Ft8TxController::Settings st = g.ctl->settings();
        st.txFreqHz = 2500;
        g.ctl->setSettings(st);
        g.enableAndGrant();
        applyFlexSliceStatus(g.model, 0, {{QStringLiteral("RF_frequency"), QStringLiteral("14.076000")}});
        check(g.ctl->windowRetuned(14.074, 14.076, 100, 3000), "...but a 2500 Hz Tx offset is still in view");
        g.at(t0 + 30000);
        check(g.ups() == 1, "...and keys");
        g.ctl->halt();
    }
    {   // never during an over: refused, and the anchor stays where it was
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        check(f.ctl->isTransmitting(), "fixture: an over is on the air");
        check(!f.ctl->setChannel(14.075) && !f.ctl->windowRetuned(14.074, 14.075, 100, 3000),
              "a retune under a live over is refused");
        check(f.ctl->isTransmitting() && f.ups() == 1, "...and the over is not touched");
        f.ctl->halt();
    }
    {   // Tune is the same
        Fixture f;
        f.clock = t0 + 16000;
        f.ctl->tune(true);
        check(!f.ctl->setChannel(14.075), "a retune under Tune is refused");
        f.ctl->halt();
    }
}

void faultsAndWatchdogs()
{
    const qint64 t0 = utcMs(15, 0, 0);
    auto inOver = [&](Fixture& f) {
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
    };
    {   // unexpected unkey by the radio
        Fixture f;
        inOver(f);
        check(f.xmits().size() == 1, "fixture: keyed");
        f.radioEchoKeyed(false);
        check(!f.ctl->isEnabled() && !f.ctl->isTransmitting() && f.lastStop().contains(QLatin1String("unkeyed")),
              "the radio unkeying mid-over stops transmit");
        check(!f.gen()->isActive() && !f.model.hasGeneratedTxStream(), "...the audio and the route with it");
        f.at(t0 + 60000);
        check(f.xmits().size() == 2 && f.lastXmit() == QLatin1String("xmit 0") || f.xmits().size() == 1,
              "...and nothing keys again");
        check(f.ups() == 1, "only the one key-up ever");
    }
    {   // the stream is deselected mid-over: the monitor's own check (the program request is still valid)
        Fixture f;
        inOver(f);
        f.stream(false);
        check(!f.model.hasGeneratedTxStream(), "fixture: the route is gone");
        f.at(t0 + 30100);
        // The RadioModel retires the over's key itself when it loses the stream, so the unkey edge
        // may be what the controller reports; the controller's own ownership check is the backstop.
        check(!f.ctl->isEnabled() && !f.gen()->isActive()
                  && (f.lastStop().contains(QLatin1String("ownership")) || f.lastStop().contains(QLatin1String("unkeyed"))),
              "losing the TX audio stream mid-over stops transmit");
        check(f.lastXmit() == QLatin1String("xmit 0"), "...with PTT dropped");
    }
    {   // the stream is removed outright: the RadioModel retires the operator's request, and the tick sees that
        Fixture f;
        inOver(f);
        f.streamRemoved();
        f.at(t0 + 30100);
        check(!f.ctl->isEnabled() && !f.gen()->isActive() && f.lastXmit() == QLatin1String("xmit 0"),
              "a removed stream stops transmit and drops PTT");
    }
    {   // audio timeout: the audio never completes
        Fixture f;
        inOver(f);
        f.at(t0 + 30000 + 13340 + 1900);
        check(f.ctl->isEnabled() && f.ctl->isTransmitting(), "inside the margin the over is still allowed");
        f.at(t0 + 30000 + 13340 + 2001);
        check(!f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("audio timeout")),
              "an over whose audio never completes is stopped by the audio time-out");
        check(f.lastXmit() == QLatin1String("xmit 0"), "...with PTT dropped");
    }
    {   // the generator stopped under us
        Fixture f;
        inOver(f);
        f.gen()->stop();
        f.at(t0 + 30100);
        check(!f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("audio source")), "a dead audio source stops transmit");
    }
    {   // the Tx watchdog: 6 minutes, counted per UTC minute, with no operator action. Tx odd, ticks
        // five seconds into each minute (a receive slot), so nothing keys.
        Fixture f(Ft8Mode::Ft8, false);
        f.clock = utcMs(15, 0, 31);
        f.enableAndGrant();
        for (int m = 1; m <= 5; ++m) {
            f.at(utcMs(15, m, 5));
            check(f.ctl->isEnabled(), "inside the watchdog");
        }
        f.at(utcMs(15, 6, 5));
        check(!f.ctl->isEnabled() && f.lastKind == Ft8TxController::StopKind::Watchdog
                  && f.lastStop().contains(QLatin1String("watchdog")),
              "six minutes without an operator action trip the Tx watchdog");
        check(f.ups() == 0, "...and nothing was ever keyed");
    }
    {   // an operator action resets it
        Fixture f(Ft8Mode::Ft8, false);
        f.clock = utcMs(15, 0, 31);
        f.enableAndGrant();
        for (int m = 1; m <= 10; ++m) {
            f.at(utcMs(15, m, 5));
            f.ctl->noteOperatorAction();
        }
        check(f.ctl->isEnabled(), "a key or mouse press every minute keeps the watchdog quiet");
    }
    {   // a new message at the key is progress (mainwindow.cpp:8187-8191); the same one repeated is not
        auto run = [&](bool newMessageEachOver) {
            Fixture f;                                   // Tx even/1st: :00 and :30 are ours
            f.clock = utcMs(15, 0, 16);
            f.enableAndGrant();
            int tripMinute = -1;
            for (int m = 1; m <= 12 && tripMinute < 0; ++m) {
                if (newMessageEachOver) f.message = QStringLiteral("CQ K1ABC FN%1").arg(10 + m);
                const qint64 slot = utcMs(15, m, 0);
                f.at(slot);
                if (!f.ctl->isEnabled()) { tripMinute = m; break; }
                f.radioEchoKeyed(true);
                f.pull(12000 + 303360);
                f.at(slot + 13140);
                f.at(slot + 13340);
                f.radioEchoKeyed(false);
            }
            return tripMinute;
        };
        check(run(false) == 7, "the same message every over: the first one is new, then six minutes trip it");
        check(run(true) == -1, "a different message at every key keeps the watchdog quiet for twelve minutes");
    }
    {   // the watchdog can be off
        Fixture f;
        Ft8TxController::Settings s = f.ctl->settings();
        s.watchdogMinutes = 0;
        f.ctl->setSettings(s);
        f.clock = utcMs(15, 0, 16);
        f.enableAndGrant();
        for (int m = 1; m <= 30; ++m) {
            f.at(utcMs(15, m, 0) + 20000);        // an Rx slot of the minute: nothing keys
        }
        check(f.ctl->isEnabled(), "watchdog 0 means off (WSJT-X: 'Disabled')");
    }
    {   // the watchdog cuts an over short
        Fixture f;
        Ft8TxController::Settings s = f.ctl->settings();
        s.watchdogMinutes = 1;
        f.ctl->setSettings(s);
        f.clock = utcMs(15, 0, 16);
        f.enableAndGrant();
        f.at(utcMs(15, 0, 30));
        f.radioEchoKeyed(true);
        check(f.ctl->isTransmitting(), "fixture: in an over");
        f.at(utcMs(15, 1, 0) + 5);
        check(!f.ctl->isEnabled() && f.lastXmit() == QLatin1String("xmit 0")
                  && f.lastKind == Ft8TxController::StopKind::Watchdog && f.finishedCut == 1,
              "the watchdog trips mid-over: PTT dropped, the over reported cut");
    }
}

void tuneAndClosing()
{
    const qint64 t0 = utcMs(15, 0, 0);
    {   // Tune: a steady carrier at the Tx offset, ended by its own watchdog
        Fixture f;
        f.clock = t0 + 1000;
        check(f.ctl->tune(true), "Tune arms");
        f.grantStream();
        f.at(t0 + 1050);
        check(f.xmits() == QStringList{QStringLiteral("xmit 1")} && f.ctl->isTuning(), "Tune keys at once, in any slot");
        f.radioEchoKeyed(true);
        f.pull(4800);
        std::vector<float> buf(2400);
        f.gen()->process(buf.data(), 2400, 1);
        check(std::any_of(buf.begin(), buf.end(), [](float v) { return v != 0.0f; }), "the carrier follows the Tx delay");
        check(f.gen()->isActive() && !f.gen()->isComplete(), "Tune never completes by itself");
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("Tune")), "Enable Tx is refused while tuning");
        f.at(t0 + 1050 + 89000);
        check(f.ctl->isTuning(), "still tuning at 89 s");
        f.at(t0 + 1050 + 90000);
        check(!f.ctl->isTuning() && f.lastXmit() == QLatin1String("xmit 0") && f.lastKind == Ft8TxController::StopKind::TuneWatchdog,
              "the Tune watchdog (90 s) stops it");
    }
    {   // Tune off by the operator
        Fixture f;
        f.clock = t0 + 1000;
        f.ctl->tune(true);
        f.grantStream();
        f.at(t0 + 1050);
        f.radioEchoKeyed(true);
        f.ctl->tune(false);
        check(!f.ctl->isTuning() && f.lastXmit() == QLatin1String("xmit 0") && !f.model.hasGeneratedTxStream(),
              "Tune off drops PTT and releases the route");
    }
    {   // Tune with the watchdog switched off in the settings is not stopped by it
        Fixture f;
        Ft8TxController::Settings s = f.ctl->settings();
        s.tuneWatchdog = false;
        f.ctl->setSettings(s);
        f.clock = t0 + 1000;
        f.ctl->tune(true);
        f.grantStream();
        f.at(t0 + 1050);
        f.radioEchoKeyed(true);
        f.at(t0 + 1050 + 3'600'000);
        check(f.ctl->isTuning(), "with the Tune watchdog off, only Halt or the time-outs stop a carrier");
        f.ctl->halt();
        check(!f.ctl->isTuning() && f.lastXmit() == QLatin1String("xmit 0"), "Halt does");
    }
    {   // Tune stops Enable Tx first (mainwindow.cpp:12219)
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        const bool tuned = f.ctl->tune(true);
        check(!f.ctl->isEnabled() && f.enabledOff == 1, "Tune turns Enable Tx off");
        check(!tuned || f.ctl->isTuning(), "...and either arms or says to press again");
        f.ctl->halt();
        f.settleRelease();
        check(f.ctl->tune(true) && f.ctl->isTuning(), "once the radio has settled the release, Tune arms");
        f.ctl->halt();
    }
    {   // Closing the window halts and disables, mid-over
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
        f.ctl->shutdown();
        check(!f.ctl->isEnabled() && f.lastXmit() == QLatin1String("xmit 0") && f.lastKind == Ft8TxController::StopKind::Shutdown
                  && !f.gen()->isActive() && !f.model.hasGeneratedTxStream(),
              "shutdown (the window closing) drops PTT, stops the audio and releases the route");
        f.ctl->shutdown();
        check(f.stops.size() == 1, "...once");
    }
    {   // Destroying the controller does the same
        auto f = std::make_unique<Fixture>();
        f->clock = t0 + 16000;
        f->enableAndGrant();
        f->at(t0 + 30000);
        f->radioEchoKeyed(true);
        f->ctl.reset();
        check(f->lastXmit() == QLatin1String("xmit 0") && !f->gen()->isActive(), "destroying the controller drops PTT too");
    }
    {   // a mode change halts a running session
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        Ft8TxController::Settings s = f.ctl->settings();
        s.mode = Ft8Mode::Ft4;
        f.ctl->setSettings(s);
        check(!f.ctl->isEnabled(), "FT8 to FT4 under an armed session halts it");
        f.settleRelease();
        check(f.enableAndGrant(), "fixture: armed again in FT4");
        s.myCall = QStringLiteral("W1AW");
        f.ctl->setSettings(s);
        check(!f.ctl->isEnabled(), "a changed callsign halts it too");
        // a change that does not touch the over leaves it alone
        f.settleRelease();
        check(f.enableAndGrant(), "fixture: armed again as W1AW");
        s.txFreqHz = 1800;
        f.ctl->setSettings(s);
        check(f.ctl->isEnabled(), "a new Tx offset takes effect at the next over without halting");
    }
    {   // disable after the 73: the over in progress is sent to the end, then everything is released
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
        f.ctl->disableTx();
        check(!f.ctl->isEnabled() && f.ctl->isTransmitting() && f.xmits().size() == 1, "Enable Tx off does not cut the over in progress");
        f.pull(12000 + 303360);
        f.at(t0 + 30000 + 13140 + 10);
        f.at(t0 + 30000 + 13140 + 260);
        check(f.xmits().size() == 2 && f.lastXmit() == QLatin1String("xmit 0") && f.finishedOk == 1,
              "...the over completes and PTT drops");
        check(!f.model.hasGeneratedTxStream() && !f.gen()->isActive(), "...and then the route is released");
        f.radioEchoKeyed(false);
        f.at(t0 + 60000);
        check(f.xmits().size() == 2, "...and it does not key again");
    }
}

void wsprBeaconIsNotDisturbed()
{
    // The two transmitters share one route claim, one at a time: with FT8 armed the beacon's prepare
    // is refused, and with the beacon armed FT8's is (through the thin WSPR wrappers, unchanged).
    Fixture f;
    f.clock = utcMs(15, 0, 16);
    f.enableAndGrant();
    const TxCoordinator::Producer producer = f.model.registerTxProducer(&f.audio);
    const TxCoordinator::Request early = producer.request();
    f.model.noteDaxTxInput(early);
    check(!f.model.prepareWsprTransmit(early), "a WSPR beacon cannot take the route while FT8 holds it");
    check(f.model.hasWsprTxStream(), "(and FT8's claim is untouched)");
    f.ctl->halt();
    f.settleRelease();
    const TxCoordinator::Request wspr = producer.request();
    f.model.noteDaxTxInput(wspr);
    check(f.model.prepareWsprTransmit(wspr), "after Halt, once the radio has settled, the beacon takes the route");
    check(!f.ctl->enableTx() && !f.ctl->isEnabled(), "and FT8 is then refused it");
    f.model.releaseWsprTransmit(wspr);
    f.settleRelease();
    check(f.ctl->enableTx(), "and gets it back when the beacon lets go");
    f.ctl->halt();
}

// #8138 review: a source refused by the pump after it has keyed must unkey, not stand with nothing sending. The route
// keeps two sources apart before that, so here the beacon has the pump without having asked for the route.
void busyPumpDropsTheKey()
{
    for (const bool tune : {false, true}) {
        Fixture f;
        f.clock = utcMs(15, 0, 16);
        TxTestAuthority beacon;
        f.audio.wsprBeacon()->start(WsprBeacon::Symbols{}, 1500.0, -20.0f, 0);
        check(f.audio.startWsprPump(beacon.context), "(the beacon is being pumped)");
        if (tune) {
            f.ctl->tune(true);
            f.grantStream();
            f.at(f.clock + 50);
        } else {
            f.enableAndGrant();
            f.at(utcMs(15, 0, 30));
        }
        check(f.lastXmit() == QLatin1String("xmit 1"), "(keyed)");
        for (int i = 0; i < 5; ++i) { QCoreApplication::processEvents(); }
        check(f.lastXmit() == QLatin1String("xmit 0") && !f.ctl->isEnabled() && !f.ctl->isTuning()
                  && f.lastStop().contains(QLatin1String("in use")) && f.lastKind == Ft8TxController::StopKind::Fault,
              tune ? "a Tune whose audio is refused unkeys at once" : "an over whose audio is refused unkeys at once, and says why");
        f.audio.wsprBeacon()->stop();
        f.audio.stopGeneratedPump();
    }
}

// The level the generator is given is the Pwr slider below full scale, as in WSJT-X, on whichever
// modulation path is in use (never above full scale).
void levelFollowsPwr()
{
    Fixture f;
    auto setPwr = [&](int a) {
        Ft8TxController::Settings s = f.ctl->settings();
        s.outAttenuation = a;
        f.ctl->setSettings(s);
    };
    // 0 dB is full scale on either modulation path, as in WSJT-X.
    f.model.transmitModel().setHostModulation(false);
    check(f.ctl->levelDb() == 0.0f, "Pwr 0 on a radio-modulated path is full scale (0 dBFS)");
    setPwr(100);
    check(f.ctl->levelDb() == -10.0f, "Pwr 100 (-10.0 dB) lowers it by 10 dB");
    f.model.transmitModel().setHostModulation(true);
    check(f.ctl->levelDb() == -10.0f, "the host-modulated path gets the same level");
    setPwr(0);
    check(f.ctl->levelDb() == 0.0f, "Pwr 0 on a host-modulated path is full scale too");
    setPwr(-50);
    check(f.ctl->levelDb() == 0.0f, "a value below 0 never goes above full scale");
    setPwr(450);
    check(f.ctl->levelDb() == -45.0f, "Pwr 450 is -45 dBFS");
}

// The rule for a TCI or DAX over and an FT8 session that want the transmitter at the same time (RFC #8044): whoever
// keys first has it until it unkeys.
void sharesTheTransmitter()
{
    const qint64 t0 = utcMs(15, 0, 0);
    const QByteArray block(int(128 * 2 * sizeof(float)), '\0');
    {   // the other over first: FT8 waits, then starts late in the same slot
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        const TxCoordinator::Producer tci = f.model.registerTxProducer(&f.audio);
        const TxCoordinator::Request over = tci.request();
        f.clock = t0 + 28000;
        check(f.model.requestProducerPttOn(over, TransmitModel::PttSource::Dax) && f.ups() == 1,
              "between FT8 overs a TCI client can key, on the stream FT8 holds");
        f.radioEchoKeyed(true);
        f.at(t0 + 30000);
        f.at(t0 + 33000);
        check(f.ups() == 1 && f.ctl->isEnabled() && f.started == 0, "FT8 does not key over it");
        f.model.requestProducerPttOff(over, TransmitModel::PttSource::Dax);
        f.radioEchoKeyed(false);
        f.at(t0 + 34000);
        check(f.ups() == 2 && f.started == 1, "when it ends, FT8 starts late in the same slot");
        f.ctl->halt();
    }
    {   // the FT8 over first: the other joins it, unheard until FT8's message has ended, and then has the transmitter
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
        const TxCoordinator::Producer tci = f.model.registerTxProducer(&f.audio);
        const TxCoordinator::Request over = tci.request();
        check(f.model.requestProducerPttOn(over, TransmitModel::PttSource::Dax), "a TCI client may join an FT8 over");
        f.audio.feedDaxTxAudio(block, f.model.captureDaxTxMedia(over));
        check(f.audio.daxTxFeedDiagnostics().value("last_drop").toString() == QLatin1String("ft8_active"),
              "and its audio is dropped, counted as ft8_active");
        f.pull(12000 + 303360);
        f.at(t0 + 43140);
        f.at(t0 + 43340);
        check(f.finishedOk == 1 && f.downs() == 0, "FT8's message ends on time, and the key stays up for the other");
        const int dropped = f.audio.daxTxFeedDiagnostics().value("dropped").toObject().value("ft8_active").toInt();
        f.audio.feedDaxTxAudio(block, f.model.captureDaxTxMedia(over));
        check(f.audio.daxTxFeedDiagnostics().value("dropped").toObject().value("ft8_active").toInt() == dropped,
              "whose audio is no longer dropped");
        f.at(t0 + 60000);
        check(f.started == 1 && f.ctl->isEnabled(), "FT8's next slot waits for it");
        f.model.requestProducerPttOff(over, TransmitModel::PttSource::Dax);
        f.radioEchoKeyed(false);
        check(f.downs() == 1, "the key drops when the other unkeys");
        f.at(t0 + 62000);
        check(f.started == 2, "and FT8 goes on");
        f.ctl->halt();
    }
    {   // the one that joined gives up first: the FT8 over goes on
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.at(t0 + 30000);
        f.radioEchoKeyed(true);
        const TxCoordinator::Producer tci = f.model.registerTxProducer(&f.audio);
        const TxCoordinator::Request over = tci.request();
        f.model.requestProducerPttOn(over, TransmitModel::PttSource::Dax);
        f.model.requestProducerPttOff(over, TransmitModel::PttSource::Dax);
        f.at(t0 + 30100);
        check(f.ctl->isTransmitting() && f.downs() == 0, "a source that leaves an FT8 over does not end it");
        f.ctl->halt();
        check(f.downs() == 1, "Halt does");
    }
    {   // Enable Tx off during the other's over: the stream is not taken from under it
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        const TxCoordinator::Producer tci = f.model.registerTxProducer(&f.audio);
        const TxCoordinator::Request over = tci.request();
        f.model.requestProducerPttOn(over, TransmitModel::PttSource::Dax);
        f.radioEchoKeyed(true);
        const size_t writes = f.daxWrites.size();
        const size_t wire = f.wire.size();
        f.ctl->disableTx();
        check(!f.ctl->isEnabled() && f.daxWrites.size() == writes, "FT8 lets go, but the stream stays selected during the over");
        check(std::none_of(f.wire.begin() + qsizetype(wire), f.wire.end(), [](const Wire& w) {
                  return w.command.contains(QLatin1String("filter_low")) || w.command == QLatin1String("xmit 0"); }),
              "and neither its TX filter nor its key is touched");
        f.model.requestProducerPttOff(over, TransmitModel::PttSource::Dax);
        f.radioEchoKeyed(false);
        check(f.daxWrites.size() > writes, "it is handed back once the radio is in receive");
    }
}

// The TX filter is narrowed for each FT8 over and handed back after it, so what goes out in between is the operator's.
void filterIsBorrowedPerOver()
{
    const qint64 t0 = utcMs(15, 0, 0);
    Fixture f;
    TransmitModel& tx = f.model.transmitModel();
    TransmitDelta d;
    d.txFilterLow = 100;
    d.txFilterHigh = 2900;
    f.model.applyBackendTransmitDeltaForTest(d);
    f.clock = t0 + 16000;
    f.enableAndGrant();
    check(tx.txFilterLow() == 100 && tx.txFilterHigh() == 2900, "filter: armed, still the operator's");
    f.at(t0 + 30000);
    check(tx.txFilterLow() == 1200 && tx.txFilterHigh() == 1843, "filter: around the signal during the over");
    const auto key = std::find_if(f.wire.begin(), f.wire.end(), [](const Wire& w) { return w.command == QLatin1String("xmit 1"); });
    check(std::any_of(f.wire.begin(), key, [](const Wire& w) { return w.command.contains(QLatin1String("filter_low=1200")); }),
          "filter: narrowed before the key");
    f.radioEchoKeyed(true);
    f.pull(12000 + 303360);
    f.at(t0 + 43140);
    f.at(t0 + 43340);
    f.radioEchoKeyed(false);
    check(f.ctl->isEnabled() && tx.txFilterLow() == 100 && tx.txFilterHigh() == 2900, "filter: back after the over, still armed");
    tx.setTxFilter(200, 2700);           // the operator changes it between overs
    f.at(t0 + 60000);
    check(tx.txFilterLow() == 1200, "filter: borrowed again for the next over");
    f.radioEchoKeyed(true);
    f.ctl->halt();
    check(tx.txFilterLow() == 200 && tx.txFilterHigh() == 2700, "filter: Halt gives back what it was before this over");
}

// A Fox: several messages in one over, where it may be, and a watchdog only the operator resets.
void foxOvers()
{
    Fixture f;
    Ft8TxController::Settings s = f.ctl->settings();
    s.fox = true;
    s.txFreqHz = 500;
    s.watchdogMinutes = 2;
    f.ctl->setSettings(s);
    f.message = QStringLiteral("K1AA RR73; K3AA <KH1/KH7Z> -10|K2AA KH7Z +05");
    check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("3 kHz")), "Fox: refused on an FT8 frequency");
    const auto dial = [&f](double mhz) {
        applyFlexSliceStatus(f.model, 0, {{QStringLiteral("in_use"), QStringLiteral("1")}, {QStringLiteral("client_handle"), QStringLiteral("0x12345678")},
            {QStringLiteral("tx"), QStringLiteral("1")}, {QStringLiteral("mode"), QStringLiteral("DIGU")}, {QStringLiteral("RF_frequency"), QString::number(mhz, 'f', 6)}});
    };
    dial(14.090);
    f.model.transmitModel().setTxFilter(100, 2900);
    check(f.ctl->enableTx(), "Fox: allowed away from it");
    f.grantStream();
    QString sent;
    QObject::connect(f.ctl.get(), &Ft8TxController::overStarted, f.ctl.get(), [&sent](const QString& m, qint64) { sent = m; });
    f.at(utcMs(15, 0, 30));
    check(f.ups() == 1 && sent == f.message, "Fox: one over carries both messages");
    check(f.model.transmitModel().txFilterLow() == 200 && f.model.transmitModel().txFilterHigh() == 1083, "Fox: the filter has room for five signals");
    // The first signal is at 500 Hz, the second 60 Hz above it. How strong is each one's own band?
    f.pull(48000);
    std::vector<float> audio(48000);
    f.gen()->process(audio.data(), int(audio.size()), 1);
    const auto band = [&audio](double from) {
        double sum = 0;
        for (double hz = from; hz <= from + 44; hz += 2) {
            std::complex<double> c;
            for (size_t i = 0; i < audio.size(); ++i) c += double(audio[i]) * std::polar(1.0, -2 * std::numbers::pi * hz * double(i) / Ft8TxGenerator::kSampleRate);
            sum += std::norm(c);
        }
        return sum;
    };
    const double first = band(500), second = band(560), above = band(700);
    check(second > first / 4 && first > second / 4 && above < first / 50, "Fox: both signals are on the air, 60 Hz apart, and no more");
    f.message = QStringLiteral("K9AA KH7Z +05");
    check(!f.ctl->restartOver(), "Fox: an over is not restarted with another message");
    for (int m = 1; m <= 2 && f.ctl->isEnabled(); ++m) {   // each over to its end
        const qint64 slot = m == 1 ? utcMs(15, 0, 30) : utcMs(15, 1, 30);
        if (m > 1) f.at(slot);
        f.radioEchoKeyed(true);
        f.pull(m == 1 ? 12000 + 303360 - 96000 : 12000 + 303360);   // of the first, two seconds are taken above
        f.at(slot + 13140);
        f.at(slot + 13340);
        f.radioEchoKeyed(false);
        f.message = QStringLiteral("K%1AA KH7Z +05").arg(m + 6);
    }
    check(f.ctl->isEnabled() && f.ups() == 2 && sent == QLatin1String("K7AA KH7Z +05"), "Fox: the next over has the next message");
    f.at(utcMs(15, 2, 0));
    check(!f.ctl->isEnabled() && f.lastKind == Ft8TxController::StopKind::Watchdog, "Fox: new messages don't hold off the Tx watchdog");

    Fixture g;
    s = g.ctl->settings();
    g.ctl->enableTx();
    s.fox = true;
    g.ctl->setSettings(s);
    check(!g.ctl->isEnabled(), "Fox: choosing it halts what was armed");
}

void timeoutsAndDisconnects()
{
    const qint64 t0 = utcMs(15, 0, 0);
    {   // the armed request is closed while another source is on the air: wait for receive, then stop
        Fixture f;
        f.clock = t0 + 16000;
        f.enableAndGrant();
        f.radioEchoKeyed(true);
        f.streamRemoved();
        f.at(t0 + 17000);
        check(f.ctl->isEnabled() && f.ctl->statusText().contains(QLatin1String("waiting for receive")),
              "a request closed during another source's over is not cleaned up under it");
        f.radioEchoKeyed(false);
        f.at(t0 + 18000);
        check(!f.ctl->isEnabled() && f.ups() == 0 && f.lastKind == Ft8TxController::StopKind::Fault, "...but once the radio is in receive");
    }
    {   // another source runs into the transmit time-out and keeps its PTT down: FT8 stops, and stays refused until
        // that PTT is released
        Fixture f;
        qint64 guard = 5'000'000;
        TxTimeoutTestAccess::setClock(f.model, &guard);
        f.clock = t0 + 16000;
        f.enableAndGrant();
        TxCoordinator::Producer stuck = f.model.registerTxProducer(&f.audio);
        const TxCoordinator::Request over = stuck.request();
        f.model.requestProducerPttOn(over, TransmitModel::PttSource::TciHardware);
        f.radioEchoKeyed(true);
        TxTimeoutTestAccess::hold(f.model, over);
        for (int i = 0; i < 181 * 4; ++i) {
            guard += 250;
            TxTimeoutTestAccess::tick(f.model);
        }
        check(f.model.txTimeoutLatched(), "(the time-out has expired, and the PTT is still held)");
        f.at(t0 + 17000);
        f.radioEchoKeyed(false);
        f.at(t0 + 18000);
        check(!f.ctl->isEnabled() && f.lastStop().contains(QLatin1String("time-out")), "a transmit time-out ends an FT8 session, and says so");
        f.settleRelease();
        check(!f.ctl->enableTx() && f.ctl->statusText().contains(QLatin1String("release every PTT")),
              "Enable Tx is refused while that PTT is held");
        stuck.invalidate();
        check(f.ctl->enableTx(), "and allowed once it is gone");
        f.ctl->halt();
    }
    {   // the radio goes away, armed and mid-over
        for (const bool over : {false, true}) {
            Fixture f;
            f.clock = t0 + 16000;
            f.enableAndGrant();
            if (over) { f.at(t0 + 30000); f.radioEchoKeyed(true); }
            f.model.disconnectFromRadio();
            f.radioEchoKeyed(false);
            f.at(t0 + 31000);
            check(!f.ctl->isEnabled() && !f.ctl->isTransmitting() && !f.gen()->isActive() && f.stops.size() == 1,
                  over ? "a disconnect during an over stops transmit" : "a disconnect while armed stops transmit");
            const int keys = f.ups();
            f.at(t0 + 60000);
            f.at(t0 + 90000);
            check(f.ups() == keys, "...and nothing keys afterwards");
        }
    }
}

} // namespace

int main(int argc, char** argv)
{
    setvbuf(stdout, nullptr, _IONBF, 0);   // a crash must not eat the lines before it
    TestSettingsProfile settings(QStringLiteral("ft8-tx-controller-test"));
    QCoreApplication app(argc, argv);
    check(settings.isValid(), "settings are isolated");
    refusalsKeyNothing();
    happyPathOvers();
    armsWithoutAStream();
    reselectWaitsForTheStatusCycle();
    restartMidOver();
    speechChainBorrowed();
    oddSlotsAndFt4();
    lateStarts();
    gatesAtTheSlot();
    windowRetunes();
    faultsAndWatchdogs();
    tuneAndClosing();
    wsprBeaconIsNotDisturbed();
    busyPumpDropsTheKey();
    levelFollowsPwr();
    sharesTheTransmitter();
    filterIsBorrowedPerOver();
    foxOvers();
    timeoutsAndDisconnects();
    std::printf("%s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}

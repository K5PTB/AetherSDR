#pragma once
// Shared by the FT8/FT4 window's tests: a stand-in decoder that says what the test tells it to, a program on the
// window's UDP server, and the decode lists by name.
#include "models/Ft8Decoder.h"
#include "models/Ft8ReceiveModel.h"
#include "models/Ft8UdpMessages.h"

#include <QCoreApplication>
#include <QDataStream>
#include <QElapsedTimer>
#include <QTableWidget>
#include <QThread>
#include <QUdpSocket>

#include <algorithm>
#include <cstdio>
#include <vector>

namespace AetherSDR {
class Ft8ReceiveModelTestAccess {
public:
    static void feed(Ft8ReceiveModel& model, const std::vector<float>& samples, qint64 captureMs)
    {
        model.ingest(samples.data(), int(samples.size()), captureMs, captureMs, false);
    }
};
} // namespace AetherSDR

using namespace AetherSDR;

namespace {

int failures = 0;

void check(bool ok, const char* what)
{
    std::printf("[%s] %s\n", ok ? "OK" : "FAIL", what);
    if (!ok) { ++failures; }
}

void settle(int ms = 100)
{
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
        QThread::msleep(2);
    }
}

class FakeDecoder final : public Ft8Decoder {
public:
    bool start() override { m_running = true; emit runningChanged(true); return true; }
    void stop() override { if (!m_running) { return; } m_running = false; emit runningChanged(false); }
    bool isRunning() const override { return m_running; }
    bool isBusy() const override { return false; }
    QString workingFolder() const override { return {}; }
    void setSettings(const Ft8DecoderSettings& s) override { settings = s; }
    Ft8MultithreadSettings effectiveMultithread() const override { return settings.multithread; }
    QVector<double> passSeconds(Ft8Mode) const override { return {12.0}; }
    void beginSlot(const Ft8DecoderSlot& s) override { slot = s; }
    void feed(const qint16*, int) override {}
    void dropSlot() override {}
    void discard() override {}
    void decode(const char* message, int snr, int hz)
    {
        Ft8DecodedMessage m;
        m.snr = snr;
        m.hz = hz;
        m.message = QString::fromLatin1(message);
        m.line = QString::asprintf("120000%4d%5.1f%5d ~  %s", snr, 0.1, hz, message);   // as jt9 prints it
        emit decoded(slot, 50, m);
    }
    void finish(int decodes) { emit passFinished(slot, 50, decodes, true); emit idle(); }

    Ft8QsoState qso() const { return qsoState(); }   // as a pass would get it
    Ft8DecoderSettings settings;
    Ft8DecoderSlot slot;

private:
    bool m_running = false;
};

// A program that listens to the window's UDP server, and asks it things.
struct UdpPeer {
    QUdpSocket socket;
    QList<QByteArray> received;
    quint16 from = 0;
    UdpPeer()
    {
        socket.bind(QHostAddress::LocalHost, 0);
        QObject::connect(&socket, &QUdpSocket::readyRead, [this] {
            while (socket.hasPendingDatagrams()) {
                QByteArray d(int(socket.pendingDatagramSize()), Qt::Uninitialized);
                socket.readDatagram(d.data(), d.size(), nullptr, &from);
                received.append(d);
            }
        });
    }
    int count(Ft8Udp::Type type) const
    {
        return int(std::count_if(received.begin(), received.end(), [type](const QByteArray& d) {
            Ft8Udp::Request r;
            return Ft8Udp::parse(d, &r) && r.type == type;
        }));
    }
    template <typename... Fields> void ask(Ft8Udp::Type type, const Fields&... fields)
    {
        QByteArray d;
        QDataStream ds(&d, QIODevice::WriteOnly);
        ds.setVersion(QDataStream::Qt_5_4);
        ds << Ft8Udp::kMagic << Ft8Udp::kMaxSchema << quint32(type) << QByteArray("AetherSDR-FT8");
        (ds << ... << fields);
        socket.writeDatagram(d, QHostAddress::LocalHost, from);
        settle();
    }
};

QTableWidget* tableNamed(QWidget& w, const char* name)
{
    for (QTableWidget* t : w.findChildren<QTableWidget*>()) {
        if (t->accessibleName() == QLatin1String(name)) { return t; }
    }
    return nullptr;
}

// The row whose message cell holds `message`; -1: none.
int rowOf(const QTableWidget* t, const char* message)
{
    for (int r = 0; r < t->rowCount(); ++r) {
        if (t->item(r, 4) && t->item(r, 4)->text() == QLatin1String(message)) { return r; }
    }
    return -1;
}

} // namespace

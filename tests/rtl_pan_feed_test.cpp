// An RTL-SDR that gives another radio's pan its spectrum (RtlPanFeed):
//  - a signal is drawn at its frequency on the air, from an antenna and from an IF output,
//    upright or reversed, in every mode's offset;
//  - the dongle moves only when it has to, and its own carrier stays off the screen;
//  - a dongle that stops is told, tried again, and never leaves its reader running.
#include "RtlInjectedDevice.h"
#include "core/RtlIfOutputs.h"
#include "core/backends/rtl/RtlPanCapture.h"
#include "core/backends/rtl/RtlPanFeed.h"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QtTest>

#include <cmath>
#include <cstring>

using namespace AetherSDR;
using namespace AetherSDR::rtl;
using AetherSDR::test::DeviceState;
using AetherSDR::test::InjectedDevice;
using Tap = RtlPanSetup::Tap;

namespace AetherSDR::rtl {
struct RtlPanFeedTestAccess {
    static void start(RtlPanFeed& feed, const RtlPanSetup& setup, std::shared_ptr<DeviceState> state,
                      bool samplesHfDirectly = true)
    {
        feed.m_samplesHfDirectly = samplesHfDirectly;
        feed.m_setup = setup;
        feed.m_chosen = true;
        state->holdReadback = false;
        feed.begin(std::make_unique<RtlPanFeed::Capture>(std::make_unique<InjectedDevice>(std::move(state)),
                                                         RtlCaptureTransaction::Hardware{}));
    }
    static bool retrying(const RtlPanFeed& feed) { return feed.m_retryTimer.isActive(); }
};
}

namespace {

constexpr int kBins = 1000;
constexpr double kRate = 1.0e6;                // 1 kHz a bin

RtlPanSetup antenna()
{
    RtlPanSetup s;
    s.serial = QStringLiteral("1");
    return s;
}
RtlPanSetup ifOutput(double ifHz, bool inverted = false)
{
    RtlPanSetup s = antenna();
    s.tap = Tap::IfOutput;
    s.ifHz = ifHz;
    s.inverted = inverted;
    return s;
}
QByteArray carrierAt(double offsetHz)
{
    QVector<float> bins(kBins, -100.0f);
    bins[kBins / 2 + static_cast<int>(std::lround(offsetHz / (kRate / kBins)))] = -20.0f;
    return QByteArray(reinterpret_cast<const char*>(bins.constData()), bins.size() * 4);
}
// The frequency of the strongest bin across the view.
double peakHz(const QByteArray& bins, const RtlPanView& v)
{
    const auto n = static_cast<int>(bins.size() / 4);
    QVector<float> f(n);
    std::memcpy(f.data(), bins.constData(), static_cast<std::size_t>(bins.size()));
    const auto at = std::max_element(f.cbegin(), f.cend()) - f.cbegin();
    return v.centerHz - v.widthHz / 2.0 + (static_cast<double>(at) + 0.5) * v.widthHz / n;
}

}  // namespace

class RtlPanFeedTest : public QObject {
    Q_OBJECT

private slots:
    void antennaShowsASignalWhereItIs()
    {
        const RtlPanView v{50.313e6, 50.313e6, 100.0e3, QStringLiteral("USB")};
        SpectrumCoverage whole;
        const auto seen = RtlPanFeed::acrossView(antenna(), v, carrierAt(-180.0e3), 50.500e6, kRate, &whole);
        QCOMPARE(static_cast<int>(seen.size() / 4), 100);
        QVERIFY(std::abs(peakHz(seen, v) - 50.320e6) <= 1000.0);
        QVERIFY(whole.valid());
        QVERIFY(std::abs(whole.lowMhz - 50.05) < 0.002 && std::abs(whole.highMhz - 50.95) < 0.002);
        // A spectrum from where the dongle was before is no picture of this view.
        QVERIFY(RtlPanFeed::acrossView(antenna(), v, carrierAt(0), 144.0e6, kRate, nullptr).isEmpty());
    }

    void publishedIfIsFoundByTheNameAServerGives()
    {
        QCOMPARE(knownIfOutput(QStringLiteral("IC-7100"))->ifHz, 124.487e6);
        QCOMPARE(knownIfOutput(QStringLiteral("FTDX-3000"))->ifHz, 9.0e6);
        QCOMPARE(knownIfOutput(QStringLiteral("TS-850"))->ifHz, 8.83e6);
        QCOMPARE(knownIfOutput(QStringLiteral("K3"))->ifHz, 8.215e6);
        QVERIFY(!knownIfOutput(QStringLiteral("K30")) && !knownIfOutput(QStringLiteral("X6200")) && !knownIfOutput({}));
        for (const RtlIfOutput& known : kRtlIfOutputs) { QVERIFY(ifOutput(known.ifHz).valid()); }
    }

    // Whatever a coupler takes off on the way, or an IF output adds or takes.
    void levelIsThatOfTheAntenna()
    {
        RtlPanSetup s = antenna();
        s.tap = Tap::Coupler;
        s.couplerLossDb = 23.5;
        QVERIFY(s.valid());
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);
        const RtlPanView v{14.074e6, 14.074e6, 100.0e3, QStringLiteral("USB")};
        SpectrumCoverage whole;
        const auto seen = RtlPanFeed::acrossView(s, v, carrierAt(-97.0e3), 14.174e6, kRate, &whole);
        QVERIFY(std::abs(peakHz(seen, v) - 14.077e6) <= 1000.0);
        const auto strongest = [](const QByteArray& bins) {
            QVector<float> f(bins.size() / 4);
            std::memcpy(f.data(), bins.constData(), static_cast<std::size_t>(bins.size()));
            return *std::max_element(f.cbegin(), f.cend());
        };
        QCOMPARE(strongest(seen), 3.5f);       // -20 as the dongle has it
        QCOMPARE(strongest(whole.bins), 3.5f);
        s.couplerLossDb = -1.0;
        QVERIFY(!s.valid());

        // The IF output of a radio that amplifies. Each connection has its own figure.
        s = ifOutput(10.7e6);
        s.couplerLossDb = 40.0;
        s.ifLevelDb = -12.0;
        QVERIFY(s.valid());
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);
        QCOMPARE(strongest(RtlPanFeed::acrossView(s, v, carrierAt(3.0e3), 10.7e6, kRate, nullptr)), -32.0f);
        s.tap = Tap::Antenna;
        QCOMPARE(strongest(RtlPanFeed::acrossView(s, v, carrierAt(3.0e3), 14.074e6, kRate, nullptr)), -20.0f);
    }

    void ifOutputPlacesASignalByTheDial()
    {
        // 3 kHz above the dial. In the middle of the IF is the dial plus the offset of the mode.
        for (const bool inverted : {false, true}) {
            RtlPanSetup s = ifOutput(10.7e6, inverted);
            s.ifOffsetHz = {{QStringLiteral("USB"), 2000}, {QStringLiteral("LSB"), -2000}};
            for (const auto& [mode, offset] : {std::pair{"USB", 2000.0}, {"DIGU", 2000.0}, {"LSB", -2000.0}, {"CW", 0.0}}) {
                const RtlPanView v{14.074e6, 14.074e6, 40.0e3, QString::fromLatin1(mode)};
                const double at = (inverted ? -1.0 : 1.0) * (3000.0 - offset);
                // The dongle is 100 kHz above the IF.
                const auto seen = RtlPanFeed::acrossView(s, v, carrierAt(at - 100.0e3), 10.8e6, kRate, nullptr);
                QVERIFY(!seen.isEmpty());
                QVERIFY2(std::abs(peakHz(seen, v) - 14.077e6) <= 1000.0, mode);
            }
        }
    }

    // As a K3: upright on HF, the other way round on 6 m.
    void ifCanBeReversedOnSomeBandsOnly()
    {
        RtlPanSetup s = ifOutput(8.215e6);
        s.flipAboveHz = 48.0e6;
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);
        for (const auto& [dial, at] : {std::pair{14.074e6, 5000.0}, {50.313e6, -5000.0}}) {
            const RtlPanView v{dial, dial, 40.0e3, QStringLiteral("CW")};
            const auto seen = RtlPanFeed::acrossView(s, v, carrierAt(at - 100.0e3), 8.315e6, kRate, nullptr);
            QVERIFY(std::abs(peakHz(seen, v) - (dial + 5000.0)) <= 1000.0);
        }
    }

    void dongleMovesOnlyWhenItMust()
    {
        RtlPanView v{50.313e6, 50.313e6, 48.0e3, QStringLiteral("USB")};
        const auto at = RtlPanGeometry::tune(antenna(), v, {});
        QVERIFY(at);
        const auto clear = [&](std::uint32_t center) {
            const double off = std::abs(center - v.centerHz);
            return off >= 24.0e3 + RtlPanGeometry::kDcGuardHz && off + 24.0e3 <= 450.0e3;
        };
        QVERIFY(clear(*at));
        v.dialHz = v.centerHz = 50.400e6;
        QCOMPARE(RtlPanGeometry::tune(antenna(), v, at), at);
        v.dialHz = v.centerHz = 52.525e6;
        const auto moved = RtlPanGeometry::tune(antenna(), v, at);
        QVERIFY(moved && moved != at && clear(*moved));

        // On an IF output the radio does the tuning.
        const auto parked = RtlPanGeometry::tune(ifOutput(10.7e6), v, {});
        v.dialHz = v.centerHz = 7.074e6;
        QCOMPARE(RtlPanGeometry::tune(ifOutput(10.7e6), v, parked), parked);
        QVERIFY(std::abs(*parked - 10.7e6) < 450.0e3);

        v.dialHz = v.centerHz = 2.4e9;
        QVERIFY(!RtlPanGeometry::tune(antenna(), v, {}));
    }

    void setupSurvivesSaving()
    {
        RtlPanSetup s = ifOutput(8.215e6, true);
        s.ifOffsetHz = {{QStringLiteral("CW"), -600}};
        s.ppm = -3;
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);
        QVERIFY(s.valid());
        s.ifHz = 0.0;
        QVERIFY(!s.valid());
        QVERIFY(!RtlPanSetup{}.valid());       // no receiver chosen
    }

    void realSamplesBecomeFramesAndARetuneIsApplied()
    {
        RtlPanFeed feed;
        QSignalSpy frames(&feed, &RtlPanFeed::frameReady);
        auto state = std::make_shared<DeviceState>();
        feed.setView({50.313e6, 50.313e6, 48.0e3, QStringLiteral("USB")});
        RtlPanFeedTestAccess::start(feed, antenna(), state);
        QVERIFY(QTest::qWaitFor([&] { state->block(); return frames.count() >= 2; }, 10000));
        QVERIFY(feed.live());
        QCOMPARE(state->hardware.sampleRateHz, 1'000'000u);
        QCOMPARE(state->hardware.directSampling, 0);
        const auto before = state->hardware.centerHz;

        // Down to HF: another place, and the way a dongle without an upconverter hears it.
        feed.setView({14.074e6, 14.074e6, 48.0e3, QStringLiteral("USB")});
        frames.clear();
        QVERIFY(QTest::qWaitFor([&] { state->block(); return frames.count() >= 1; }, 10000));
        QVERIFY(state->hardware.centerHz != before && state->hardware.centerHz < 15'000'000u);
        QCOMPARE(state->hardware.directSampling, 2);
        feed.stop();
        QVERIFY(state->destroyed);
        QVERIFY(feed.name().isEmpty() && feed.status().isEmpty() && !feed.live());
    }

    // The names are those the driver looks for (librtlsdr.c, rtlsdr_check_dongle_model).
    void aV4TakesHfThroughItsTuner()
    {
        const QString blog = QStringLiteral("RTLSDRBlog");
        RtlPanSetup s = antenna();
        QVERIFY(s.samplesHfDirectly(blog, QStringLiteral("Blog V3"), false));
        QVERIFY(s.samplesHfDirectly(QStringLiteral("Realtek"), QStringLiteral("RTL2838UHIDIR"), false));
        QVERIFY(!s.samplesHfDirectly(blog, QStringLiteral("Blog V4"), true));
        QVERIFY(!s.samplesHfDirectly(blog, QStringLiteral("Blog V4L"), false));
        QVERIFY(!s.samplesHfDirectly({}, {}, true));                     // over rtl_tcp
        s.hf = RtlPanSetup::Hf::Tuner;                                   // a Lite over rtl_tcp
        QVERIFY(!s.samplesHfDirectly({}, {}, false));
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);
        s.hf = RtlPanSetup::Hf::Direct;
        QVERIFY(s.samplesHfDirectly(blog, QStringLiteral("Blog V4"), true));
        QCOMPARE(RtlPanSetup::fromMap(s.toMap()), s);

        RtlPanFeed feed;
        auto state = std::make_shared<DeviceState>();
        feed.setView({50.313e6, 50.313e6, 48.0e3, QStringLiteral("USB")});
        RtlPanFeedTestAccess::start(feed, antenna(), state, false);
        QVERIFY(QTest::qWaitFor([&] { state->block(); return feed.live(); }, 10000));
        QSignalSpy frames(&feed, &RtlPanFeed::frameReady);
        feed.setView({14.074e6, 14.074e6, 48.0e3, QStringLiteral("USB")});
        QVERIFY(QTest::qWaitFor([&] { state->block(); return frames.count() >= 1; }, 10000));
        QVERIFY(state->hardware.centerHz < 15'000'000u);
        QCOMPARE(state->hardware.directSampling, 0);
    }

    void aDongleThatRefusesIsToldAndOneThatWorkedIsTriedAgain()
    {
        for (const bool worked : {false, true}) {
            RtlPanFeed feed;
            auto state = std::make_shared<DeviceState>();
            feed.setView({50.313e6, 50.313e6, 48.0e3, QStringLiteral("USB")});
            if (!worked) { state->failWriteAt = 1; }
            RtlPanFeedTestAccess::start(feed, antenna(), state);
            if (worked) {
                QVERIFY(QTest::qWaitFor([&] { state->block(); return feed.live(); }, 10000));
                state->failWriteAt = state->writes + 1;
                feed.setView({144.2e6, 144.2e6, 48.0e3, QStringLiteral("USB")});
            }
            QTRY_VERIFY(state->destroyed);
            QVERIFY(!feed.live());
            QVERIFY(!feed.status().isEmpty() && !feed.detail().isEmpty());
            QCOMPARE(RtlPanFeedTestAccess::retrying(feed), worked);
        }
    }
};

QTEST_GUILESS_MAIN(RtlPanFeedTest)
#include "rtl_pan_feed_test.moc"

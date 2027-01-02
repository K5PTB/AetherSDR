#pragma once

// The dongle's side of RtlPanFeed. Only in a build with librtlsdr.
#include "core/backends/rtl/RtlDcBlocker.h"
#include "core/backends/rtl/RtlPanFeed.h"
#include "core/backends/rtl/RtlSdrDdc.h"
#include "core/backends/rtl/RtlSdrWorker.h"

#include <QCoreApplication>
#include <QScopeGuard>
#include <QThread>
#include <QVector>

#include <atomic>
#include <complex>
#include <functional>
#include <memory>
#include <mutex>
#include <span>

namespace AetherSDR::rtl {

// Reads one dongle and turns its samples into spectra. A change of frequency ends the read,
// is applied on this thread and starts it again, as RtlSdrWorker does.
class RtlPanFeed::Capture final : public QThread {
public:
    using T = RtlCaptureTransaction;
    using Device = RtlSdrWorker::Device;
    using OnFrame = std::function<void(const QByteArray&, double centerHz, double rateHz)>;
    using OnEnded = std::function<void(const QString&)>;

    Capture(std::unique_ptr<Device> device, const T::Hardware& first) : m_device(std::move(device)), m_target(first)
    {
        m_ddc.setSpectrumRateFps(RtlPanFeed::kFramesPerSecond);
        QObject::connect(&m_ddc, &RtlSdrDdc::spectrumFrameReady, &m_ddc, [this](int, const QByteArray& frame) {
            if (onFrame) { onFrame(frame, m_centerHz, m_rateHz); }
        }, Qt::DirectConnection);
    }
    ~Capture() override { finish(); }

    OnFrame onFrame;               // both on this thread
    OnEnded onEnded;

    // Before begin().
    void setUp(std::uint32_t rateHz, int ppm, std::uint32_t centerHz, bool samplesHfDirectly)
    {
        m_samplesHfDirectly = samplesHfDirectly;
        m_target.sampleRateHz = rateHz;
        m_target.ppm = ppm;
        m_target.offsetTuning = 0;
        m_target.centerHz = centerHz;
        m_target.directSampling = directSamplingFor(centerHz);
    }
    void begin()
    {
        m_device->attachReader(this);
        start();
    }
    void tune(std::uint32_t centerHz)
    {
        {
            const std::lock_guard lock(m_mutex);
            m_target.centerHz = centerHz;
            m_target.directSampling = directSamplingFor(centerHz);
        }
        m_pending.store(true, std::memory_order_release);
        m_device->cancelAsync();
    }
    void finish()
    {
        m_stop.store(true, std::memory_order_release);
        // A cancel can land just before a read begins, so it is repeated.
        for (int i = 0; isRunning() && i < 100; ++i) {
            m_device->cancelAsync();
            if (wait(100)) { break; }
        }
        if (isRunning()) { qFatal("RtlPanFeed: the dongle's reader did not stop"); }
    }
    // Below the tuner's range most dongles sample the antenna itself (their Q input). On a V4
    // that input is not connected; its driver converts up instead.
    [[nodiscard]] int directSamplingFor(std::uint32_t centerHz) const
    {
        return m_samplesHfDirectly && centerHz < 24'000'000 ? 2 : 0;
    }

protected:
    void run() override
    {
        const auto release = qScopeGuard([this] { m_device->releaseReader(); });
        m_pending.store(true, std::memory_order_release);
        while (!stopping()) {
            if (m_pending.exchange(false, std::memory_order_acq_rel) && !apply()) {
                end(QCoreApplication::translate("AetherSDR::rtl::RtlPanFeed", "The dongle refused the frequency, rate or gain."));
                return;
            }
            if (!m_device->resetBuffer()) {
                end(QCoreApplication::translate("AetherSDR::rtl::RtlPanFeed", "The dongle could not be started."));
                return;
            }
            const int rc = m_device->readAsync(&Capture::onSamples, this);
            if (stopping() || m_pending.load(std::memory_order_acquire)) { continue; }
            const QString why = m_device->readErrorText(rc);
            end(why.isEmpty() ? QCoreApplication::translate("AetherSDR::rtl::RtlPanFeed", "The dongle stopped sending (%1).").arg(rc) : why);
            return;
        }
    }

private:
    bool stopping() const { return m_stop.load(std::memory_order_acquire); }
    void end(const QString& why)
    {
        if (!stopping() && onEnded) { onEnded(why); }
    }
    bool apply()
    {
        T::Hardware want;
        {
            const std::lock_guard lock(m_mutex);
            want = m_target;
        }
        // Changing how it samples drops the tuner's settings: then all of them again.
        const bool all = !m_applied || m_applied->directSampling != want.directSampling;
        const auto set = [&](T::Control control, std::int64_t value, bool differs) {
            return (!all && !differs) || m_device->set(control, value);
        };
        const T::Hardware had = m_applied.value_or(T::Hardware{});
        if (!set(T::Control::DirectSampling, want.directSampling, false)
            || !set(T::Control::SampleRate, want.sampleRateHz, had.sampleRateHz != want.sampleRateHz)
            || !set(T::Control::Ppm, want.ppm, had.ppm != want.ppm)
            || !set(T::Control::OffsetTuning, 0, false)
            || !set(T::Control::Center, want.centerHz, had.centerHz != want.centerHz)
            || !set(T::Control::Gain, want.gainTenths, had.gainTenths != want.gainTenths)) { return false; }
        const auto actual = m_device->read();
        if (!actual || actual->sampleRateHz == 0) { return false; }
        m_applied = want;
        m_centerHz = actual->centerHz;
        m_rateHz = actual->sampleRateHz;
        m_dc.configure(true, m_rateHz);
        const double usable = RtlPanGeometry::kUsable * m_rateHz;
        m_ddc.applyCapture(m_rateHz, m_centerHz, m_centerHz, T::Mode::Usb, 0, 0, usable, usable);
        return true;
    }
    static void onSamples(unsigned char* bytes, std::uint32_t size, void* context)
    {
        auto* self = static_cast<Capture*>(context);
        if (self->stopping() || self->m_pending.load(std::memory_order_acquire)) {
            self->m_device->cancelAsync();
            return;
        }
        if (!bytes || size == 0 || size % 2 != 0) { return; }
        self->m_iq.resize(size / 2);
        for (std::uint32_t i = 0; i < size / 2; ++i) {
            self->m_iq[i] = {(static_cast<float>(bytes[2 * i]) - 127.5f) / 127.5f,
                             (static_cast<float>(bytes[2 * i + 1]) - 127.5f) / 127.5f};
        }
        self->m_dc.process(std::span(self->m_iq.data(), static_cast<std::size_t>(self->m_iq.size())));
        self->m_ddc.processIqData(self->m_iq, /*audio*/ false, /*measureSquelch*/ false);
    }

    std::unique_ptr<Device> m_device;
    bool m_samplesHfDirectly = true;           // not changed once it runs
    std::mutex m_mutex;
    T::Hardware m_target;                      // under m_mutex
    std::atomic<bool> m_pending{false};
    std::atomic<bool> m_stop{false};
    std::optional<T::Hardware> m_applied;      // this thread's from here on
    double m_centerHz = 0.0;
    double m_rateHz = 0.0;
    RtlSdrDdc m_ddc;
    RtlDcBlocker m_dc;
    QVector<std::complex<float>> m_iq;
};

}  // namespace AetherSDR::rtl

#pragma once

#include <cstdint>

namespace AetherSDR {

// A transmit-audio source that AudioEngine's paced pump drives: a generator that
// makes its samples itself and is fed to the radio on the wall clock: the WSPR beacon
// and the FT8/FT4 transmitter. The control thread prepares and starts it; the pump calls process()
// without locks. The pump owns the pacing: sampleRate() is the rate the frames are
// counted at, and the two lag limits say how far behind the wall clock it may fall
// before it gives up on the frame instead of sending it late.
class GeneratedTxSource {
public:
    virtual ~GeneratedTxSource() = default;

    virtual int sampleRate() const noexcept = 0;
    virtual bool isActive() const noexcept = 0;
    // Audio thread. While active, always replaces the supplied buffer.
    virtual void process(float* interleaved, int frames, int channels) noexcept = 0;
    virtual void stop() noexcept = 0;
    // A pump that falls further behind than this aborts the frame.
    virtual int64_t maxRecoverableLagFrames() const noexcept = 0;
    // The most frames one pump tick emits when it is catching up.
    virtual int maxCatchUpFrames() const noexcept = 0;

    static constexpr int64_t framesForElapsedNanoseconds(int64_t nanoseconds, int sampleRate)
    {
        return nanoseconds * sampleRate / 1000000000LL;
    }
};

// The checks the generated transmitters share, each with its own minimum time-out.
namespace generatedtx {

constexpr bool isInterlockTimeoutSufficient(int timeoutMs, int minimumMs)
{
    return timeoutMs == 0 || timeoutMs >= minimumMs;
}

// The host transmit time-out (RFC #7021, TxTimeoutSettings) stops any over longer than timeoutS, so a
// frame needs the same minimum from it.
constexpr bool isHostTimeoutSufficient(bool enabled, int timeoutS, int minimumMs)
{
    return !enabled || static_cast<int64_t>(timeoutS) * 1000 >= minimumMs;
}

// An active latch blocks the next frame even with sufficient durations.
enum class TimeoutShortfall { None, HostLatched, Radio, Host };
constexpr TimeoutShortfall timeoutShortfall(int radioTimeoutMs, bool hostEnabled, int hostTimeoutS,
                                            bool hostLatched, int minimumMs)
{
    if (hostLatched) { return TimeoutShortfall::HostLatched; }
    if (!isInterlockTimeoutSufficient(radioTimeoutMs, minimumMs)) { return TimeoutShortfall::Radio; }
    if (!isHostTimeoutSufficient(hostEnabled, hostTimeoutS, minimumMs)) { return TimeoutShortfall::Host; }
    return TimeoutShortfall::None;
}

// The slot-boundary preflight. A busy transmitter is waited out first: a refusal restores what was
// borrowed, which must not reach the radio during another producer's over.
enum class SlotDecision { Key, Defer, StopBusy, StopTimeout };
constexpr SlotDecision slotDecision(bool transmitterBusy, bool deferralsLeft, bool timeoutsSufficient)
{
    if (transmitterBusy) { return deferralsLeft ? SlotDecision::Defer : SlotDecision::StopBusy; }
    if (!timeoutsSufficient) { return SlotDecision::StopTimeout; }
    return SlotDecision::Key;
}

// An armed transmitter whose request is no longer valid. Its own over stops at once; otherwise nothing
// borrowed is restored until the transmitter is idle. A time-out names the latch only while the latch
// still holds.
enum class InvalidatedRequest { Stop, WaitForReceive, StopLatched, StopTimedOut };
constexpr InvalidatedRequest invalidatedRequest(bool ownOverKeyed, bool transmitterBusy, bool timedOut,
                                                bool hostLatched)
{
    if (ownOverKeyed) { return InvalidatedRequest::Stop; }
    if (transmitterBusy) { return InvalidatedRequest::WaitForReceive; }
    if (!timedOut) { return InvalidatedRequest::Stop; }
    return hostLatched ? InvalidatedRequest::StopLatched : InvalidatedRequest::StopTimedOut;
}

} // namespace generatedtx
} // namespace AetherSDR

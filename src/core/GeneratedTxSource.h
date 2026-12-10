#pragma once

#include <cstdint>

namespace AetherSDR {

// A transmit-audio source that AudioEngine's paced pump drives: a generator that
// makes its samples itself and is fed to the radio on the wall clock (the WSPR
// beacon, the FT8/FT4 transmitter). The control thread prepares and starts it;
// the pump calls process() without locks. The pump owns the pacing, not the
// source: sampleRate() is the rate the frames are counted at, and the two lag
// limits say how far behind the wall clock the pump may fall before it gives up
// on the frame instead of sending it late.
class GeneratedTxSource {
public:
    virtual ~GeneratedTxSource() = default;

    virtual int sampleRate() const noexcept = 0;
    virtual bool isActive() const noexcept = 0;
    virtual bool isComplete() const noexcept = 0;
    // Audio thread. While active, always replaces the supplied buffer.
    virtual void process(float* interleaved, int frames, int channels) noexcept = 0;
    virtual void stop() noexcept = 0;
    // Incremented by every start(), so an old owner's cleanup cannot stop a
    // replacement frame.
    virtual uint64_t generation() const noexcept = 0;
    // A pump that falls further behind than this aborts the frame.
    virtual int64_t maxRecoverableLagFrames() const noexcept = 0;
    // The most frames one pump tick emits when it is catching up.
    virtual int maxCatchUpFrames() const noexcept = 0;

    static constexpr int64_t framesForElapsedNanoseconds(int64_t nanoseconds, int sampleRate)
    {
        return nanoseconds * sampleRate / 1000000000LL;
    }
};

// The pure gates the generated-audio transmitters share. WsprBeacon keeps its
// own names for them as thin forwards; FT8/FT4 calls these with its own minimum.
namespace generatedtx {

// The slot-boundary gate once the stream is ready. A busy transmitter is
// waited out first: a refusal restores the borrowed TX filter, which must
// not reach the radio during another producer's over.
enum class SlotDecision { Key, Defer, StopBusy, StopTimeout };
constexpr SlotDecision slotDecision(bool transmitterBusy, bool deferralsLeft,
                                    bool timeoutsSufficient)
{
    if (transmitterBusy) { return deferralsLeft ? SlotDecision::Defer : SlotDecision::StopBusy; }
    if (!timeoutsSufficient) { return SlotDecision::StopTimeout; }
    return SlotDecision::Key;
}

constexpr bool isInterlockTimeoutSufficient(int timeoutMs, int minimumMs)
{
    return timeoutMs == 0 || timeoutMs >= minimumMs;
}

// The host transmit time-out (RFC #7021, TxTimeoutSettings) stops any over
// longer than timeoutS, so a frame needs the same minimum from it.
constexpr bool isHostTimeoutSufficient(bool enabled, int timeoutS, int minimumMs)
{
    return !enabled || static_cast<int64_t>(timeoutS) * 1000 >= minimumMs;
}

// Which time-out would cut a frame short; the radio's is reported first.
enum class TimeoutShortfall { None, Radio, Host };
constexpr TimeoutShortfall timeoutShortfall(int radioTimeoutMs, bool hostEnabled, int hostTimeoutS,
                                            int minimumMs)
{
    if (!isInterlockTimeoutSufficient(radioTimeoutMs, minimumMs)) { return TimeoutShortfall::Radio; }
    if (!isHostTimeoutSufficient(hostEnabled, hostTimeoutS, minimumMs)) { return TimeoutShortfall::Host; }
    return TimeoutShortfall::None;
}

} // namespace generatedtx
} // namespace AetherSDR

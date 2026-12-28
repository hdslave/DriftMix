// Player side of Touch Audio. Only the library's preview is eligible, never the live mix.
#pragma once

#include "base/CueSelection.h"
#include "engine/voice/PreviewVoice.h"
#include "sync/TouchMixer.h"

#include <mutex>

namespace pdjl
{
// The library submits retained memory on the message thread. The LINK worker renders at the
// mixer's packet rate. Neither of these operations runs on the engine's audio callback.
class LinkAudition
{
public:
    bool submit(const engine::voice::Audition& region);
    bool pause(unsigned expected, bool hold);
    void stop(unsigned expected = 0); // an old network event must not stop a newer browser selection
    void setGain(float gain) noexcept { gain_.store(gain, std::memory_order_relaxed); }
    unsigned generation() const noexcept { return generation_.load(std::memory_order_acquire); }
    bool render(unsigned generation, TouchMixer::Cue::Packet& packet);

private:
    std::mutex mutex_;
    engine::voice::PreviewVoice voice_;
    engine::StereoBlock block_{};
    int offset_ = base::kBlockFrames;
    std::atomic<float> gain_{50.0f / 127};
    std::atomic<unsigned> generation_{0};
    unsigned serial_ = 0;
    bool paused_ = false;
};

class TouchPlayer
{
public:
    using Address = TouchMixer::Address;
    using Interface = TouchMixer::Interface;
    using Audio = std::array<std::byte, 44 + TouchMixer::Cue::kFrames * 4>;
    static constexpr std::int64_t kStatus = 200'000'000;
    explicit TouchPlayer(LinkAudition& source) noexcept : source_(source) {}
    void observe(const Packet&, Address, std::int64_t now) noexcept;
    void tick(std::int64_t now) noexcept;
    Address mixer() const noexcept { return mixer_; }
    unsigned number() const noexcept { return number_; }
    base::LinkState state() const noexcept;
    std::array<std::byte, 54> presence(const Interface&) const noexcept;
    std::array<std::byte, 0xd4> status() noexcept;
    bool reply(std::span<const std::byte> timing, Address from, std::int64_t now, Audio& out);

private:
    void loseClock() noexcept;
    void disconnect() noexcept;
    LinkAudition& source_;
    Address mixer_{};
    std::array<std::int64_t, 7> busy_{};
    std::int64_t expires_ = 0, lastTiming_ = 0;
    unsigned number_ = 0, preview_ = 0;
    std::uint32_t counter_ = 0, sequence_ = 0;
    bool timed_ = false, enabled_ = false, elected_ = false, playing_ = false;
};
} // namespace pdjl

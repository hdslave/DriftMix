// Mixer side of the public PRO DJ LINK Touch Audio protocol. One elected source regardless of deck count.
#pragma once

#include "base/os/Socket.h"
#include "engine/mix/LinkCue.h"
#include "sync/PdjlPackets.h"

namespace pdjl
{
inline constexpr std::uint16_t kPortTouch = 50004;

class TouchMixer
{
public:
    using Address = base::os::Ipv4;
    using Interface = base::os::NetInterface;
    using Cue = engine::mix::LinkCue;
    static constexpr std::int64_t kPeriod = 7'000'000;
    static constexpr std::int64_t kAnnounce = 1'500'000'000;
    static constexpr int kMixer = 33;
    explicit TouchMixer(Cue& audio) noexcept : audio_(audio) {}

    void observe(const Packet& packet, Address from, std::int64_t now) noexcept;
    // Returns true only when a new election requires a handover reply to the sender.
    bool receive(std::span<const std::byte> bytes, Address from, std::int64_t now) noexcept;
    void tick(std::int64_t now, std::uint32_t periods = 1) noexcept;
    void reset() noexcept;
    bool conflict() const noexcept { return conflict_; }
    bool ready() const noexcept;
    int elected() const noexcept { return elected_; }
    int audible() const noexcept { return audible_; }
    std::array<std::byte, 42> timing(bool enabled) const noexcept;
    static std::array<std::byte, 36> handover() noexcept;
    std::array<std::byte, 54> presence(const Interface& nic) const noexcept;
    struct Peer
    {
        Address address{};
        std::int64_t seen = 0, capable = 0;
        bool active = false;
    };
    const auto& peers() const noexcept { return peers_; }
    static bool local(const Interface& nic, Address from) noexcept;

private:
    void release() noexcept;
    Cue& audio_;
    std::array<Peer, 19> peers_{}; // players 1–6, computer sources 17 and 18
    int elected_ = 0, audible_ = 0;
    std::int64_t busyUntil_ = 0, lastAudio_ = 0;
    std::uint32_t counter_ = 0, lastCounter_ = 0;
    bool conflict_ = false, haveCounter_ = false;
};
} // namespace pdjl

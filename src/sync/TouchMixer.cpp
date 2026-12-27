#include "sync/TouchMixer.h"

#include <algorithm>
#include <cstring>

namespace pdjl
{
namespace
{
using Byte = std::byte;
constexpr std::int64_t kPeerLife = 6'000'000'000;
constexpr std::int64_t kQuiet = 84'000'000;
constexpr std::uint8_t kData = 0x1e, kHandover = 0x1f, kTiming = 0x20;
constexpr int kLastPlayer = 6; // LINK player numbers are independent of the local deck count
constexpr unsigned kAudioSubtype = 0x06;
constexpr std::size_t kHeader = 44;
constexpr std::size_t kSize = kHeader + 4 * TouchMixer::Cue::kFrames;
constexpr std::string_view kName = "DriftMix";

template <std::size_t N> std::array<Byte, N> header(std::uint8_t type) noexcept
{
    std::array<Byte, N> a{};
    std::memcpy(a.data(), kMagic.data(), kMagic.size());
    a[10] = Byte(type);
    std::memcpy(a.data() + 11, kName.data(), kName.size());
    a[31] = Byte{1};
    a[33] = Byte{TouchMixer::kMixer};
    a[35] = Byte(N - 36);
    return a;
}

std::uint32_t u(Byte b) noexcept
{
    return std::to_integer<std::uint32_t>(b);
}

float sample(const Byte* p) noexcept
{
    const auto word = u(p[0]) | (u(p[1]) << 8);
    return static_cast<float>(static_cast<int>(word ^ 0x8000u) - 32768) / 32768.0f;
}
} // namespace

bool TouchMixer::local(const Interface& nic, Address from) noexcept
{
    if (! nic.up || nic.address == Address::any() || nic.netmask == Address::any() || from == Address::any() ||
        from.octets[0] >= 224 || from == nic.broadcastAddress)
        return false;
    for (std::size_t i = 0; i < from.octets.size(); ++i)
        if (((from.octets[i] ^ nic.address.octets[i]) & nic.netmask.octets[i]) != 0)
            return false;
    return true;
}

void TouchMixer::observe(const Packet& p, Address from, std::int64_t now) noexcept
{
    if (p.kind == PacketKind::MixerStatus || (p.kind == PacketKind::KeepAlive && p.device == kMixer))
    {
        conflict_ = true;
        busyUntil_ = now + kPeerLife;
        release();
        return;
    }
    const int id = p.device;
    if (! ((id >= 1 && id <= kLastPlayer) || id == 17 || id == 18))
        return;
    auto& peer = peers_[static_cast<std::size_t>(id)];
    if (p.kind == PacketKind::KeepAlive && from.octets == p.ip)
    {
        if (p.protectedLink)
        {
            if (peer.address == from)
            {
                if (elected_ == id)
                    release();
                peer = {};
            }
            return;
        }
        if (peer.address != from)
        {
            if (elected_ == id)
                release();
            peer = {};
            peer.address = from;
        }
        peer.seen = now + kPeerLife;
        if (id >= 17)
            peer.capable = peer.seen;
    }
    if (p.kind == PacketKind::CdjStatus && id <= kLastPlayer && peer.address == from)
    {
        peer.capable = p.touchAudio ? now + 2'000'000'000 : 0;
        if (! p.touchAudio)
        {
            peer.active = false;
            if (elected_ == id)
                release();
        }
    }
}

void TouchMixer::release() noexcept
{
    elected_ = audible_ = 0;
    haveCounter_ = false;
    audio_.flush();
}

void TouchMixer::reset() noexcept
{
    release();
    peers_ = {};
    counter_ = 0;
    conflict_ = false;
    busyUntil_ = 0;
}

void TouchMixer::tick(std::int64_t now, std::uint32_t periods) noexcept
{
    counter_ += periods;
    conflict_ = now < busyUntil_;
    for (auto& p : peers_)
    {
        if (now >= p.seen)
            p = {};
        p.active = ! conflict_ && now < p.capable;
    }
    if (elected_ && (! peers_[static_cast<std::size_t>(elected_)].active || now - lastAudio_ > kQuiet))
        release();
}

bool TouchMixer::ready() const noexcept
{
    return ! conflict_ && std::any_of(peers_.begin(), peers_.end(), [](const Peer& p) { return p.active; });
}

bool TouchMixer::receive(std::span<const Byte> a, Address from, std::int64_t now) noexcept
{
    if (conflict_ || a.size() != kSize || std::memcmp(a.data(), kMagic.data(), kMagic.size()) != 0 ||
        u(a[10]) != kData || u(a[31]) != 1 || u(a[32]) != kAudioSubtype || u(a[36]) > 2)
        return false;
    const auto id = u(a[33]);
    const auto size = (u(a[34]) << 8) | u(a[35]);
    if (id >= peers_.size() || ! peers_[id].active || peers_[id].address != from || (size != kSize && size != kHeader))
        return false;
    const auto count = (u(a[40]) << 24) | (u(a[41]) << 16) | (u(a[42]) << 8) | u(a[43]);
    // Check the shared mixer clock before changing ownership. A reordered start from the
    // previous player must not steal the headphones back or flush the new player's audio.
    if (counter_ - count > 10u || (haveCounter_ && count - lastCounter_ > 0x7fffffffu))
        return false;
    if (static_cast<int>(id) != elected_)
    {
        if (u(a[36]) == 0)
            return false;
        release();
        elected_ = static_cast<int>(id);
        lastCounter_ = count;
        haveCounter_ = true;
        lastAudio_ = now;
        return true;
    }
    if (haveCounter_ && count == lastCounter_)
        return false;
    if (size != kSize)
        return false;
    Cue::Packet data{};
    bool signal = false;
    for (std::size_t i = 0; i < data.size(); ++i)
    {
        const auto* src = a.data() + kHeader + 4 * i;
        data[i] = {sample(src), sample(src + 2)};
        signal |= data[i].left != 0 || data[i].right != 0;
    }
    // Keep small losses in time, never repeat a fragment of the previous track.
    if (haveCounter_ && count - lastCounter_ > 1)
    {
        if (count - lastCounter_ == 2)
            audio_.push({});
        else
            audio_.flush();
    }
    if (! audio_.push(data))
        audio_.flush();
    lastCounter_ = count;
    haveCounter_ = true;
    lastAudio_ = now;
    audible_ = signal ? elected_ : 0;
    return false;
}

std::array<Byte, 42> TouchMixer::timing(bool enabled) const noexcept
{
    auto a = header<42>(kTiming);
    for (unsigned i = 0; i < 4; ++i)
        a[36 + i] = Byte((counter_ >> (24 - i * 8)) & 255u);
    a[40] = enabled ? Byte{1} : Byte{0};
    a[41] = Byte(elected_);
    return a;
}

std::array<Byte, 36> TouchMixer::handover() noexcept
{
    return header<36>(kHandover);
}

std::array<Byte, 54> TouchMixer::presence(const Interface& nic) const noexcept
{
    std::array<Byte, 54> a{};
    std::memcpy(a.data(), kMagic.data(), kMagic.size());
    a[10] = Byte{6};
    std::memcpy(a.data() + 12, kName.data(), kName.size());
    a[32] = Byte{1};
    a[33] = Byte{2};
    a[35] = Byte{54};
    a[36] = Byte{kMixer};
    a[37] = Byte{2};
    std::memcpy(a.data() + 38, nic.mac.data(), nic.mac.size());
    std::memcpy(a.data() + 44, nic.address.octets.data(), nic.address.octets.size());
    a[48] = Byte{1};
    for (const auto& p : peers_)
        if (p.seen != 0)
            a[48] = Byte(u(a[48]) + 1);
    a[52] = Byte{2};
    return a;
}
} // namespace pdjl

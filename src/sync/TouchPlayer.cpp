#include "sync/TouchPlayer.h"

#include <algorithm>
#include <cmath>
#include <cstring>

namespace pdjl
{
namespace
{
using Byte = std::byte;
constexpr std::int64_t kExpiry = 6'000'000'000;
constexpr std::int64_t kTimingLoss = 100'000'000;
constexpr unsigned kLastPlayer = 6;
constexpr unsigned kSubtype = 0x06;
constexpr std::string_view kName = "DriftMix";

void put32(Byte* p, std::uint32_t value) noexcept
{
    for (unsigned i = 0; i < 4; ++i)
        p[i] = Byte((value >> (24 - 8 * i)) & 255u);
}

void header(Byte* p, unsigned type, unsigned number) noexcept
{
    std::memcpy(p, kMagic.data(), kMagic.size());
    p[10] = Byte(type);
    std::memcpy(p + 11, kName.data(), kName.size());
    p[31] = Byte{1};
    p[32] = Byte(kSubtype);
    p[33] = Byte(number);
}

void encode(Byte* dst, float sample) noexcept
{
    const auto value = std::isfinite(sample) ? std::clamp(sample * 32768.0f, -32768.0f, 32767.0f) : 0.0f;
    const auto word = static_cast<unsigned>(static_cast<int>(value));
    dst[0] = Byte(word & 255u);
    dst[1] = Byte((word >> 8) & 255u);
}
} // namespace

bool LinkAudition::submit(const engine::voice::Audition& region)
{
    const std::lock_guard lock(mutex_);
    if (region.restart)
    {
        generation_.store(0, std::memory_order_release);
        voice_.setGain(gain_.load(std::memory_order_relaxed));
        voice_.prepare(48000);
        paused_ = false;
        offset_ = base::kBlockFrames;
    }
    if (! region.buffer || region.buffer->streamed() || region.buffer->frames <= 0)
        return false; // never read the drive on the network clock
    voice_.audition(region);
    if (region.restart && voice_.active())
    {
        if (++serial_ == 0)
            ++serial_;
        generation_.store(serial_, std::memory_order_release);
    }
    return voice_.active();
}

bool LinkAudition::pause(unsigned expected, bool hold)
{
    const std::lock_guard lock(mutex_);
    if (! expected || expected != generation())
        return false;
    paused_ = hold;
    return true;
}

void LinkAudition::stop(unsigned expected)
{
    const std::lock_guard lock(mutex_);
    if (expected && generation() != expected)
        return;
    generation_.store(0, std::memory_order_release);
    voice_.prepare(48000); // release references even when the mixer has gone away
    offset_ = base::kBlockFrames;
}

bool LinkAudition::render(unsigned generation, TouchMixer::Cue::Packet& packet)
{
    const std::lock_guard lock(mutex_);
    if (! generation || generation != this->generation())
        return false;
    if (paused_)
    {
        packet = {}; // Keep the mixer's packet cadence and the exact offset in the partial block.
        return true;
    }
    voice_.setGain(gain_.load(std::memory_order_relaxed));
    for (auto& frame : packet)
    {
        if (offset_ == base::kBlockFrames)
        {
            if (! voice_.active())
            {
                generation_.store(0, std::memory_order_release);
                break;
            }
            block_.clear();
            voice_.render(block_.l, block_.r);
            offset_ = 0;
        }
        frame = {block_.l[offset_], block_.r[offset_]};
        ++offset_;
    }
    return true;
}

void TouchPlayer::loseClock() noexcept
{
    if (preview_)
        source_.stop(preview_);
    preview_ = 0;
    timed_ = enabled_ = playing_ = elected_ = false;
}

void TouchPlayer::disconnect() noexcept
{
    loseClock();
    mixer_ = {};
    number_ = 0;
    expires_ = 0;
}

void TouchPlayer::observe(const Packet& p, Address from, std::int64_t now) noexcept
{
    if (p.kind != PacketKind::KeepAlive || p.ip != from.octets)
        return;
    if (p.device == TouchMixer::kMixer)
    {
        if (p.protectedLink)
        {
            if (mixer_ == from)
                disconnect();
            return;
        }
        if (mixer_ != Address::any() && mixer_ != from && expires_ > now)
            return;
        if (mixer_ != Address::any() && (mixer_ != from || now >= expires_))
            disconnect();
        mixer_ = from;
        expires_ = now + kExpiry;
    }
    else if (p.device > 0 && p.device <= static_cast<int>(kLastPlayer))
    {
        const auto id = static_cast<unsigned>(p.device);
        busy_[id] = now + kExpiry;
        if (number_ == id)
        {
            loseClock();
            number_ = 0;
        }
    }
}

void TouchPlayer::tick(std::int64_t now) noexcept
{
    if (now >= expires_)
    {
        disconnect();
        return;
    }
    if (! number_)
        for (unsigned id = 1; id <= kLastPlayer; ++id)
            if (busy_[id] <= now)
            {
                number_ = id;
                break;
            }
    if (timed_ && now - lastTiming_ > kTimingLoss)
        loseClock();
}

base::LinkState TouchPlayer::state() const noexcept
{
    using State = base::LinkState;
    if (mixer_ == Address::any())
        return State::Waiting;
    if (! number_)
        return State::NoSlot;
    if (! timed_)
        return State::Negotiating;
    if (! enabled_)
        return State::MixerOff;
    return playing_ ? State::Preview : State::Ready;
}

std::array<Byte, 54> TouchPlayer::presence(const Interface& nic) const noexcept
{
    std::array<Byte, 54> a{};
    std::memcpy(a.data(), kMagic.data(), kMagic.size());
    a[10] = Byte{6};
    std::memcpy(a.data() + 12, kName.data(), kName.size());
    a[32] = Byte{1};
    a[33] = Byte{2};
    a[35] = Byte{54};
    a[36] = Byte(number_);
    a[37] = Byte{1};
    std::memcpy(a.data() + 38, nic.mac.data(), nic.mac.size());
    std::memcpy(a.data() + 44, nic.address.octets.data(), nic.address.octets.size());
    a[48] = Byte{2};
    a[52] = Byte{1};
    return a;
}

std::array<Byte, 0xd4> TouchPlayer::status() noexcept
{
    std::array<Byte, 0xd4> a{};
    header(a.data(), 0x0a, number_);
    a[35] = Byte(a.size() - 36);
    a[36] = Byte(number_);
    // Idle preview source. No transport, beat master, loaded song, or library identity.
    put32(a.data() + 0x8c, kPitchNormal);
    a[0x92] = a[0x93] = Byte{0xff};
    a[0x9f] = Byte{0xff};
    put32(a.data() + 0xa0, 0xffffffffu);
    put32(a.data() + 0xc8, ++sequence_);
    a[0xcd] = Byte{0x20};
    return a;
}

bool TouchPlayer::reply(std::span<const Byte> timing, Address from, std::int64_t now, Audio& out)
{
    if (! number_ || from != mixer_ || now >= expires_ || timing.size() != 42 ||
        std::memcmp(timing.data(), kMagic.data(), kMagic.size()) != 0 || timing[10] != Byte{0x20} ||
        timing[31] != Byte{1} || timing[32] != Byte{0} || timing[33] != Byte{TouchMixer::kMixer} ||
        timing[34] != Byte{0} || timing[35] != Byte{6} || timing[40] > Byte{1})
        return false;
    // A gap can begin and end between two status polls. Check it on the packet path as well.
    if (timed_ && now - lastTiming_ > kTimingLoss)
        loseClock();
    std::uint32_t count = 0;
    for (unsigned i = 36; i < 40; ++i)
        count = (count << 8) | std::to_integer<unsigned>(timing[i]);
    if (timed_ && (count == counter_ || count - counter_ > 0x7fffffffu))
        return false;
    counter_ = count;
    lastTiming_ = now;
    timed_ = true;
    enabled_ = timing[40] == Byte{1};
    const auto generation = source_.generation();
    // A new audition begins with a silent engage packet even if the mixer kept our number.
    const bool starting = generation && generation != preview_;
    if (generation != preview_)
    {
        preview_ = generation;
        elected_ = false;
    }
    const bool mine = timing[41] == Byte(number_);
    if (elected_ && ! mine && generation)
    {
        source_.stop(generation); // a later election cannot resume a stale section
        playing_ = elected_ = false;
        return false;
    }
    elected_ = mine;
    playing_ = false;
    if ((! mine && ! generation) || (! enabled_ && (! generation || (count & 1u))))
        return false;
    out.fill(Byte{0});
    header(out.data(), 0x1e, number_);
    const auto size = enabled_ ? out.size() : 44u;
    out[34] = Byte(size >> 8);
    out[35] = Byte(size & 255u);
    out[36] = mine && ! starting ? Byte{0} : Byte{1};
    put32(out.data() + 40, count);
    if (mine && enabled_ && generation && ! starting)
    {
        TouchMixer::Cue::Packet audio{};
        if (source_.render(generation, audio))
        {
            playing_ = true;
            for (std::size_t i = 0; i < audio.size(); ++i)
            {
                encode(out.data() + 44 + 4 * i, audio[i].left);
                encode(out.data() + 46 + 4 * i, audio[i].right);
            }
        }
    }
    return true;
}
} // namespace pdjl

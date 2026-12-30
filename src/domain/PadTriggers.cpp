#include "domain/PadTriggers.h"

#include "base/DeckOrder.h"
#include "base/Limits.h"
#include "engine/bridge/EngineBridge.h"

namespace domain
{
namespace
{
constexpr std::uint32_t kByte = 0xFFu;

std::uint32_t pack(const PadFeel& f) noexcept
{
    const auto fixed = static_cast<std::uint32_t>(f.fixed < 1 ? 1 : (f.fixed > 127 ? 127 : f.fixed));
    return static_cast<std::uint32_t>(f.curve) | fixed << 8;
}

PadFeel unpack(std::uint32_t v) noexcept
{
    PadFeel f;
    f.curve = static_cast<VelocityCurve>(v & kByte);
    f.fixed = static_cast<int>(v >> 8 & kByte);
    return f;
}

engine::notes::LiveNote note(base::PadIndex pad, int velocity, std::int64_t timeNs = 0) noexcept
{
    engine::notes::LiveNote n;
    n.timeNs = timeNs; // a recording places the hit where it was heard (Engine::heardOffset)
    n.pad = static_cast<std::int8_t>(pad.value());
    n.track = static_cast<std::uint8_t>(pad.value());
    n.velocity = static_cast<std::uint8_t>(velocity);
    return n;
}
} // namespace

void PadTriggers::setFeel(const PadFeel& feel) noexcept
{
    feel_.store(pack(feel), std::memory_order_relaxed);
}

PadFeel PadTriggers::feel() const noexcept
{
    return unpack(feel_.load(std::memory_order_relaxed));
}

void PadTriggers::padHit(base::PadIndex pad, int velocity, std::int64_t timeNs) noexcept
{
    if (! pad.valid() || ! base::deckIndex(pad.value()) || silent_.load(std::memory_order_relaxed))
        return;
    const int v = padVelocity(velocity, feel());
    if (v <= 0)
        return;
    const base::DeckOrder order {mixerLayout_.load(std::memory_order_relaxed)};
    const base::PadIndex target {order.indexAt(pad.value())};
    if (bridge_.postNote(note(target, v, timeNs)))
    {
        held_[static_cast<std::size_t>(pad.value())] = target;
        hits_.fetch_add(1, std::memory_order_relaxed);
    }
    else
        dropped_.fetch_add(1, std::memory_order_relaxed);
}

void PadTriggers::padRelease(base::PadIndex pad, std::int64_t) noexcept
{
    if (! pad.valid() || ! base::deckIndex(pad.value()))
        return;
    auto& held = held_[static_cast<std::size_t>(pad.value())];
    if (! bridge_.postNote(note(held.valid() ? held : pad, 0)))
        dropped_.fetch_add(1, std::memory_order_relaxed);
    else
        held = {};
}
} // namespace domain

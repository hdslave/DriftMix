// Optional jog display transport. Only the UI publishes snapshots. No audio or MIDI writer traffic.
#pragma once

#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace hal
{
using DdjReport = std::array<std::uint8_t, 64>;
using DdjTransfer = std::shared_ptr<const std::vector<DdjReport>>;
struct DdjScreen
{
    DdjReport live {};
    DdjTransfer grid, cues, wave; // immutable, reused until that part of the song changes
};

class DdjDisplay
{
public:
    virtual ~DdjDisplay() = default;
    // Result of the last ordinary open attempt. Reading it never requests a session.
    enum class Probe : std::uint8_t { Unknown, Unavailable, Opened };
    virtual Probe probe() const noexcept { return Probe::Unknown; }
    // Zero while there is no verified performance-mode input. Each new session requires a full redraw.
    virtual std::uint64_t session() = 0;
    virtual void publish(std::uint64_t session, int deck, const DdjScreen& screen) = 0;
    virtual void disconnect() = 0;
};
} // namespace hal

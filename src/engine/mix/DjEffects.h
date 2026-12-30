// Live performance controls. Independent of project inserts, locks and undo history.
#pragma once

#include "base/Limits.h"
#include "base/rt/TripleBuffer.h"

#include <array>
#include <memory>

namespace engine::mix
{
class DjEffects
{
public:
    enum class Color { Off, Dub, Pitch, Noise, Filter };
    enum class Beat { LowCut, Echo, MultiTap, Spiral, Reverb, Trans, Jet, Flanger, Phaser, Pitch,
                      SlipRoll, Roll, Saw, Triangle };
    static constexpr int kMaster = base::kDecks;
    static constexpr int kMaxDivision = 6; // 1/16, 1/8, 1/4, 1/2, 1, 2, 4
    struct Strip
    {
        float trim = 0, hi = 0, mid = 0, low = 0, color = 0; // bipolar
        friend bool operator==(const Strip&, const Strip&) = default;
    };
    struct Controls
    {
        std::array<Strip, base::kDecks> strip {};
        Color color = Color::Off;
        Beat beat = Beat::Echo;
        int target = kMaster, division = 3;
        float depth = 0;
        bool on = false;
        int scene = -1;
        friend bool operator==(const Controls&, const Controls&) = default;
    };

    DjEffects();
    ~DjEffects();
    // Message thread. Once allocated, the state belongs to the engine for its entire lifetime.
    void publish(const Controls& controls);
    const Controls& settings() const noexcept { return sent_; }

    // Called before the track workers start. The selected track (or master) owns the sole Beat processor.
    DjEffects* beginBlock(double bpm, int scene, bool internal) noexcept;
    void clearTails() noexcept;
    bool fourStripsEngaged() const noexcept; // audio thread after join, diagnostic mode only
    unsigned liveTracks() const noexcept; // strips that still need silence rendered when a player is idle
    void process(int target, float* l, float* r) noexcept;

private:
    struct State;
    struct Snapshot
    {
        State* state = nullptr;
        Controls controls {};
        unsigned generation = 0;
    };
    std::unique_ptr<State> storage_;
    base::rt::TripleBuffer<Snapshot> mailbox_;
    Controls sent_ {};
    unsigned generation_ = 0;
    State* active_ = nullptr; // audio thread only
};
} // namespace engine::mix

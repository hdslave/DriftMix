// The BROWSE preview voice (LIB-011): plays each SampleBuffer it is given once, from its first frame, added into
// the headphone bus (BlockBuffers::phonesAux). Every install() is a new audition: it fades the current
// preview out over 2 ms and starts the buffer, even one with the address of the buffer it played last (a pool-resident
// file selected again, or a new decode placed where the last, freed, preview was: the address is no identity). The
// bridge calls it once per request (EngineBridge::installPreview); install(nullptr) fades out and stops. Gain changes
// ramp over one block. Real-time: noexcept, no allocation.
// It also plays the wave screens' audition: frames [from, to) of a loaded sample, once or looped (a slice, SAMPLING/EDIT's
// selection). Its edges can move while it sounds (`restart` false): the play position stays when it is still inside,
// else the audition fades over and starts again at `from`.
#pragma once

#include "engine/Block.h"
#include "engine/voice/VoiceHead.h"

#include <atomic>

namespace engine::voice
{
struct Audition
{
    const SampleBuffer* buffer = nullptr;
    std::int64_t from = 0, to = 0; // frames of the buffer
    bool loop = false;
    bool restart = true; // false: only the edges of the audition sounding now; nothing starts
};

class PreviewVoice
{
public:
    PreviewVoice() = default;
    ~PreviewVoice();
    PreviewVoice(const PreviewVoice&) = delete;
    PreviewVoice& operator= (const PreviewVoice&) = delete;

    void prepare(double sampleRate); // message thread

    // ---- audio thread, block start ----
    void install(const SampleBuffer*) noexcept;
    void audition(const Audition&) noexcept;
    void stop() noexcept;
    void pause(bool hold) noexcept { paused_ = hold && head_.active; }
    // Message-thread observation includes a paused head but excludes the old voice fading out.
    bool live() const noexcept { return live_.load(std::memory_order_acquire); }
    void setGain(float) noexcept; // linear, ramped over the next block
    float gain() const noexcept { return target_; } // the gain setGain last asked for
    void render(float* auxL, float* auxR) noexcept; // adds 64 frames
    bool active() const noexcept { return (head_.active && (! paused_ || gain_ != 0)) || fading_.active; }
    // The buffer frame the audition plays now, −1 = none (a BROWSE preview shows none).
    std::int64_t auditionFrame() const noexcept { return auditioning_ && head_.active ? head_.position() : -1; }

private:
    void begin(const SampleBuffer*, const Region&) noexcept; // over a 2 ms fade of what sounds now
    double engineRate_ = 44100.0;
    int fadeFrames_ = 88;
    bool auditioning_ = false;                // head_ plays an audition, not a whole preview buffer
    bool paused_ = false;
    std::atomic<bool> live_ {false};
    Head head_, fading_;
    float gain_ = 1.0f, target_ = 1.0f;
    alignas(16) float scratch_[2][kBlockFrames] {};
    alignas(16) float seam_[2][kBlockFrames] {};
};
} // namespace engine::voice

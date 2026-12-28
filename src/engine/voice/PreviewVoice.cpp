#include "engine/voice/PreviewVoice.h"

#include <algorithm>
#include <cmath>

namespace engine::voice
{
PreviewVoice::~PreviewVoice()
{
    endHead(head_);
    endHead(fading_);
}

void PreviewVoice::prepare(double sampleRate)
{
    engineRate_ = sampleRate > 0.0 ? sampleRate : 44100.0;
    const long n = std::lround(0.002 * engineRate_);
    fadeFrames_ = n < 1 ? 1 : static_cast<int>(n);
    endHead(head_);
    endHead(fading_);
    auditioning_ = paused_ = false;
    live_.store(false, std::memory_order_release);
    gain_ = target_;
}

void PreviewVoice::install(const SampleBuffer* buffer) noexcept
{
    auditioning_ = false;
    begin(buffer, buffer != nullptr ? Region {0, 0, buffer->frames, false, false} : Region {});
}

void PreviewVoice::audition(const Audition& a) noexcept
{
    if (a.buffer == nullptr || a.buffer->frames <= 0)
        return;
    const auto from = std::clamp<std::int64_t>(a.from, 0, a.buffer->frames - 1);
    const auto to = std::clamp<std::int64_t>(a.to, from + 1, a.buffer->frames);
    const Region region {from, from, to - from, a.loop, false};
    if (! a.restart)
    {
        if (! auditioning_ || ! head_.active || head_.buf != a.buffer)
            return;
        if (const auto at = head_.position(); at >= from && at < to)
        {
            setHeadRegion(head_, region);
            return;
        }
        if (! a.loop) // what was left of it is cut away
        {
            stop();
            return;
        }
    }
    auditioning_ = true;
    begin(a.buffer, region);
}

void PreviewVoice::begin(const SampleBuffer* buffer, const Region& region) noexcept
{
    if (paused_)
    {
        // A silent, parked head must never fade back in under the next preview.
        if (gain_ == 0)
        {
            endHead(head_);
            endHead(fading_);
        }
        paused_ = false;
    }
    if (head_.active)
    {
        endHead(fading_);
        fading_ = head_;
        head_ = Head {};
        fadeHead(fading_, fadeFrames_);
    }
    if (buffer == nullptr || buffer->frames <= 0)
    {
        live_.store(false, std::memory_order_release);
        return;
    }
    const double rate = buffer->sampleRate > 0.0 ? buffer->sampleRate / engineRate_ : 1.0; // 1 after LIB resampled
    Fixed step = kernels::toFixed(rate);
    step = step < 1 ? 1 : step;
    beginHead(head_, buffer, region, step, InterpolatorKind::Hermite4);
    live_.store(head_.active, std::memory_order_release);
}

void PreviewVoice::stop() noexcept
{
    auditioning_ = false;
    if (paused_ && gain_ == 0)
    {
        endHead(head_);
        endHead(fading_);
    }
    else
        fadeHead(head_, fadeFrames_);
    paused_ = false;
    live_.store(false, std::memory_order_release);
}

void PreviewVoice::setGain(float g) noexcept { target_ = g < 0.0f ? 0.0f : g; }

void PreviewVoice::render(float* auxL, float* auxR) noexcept
{
    float* aux[2] = {auxL, auxR};
    float* s[2] = {scratch_[0], scratch_[1]};
    float* seam[2] = {seam_[0], seam_[1]};
    // Ramp for one block at either edge of a pause. While held, leave the reader exactly in place.
    const float next = paused_ ? 0.0f : target_;
    const float g0 = gain_, dg = (next - gain_) / static_cast<float>(kBlockFrames);
    gain_ = next;
    for (Head* h : {&head_, &fading_})
    {
        if (! h->active || (h == &head_ && paused_ && g0 == 0))
            continue;
        const int m = h->fadeLeft > 0 && h->fadeLeft < kBlockFrames ? h->fadeLeft : kBlockFrames;
        renderHead(*h, s, m, seam);
        if (dg != 0.0f || g0 != 1.0f) // the preview volume (block ramp) on top of the head's own fade
            for (int c = 0; c < 2; ++c)
                for (int j = 0; j < m; ++j)
                    s[c][j] *= g0 + static_cast<float>(j + 1) * dg;
        const bool finished = h->finished;
        addWithGain(*h, aux, s, m);
        if (h->active && finished)
            endHead(*h);
        if (h == &head_ && ! h->active)
            live_.store(false, std::memory_order_release);
    }
}
} // namespace engine::voice

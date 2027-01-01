// A planar single-producer / single-consumer audio ring between two clock domains (plan §8.2): one writer thread
// (a secondary device's T_usb for capture, the master's audio thread for playback) and one reader thread.
//
//  - Capacity a power of two (2048 frames by default) per channel; every frame is stored twice (at i and i + capacity),
//    so any window of up to `capacity` frames starting anywhere is contiguous (at() keeps kHistory frames before the
//    position inside it): a converter's filter reads straight from the ring, no wrap test in the inner loop.
//  - Positions are 64-bit frame counters. The writer publishes a complete position after its samples. The reader
//    publishes `released` = the oldest frame it may still read (its base minus the converter's history), which is what
//    bounds the writer's room.
//  - Each commit records the writer's monotonic stamp. Capture also tracks the largest burst for the drift target.
//
// Storage is allocated before either side runs. Only the explicit reader wait may block.
#pragma once

#include "base/os/Time.h"
#include "base/os/WaitWord.h"
#include "base/rt/TripleBuffer.h"
#include "base/simd/F32x4.h"

#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <vector>

namespace audio::bridge
{
class MirroredRing
{
public:
    static constexpr int kDefaultFrames = 2048;

    // Message thread (neither side running). `frames` is rounded up to a power of two.
    void allocate(int channels, int frames = kDefaultFrames)
    {
        int cap = 1;
        while (cap < frames)
            cap <<= 1;
        channels_ = channels < 0 ? 0 : channels;
        capacity_ = cap;
        mask_ = static_cast<std::uint64_t>(cap - 1);
        data_.assign(static_cast<std::size_t>(channels_) * static_cast<std::size_t>(2 * cap), 0.0f);
        reset();
    }
    // Message thread, or the reader while the writer is known to be idle.
    void reset() noexcept
    {
        std::fill(data_.begin(), data_.end(), 0.0f);
        writer_ = {};
        publish();
        released_.store(0, std::memory_order_relaxed);
        maxCommit_.store(0, std::memory_order_relaxed);
        commits_.store(0, std::memory_order_relaxed);
        waiting_.store(0, std::memory_order_relaxed);
        run_ = 0;
    }

    int channels() const noexcept { return channels_; }
    int capacity() const noexcept { return capacity_; }

    // ---- writer ----
    // Includes periods skipped for lack of space. Only the writer reads its private cursor.
    std::uint64_t produced() const noexcept { return writer_.written + writer_.skipped; }
    // Frames the writer may add now.
    int writable() const noexcept
    {
        const auto used = writer_.written - released_.load(std::memory_order_acquire);
        return capacity_ - static_cast<int>(used);
    }
    // Writes n frames of channel c at the write position (not visible until commit). n ≤ writable().
    void write(int c, const float* src, int n) noexcept
    {
        float* plane = planeOf(c);
        const auto at = static_cast<int>(writer_.written & mask_);
        const int first = std::min(n, capacity_ - at);
        std::memcpy(plane + at, src, sizeof(float) * static_cast<std::size_t>(first));
        std::memcpy(plane + at + capacity_, src, sizeof(float) * static_cast<std::size_t>(first));
        if (n > first)
        {
            std::memcpy(plane, src + first, sizeof(float) * static_cast<std::size_t>(n - first));
            std::memcpy(plane + capacity_, src + first, sizeof(float) * static_cast<std::size_t>(n - first));
        }
    }
    // Writes n frames of channel c scaled by a gain ramp from g0 to g1 (routing fades); g0 = g1 = 0 writes silence.
    void writeRamp(int c, const float* src, int n, float g0, float g1) noexcept
    {
        float* plane = planeOf(c);
        auto at = static_cast<int>(writer_.written & mask_);
        const float d = n > 0 ? (g1 - g0) / static_cast<float>(n) : 0.0f;
        float g = g0;
        for (int i = 0; i < n; ++i)
        {
            g += d;
            const float v = src != nullptr ? src[i] * g : 0.0f;
            plane[at] = v;
            plane[at + capacity_] = v;
            at = (at + 1) & static_cast<int>(mask_);
        }
    }
    // Writes n frames of channel c scaled per sample by gains[i] · scale (null gains means unity).
    // n ≤ writable(). A longer run could write past the plane.
    void writeScaled(int c, const float* src, const float* gains, float scale, int n) noexcept
    {
        float* plane = planeOf(c);
        const auto at = static_cast<int>(writer_.written & mask_);
        const int first = std::min(n, capacity_ - at);
        writeScaledRun(plane + at, src, gains, scale, first);
        writeScaledRun(plane, src + first, gains != nullptr ? gains + first : nullptr, scale, n - first);
    }
    // Publishes the n frames written to every channel, stamped with the writer's monotonic time.
    void commit(int n, std::int64_t stampNs, std::int64_t gapNs = kBurstGapNs) noexcept
    {
        // Commits less than gapNs apart belong to one burst (a late device thread reading several periods at once).
        const std::int64_t last = writer_.stampNs;
        run_ = stampNs - last < gapNs && commits_.load(std::memory_order_relaxed) > 0
                   ? std::min(capacity_, run_ + n)
                   : n;
        writer_.written += static_cast<std::uint64_t>(n);
        writer_.stampNs = stampNs;
        publish();
        if (run_ > maxCommit_.load(std::memory_order_relaxed))
            maxCommit_.store(run_, std::memory_order_relaxed);
        commits_.fetch_add(1, std::memory_order_relaxed);
    }

    // DDJ playback has no use for capture burst statistics. The master
    // never waits. Only an armed reader needs a wake syscall.
    void commitPlayback(int n, std::int64_t stampNs) noexcept
    {
        writer_.written += static_cast<std::uint64_t>(n);
        writer_.stampNs = stampNs;
        publish();
        if (waiting_.exchange(0, std::memory_order_acq_rel))
            base::os::wakeOne(waiting_);
    }

    // The writer had n frames but no room (the reader stalled): they are dropped, and counted, so that a model of
    // the writer's position (FillEstimator) can tell frames it never got from frames not yet produced.
    void skip(int n, std::int64_t stampNs) noexcept
    {
        writer_.skipped += static_cast<std::uint64_t>(n);
        writer_.stampNs = stampNs;
        publish();
    }

    // ---- single reader only, including the optional check before conversion ----
    std::uint64_t written() const noexcept { return published_.read().written; }

    // Arm before checking the position again. The exchanges on the same
    // word order us against a racing commit: either we see its frames or it
    // disarms the wait, including in the gap just before the kernel check.
    void waitForCommit(std::uint64_t seen, std::int64_t untilNs) const noexcept
    {
        waiting_.exchange(1, std::memory_order_acq_rel);
        if (written() == seen)
        {
            const auto left = untilNs - base::os::monotonicNs();
            if (left > 0)
                base::os::waitWhileEqual(waiting_, 1, left);
        }
        waiting_.store(0, std::memory_order_release);
    }

    std::uint64_t snapshot(std::int64_t& stampNs, std::uint64_t* skipped = nullptr) const noexcept
    {
        const auto& p = published_.read();
        stampNs = p.stampNs;
        if (skipped != nullptr)
            *skipped = p.skipped;
        return p.written;
    }
    // Pointer to frame `pos` of channel c. Frames [pos − kHistory, pos + capacity − kHistory) are contiguous around
    // it (a converter's filter reaches up to kHistory frames back).
    static constexpr int kHistory = 32;
    const float* at(int c, std::uint64_t pos) const noexcept
    {
        const auto i = (pos - static_cast<std::uint64_t>(kHistory)) & mask_;
        return planeOf(c) + static_cast<std::ptrdiff_t>(i) + kHistory;
    }
    // Frames before `oldest` may be overwritten from now on.
    void release(std::uint64_t oldest) noexcept { released_.store(oldest, std::memory_order_release); }
    std::uint64_t released() const noexcept { return released_.load(std::memory_order_relaxed); }

    // ---- diagnostics (any thread) ----
    std::int64_t lastCommitNs() const noexcept { return stampNs_.load(std::memory_order_relaxed); }
    // The largest burst: frames of commits within the configured gap (or the largest single commit).
    int maxCommit() const noexcept { return maxCommit_.load(std::memory_order_relaxed); }
    void clearMaxCommit() noexcept { maxCommit_.store(0, std::memory_order_relaxed); }
    std::uint64_t commits() const noexcept { return commits_.load(std::memory_order_relaxed); }

private:
    // The reader can keep using the last complete position if the writer is
    // preempted mid-commit. Only the metadata rotates, never the audio planes.
    struct Position
    {
        std::uint64_t written = 0, skipped = 0;
        std::int64_t stampNs = 0;
    };

    void publish() noexcept
    {
        published_.write() = writer_;
        published_.publish();
        stampNs_.store(writer_.stampNs, std::memory_order_relaxed);
    }

    // dst[i] and its mirror dst[i + capacity] = src[i] × (gains[i] × scale), i < n (one contiguous run of a plane),
    // four at a time: the same products as one at a time (on ARMv7 with FZ set, as on every DSP thread; see storeSum),
    // NaN payloads aside (ARMv7 NEON returns the default NaN, VFP the input's; a NaN stays a NaN).
    void writeScaledRun(float* dst, const float* src, const float* gains, float scale, int n) const noexcept
    {
        using base::simd::F32x4;
        const F32x4 s = F32x4::splat(scale);
        float* const mirror = dst + capacity_; // once: the stores could alias capacity_, which was re-read every 4
        const int body = n - n % 4;
        if (gains == nullptr)
        {
            for (int i = 0; i < body; i += 4)
            {
                const F32x4 v = F32x4::load(src + i) * s;
                v.store(dst + i);
                v.store(mirror + i);
            }
            for (int i = body; i < n; ++i)
                dst[i] = mirror[i] = src[i] * scale;
            return;
        }
        for (int i = 0; i < body; i += 4)
        {
            const F32x4 v = F32x4::load(src + i) * (F32x4::load(gains + i) * s);
            v.store(dst + i);
            v.store(mirror + i);
        }
        for (int i = body; i < n; ++i)
        {
            const float v = src[i] * (gains[i] * scale);
            dst[i] = v;
            mirror[i] = v;
        }
    }
    float* planeOf(int c) noexcept { return data_.data() + static_cast<std::size_t>(c) * 2u * static_cast<std::size_t>(capacity_); }
    const float* planeOf(int c) const noexcept
    {
        return data_.data() + static_cast<std::size_t>(c) * 2u * static_cast<std::size_t>(capacity_);
    }

    int channels_ = 0, capacity_ = 0;
    std::uint64_t mask_ = 0;
    std::vector<float> data_;
    alignas(64) base::rt::TripleBuffer<Position> published_;
    alignas(64) std::atomic<std::uint64_t> released_ {0};
    alignas(64) Position writer_;
    std::atomic<std::int64_t> stampNs_ {0};
    static constexpr std::int64_t kBurstGapNs = 1000000;
    int run_ = 0; // writer: frames of the current burst
    std::atomic<int> maxCommit_ {0};
    std::atomic<std::uint64_t> commits_ {0};
    mutable std::atomic<std::uint32_t> waiting_ {0}; // spare space on the writer cache line
    static_assert(std::atomic<std::uint64_t>::is_always_lock_free);
};
} // namespace audio::bridge

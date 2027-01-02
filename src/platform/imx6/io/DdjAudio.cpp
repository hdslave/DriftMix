#include "platform/imx6/io/DdjAudio.h"

#include "base/Compiler.h"
#include "base/Log.h"
#include "base/os/Time.h"
#include "base/rt/RealtimeContract.h"
#include "base/simd/F32x4.h"
#include "base/threads/Spawn.h"
#include "platform/imx6/io/DdjRefill.h"
#include "platform/shared/audio/PcmFormat.h"
#include "platform/shared/audio/PlanarBuffers.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/usbdevice_fs.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <new>

namespace platform::imx6::io
{
namespace
{
constexpr unsigned kIn = 0x82, kOut = 0x01;
// High-speed interval 2 gives one packet per 250 us. Smaller transfers
// reduce the bridge's period without shortening the worker's 8 ms runway.
constexpr int kPackets = 8;
constexpr int kDepth = 5;
static_assert(hal::kDdj1000PeriodsPerSecond * kPackets == 4000);
static_assert((kDepth - 1) * kPackets == 32);
constexpr int kMaxFrames = 12 * kPackets;
constexpr int kInBytes = 12 * 3, kOutBytes = 6 * 3;
constexpr int kMaxPacket = 1024; // endpoint descriptor
// usbfs clears and copies the full IN buffer on each completion, including packet padding.
// Allow 80 bytes beyond the largest valid 432-byte packet in a 4 KiB transfer.
constexpr int kReadPacket = 512;
static_assert(12 * kInBytes <= kReadPacket && kReadPacket <= kMaxPacket);
constexpr int kWindow = 2000 / kPackets; // half a second
constexpr int kWarmup = 128 / kPackets; // allow the clock 32 ms to start
constexpr int kNominalFrames = 22050;
constexpr int kTolerance = 32; // bridge tracking range plus packet-boundary jitter
constexpr int kTimeoutMs = 40;
constexpr std::int64_t kTimeoutNs = kTimeoutMs * 1'000'000LL;

struct Address
{
    int bus = 0, device = 0, speed = 0;
};

int number(const std::string& path, int radix = 10)
{
    std::ifstream file(path);
    int n = 0;
    if (radix == 16)
        file >> std::hex;
    return file >> n ? n : -1;
}

Address findDdj()
{
    Address found;
    constexpr auto root = "/sys/bus/usb/devices/";
    DIR* dir = ::opendir(root);
    if (! dir)
        return {};
    while (const auto* entry = ::readdir(dir))
    {
        const auto* name = entry->d_name;
        if (name[0] < '0' || name[0] > '9' || std::strchr(name, ':'))
            continue;
        const auto dirName = std::string(root) + name + "/";
        if (number(dirName + "idVendor", 16) != 0x2b73 || number(dirName + "idProduct", 16) != 0x0020)
            continue;
        const int bus = number(dirName + "busnum"), device = number(dirName + "devnum");
        if (bus < 1 || bus > 999 || device < 1 || device > 127)
            continue;
        if (found.bus != 0)
        {
            found = {}; // ambiguous: never choose between two connected sound cards with the same id
            break;
        }
        found = {bus, device, number(dirName + "speed")};
    }
    ::closedir(dir);
    return found;
}

// Check the opened node again, including the complete streaming alternate, before any write.
// The fixed format and implicit feedback are described in the public DDJ-1000 Linux capture notes.
bool matches(std::span<const std::uint8_t> bytes)
{
    if (bytes.size() < 27 || bytes[0] != 18 || bytes[1] != 1 || bytes[8] != 0x73 || bytes[9] != 0x2b ||
        bytes[10] != 0x20 || bytes[11] != 0 || bytes[17] != 1)
        return false;
    bytes = bytes.subspan(18);
    if (bytes[0] != 9 || bytes[1] != 2 || bytes.size() != std::size_t(bytes[2] | (bytes[3] << 8)))
        return false;
    bytes = bytes.subspan(9);
    bool idle = false, streaming = false, target = false, in = false, out = false;
    while (! bytes.empty())
    {
        const auto n = bytes.front();
        if (n < 2 || n > bytes.size() || bytes[1] == 1 || bytes[1] == 2)
            return false;
        if (bytes[1] == 4)
        {
            if (n < 9)
                return false;
            target = bytes[2] == 0 && bytes[3] == 1;
            if (bytes[2] == 0 && bytes[3] == 0)
            {
                if (idle || bytes[4] != 0)
                    return false;
                idle = true;
            }
            if (target)
            {
                if (streaming || bytes[4] != 2 || bytes[5] != 0xff)
                    return false;
                streaming = true;
            }
        }
        else if (target && bytes[1] == 5)
        {
            if (n < 7 || bytes[3] != 5 || (bytes[4] | (bytes[5] << 8)) != kMaxPacket || bytes[6] != 2)
                return false;
            if (bytes[2] == kIn && ! in)
                in = true;
            else if (bytes[2] == kOut && ! out)
                out = true;
            else
                return false;
        }
        bytes = bytes.subspan(n);
    }
    return idle && streaming && in && out;
}

// usbdevfs_urb ends with a variable-sized array. Both it and its buffer must keep their
// addresses until reap or close. The period thread never allocates or moves a transfer.
struct Transfer
{
    alignas(usbdevfs_urb) std::byte storage[sizeof(usbdevfs_urb) + kPackets * sizeof(usbdevfs_iso_packet_desc)] {};
    bool pending = false;

    // The request lives at the start of storage for the lifetime of this slot.
    Transfer() noexcept { ::new (storage) usbdevfs_urb {}; }
    usbdevfs_urb* urb() noexcept { return std::launder(reinterpret_cast<usbdevfs_urb*>(storage)); }

    void bind(unsigned ep, std::uint8_t* data) noexcept
    {
        auto& request = *urb();
        request.type = USBDEVFS_URB_TYPE_ISO;
        request.endpoint = ep;
        request.flags = USBDEVFS_URB_ISO_ASAP;
        request.buffer = data;
        request.number_of_packets = kPackets;
    }

    // Every submission supplies all eight packet lengths and the total.
    // Clear each packet's completion fields when writing its new length.
    void clearCompletion() noexcept
    {
        auto& request = *urb();
        request.status = request.error_count = request.actual_length = 0;
    }

    void packet(int i, unsigned length) noexcept
    {
        urb()->iso_frame_desc[i] = {length, 0, 0};
    }
};
} // namespace

// Four audible channels and a silent pair, all packed little-endian.
// No valid or replacement packet splits a frame. The unused pair in
// each zero-initialized transfer therefore stays silent across reuses.
void packDdjOutput(const hal::AudioIO& io, std::uint8_t* dst) noexcept
{
#if APP_SIMD_NEON
    using namespace base::simd;
    // Keep the channel pointers and length in registers across byte stores.
    const int frames = io.frames;
    const float* const src[] = {io.outputs[0], io.outputs[1], io.outputs[2], io.outputs[3]};
    // Zip master and cue separately, then strip each word's high byte.
    // The last four indices are out of range and write silence.
#if APP_SIMD_NEON_64
    const uint8x16_t layout = {0, 1, 2, 4, 5, 6, 8, 9, 10, 12, 13, 14, 16, 16, 16, 16};
#else
    const uint8x8_t first = {0, 1, 2, 4, 5, 6, 8, 9};
    const uint8x8_t last = {10, 12, 13, 14, 16, 16, 16, 16};
#endif
    const auto packFour = [&](int i) {
        auto* out = dst + i * kOutBytes;
        const auto words = [&](int c) {
            const auto x = F32x4::load(src[c] + i);
            // Use one absolute value for both the finite check and clipping.
            // Restore the sign after rounding the magnitude, ties away from zero.
            const auto magnitude = abs(x);
            const auto finite = lessThan(magnitude, F32x4::splat(std::numeric_limits<float>::infinity()));
            const auto bounded = select(finite, min(magnitude, F32x4::splat(1.0f)), F32x4::zero());
            const auto rounded = bounded * 8388607.0f + F32x4::splat(0.5f);
            return vcvtq_s32_f32(vbslq_f32(vdupq_n_u32(0x80000000u), x.v, rounded.v));
        };
        const auto master = vzipq_s32(words(0), words(1));
        const auto cue = vzipq_s32(words(2), words(3));
        const auto frame = [&](int32x4_t row) {
#if APP_SIMD_NEON_64
            vst1q_u8(out, vqtbl1q_u8(vreinterpretq_u8_s32(row), layout));
#else
            // Keep both table results in one vector for the 16-byte store.
            // The first lookup must not overwrite an input to the second.
            uint8x16_t packed;
            asm("vtbl.8 %e0, {%e1, %f1}, %P2\n\t"
                "vtbl.8 %f0, {%e1, %f1}, %P3"
                : "=&w"(packed) : "w"(row), "w"(first), "w"(last));
            vst1q_u8(out, packed);
#endif
            out += kOutBytes;
        };
        for (int j = 0; j < 2; ++j)
        {
            auto m = master.val[j];
            auto c = cue.val[j];
#if APP_SIMD_NEON_64
            frame(vcombine_s32(vget_low_s32(m), vget_low_s32(c)));
            frame(vcombine_s32(vget_high_s32(m), vget_high_s32(c)));
#else
            // [M0 M1] [C0 C1] becomes [M0 C0] [M1 C1] in place.
            asm("vswp %f0, %e1" : "+w"(m), "+w"(c));
            frame(m);
            frame(c);
#endif
        }
    };
    // End the last vector at the transfer boundary. A partial vector
    // rewrites up to three identical frames without reading past the input.
    if (frames >= 4)
    {
        int i = 0;
        for (; i + 4 <= frames; i += 4)
            packFour(i);
        if (i < frames)
            packFour(frames - 4);
        return;
    }
#endif
    for (int i = 0; i < io.frames; ++i)
    {
        for (auto* channel : io.outputs)
        {
            const float sample = channel[i];
            const auto s = static_cast<std::uint32_t>(shared::toS24(std::isfinite(sample) ? sample : 0.0f));
            *dst++ = static_cast<std::uint8_t>(s);
            *dst++ = static_cast<std::uint8_t>(s >> 8);
            *dst++ = static_cast<std::uint8_t>(s >> 16);
        }
        dst += 6;
    }
}

namespace
{
class DdjDevice final : public hal::AudioDevice
{
public:
    DdjDevice(int fd, const base::threads::ThreadMap& map, UsbIoctl usb) : fd_(fd), map_(map), usb_(usb) {}
    ~DdjDevice() override { stop(); }

    base::Result<void> configure()
    {
        for (int i = 0; i < kDepth; ++i)
            transfers_[i].bind(kIn, reads_[i].data());
        for (int i = 0; i < 2 * kDepth; ++i)
            transfers_[kDepth + i].bind(kOut, writes_[i].data());
        std::array<std::uint8_t, 4096> bytes {};
        const auto n = ::read(fd_, bytes.data(), bytes.size());
        if (n <= 0 || ! matches({bytes.data(), static_cast<std::size_t>(n)}))
            return base::Result<void>::failure("DDJ USB descriptors differ");
        if (usb_(fd_, USBDEVFS_CLAIMINTERFACE, &interface_) < 0)
            return base::Result<void>::failure("DDJ audio interface busy or unavailable", std::strerror(errno));
        claimed_ = true;
        usbdevfs_setinterface alt {0, 1};
        if (usb_(fd_, USBDEVFS_SETINTERFACE, &alt) < 0)
            return base::Result<void>::failure("DDJ audio alternate failed", std::strerror(errno));
        active_ = true;
        std::uint8_t rate[] = {0x44, 0xac, 0}; // 44100, SET_CUR on the clock source
        usbdevfs_ctrltransfer cur {0x22, 1, 0x0100, kIn, 3, 250, rate};
        const int result = usb_(fd_, USBDEVFS_CONTROL, &cur);
        if (result != 3)
            return base::Result<void>::failure("DDJ 44.1 kHz setup failed",
                                               result < 0 ? std::strerror(errno) : "short transfer");
        return {};
    }

    const hal::AudioDeviceInfo& info() const noexcept override { return info_; }
    const hal::AudioFormat& format() const noexcept override { return format_; }
    std::span<const hal::ChannelInfo> inputs() const noexcept override { return {}; }
    std::span<const hal::ChannelInfo> outputs() const noexcept override { return names_; }
    bool lost() const noexcept override { return lost_.load(); }
    hal::AudioStats stats() const noexcept override
    {
        // Report packet discontinuities as well as a terminal stream loss.
        return {periods_.load(), packetErrors_.load(std::memory_order_relaxed) + (lost() ? 1u : 0u)};
    }

    base::Result<void> start(hal::AudioCallback& callback) override
    {
        if (! active_ || thread_.joinable())
            return base::Result<void>::failure("DDJ audio is closed or running");
        callback.prepare(format_);
        buffers_.allocate(0, 4, kMaxFrames);
        auto t = base::threads::spawn(map_, base::threads::Role::UsbAudio, [this, &callback] { run(callback); });
        if (! t)
            return t.error();
        thread_ = std::move(t.value());
        return {};
    }

    void stop() override
    {
        quit_.store(true);
        if (thread_.joinable())
            thread_.join();
        if (fd_ < 0)
            return;
        if (active_)
            APP_LOG_INFO("audio", "DDJ USB %s detail=%d periods=%llu frames=%llu startup_silence=%d packet_errors=%llu",
                         reason_, detail_, static_cast<unsigned long long>(periods_.load()),
                         static_cast<unsigned long long>(framesSent_), warmup_,
                         static_cast<unsigned long long>(packetErrors_.load()));
        for (auto& t : transfers_)
            if (t.pending)
                usb_(fd_, USBDEVFS_DISCARDURB, t.urb());
        if (active_)
        {
            usbdevfs_setinterface alt {0, 0};
            usb_(fd_, USBDEVFS_SETINTERFACE, &alt);
            active_ = false;
        }
        if (claimed_)
            usb_(fd_, USBDEVFS_RELEASEINTERFACE, &interface_);
        ::close(fd_); // usbfs drops any remaining completions before the buffers can go
        fd_ = -1;
    }

private:
    // Worker diagnostics are read and logged only after the message thread has joined it.
    bool fail(const char* reason, int detail) noexcept
    {
        reason_ = reason;
        detail_ = detail;
        return false;
    }

    bool submit(Transfer& t) noexcept
    {
        t.pending = usb_(fd_, USBDEVFS_SUBMITURB, t.urb()) == 0;
        return t.pending || fail(t.urb()->endpoint == kIn ? "submit IN" : "submit OUT", errno);
    }

    bool receive(Transfer& t) noexcept
    {
        t.clearCompletion();
        t.urb()->buffer_length = kReadPacket * kPackets;
        for (int i = 0; i < kPackets; ++i)
            t.packet(i, kReadPacket);
        return submit(t);
    }

    bool silence(Transfer& t, int index) noexcept
    {
        // The buffers are zero until the first valid feedback block. 44100 / 4000 = 11 + 1/40.
        t.clearCompletion();
        int bytes = 0;
        for (int p = 0; p < kPackets; ++p)
        {
            const int length = (11 + ((index * kPackets + p + 1) % 40 == 0)) * kOutBytes;
            t.packet(p, length);
            bytes += length;
        }
        t.urb()->buffer_length = bytes;
        return submit(t);
    }

    bool prime() noexcept
    {
        // Queue silence before feedback arrives. Both endpoints share the same alternate.
        for (int i = 0; i < kDepth; ++i)
        {
            if (! receive(transfers_[i]) || ! silence(transfers_[kDepth + i], i))
                return false;
        }
        return true;
    }

    // IN and OUT completions can interleave or arrive in bursts. One clean
    // transfer in the same direction restores the single-packet allowance.
    bool packetsOk(bool input, int errors) noexcept
    {
        bool& previous = input ? lastInBad_ : lastOutBad_;
        if (errors)
            packetErrors_.fetch_add(static_cast<unsigned>(errors), std::memory_order_relaxed);
        if (errors > 1 || (errors && previous))
            return fail(input ? "repeated IN packet faults" : "repeated OUT packet faults", errors);
        previous = errors != 0;
        return true;
    }

    bool playback(Transfer& input, hal::AudioCallback& callback) noexcept
    {
        // Each 12-channel capture frame clocks one 6-channel playback frame. Capture
        // samples never enter the mixer. Preserve the individual packet lengths.
        Transfer* output = nullptr;
        for (int i = kDepth; i < static_cast<int>(transfers_.size()); ++i)
            if (! transfers_[i].pending && &transfers_[i] != held_)
            {
                output = &transfers_[i];
                break;
            }
        if (! output)
            return fail("no free OUT transfer", 0);
        output->clearCompletion();
        // Keep the descriptor base local while accumulating the frame count.
        // An empty warmup packet sends this transfer through silence() instead.
        const auto& feedback = *input.urb();
        auto* const packets = output->urb()->iso_frame_desc;
        bool empty = false;
        int frames = 0, errors = 0, received = 0;
        for (int i = 0; i < kPackets; ++i)
        {
            const auto& packet = feedback.iso_frame_desc[i];
            const unsigned bytes = packet.actual_length;
            if (bytes > packet.length)
                return fail("oversize feedback", static_cast<int>(bytes));
            received += static_cast<int>(bytes);
            if (! packet.status && bytes == 0 && framesSent_ == 0 && ! held_)
            {
                if (warmup_ >= kWarmup)
                    return fail("feedback clock did not start", warmup_);
                empty = true;
                continue;
            }
            int n = static_cast<int>(bytes / kInBytes);
            if (packet.status || bytes % kInBytes || n < 10 || n > 12)
            {
                // Only the frame count is consumed. Reconstruct one interval at
                // 44.1 kHz and keep the surrounding valid feedback untouched.
                ++errors;
                n = 11 + ((windowPeriods_ * kPackets + i + 1) % 40 == 0);
            }
            frames += n;
            packets[i] = {static_cast<unsigned>(n * kOutBytes), 0, 0};
        }
        output->urb()->buffer_length = frames * kOutBytes;
        if (! errors && feedback.actual_length != received)
            errors = 1;
        if (! packetsOk(true, std::max(errors, feedback.error_count)))
            return false;
        // An unchanging 11 frames per packet looks legal but would run at 44,000 Hz.
        // Reject it during bridge priming, before silently drifting or overrunning the ring.
        if (! empty)
        {
            windowFrames_ += frames;
            if (++windowPeriods_ == kWindow)
            {
                if (std::abs(windowFrames_ - kNominalFrames) > kTolerance)
                    return fail("clock frames per half second", windowFrames_);
                windowFrames_ = windowPeriods_ = 0;
            }
        }
        if (! receive(input))
            return false;
        if (empty)
            return silence(*output, kDepth + warmup_++);
        const auto wake = base::os::monotonicNs();
        // Refill the input endpoint first. A short master ring can use one
        // of the four queued intervals to finish a render. Always submit the
        // older transfer first, even if it is still short. No sleep or retry.
        if (held_ && ! submitHeld(callback))
            return false;
        if (callback.deferPlayback(frames))
        {
            held_ = output;
            heldFrames_ = frames;
            refill_.start(wake);
            return true;
        }
        return render(*output, frames, wake, callback);
    }

    bool submitHeld(hal::AudioCallback& callback) noexcept
    {
        auto& output = *held_;
        held_ = nullptr;
        return render(output, heldFrames_, refill_.wakeNs(), callback);
    }

    bool waitForWriter(hal::AudioCallback& callback) noexcept
    {
        refill_.markWriterWait();
        return callback.waitForPlayback(heldFrames_, refill_.lastNs());
    }

    bool refillIfReady(hal::AudioCallback& callback) noexcept
    {
        return ! held_ || callback.deferPlayback(heldFrames_) || submitHeld(callback);
    }

    bool render(Transfer& output, int frames, std::int64_t wake, hal::AudioCallback& callback) noexcept
    {
        const auto period = periods_.load(std::memory_order_relaxed);
        auto io = buffers_.io(period, wake);
        io.frames = frames;
        callback.process(io);
        packDdjOutput(io, static_cast<std::uint8_t*>(output.urb()->buffer));
        if (! submit(output))
            return false;
        framesSent_ += static_cast<unsigned>(frames);
        periods_.store(period + 1, std::memory_order_relaxed);
        return true;
    }

    // A readiness notification can race a nonblocking reap. A stream of stale events
    // must not spin forever at USB-audio priority, even when poll keeps waking.
    APP_COLD bool retry(hal::AudioCallback& callback) noexcept
    {
        const auto now = base::os::monotonicNs();
        const auto since = stalledSince_;
        const bool repeated = since != 0;
        if (! repeated)
            stalledSince_ = now;
        else if (now - stalledSince_ >= kTimeoutNs)
            return fail("no completions", 0);

        // A signal or stale readiness can keep ppoll from ever timing out.
        // If the master caught up, use this wake before backing off. Sending
        // the held OUT does not count as a USB completion for the watchdog.
        std::int64_t wait = repeated ? 1'000'000 : 0;
        if (held_ && refill_.nextNs())
        {
            if (! callback.deferPlayback(heldFrames_))
                return submitHeld(callback);
            if (! repeated && refill_.canWaitForWriter(now))
            {
                const bool ready = waitForWriter(callback);
                if (quit_.load())
                    return false;
                if (ready)
                    return submitHeld(callback);
            }
            wait = refill_.retryDelayNs(now, since);
        }
        if (wait > 0)
        {
            wait = std::min(wait, kTimeoutNs - (now - stalledSince_));
            const timespec delay {0, static_cast<long>(wait)};
            ::ppoll(nullptr, 0, &delay, nullptr);
        }
        return true;
    }

    bool reap(hal::AudioCallback& callback, bool& received) noexcept
    {
        void* done = nullptr;
        if (usb_(fd_, USBDEVFS_REAPURBNDELAY, &done) < 0)
        {
            if (errno != EAGAIN && errno != EINTR)
                return fail("reap", errno);
            return true; // service checks for progress after the first reap
        }
        received = true;
        stalledSince_ = 0;
        for (auto& t : transfers_)
        {
            const auto& request = *t.urb();
            if (done != &request || ! t.pending)
                continue;
            t.pending = false;
            if (request.status)
                return fail("transfer", request.status);
            if (request.actual_length < 0 || request.actual_length > request.buffer_length ||
                request.error_count < 0 || request.error_count > kPackets)
                return fail("invalid transfer", request.actual_length);
            if (request.endpoint == kIn)
                return playback(t, callback);
            // An OUT packet already missed its deadline. Never replay old
            // samples. The next scheduled packet continues on the same clock.
            int errors = 0;
            for (int i = 0; i < kPackets; ++i)
            {
                const auto& packet = request.iso_frame_desc[i];
                if (packet.actual_length > packet.length)
                    return fail("oversize OUT", static_cast<int>(packet.actual_length));
                if (packet.status || packet.actual_length != packet.length)
                    ++errors;
            }
            if (! errors && request.actual_length != request.buffer_length)
                errors = 1;
            if (! packetsOk(false, std::max(errors, request.error_count)))
                return false;
            // An OUT completion can arrive after the master caught up but
            // before the next IN. Refill now if ready, using the original
            // feedback and timestamp. Only the next IN can force a short read.
            return refillIfReady(callback);
        }
        return fail("unknown completion", 0);
    }

    // Deal with poll interruptions separately from a failed OUT submission.
    bool service(hal::AudioCallback& callback, const pollfd& fd, int result) noexcept
    {
        if (quit_.load())
            return false;
        if (result < 0 && errno == EINTR)
            return retry(callback);
        if (result <= 0 || (fd.revents & (POLLERR | POLLHUP | POLLNVAL)))
            return fail(result == 0 ? "timeout" : "poll", result < 0 ? errno : fd.revents);

        // The endpoints usually complete together. Try the second completion
        // without a second poll, then return to the blocking wait.
        bool received = false;
        if (! reap(callback, received))
            return false;
        // Unwind the reap before retrying. Only an empty first reap counts
        // as stalled, never the speculative second one.
        if (! received)
            return retry(callback);
        return quit_.load() || reap(callback, received);
    }

    bool waitForUsb(hal::AudioCallback& callback) noexcept
    {
        pollfd fd {fd_, POLLOUT, 0};
        // Steady playback takes one poll and no additional clock reads.
        if (! held_ && ! stalledSince_)
            return service(callback, fd, ::poll(&fd, 1, kTimeoutMs));

        auto now = base::os::monotonicNs();
        // If both endpoints are quiet, a timer may sleep through the
        // master write. Drain ready completions before arming. On a writer
        // wake, submit the oldest period first, just as in retry().
        if (held_ && ! stalledSince_ && refill_.canWaitForWriter(now))
        {
            const int pending = ::poll(&fd, 1, 0);
            if (pending != 0 || quit_.load())
                return service(callback, fd, pending);
            const bool ready = waitForWriter(callback);
            if (quit_.load())
                return false;
            if (ready)
                return submitHeld(callback);
            now = base::os::monotonicNs();
        }
        // A short backoff can run past a whole USB packet. Reuse the wait
        // clock to catch a ready master before another blocking poll.
        if (held_ && refill_.resume(now) && ! quit_.load() && ! callback.deferPlayback(heldFrames_))
            return submitHeld(callback);
        const auto timeout = (stalledSince_ ? stalledSince_ : now) + kTimeoutNs;
        // At most two timed checks per held transfer. Let real completions
        // interrupt the wait, even if a check is already due.
        for (;;)
        {
            const auto check = held_ ? refill_.nextNs() : 0;
            const auto until = check ? std::min(check, timeout) : timeout;
            const auto left = std::max<std::int64_t>(0, until - now);
            const timespec delay {0, static_cast<long>(left)};
            const int result = ::ppoll(&fd, 1, &delay, nullptr);
            if (result != 0 || until == timeout || quit_.load())
                return service(callback, fd, result);

            now = base::os::monotonicNs();
            if (now >= timeout)
                return fail("timeout", 0);
            if (refill_.takeDue(now) && ! refillIfReady(callback))
                return false;
            now = base::os::monotonicNs();
        }
    }

    void run(hal::AudioCallback& callback) noexcept
    {
        const base::rt::ScopedRealtimeThread guard;
        if (prime())
            while (! quit_.load() && waitForUsb(callback)) {}
        if (! quit_.load())
        {
            lost_.store(true);
            callback.stopped();
        }
    }

    int fd_;
    const base::threads::ThreadMap& map_;
    UsbIoctl usb_;
    unsigned interface_ = 0;
    bool claimed_ = false, active_ = false;
    const hal::AudioDeviceInfo info_ = ddjInfo();
    const hal::AudioFormat format_ {44100, kMaxFrames, kDepth, 0, 4, hal::SampleFormat::S24_3LE};
    const std::array<hal::ChannelInfo, 4> names_ {{{"MASTER L"}, {"MASTER R"}, {"CUE L"}, {"CUE R"}}};
    base::os::Thread thread_;
    std::atomic<bool> quit_ {false}, lost_ {false};
    std::atomic<std::uint64_t> periods_ {0}, packetErrors_ {0};
    bool lastInBad_ = false, lastOutBad_ = false;
    const char* reason_ = "stopped";
    int detail_ = 0, warmup_ = 0;
    int windowFrames_ = 0, windowPeriods_ = 0;
    std::int64_t stalledSince_ = 0;
    std::uint64_t framesSent_ = 0;
    Transfer* held_ = nullptr; // worker only, packet lengths set but not submitted
    int heldFrames_ = 0;
    DdjRefill refill_;
    shared::PlanarBuffers buffers_;
    std::array<Transfer, 3 * kDepth> transfers_ {};
    std::array<std::array<std::uint8_t, kPackets * kReadPacket>, kDepth> reads_ {};
    std::array<std::array<std::uint8_t, kMaxFrames * kOutBytes>, 2 * kDepth> writes_ {};
};
} // namespace

bool ddjPresent() { return findDdj().bus != 0; }

hal::AudioDeviceInfo ddjInfo()
{
    return {hal::kDdj1000AudioId, "DDJ-1000 USB (TEST)", hal::AudioDeviceKind::Usb,
            {{44100, 0, 4, {hal::SampleFormat::S24_3LE}}}, false};
}

DdjResult adoptDdj(int fd, const base::threads::ThreadMap& map, UsbIoctl usb)
{
    auto device = std::make_unique<DdjDevice>(fd, map, usb);
    if (auto configured = device->configure(); ! configured)
        return configured.error();
    return std::unique_ptr<hal::AudioDevice>(std::move(device));
}

DdjResult openDdj(const hal::AudioRequest& request, const base::threads::ThreadMap& map)
{
    if (request.id != hal::kDdj1000AudioId || ! request.secondary || request.rate != 44100 ||
        request.inputChannels > 0 || (request.outputChannels != -1 && request.outputChannels != 4))
        return DdjResult::failure("DDJ requires secondary 44.1 kHz playback");
    const auto a = findDdj();
    if (! a.bus || a.speed != 480)
        return DdjResult::failure("DDJ requires one high-speed USB connection");
    char path[64];
    for (int kind = 0; kind < 2; ++kind)
    {
        if (kind == 0)
            std::snprintf(path, sizeof path, "/dev/bus/usb/%03d/%03d", a.bus, a.device);
        else
            std::snprintf(path, sizeof path, "/dev/usbdev%d.%d", a.bus, a.device);
        struct stat st {};
        const auto expected = makedev(189, (a.bus - 1) * 128 + a.device - 1);
        if (::stat(path, &st) != 0 || ! S_ISCHR(st.st_mode) || st.st_rdev != expected)
            continue;
        const int fd = ::open(path, O_RDWR | O_NOFOLLOW | O_CLOEXEC);
        if (fd < 0)
            return DdjResult::failure("DDJ USB open failed", std::strerror(errno));
        if (::fstat(fd, &st) != 0 || ! S_ISCHR(st.st_mode) || st.st_rdev != expected)
        {
            ::close(fd);
            return DdjResult::failure("DDJ USB device changed", path);
        }
        APP_LOG_INFO("audio", "DDJ USB %s speed=%d", path, a.speed);
        return adoptDdj(fd, map, [](int handle, unsigned long cmd, void* arg) noexcept {
            return ::ioctl(handle, cmd, arg);
        });
    }
    return DdjResult::failure("DDJ USB device node missing", path);
}
} // namespace platform::imx6::io

// Synthetic descriptors and usbfs completions. Exercise the actual playback worker on a socket.
#include "base/os/Time.h"
#include "platform/imx6/io/DdjAudio.h"
#include "platform/imx6/io/DdjDisplay.h"
#include "platform/imx6/io/DdjRefill.h"
#include "platform/shared/audio/PcmFormat.h"

#include <catch_amalgamated.hpp>

#include <linux/usbdevice_fs.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <limits>

namespace
{
namespace io = platform::imx6::io;
constexpr std::uint8_t descriptors[] = {
    18, 1, 0, 2, 0, 0, 0, 64, 0x73, 0x2b, 0x20, 0, 1, 0, 1, 2, 3, 1,
    9, 2, 41, 0, 1, 1, 0, 0xc0, 0,
    9, 4, 0, 0, 0, 0xff, 0, 0, 0,
    9, 4, 0, 1, 2, 0xff, 0, 0, 0,
    7, 5, 1, 5, 0, 4, 2,
    7, 5, 0x82, 5, 0, 4, 2};

float ramp(int frame)
{
    return static_cast<float>((frame * 7919) % 65537 - 32768) / 30000.0f;
}

struct Source final : hal::AudioCallback
{
    int channels = 0, frames = 0;
    bool hold = false, orderOk = true;
    const bool* masterReady = nullptr;
    bool recoverInGap = false, signalWriter = false;
    mutable int checks = 0, waits = 0;
    mutable std::int64_t deadline = 0;
    std::uint64_t next = 0;
    std::int64_t last = 0;
    bool deferPlayback(int) const noexcept override
    {
        if (! hold || next < 98 || next >= 103)
            return false;
        ++checks;
        return (! masterReady || ! *masterReady) && (! recoverInGap || (checks + (signalWriter ? waits : 0)) % 3 != 0);
    }
    bool waitForPlayback(int n, std::int64_t untilNs) const noexcept override
    {
        ++waits;
        deadline = untilNs;
        return signalWriter || hal::AudioCallback::waitForPlayback(n, untilNs);
    }
    std::atomic<bool> ended {false};
    void prepare(const hal::AudioFormat& f) override { channels = f.outputChannels; }
    void process(const hal::AudioIO& b) noexcept override
    {
        orderOk &= b.periodIndex == next++ && b.wakeNs >= last;
        last = b.wakeNs;
        // The fourth channel changes at every frame, including across packet and transfer boundaries.
        constexpr float cueRight[] = {-0.5f, std::numeric_limits<float>::quiet_NaN(), 1.0f,
                                      std::numeric_limits<float>::infinity(), -1.5f};
        for (int i = 0; i < b.frames; ++i)
        {
            b.outputs[0][i] = ramp(frames);
            b.outputs[1][i] = -1.0f;
            b.outputs[2][i] = 0.5f;
            b.outputs[3][i] = cueRight[frames++ % 5];
        }
    }
    void stopped() noexcept override { ended = true; }
};

struct Bus
{
    enum Fault
    {
        None, Busy, Rate, Submit, Short, Packet, Silent, Warmup, ShortOut, TotalOut, TotalIn,
        WrongRate, Stale, Interrupted, Split, Reordered, LossAfterStart, Alt, Stop,
        OneShortIn, OneBadIn, OneShortOut, OneBadOut, Separated, TwoIn, Hold, Refill, Quiet, Resume, Sweep
    } fault = None;
    int retries = 0, readBytes = 0, maxWrite = 0, checkedFrames = 0;
    std::atomic<bool> primed {false};
    bool ok = true;
    int claims = 0, alt = 0, sets = 0, releases = 0, cancelled = 0, sent = 0, packets = 0, completions = 0;
    std::array<usbdevfs_urb*, 16> queue {};
    int count = 0, feedback = 0, maxAhead = 0;
    int refills = 0;
    bool masterReady = false, waiting = false, staleInGap = false;
    static inline Bus* bus = nullptr;
    base::threads::ThreadMap map = base::threads::desktopThreadMap();

    io::DdjResult open(std::span<const std::uint8_t> bytes = descriptors)
    {
        int fds[2];
        REQUIRE(::socketpair(AF_UNIX, SOCK_SEQPACKET, 0, fds) == 0);
        REQUIRE(::write(fds[0], bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size()));
        bus = this;
        sender = fds[0];
        worker = fds[1];
        return io::adoptDdj(fds[1], map, [](int, unsigned long cmd, void* data) noexcept {
            return bus->handle(cmd, data);
        });
    }
    int sender = -1, worker = -1;
    ~Bus() { if (sender >= 0) ::close(sender); }

    int handle(unsigned long cmd, void* data) noexcept
    {
        if (cmd == USBDEVFS_CLAIMINTERFACE || cmd == USBDEVFS_RELEASEINTERFACE)
        {
            ok &= *static_cast<unsigned*>(data) == 0 && alt == 0;
            if (cmd == USBDEVFS_RELEASEINTERFACE)
                ++releases;
            else
            {
                ++claims;
                if (fault == Busy)
                    return -1;
            }
        }
        else if (cmd == USBDEVFS_SETINTERFACE)
        {
            auto& a = *static_cast<usbdevfs_setinterface*>(data);
            ok &= a.interface == 0 && a.altsetting == static_cast<unsigned>(1 - alt) && claims == 1;
            if (fault == Alt)
                return -1;
            alt = a.altsetting;
            ++sets;
        }
        else if (cmd == USBDEVFS_CONTROL)
        {
            auto& c = *static_cast<usbdevfs_ctrltransfer*>(data);
            auto* rate = static_cast<unsigned char*>(c.data);
            ok &= alt == 1 && c.bRequestType == 0x22 && c.bRequest == 1 && c.wValue == 0x100 &&
                  c.wIndex == 0x82 && c.wLength == 3 && rate[0] == 0x44 && rate[1] == 0xac && rate[2] == 0;
            return fault == Rate ? 2 : 3;
        }
        else if (cmd == USBDEVFS_SUBMITURB)
        {
            if (fault == Submit && count == 3)
                return -1;
            auto* u = static_cast<usbdevfs_urb*>(data);
            if (count >= 16 || u->number_of_packets != 8 || (u->endpoint != 1 && u->endpoint != 0x82))
            {
                ok = false;
                return -1;
            }
            ok &= u->type == USBDEVFS_URB_TYPE_ISO && u->flags == USBDEVFS_URB_ISO_ASAP && alt == 1;
            // Reused transfers must not carry any previous completion into the next submission.
            ok &= u->status == 0 && u->error_count == 0 && u->actual_length == 0;
            int packetBytes = 0;
            for (int p = 0; p < 8; ++p)
            {
                const auto& packet = u->iso_frame_desc[p];
                ok &= packet.length != 0 && packet.actual_length == 0 && packet.status == 0;
                packetBytes += static_cast<int>(packet.length);
            }
            ok &= u->buffer_length == packetBytes;
            for (int i = 0; i < count; ++i)
                ok &= queue[i] != u;
            queue[count++] = u;
            if (count == 10)
                primed = true;
            if (u->endpoint == 1)
            {
                if (fault == Resume && waiting)
                {
                    // Restore POLLOUT once the worker has submitted the held transfer.
                    std::array<char, 1024> block {};
                    while (::recv(sender, block.data(), block.size(), MSG_DONTWAIT) > 0) {}
                    ok &= errno == EAGAIN;
                    waiting = false;
                    ++refills;
                }
                maxWrite = std::max(maxWrite, u->buffer_length);
                auto* bytes = static_cast<const std::uint8_t*>(u->buffer);
                if (sent++ < (fault == Warmup ? 6 : 5) || fault == Silent)
                    ok &= std::all_of(bytes, bytes + u->buffer_length, [](auto c) { return c == 0; });
                else
                {
                    std::uint8_t sample[] = {255,255,127, 1,0,128, 0,0,64, 0,0,0, 0,0,0, 0,0,0};
                    constexpr unsigned right[] = {0xc00000, 0, 0x7fffff, 0, 0x800001};
                    int len = 0;
                    for (int p = 0; p < 8; ++p)
                    {
                        const int n = framesAt(packets++);
                        ok &= u->iso_frame_desc[p].length == static_cast<unsigned>(n * 18);
                        len += n * 18;
                    }
                    ok &= u->buffer_length == len;
                    for (int off = 0; off < len; off += 18)
                    {
                        const auto left = static_cast<std::uint32_t>(platform::shared::toS24(ramp(checkedFrames)));
                        for (int j = 0; j < 3; ++j)
                            sample[j] = static_cast<std::uint8_t>(left >> (8 * j));
                        const auto cue = right[checkedFrames++ % 5];
                        for (int j = 0; j < 3; ++j)
                            sample[9 + j] = static_cast<std::uint8_t>(cue >> (8 * j));
                        ok &= std::equal(std::begin(sample), std::end(sample), bytes + off);
                    }
                }
            }
        }
        else if (cmd == USBDEVFS_REAPURBNDELAY)
        {
            if (fault == Split && (retries++ & 1))
            {
                errno = EAGAIN;
                return -1;
            }
            if (fault == Stale || fault == Stop || (staleInGap && waiting) || (fault == Interrupted && retries < 2))
            {
                errno = ++retries == 1 ? EINTR : EAGAIN;
                return -1;
            }
            if (! count || completions++ == (fault == Warmup ? 1002 : 1000))
            {
                errno = ENODEV;
                return -1;
            }
            // Let the five already queued output completions arrive in a burst.
            int at = 0;
            if (fault == Reordered && completions <= 5)
                while (at + 1 < count && queue[at]->endpoint != 1)
                    ++at;
            auto* u = queue[at];
            for (int i = at + 1; i < count; ++i)
                queue[i - 1] = queue[i];
            --count;
            *static_cast<void**>(data) = u;
            if (u->endpoint == 0x82)
            {
                readBytes += u->buffer_length;
                masterReady = false;
                const bool trackFeedback = fault == Hold || fault == Refill || fault == Quiet || fault == Resume;
                for (int p = 0; p < 8; ++p)
                {
                    ok &= u->iso_frame_desc[p].length >= 432 && u->iso_frame_desc[p].length <= 1024;
                    u->iso_frame_desc[p].actual_length = framesAt((trackFeedback ? feedback : packets) + p) * 36;
                }
                if (trackFeedback)
                {
                    maxAhead = std::max(maxAhead, feedback - packets);
                    feedback += 8;
                }
                if (fault == Silent || (fault == Warmup && completions == 1) ||
                    (fault == LossAfterStart && completions > 1))
                    u->iso_frame_desc[0].actual_length = 0;
                if (fault == Short)
                    u->iso_frame_desc[5].actual_length = 395;
                if (fault == Packet)
                    u->iso_frame_desc[6].status = 1;
                if ((fault == OneShortIn && packets == 32) ||
                    (fault == Separated && (packets == 32 || packets == 64)))
                    u->iso_frame_desc[7].actual_length = 395; // includes a 12-frame interval
                if (fault == OneBadIn && packets == 32)
                {
                    u->iso_frame_desc[7].actual_length = 0;
                    u->iso_frame_desc[7].status = 1;
                    u->error_count = 1; // aggregate and descriptor refer to the same fault
                }
                if (fault == TwoIn)
                    u->iso_frame_desc[4].status = u->iso_frame_desc[5].status = 1;
            }
            else
            {
                if (fault == Refill && feedback > packets)
                {
                    masterReady = true;
                    ++refills;
                }
                if ((fault == Quiet || fault == Resume) && feedback > packets)
                {
                    // Only the writer or a timed check can rescue this transfer.
                    // Either suppress POLLOUT or leave it set with nothing to reap.
                    waiting = true;
                    if (! staleInGap)
                    {
                        std::array<char, 1024> block {};
                        while (::send(worker, block.data(), block.size(), MSG_DONTWAIT) > 0) {}
                        ok &= errno == EAGAIN;
                    }
                }
                for (int p = 0; p < 8; ++p)
                    u->iso_frame_desc[p].actual_length = u->iso_frame_desc[p].length;
                if (fault == ShortOut || (fault == OneShortOut && completions == 8))
                    --u->iso_frame_desc[7].actual_length;
                if (fault == OneBadOut && completions == 8)
                    u->iso_frame_desc[3].status = 1;
            }
            u->actual_length = 0;
            for (int p = 0; p < 8; ++p)
                u->actual_length += u->iso_frame_desc[p].actual_length;
            if ((fault == TotalIn && u->endpoint == 0x82) || (fault == TotalOut && u->endpoint == 1))
                --u->actual_length;
        }
        else if (cmd == USBDEVFS_DISCARDURB)
        {
            auto i = std::find(queue.begin(), queue.begin() + count, data);
            if (i == queue.begin() + count || alt != 1)
                ok = false;
            else
                *i = nullptr;
            ++cancelled;
        }
        else
            ok = false;
        return 0;
    }

    int framesAt(int p) const
    {
        if (fault == Sweep)
        {
            // Exercise every 80..96-frame transfer and each tail length. Alternate
            // short and long so the half-second clock stays inside its tolerance.
            constexpr int totals[] = {80, 96, 81, 95, 82, 94, 83, 93, 84, 92,
                                      85, 91, 86, 90, 87, 89, 88, 89, 89, 90};
            const int frames = totals[(p / 8) % 20]; // 1,764 frames in 20 transfers
            return frames / 8 + (p % 8 < frames % 8);
        }
        if (fault == WrongRate)
            return 11;
        if (p == 2 || p == 3)
            return p == 2 ? 10 : 12;
        return p % 40 == 39 ? 12 : 11;
    }
};
} // namespace

TEST_CASE("DDJ: restrict audio setup to the expected interface and release on errors", "[ddj-audio]")
{
    Bus b;
    SECTION("other product") { auto bytes = std::to_array(descriptors); bytes[10]++; CHECK_FALSE(b.open(bytes)); }
    SECTION("wrong interval") { auto bytes = std::to_array(descriptors); bytes.back()++; CHECK_FALSE(b.open(bytes)); }
    SECTION("truncated") { CHECK_FALSE(b.open(std::span(descriptors).first(52))); }
    SECTION("invalid descriptor length") { auto bytes = std::to_array(descriptors); bytes[36] = 0; CHECK_FALSE(b.open(bytes)); }
    SECTION("duplicate idle alternate")
    {
        auto bytes = std::to_array(descriptors);
        std::array<std::uint8_t, sizeof(descriptors) + 9> extra {};
        std::copy(bytes.begin(), bytes.end(), extra.begin());
        std::copy_n(bytes.begin() + 27, 9, extra.begin() + bytes.size());
        extra[20] += 9;
        CHECK_FALSE(b.open(extra));
    }
    SECTION("alternate fails") { b.fault = Bus::Alt; CHECK_FALSE(b.open()); }
    SECTION("claimed by kernel") { b.fault = Bus::Busy; CHECK_FALSE(b.open()); }
    SECTION("short control write") { b.fault = Bus::Rate; CHECK_FALSE(b.open()); }
    CHECK(b.ok);
    CHECK(b.claims == (b.fault == Bus::None ? 0 : 1));
    CHECK(b.sets == (b.fault == Bus::Rate ? 2 : 0));
    CHECK(b.releases == (b.fault == Bus::Rate || b.fault == Bus::Alt ? 1 : 0));
    CHECK(b.alt == 0);
}

TEST_CASE("DDJ: the last four samples stay inside the transfer", "[ddj-audio]")
{
    std::array<std::array<float, 96>, 4> signals {};
    std::array<float*, 4> channels {};
    for (std::size_t c = 0; c < channels.size(); ++c)
    {
        for (std::size_t i = 0; i < signals[c].size(); ++i)
            signals[c][i] = ramp(static_cast<int>(i + 97 * c));
        channels[c] = signals[c].data();
    }
    // Include the scalar fallback and every overlap of the final vector.
    for (int n = 0; n <= 96; ++n)
    {
        CAPTURE(n);
        std::array<std::uint8_t, 96 * 18 + 128> actual;
        actual.fill(0xa5);
        std::fill_n(actual.begin() + 64, n * 18, 0);
        auto expected = actual;
        for (int i = 0; i < n; ++i)
            for (std::size_t c = 0; c < channels.size(); ++c)
            {
                const auto sample = static_cast<std::uint32_t>(platform::shared::toS24(channels[c][i]));
                const auto offset = 64 + static_cast<std::size_t>(i) * 18 + c * 3;
                for (unsigned j = 0; j < 3; ++j)
                    expected[offset + j] = static_cast<std::uint8_t>(sample >> (8 * j));
            }
        io::packDdjOutput({{}, channels, n}, actual.data() + 64);
        CHECK(actual == expected);
    }
}

TEST_CASE("DDJ: feedback clocks six packed channels, the third pair stays silent", "[ddj-audio]")
{
    Bus b;
    Source audio;
    SECTION("one second then unplug") {}
    SECTION("all valid transfer lengths across buffer reuse") { b.fault = Bus::Sweep; }
    SECTION("short master holds at most one transfer across packet size changes") { b.fault = Bus::Hold; }
    SECTION("master catches up on OUT before the next feedback") { b.fault = Bus::Refill; }
    SECTION("five paired completions followed by quiet intervals")
    {
        b.fault = Bus::Resume;
        SECTION("timer fallback") {}
        SECTION("writer publishes while USB stays quiet") { audio.signalWriter = true; }
    }
    SECTION("OUT burst before IN feedback") { b.fault = Bus::Reordered; }
    SECTION("only one completion ready per poll") { b.fault = Bus::Split; }
    SECTION("transient interruptions") { b.fault = Bus::Interrupted; }
    SECTION("empty packet before the clock starts") { b.fault = Bus::Warmup; }
    SECTION("clock never starts") { b.fault = Bus::Silent; }
    SECTION("one short feedback packet") { b.fault = Bus::OneShortIn; }
    SECTION("one missed feedback packet") { b.fault = Bus::OneBadIn; }
    SECTION("one short output packet") { b.fault = Bus::OneShortOut; }
    SECTION("one failed output packet") { b.fault = Bus::OneBadOut; }
    SECTION("two faults with clean feedback in between") { b.fault = Bus::Separated; }
    SECTION("queue failure") { b.fault = Bus::Submit; }
    audio.recoverInGap = b.fault == Bus::Resume;
    audio.hold = b.fault == Bus::Hold || b.fault == Bus::Refill || audio.recoverInGap;
    audio.masterReady = &b.masterReady;
    auto d = b.open();
    REQUIRE(d);
    auto& device = *d.value();
    REQUIRE_FALSE(device.info().canBeMaster);
    CHECK(device.inputs().empty());
    CHECK(device.outputs().size() == 4);
    CHECK(device.format().periodFrames == 96);
    CHECK(device.format().periods == 5);
    REQUIRE(device.start(audio));
    for (int n = 0; n < 1000 && ! audio.ended; ++n)
        base::os::sleepForNs(1'000'000);
    device.stop();
    device.stop();
    REQUIRE(audio.ended.load());
    CHECK(device.lost());
    CHECK(b.ok);
    CHECK(audio.channels == 4);
    CHECK(audio.orderOk);
    if (b.fault == Bus::Hold)
        CHECK(b.maxAhead == 8);
    if (b.fault == Bus::Resume)
    {
        CHECK(audio.waits <= 5);
        if (audio.signalWriter)
        {
            // A wake replaces the timer check. Allow the worker to be
            // preempted past a deadline in this real-clock test.
            CHECK(audio.waits > 0);
            CHECK(audio.checks == 15 - audio.waits);
        }
        else
            CHECK(audio.checks == 15);
    }
    if (b.fault == Bus::Refill || b.fault == Bus::Resume)
    {
        CHECK(b.refills == 5);
        CHECK(b.maxAhead == 0);
    }
    const bool played = b.fault != Bus::Silent && b.fault != Bus::Submit;
    if (played)
    {
        const unsigned faults = b.fault == Bus::Separated ? 2u :
            (b.fault == Bus::OneShortIn || b.fault == Bus::OneBadIn ||
             b.fault == Bus::OneShortOut || b.fault == Bus::OneBadOut) ? 1u : 0u;
        CHECK(device.stats().xruns == faults + 1); // final unplug
        CHECK(b.maxWrite <= 8 * 216);
        if (b.fault == Bus::Sweep)
            CHECK(b.maxWrite == 96 * 18);
        CHECK(b.readBytes == (500 + (b.fault == Bus::Warmup)) * 4096);
    }
    CHECK(audio.frames == (played ? 44100 : 0));
    CHECK(b.checkedFrames == audio.frames);
    CHECK(b.packets == (played ? 4000 : 0));
    CHECK(b.cancelled == b.count);
    CHECK(b.releases == 1);
    CHECK(b.alt == 0);
}

TEST_CASE("DDJ: refill checks stay on the feedback clock", "[ddj-audio]")
{
    io::DdjRefill refill;
    constexpr std::int64_t wake = 8'000'000'000;
    refill.start(wake);
    CHECK(refill.nextNs() - (wake + 750'000) == 250'000);
    CHECK_FALSE(refill.takeDue(wake + 999'999));
    CHECK(refill.takeDue(wake + 1'200'000));
    CHECK(refill.nextNs() == wake + 1'500'000);
    CHECK_FALSE(refill.takeDue(wake + 1'200'000));
    CHECK(refill.takeDue(wake + 1'500'000));
    CHECK(refill.nextNs() == 0);
    CHECK(refill.wakeNs() == wake);

    // A delayed first check already covers the second. Never replay it.
    refill.start(wake + 2'000'000);
    CHECK(refill.nextNs() == wake + 3'000'000);
    CHECK(refill.takeDue(wake + 3'700'000));
    CHECK(refill.nextNs() == 0);
    CHECK_FALSE(refill.takeDue(wake + 4'000'000));
    CHECK(refill.nextNs() == 0);
}

TEST_CASE("DDJ: a quiet USB interval and stale wakes share one writer wait", "[ddj-audio]")
{
    static_assert(sizeof(io::DdjRefill) <= 24);
    io::DdjRefill refill;
    constexpr std::int64_t wake = 9'000'000'000;
    refill.start(wake);
    CHECK(refill.writerNs() == wake + 375'000);
    CHECK(refill.canWaitForWriter(wake));
    CHECK_FALSE(refill.canWaitForWriter(wake + 1'500'000));
    refill.markWriterWait();
    CHECK_FALSE(refill.canWaitForWriter(wake + 70'000));
    CHECK(refill.retryDelayNs(wake + 90'000, 0) == 0);
    CHECK(refill.takeDue(wake + 1'000'000));
    CHECK_FALSE(refill.canWaitForWriter(wake + 1'200'000));
    refill.start(wake + 2'000'000);
    CHECK(refill.canWaitForWriter(wake + 3'499'999));
}

TEST_CASE("DDJ: a stale wake yields only until the next refill check", "[ddj-audio]")
{
    io::DdjRefill refill;
    constexpr std::int64_t wake = 8'000'000'000;
    refill.start(wake);
    const auto first = wake + 700'000;
    CHECK(refill.retryDelayNs(wake + 700'000, 0) == 0);
    CHECK(refill.retryDelayNs(wake + 720'000, first) == 105'000);
    CHECK_FALSE(refill.resume(wake + 825'000));
    CHECK(refill.retryDelayNs(wake + 825'000, first) == 0);
    CHECK(refill.retryDelayNs(wake + 950'000, first) == 0);
    CHECK(refill.retryDelayNs(wake + 990'000, first) == 10'000);
    CHECK_FALSE(refill.resume(wake + 1'000'000));
    CHECK(refill.retryDelayNs(wake + 1'000'000, first) == 0);
    CHECK(refill.nextNs() == wake + 1'500'000);
    CHECK(refill.retryDelayNs(wake + 1'010'000, first) == 115'000);
    CHECK_FALSE(refill.resume(wake + 1'125'000));
    CHECK(refill.retryDelayNs(wake + 1'450'000, 0) == 0);
    CHECK(refill.retryDelayNs(wake + 1'460'000, wake + 1'450'000) == 40'000);
    CHECK_FALSE(refill.resume(wake + 1'520'000));
    CHECK(refill.retryDelayNs(wake + 1'520'000, first) == 0);
    CHECK(refill.nextNs() == 0);
    CHECK(refill.retryDelayNs(wake + 1'530'000, first) == 0);
    CHECK(refill.wakeNs() == wake);
}

TEST_CASE("DDJ: late backoff keeps a ready master ahead of another USB wait", "[ddj-audio]")
{
    static_assert(sizeof(io::DdjRefill) <= 3 * sizeof(std::int64_t));
    io::DdjRefill refill;
    constexpr std::int64_t wake = 8'000'000'000;
    refill.start(wake);
    const auto first = wake + 92'000;
    CHECK(refill.retryDelayNs(first, 0) == 0);
    CHECK(refill.retryDelayNs(wake + 184'000, first) == 33'000);

    SECTION("a late wake can service the master just once before the next check")
    {
        CHECK(refill.resume(wake + 405'000));
        CHECK_FALSE(refill.resume(wake + 405'000));
        CHECK(refill.retryDelayNs(wake + 902'000, first) == 0);
        CHECK(refill.retryDelayNs(wake + 994'000, first) == 0);
        // Even a stream of stale notifications must give up the CPU.
        CHECK(refill.retryDelayNs(wake + 994'000, first) == 6'000);
        CHECK_FALSE(refill.resume(wake + 1'188'000));
        CHECK(refill.takeDue(wake + 1'188'000));
        CHECK(refill.nextNs() == wake + 1'500'000);
    }

    SECTION("a full packet late shortens the retry window only for this hold")
    {
        CHECK(refill.resume(wake + 861'000));
        CHECK(refill.retryDelayNs(wake + 953'000, first) == 0);
        CHECK(refill.retryDelayNs(wake + 1'045'000, first) == 0);
        CHECK(refill.retryDelayNs(wake + 1'137'000, first) == 0);
        CHECK(refill.retryDelayNs(wake + 1'137'000, first) == 31'250);
        refill.start(wake + 2'000'000);
        CHECK_FALSE(refill.resume(wake + 2'000'000));
        CHECK(refill.retryDelayNs(wake + 3'000'000, 0) == 0);
        CHECK(refill.retryDelayNs(wake + 3'010'000, wake + 3'000'000) == 115'000);
    }

    SECTION("a due check still gives a real completion priority")
    {
        CHECK_FALSE(refill.resume(wake + 1'700'000));
        CHECK(refill.retryDelayNs(wake + 1'700'000, first) == 0);
        CHECK(refill.nextNs() == 0);
    }

    SECTION("an interrupted backoff cannot claim a late wake")
    {
        CHECK_FALSE(refill.resume(wake + 190'000));
        CHECK(refill.retryDelayNs(wake + 190'000, first) == 27'000);
        CHECK_FALSE(refill.resume(wake + 341'999));
    }
}

TEST_CASE("DDJ: repeated late timers do not mask a ready master after the halfway check", "[ddj-audio]")
{
    io::DdjRefill refill;
    constexpr std::int64_t wake = 8'000'000'000;
    const auto first = wake + 46'000;
    refill.start(wake);
    CHECK(refill.retryDelayNs(first, 0) == 0);
    CHECK(refill.retryDelayNs(wake + 92'000, first) == 79'000);
    CHECK(refill.resume(wake + 465'000));
    // Outside the critical window the worker still backs off normally.
    CHECK(refill.retryDelayNs(wake + 511'000, first) == 0);
    CHECK(refill.retryDelayNs(wake + 557'000, first) == 79'000);
    CHECK(refill.resume(wake + 930'000));
    for (const auto offset : {976'000, 1'022'000, 1'068'000, 1'114'000})
        CHECK(refill.retryDelayNs(wake + offset, first) == 0);
    CHECK(refill.nextNs() == wake + 1'500'000);
}

TEST_CASE("DDJ: refill between completions without hiding a lost device", "[ddj-audio]")
{
    Bus b;
    b.fault = Bus::Quiet;
    Source audio;
    audio.hold = true;
    SECTION("master finishes after both completions") { audio.recoverInGap = true; }
    SECTION("master remains short") {}
    SECTION("ready notifications without a completion")
    {
        b.staleInGap = true;
        SECTION("master finishes") { audio.recoverInGap = true; }
        SECTION("master remains short") {}
    }
    auto d = b.open();
    REQUIRE(d);
    auto& device = *d.value();
    REQUIRE(device.start(audio));
    for (int n = 0; n < 1000 && ! audio.ended; ++n)
        base::os::sleepForNs(1'000'000);
    device.stop();
    REQUIRE(audio.ended.load());
    CHECK(device.lost());
    CHECK(device.stats().xruns == 1);
    // Stale wakes also check the master, but only during the first 1.5 ms.
    // At most two attempts per microframe, plus IN, OUT and two deadlines.
    CHECK(audio.waits <= 1);
    if (audio.waits && audio.recoverInGap)
        CHECK(audio.deadline == audio.last + 1'500'000);
    CHECK(audio.checks >= 3);
    CHECK(audio.checks <= (audio.recoverInGap ? 3 : b.staleInGap ? 28 : 4));
    CHECK(audio.orderOk);
    CHECK(b.ok);
    if (b.staleInGap)
        CHECK((b.retries > 0 && b.retries < 200));
    CHECK(b.feedback == 99 * 8);
    CHECK(b.packets == (audio.recoverInGap ? 99 : 98) * 8);
    CHECK(b.checkedFrames == audio.frames);
    CHECK(b.cancelled == b.count);
}

TEST_CASE("DDJ: reject broken clock and partial completion reports", "[ddj-audio][ddj-review]")
{
    Bus b;
    int expectedPeriods = 0;
    SECTION("short feedback") { b.fault = Bus::Short; expectedPeriods = 1; }
    SECTION("missed packet") { b.fault = Bus::Packet; expectedPeriods = 1; }
    SECTION("two missed packets in one transfer") { b.fault = Bus::TwoIn; }
    SECTION("short OUT packet") { b.fault = Bus::ShortOut; expectedPeriods = 2; }
    SECTION("short OUT total") { b.fault = Bus::TotalOut; expectedPeriods = 2; }
    SECTION("bad IN total") { b.fault = Bus::TotalIn; expectedPeriods = 1; }
    SECTION("clock yields exactly 44000 Hz") { b.fault = Bus::WrongRate; expectedPeriods = 249; }
    SECTION("feedback lost after playback starts") { b.fault = Bus::LossAfterStart; expectedPeriods = 2; }
    SECTION("ready but no completions") { b.fault = Bus::Stale; }
    Source audio;
    auto d = b.open();
    REQUIRE(d);
    auto& device = *d.value();
    REQUIRE(device.start(audio));
    for (int n = 0; n < 1000 && ! audio.ended; ++n)
        base::os::sleepForNs(1'000'000);
    device.stop();
    CHECK(audio.ended.load());
    CHECK(device.lost());
    CHECK(b.ok);
    CHECK(b.cancelled == b.count);
    CHECK(b.releases == 1);
    CHECK(b.alt == 0);
    CHECK(b.packets == expectedPeriods * 8);
    CHECK(device.stats().periods == static_cast<std::uint64_t>(expectedPeriods));
    if (b.fault != Bus::Stale && b.fault != Bus::WrongRate)
        CHECK(device.stats().xruns == 3); // two packet faults and one stream loss
    if (b.fault == Bus::Stale)
        CHECK(b.retries < 200);
}

TEST_CASE("DDJ: deliberate stop releases all queued USB requests exactly once", "[ddj-audio]")
{
    Bus b;
    b.fault = Bus::Stop;
    Source audio;
    auto d = b.open();
    REQUIRE(d);
    auto& device = *d.value();
    REQUIRE(device.start(audio));
    for (int n = 0; n < 500 && ! b.primed; ++n)
        base::os::sleepForNs(1'000'000);
    REQUIRE(b.primed.load());
    CHECK_FALSE(device.start(audio));
    device.stop();
    device.stop();
    CHECK_FALSE(audio.ended.load());
    CHECK_FALSE(device.lost());
    CHECK(b.ok);
    CHECK(b.cancelled == 10);
    CHECK(b.releases == 1);
    CHECK(b.alt == 0);
    CHECK_FALSE(device.start(audio));
}

TEST_CASE("DDJ jog status distinguishes a missing HID device from an inactive display", "[ddj-audio][ddj-wheel]")
{
    base::threads::ThreadMap map;
    auto display = io::startDdjDisplay(map, [] { return -1; });
    REQUIRE(display);
    using Probe = hal::DdjDisplay::Probe;
    REQUIRE(display->probe() == Probe::Unknown);
    REQUIRE(display->session() == 0);
    for (int i = 0; i < 300 && display->probe() == Probe::Unknown; ++i)
        base::os::sleepForNs(1'000'000);
    CHECK(display->probe() == Probe::Unavailable);
    CHECK(display->session() == 0);
    display->disconnect();
    CHECK(display->probe() == Probe::Unknown);
}

TEST_CASE("DDJ jog worker waits for performance input and replaces transfers on all decks", "[ddj-wheel][ddj-audio]")
{
    int pair[2] {};
    REQUIRE(::socketpair(AF_UNIX, SOCK_SEQPACKET | SOCK_NONBLOCK, 0, pair) == 0);
    std::atomic<int> fd {pair[0]};
    base::threads::ThreadMap map;
    auto display = io::startDdjDisplay(map, [&] { return fd.exchange(-1); });
    REQUIRE(display);
    const auto wait = [&](auto done) {
        for (int i = 0; i < 300; ++i)
        {
            if (done())
                return true;
            base::os::sleepForNs(1'000'000);
        }
        return false;
    };
    REQUIRE(display->session() == 0);
    REQUIRE(wait([&] { return fd.load() < 0; }));
    REQUIRE(wait([&] { return display->probe() == hal::DdjDisplay::Probe::Opened; }));
    base::os::sleepForNs(10'000'000);
    REQUIRE(display->session() == 0);
    std::array<std::uint8_t, 65> msg {};
    CHECK(::read(pair[1], msg.data(), msg.size()) == -1);
    hal::DdjReport input {};
    SECTION("zero and malformed input cannot activate the screen")
    {
        REQUIRE(::write(pair[1], input.data(), input.size()) == 64);
        REQUIRE(wait([&] { return ::read(pair[1], msg.data(), msg.size()) == 0; }));
        CHECK(display->session() == 0);
    }
    SECTION("short packet with performance prefix is rejected")
    {
        input[1] = 0x20;
        REQUIRE(::write(pair[1], input.data(), 2) == 2);
        REQUIRE(wait([&] { return ::read(pair[1], msg.data(), msg.size()) == 0; }));
        CHECK(display->session() == 0);
    }
    SECTION("live and static packets are interleaved, then MIDI mode stops output")
    {
        const bool pressure = GENERATE(false, true);
        input[1] = 0x20;
        REQUIRE(::write(pair[1], input.data(), input.size()) == 64);
        REQUIRE(wait([&] { return display->session() != 0; }));
        const auto session = display->session();
        std::array<hal::DdjScreen, 4> screens;
        for (std::size_t i = 0; i < screens.size(); ++i)
        {
            auto& s = screens[i];
            const auto addr = static_cast<std::uint8_t>((i + 1) << 4);
            const auto transfer = [addr](std::uint8_t type) {
                return std::make_shared<std::vector<hal::DdjReport>>(1, hal::DdjReport {addr, type, 1, 0, 1});
            };
            s.live = {addr, 0x21};
            s.grid = transfer(0x2f);
            s.cues = transfer(0x30);
            s.wave = transfer(0x2c);
            display->publish(session + 1, static_cast<int>(i), s);
        }
        base::os::sleepForNs(5'000'000);
        CHECK(::read(pair[1], msg.data(), msg.size()) == -1);
        if (pressure)
        {
            // Fill the nonblocking writer before publishing. A short stall must
            // not tear down graphics or consume a static packet that never went out.
            std::size_t queued = 0;
            while (::write(pair[0], msg.data(), msg.size()) == 65)
                ++queued;
            REQUIRE(errno == EAGAIN);
            REQUIRE(queued > 0);
            for (int n = 0; n < 5; ++n)
            {
                display->publish(session, 0, screens[0]);
                base::os::sleepForNs(1'000'000);
            }
            REQUIRE(display->session() == session);
            for (std::size_t i = 0; i < queued; ++i)
                REQUIRE(::read(pair[1], msg.data(), msg.size()) == 65);
        }
        std::array<int, 4> done {};
        const auto all = wait([&] {
            for (int i = 0; i < 4; ++i)
                display->publish(session, i, screens[static_cast<std::size_t>(i)]);
            while (const auto length = ::read(pair[1], msg.data(), msg.size()))
            {
                if (length < 0)
                    break;
                REQUIRE(length == 65);
                REQUIRE(msg[0] == 0);
                REQUIRE(msg[1] >= 16);
                REQUIRE(msg[1] <= 64);
                if (msg[2] == 0x21)
                    continue;
                auto& progress = done[static_cast<std::size_t>(msg[1] / 16 - 1)];
                constexpr std::array order {0x2f, 0x30, 0x2c};
                REQUIRE(progress < 3);
                CHECK(msg[2] == order[static_cast<std::size_t>(progress)]);
                ++progress;
            }
            return std::all_of(done.begin(), done.end(), [](int n) { return n == 3; });
        });
        REQUIRE(all);
        input[1] = 0;
        REQUIRE(::write(pair[1], input.data(), input.size()) == 64);
        REQUIRE(wait([&] { return display->session() == 0; }));
        display->disconnect();
    }
    display.reset();
    ::close(pair[1]);
}

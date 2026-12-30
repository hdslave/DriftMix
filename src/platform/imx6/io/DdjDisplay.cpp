#include "platform/imx6/io/DdjDisplay.h"

#include "base/Limits.h"
#include "base/Log.h"
#include "base/os/Time.h"
#include "base/threads/Spawn.h"
#include "platform/imx6/io/DdjAudio.h"

#include <dirent.h>
#include <fcntl.h>
#include <linux/hidraw.h>
#include <linux/input.h>
#include <sys/ioctl.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <fstream>
#include <mutex>
#include <string_view>
#include <utility>

namespace platform::imx6::io
{
namespace
{
using base::os::monotonicNs;
using base::os::sleepForNs;

int discover()
{
    // No unbinding or interface claims. Leave the kernel MIDI and HID drivers in place.
    if (! ddjPresent())
        return -1;
    constexpr char root[] = "/sys/class/hidraw/";
    auto* dir = ::opendir(root);
    if (! dir)
        return -1;
    int result = -1;
    while (auto* entry = ::readdir(dir))
    {
        const std::string name(entry->d_name);
        if (! name.starts_with("hidraw") || name.size() <= 6 || name.find_first_not_of("0123456789", 6) != name.npos)
            continue;
        std::ifstream interface(std::string(root) + name + "/device/../bInterfaceNumber");
        int number = -1;
        if (! (interface >> number) || number != 3)
            continue;
        const int fd = ::open(("/dev/" + name).c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0)
            continue;
        hidraw_devinfo id {};
        if (::ioctl(fd, HIDIOCGRAWINFO, &id) == 0 && id.bustype == BUS_USB &&
            id.vendor == 0x2b73 && id.product == 0x0020)
        {
            result = fd;
            break;
        }
        ::close(fd);
    }
    ::closedir(dir);
    return result;
}

// Commit cursors only after a whole report is accepted. On a busy
// descriptor the next tick uses the newest motion and song, at the same offset.
struct Progress
{
    std::size_t grid = 0, cues = 0, wave = 0;
    std::int64_t liveDue = 0;
    bool beforeWave = true, lastLive = false;

    const hal::DdjReport* report(const hal::DdjScreen& screen, std::int64_t now)
    {
        if (! screen.grid)
            return nullptr;
        const bool metadata = grid < screen.grid->size() || cues < screen.cues->size();
        const bool drawing = wave < screen.wave->size();
        const bool startWave = ! metadata && drawing && beforeWave;
        // With four decks on a slow link, live data can be overdue on every
        // turn. Reserve at least every other turn for the static drawing.
        if (startWave || (now >= liveDue && (! lastLive || (! metadata && ! drawing))))
        {
            if (startWave)
                beforeWave = false;
            lastLive = true;
            liveDue = now + 20'000'000;
            return &screen.live;
        }
        lastLive = false;
        if (grid < screen.grid->size())
            return &(*screen.grid)[grid++];
        if (cues < screen.cues->size())
            return &(*screen.cues)[cues++];
        if (drawing)
            return &(*screen.wave)[wave++];
        return nullptr;
    }
};

struct Output
{
    hal::DdjScreen screen;
    Progress sent;

    void update(const hal::DdjScreen& next)
    {
        if (screen.grid != next.grid)
            sent = {};
        if (screen.cues != next.cues)
            sent.cues = 0;
        if (screen.wave != next.wave)
        {
            sent.wave = 0;
            sent.beforeWave = true;
        }
        screen = next;
    }
};

class Display final : public hal::DdjDisplay
{
public:
    explicit Display(std::function<int()> opener) : open_(std::move(opener)) {}
    ~Display() override
    {
        quit_.store(true);
        if (worker_.joinable())
            worker_.join();
    }

    bool start(const base::threads::ThreadMap& map)
    {
        auto thread = base::threads::spawn(map, base::threads::Role::Worker, [this] { run(); }, "ddj-screen");
        if (! thread)
            return false;
        worker_ = std::move(thread.value());
        return true;
    }

    Probe probe() const noexcept override { return probe_.load(); }

    std::uint64_t session() override
    {
        until_.store(monotonicNs() + 500'000'000);
        return session_.load();
    }

    void disconnect() override
    {
        until_.store(0);
        ++reset_;
        probe_.store(Probe::Unknown);
        session_.store(0);
    }

    void publish(std::uint64_t session, int deck, const hal::DdjScreen& screen) override
    {
        if (! session || ! base::deckIndex(deck) || ! screen.grid || ! screen.cues || ! screen.wave)
            return;
        std::unique_lock lock(mutex_, std::try_to_lock);
        if (lock && session == session_.load())
            pending_[static_cast<std::size_t>(deck)] = screen; // newest wins, retry on next UI tick if busy
    }

private:
    void stream(int fd, unsigned reset)
    {
        std::array<Output, base::kDecks> out {};
        std::size_t cursor = 0;
        const auto opened = monotonicNs();
        std::int64_t lastInput = 0, blocked = 0;
        while (! quit_.load() && reset == reset_.load() && monotonicNs() < until_.load())
        {
            // Wait for the 64-byte performance-mode input before sending display data.
            // No mode requests. A return to standard MIDI, malformed report or stalled input ends the session.
            for (int i = 0; i < 16; ++i)
            {
                std::array<std::uint8_t, 65> input {};
                const auto n = ::read(fd, input.data(), input.size());
                if (n < 0 && (errno == EAGAIN || errno == EINTR))
                    break;
                if (n != 64 || input[0] != 0 || input[1] != 0x20)
                    return;
                lastInput = monotonicNs();
            }
            const auto now = monotonicNs();
            if (now - (lastInput ? lastInput : opened) > 200'000'000)
                return;
            if (! lastInput)
            {
                sleepForNs(2'000'000);
                continue;
            }
            if (! session_.load())
            {
                {
                    std::lock_guard lock(mutex_);
                    pending_ = {};
                }
                if (reset != reset_.load())
                    return;
                session_.store(++serial_);
                APP_LOG_INFO("midi", "DDJ jog HID performance input active");
            }
            {
                std::lock_guard lock(mutex_);
                for (std::size_t i = 0; i < out.size(); ++i)
                    out[i].update(pending_[i]);
            }
            // Interleave decks, at most one transfer each millisecond. Never queue stale motion.
            for (std::size_t n = 0; n < out.size(); ++n)
            {
                const auto i = cursor;
                cursor = (cursor + 1) % out.size();
                auto next = out[i].sent;
                if (const auto* report = next.report(out[i].screen, now))
                {
                    std::array<std::uint8_t, 65> bytes {}; // hidraw requires the unnumbered report's leading zero
                    std::copy(report->begin(), report->end(), bytes.begin() + 1);
                    if (reset != reset_.load())
                        return;
                    const auto wrote = ::write(fd, bytes.data(), bytes.size());
                    if (wrote == 65)
                    {
                        out[i].sent = next;
                        blocked = 0;
                    }
                    else if (wrote < 0 && (errno == EAGAIN || errno == EINTR))
                    {
                        if (! blocked)
                            blocked = now;
                        if (now - blocked >= 50'000'000)
                            return;
                    }
                    else
                        return; // partial report or device failure, redraw on the next verified session
                    break;
                }
            }
            sleepForNs(1'000'000);
        }
    }

    void run()
    {
        while (! quit_.load())
        {
            if (monotonicNs() < until_.load())
            {
                const unsigned reset = reset_.load();
                const int fd = open_();
                if (reset == reset_.load())
                    probe_.store(fd >= 0 ? Probe::Opened : Probe::Unavailable);
                if (fd >= 0)
                {
                    stream(fd, reset);
                    session_.store(0);
                    ::close(fd);
                }
                for (int i = 0; i < 19 && ! quit_.load(); ++i)
                    sleepForNs(50'000'000);
            }
            sleepForNs(50'000'000);
        }
    }

    std::function<int()> open_;
    std::atomic<Probe> probe_ {Probe::Unknown};
    std::atomic<bool> quit_ {false};
    std::atomic<unsigned> reset_ {0};
    std::atomic<std::int64_t> until_ {0};
    std::atomic<std::uint64_t> session_ {0};
    std::uint64_t serial_ = 0;
    std::mutex mutex_;
    std::array<hal::DdjScreen, base::kDecks> pending_ {};
    base::os::Thread worker_;
};
} // namespace

std::unique_ptr<hal::DdjDisplay> startDdjDisplay(const base::threads::ThreadMap& map, std::function<int()> opener)
{
    auto display = std::make_unique<Display>(opener ? std::move(opener) : std::function<int()>(discover));
    if (! display->start(map))
        return {};
    return display;
}
} // namespace platform::imx6::io

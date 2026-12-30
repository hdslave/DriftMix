#include "sync/ProDjLink.h"

#include "base/os/Poller.h"
#include "base/os/Time.h"
#include "base/threads/Spawn.h"

#include <algorithm>
#include <cstring>
#include <optional>

namespace pdjl
{
namespace
{
// Players that support beat sync with other devices (to confirm against A p.72 and hardware, §17).
constexpr std::string_view kCompatible[] = {"CDJ-3000",    "CDJ-2000NXS2", "CDJ-2000NXS", "CDJ-TOUR1", "XDJ-1000MK2",
                                            "XDJ-1000",    "XDJ-700",      "XDJ-XZ",      "XDJ-RX3",   "CDJ-3000X"};

// The numbers AUTO announces itself with: clear of the players (1–6) and of the mixer.
constexpr int kFirstNumber = 7, kNumbers = 9;
// Every device repeats its keep-alive within about 2 s. Hear them all before taking a number.
constexpr std::int64_t kListenNs = 2'200'000'000;

std::string_view nameOf(const std::array<char, 21>& n) noexcept { return {n.data(), ::strnlen(n.data(), n.size())}; }
} // namespace

std::span<const std::string_view> ProDjLinkFollower::defaultCompatible() noexcept { return kCompatible; }

bool ProDjLinkFollower::compatible(std::string_view name) const noexcept
{
    for (const auto& m : compatible_)
        if (m == name)
            return true;
    return false;
}

Device* ProDjLinkFollower::find(int number) noexcept
{
    for (int i = 0; i < count_; ++i)
        if (devices_[static_cast<std::size_t>(i)].number == number)
            return &devices_[static_cast<std::size_t>(i)];
    return nullptr;
}

Device* ProDjLinkFollower::upsert(const Packet& p, std::int64_t at) noexcept
{
    if (p.device <= 0)
        return nullptr;
    Device* d = find(p.device);
    if (d == nullptr)
    {
        if (count_ == kMaxDevices)
            return nullptr;
        d = &devices_[static_cast<std::size_t>(count_++)];
        *d = Device {};
        d->number = p.device;
    }
    d->seenNs = at;
    if (p.name[0] != 0)
        d->name = p.name;
    switch (p.kind)
    {
        case PacketKind::KeepAlive: d->ip = p.ip; break;
        case PacketKind::CdjStatus:
            d->player = true;
            [[fallthrough]];
        case PacketKind::MixerStatus:
            d->flags = p.flags;
            d->statusNs = at;
            d->bpm = p.effectiveBpm();
            break;
        case PacketKind::Beat: d->bpm = p.effectiveBpm(); break;
        default: break;
    }
    return d;
}

bool ProDjLinkFollower::autoAvailable() const noexcept
{
    if (compatible_.empty())
        return true;
    for (int i = 0; i < count_; ++i)
    {
        const Device& d = devices_[static_cast<std::size_t>(i)];
        if (d.player && ! compatible(nameOf(d.name)))
            return false;
    }
    return true;
}

int ProDjLinkFollower::choose() const noexcept
{
    if (choice_ != MasterChoice::Auto)
    {
        const int n = static_cast<int>(choice_); // Player1 = 1 …
        for (int i = 0; i < count_; ++i)
            if (devices_[static_cast<std::size_t>(i)].number == n)
                return n;
        return 0;
    }
    if (! autoAvailable())
        return 0;
    for (int i = 0; i < count_; ++i)
        if ((devices_[static_cast<std::size_t>(i)].flags & flags::kMaster) != 0)
            return devices_[static_cast<std::size_t>(i)].number;
    return 0;
}

bool ProDjLinkFollower::invalidate() noexcept
{
    if (! grid_.valid)
        return false;
    grid_.valid = false;
    return true;
}

bool ProDjLinkFollower::onPacket(const Packet& p, std::int64_t at) noexcept
{
    if (p.kind == PacketKind::None)
        return false;
    upsert(p, at);
    bool changed = false;
    const int m = choose();
    if (m != master_)
    {
        master_ = m;
        changed = invalidate(); // a new master: its own beat places the grid afresh
    }
    if (master_ == 0 || p.device != master_)
        return changed;
    if (p.kind == PacketKind::KeepAlive)
        return changed; // A keep-alive carries no tempo.
    const double bpm = p.effectiveBpm();
    if (bpm > kMaxBpm)
        return changed; // a damaged packet
    masterSeenNs_ = at;
    if (bpm < kMinBpm)
        return invalidate() || changed; // no track loaded, or its pitch turned down to a stop
    if (p.kind == PacketKind::Beat)
    {
        grid_.valid = true;
        grid_.beatNs = at - latencyNs_;
        grid_.beatInBar = p.beatInBar > 0 ? p.beatInBar : 1;
        grid_.bpm = bpm;
        grid_.mode = mode_;
        return true;
    }
    if (p.kind == PacketKind::CdjStatus || p.kind == PacketKind::MixerStatus)
    {
        // Between beats: the tempo (a pitch move); BPM SYNC needs no beat at all.
        if (! grid_.valid && mode_ == engine::midi_rt::BeatGrid::Bpm)
        {
            grid_ = engine::midi_rt::BeatGrid {true, at, 1, bpm, mode_};
            return true;
        }
        if (grid_.valid && (grid_.bpm != bpm || grid_.mode != mode_))
        {
            grid_.bpm = bpm;
            grid_.mode = mode_;
            return true;
        }
    }
    return changed;
}

bool ProDjLinkFollower::tick(std::int64_t now) noexcept
{
    for (int i = 0; i < count_;)
    {
        Device& d = devices_[static_cast<std::size_t>(i)];
        if (now - d.seenNs > kForgetNs)
        {
            d = devices_[static_cast<std::size_t>(--count_)];
            continue;
        }
        if (now - d.statusNs > kLossNs)
            d.flags = 0; // its beats go on, but nothing says any more that it is the master
        ++i;
    }
    bool changed = false;
    const int m = choose();
    if (m != master_)
    {
        master_ = m;
        changed = invalidate();
    }
    if (master_ != 0 && now - masterSeenNs_ > kLossNs)
        changed = invalidate() || changed; // SYN-013: the engine keeps the last tempo
    if (grid_.valid && grid_.mode != mode_)
    {
        grid_.mode = mode_;
        changed = true;
    }
    return changed;
}

// ------------------------------------------------------------------------------------------------------- listener

ProDjLinkListener::ProDjLinkListener(engine::midi_rt::MidiHub& hub, const base::threads::ThreadMap& map,
                                     engine::mix::LinkCue* phones)
    : hub_(hub), map_(map), phones_(phones)
{
}

ProDjLinkListener::~ProDjLinkListener() { stop(); }

base::Result<void> ProDjLinkListener::start(base::os::Ipv4 address, ListenerPorts ports)
{
    stop();
    linkState_.store(base::LinkState::Off);
    address_ = address;
    ports_ = ports;
    const std::array<std::uint16_t, 3> want {ports.announce, ports.beat, ports.status};
    for (std::size_t i = 0; i < want.size(); ++i)
    {
        auto s = base::os::UdpSocket::bind(address, want[i]);
        if (! s.ok())
        {
            sockets_ = {};
            bound_ = {};
            if (cue_.load() != base::CueInput::Off)
                linkState_.store(base::LinkState::Unavailable);
            return base::Result<void>::failure("PRO DJ LINK: cannot listen on UDP " + std::to_string(want[i]),
                                               s.error().detail);
        }
        sockets_[i] = std::move(s.value());
        bound_[i] = sockets_[i].localPort();
    }
    stopping_.store(false);
    auto t = base::threads::spawn(map_, base::threads::Role::Pdjl, [this] { loop(sockets_); }, "pdjl");
    if (! t.ok())
    {
        sockets_ = {};
        bound_ = {};
        if (cue_.load() != base::CueInput::Off)
            linkState_.store(base::LinkState::Unavailable);
        return base::Result<void>::failure("PRO DJ LINK: cannot start its thread", t.error().detail);
    }
    thread_ = std::move(t.value());
    return {};
}

void ProDjLinkListener::setLinkCue(bool selected, bool sending) noexcept
{
    using Input = base::CueInput;
    const auto mode = ! selected ? Input::Off : sending ? Input::LinkSend : Input::Link;
    if (cue_.exchange(mode, std::memory_order_release) != mode)
    {
        if (mode != Input::LinkSend)
            audition_->stop();
        if (! running())
            linkState_.store(base::LinkState::Off);
        else
            stop_.signal(); // also wakes an idle listener without changing sync source
    }
}

void ProDjLinkListener::stop() noexcept
{
    if (! thread_.joinable())
        return;
    stopping_.store(true, std::memory_order_release);
    stop_.signal();
    thread_.join();
    audition_->stop(); // a later service start must not resume a pending browser selection
    thread_ = base::os::Thread {};
    for (auto& s : sockets_)
        s = base::os::UdpSocket {};
    followed_.store(0);
    hub_.publishGrid({}); // nothing followed any more
}

void ProDjLinkListener::loop(std::array<base::os::UdpSocket, 3>& sockets) noexcept
{
    constexpr std::array<std::uint16_t, 3> kRoles {kPortAnnounce, kPortBeat, kPortStatus};
    base::os::Poller poller;
    poller.add(stop_.nativeHandle(), base::os::kReadable, 3);
    for (std::size_t i = 0; i < sockets.size(); ++i)
        poller.add(sockets[i].nativeHandle(), base::os::kReadable, i);
    ProDjLinkFollower f;
    std::array<base::os::PollReady, 5> ready{};
    using State = base::LinkState;
    using Input = base::CueInput;
    auto role = Input::Off;
    std::optional<TouchPlayer> player;
    TouchPlayer::Audio reply{};
    bool sendFailed = false;
    using namespace base::os;
    std::optional<TouchMixer> touch;
    UdpSocket audio;
    std::vector<NetInterface> interfaces;
    std::int64_t next = 0, announce = 0;
    std::int64_t hello = 0; // AUTO's next announcement, 0 = none wanted
    int self = 0;           // the number it announces, 0 = none
    constexpr unsigned kAudio = 4;
    const auto local = [&](Ipv4 from) -> const NetInterface*
    {
        for (const auto& nic : interfaces)
            if ((address_ == Ipv4::any() ? ! nic.loopback && nic.address != from : nic.address == address_) &&
                TouchMixer::local(nic, from))
                return &nic;
        return nullptr;
    };
    const auto timing = [&](bool on)
    {
        const auto clock = touch->timing(on);
        if (! touch->conflict())
            for (const auto& p : touch->peers())
                if (p.active && local(p.address))
                    audio.sendTo(p.address, ports_.peerTouch, clock);
    };
    // The packets we broadcast come back to our own sockets.
    const auto ours = [&](const Packet& p, Ipv4 from)
    {
        return p.kind == PacketKind::KeepAlive &&
               ((self != 0 && p.device == self) || (touch && p.device == TouchMixer::kMixer) ||
                (player && player->number() != 0 && p.device == static_cast<int>(player->number()))) &&
               std::any_of(interfaces.begin(), interfaces.end(),
                           [&](const NetInterface& nic) { return nic.address == from && ! nic.loopback; });
    };
    const auto broadcast = [&](const NetInterface& nic, Ipv4 heard, std::span<const std::byte> packet)
    { sockets[0].sendTo(nic.broadcastAddress == Ipv4::any() ? heard : nic.broadcastAddress, ports_.peerAnnounce, packet); };
    const auto closeCue = [&]
    {
        if (touch)
        {
            timing(false);
            touch->reset();
            touch.reset();
        }
        player.reset();
        sendFailed = false;
        if (audio.valid())
        {
            poller.remove(audio.nativeHandle());
            audio = {};
        }
        touchPort_.store(0);
        cueSource_.store(0);
        linkState_.store(State::Off);
    };
    std::array<std::byte, 1500> buffer {};
    const auto apply = [&]
    {
        f.setMaster(static_cast<MasterChoice>(master_.load(std::memory_order_relaxed)));
        f.setMode(static_cast<engine::midi_rt::BeatGrid::Mode>(mode_.load(std::memory_order_relaxed)));
        f.setLatencyNs(latency_.load(std::memory_order_relaxed));
    };
    const auto publish = [&]
    {
        hub_.publishGrid(f.grid());
        followed_.store(f.master(), std::memory_order_relaxed);
    };
    while (! stopping_.load(std::memory_order_acquire))
    {
        const auto before = monotonicNs();
        const auto wanted = cue_.load(std::memory_order_acquire);
        if (wanted != role)
        {
            closeCue();
            role = wanted;
        }
        if (role != Input::Off && ! audio.valid() && linkState_.load() != State::Unavailable)
        {
            auto socket = UdpSocket::bind(address_, ports_.touch, false);
            if ((role == Input::Link && ! phones_) || ! socket ||
                ! poller.add(socket->nativeHandle(), kReadable, kAudio))
                linkState_.store(State::Unavailable);
            else
            {
                audio = std::move(socket.value());
                if (role == Input::LinkSend)
                    player.emplace(*audition_);
                else
                    touch.emplace(*phones_);
                touchPort_.store(audio.localPort());
                interfaces = networkInterfaces();
                linkState_.store(State::Waiting);
                // Listen for occupied numbers before advertising either role.
                next = announce = before + kListenNs;
            }
        }
        const auto timeout = audio.valid() ? std::clamp<std::int64_t>(next - before, 0, 250'000'000) : 250'000'000;
        const int n = poller.wait(ready, timeout);
        apply();
        bool changed = false;
        for (int i = 0; i < n; ++i)
        {
            const auto tag = ready[static_cast<std::size_t>(i)].tag;
            if (tag == 3)
            {
                stop_.consume();
                continue;
            }
            auto& socket = tag == kAudio ? audio : sockets[tag];
            base::os::Datagram info;
            // Bound each drain so timing, shutdown and beat reception all make progress.
            for (int batch = 0; batch < 32 && socket.receive(buffer, info); ++batch)
            {
                const std::int64_t at = base::os::monotonicNs();
                packets_.fetch_add(1, std::memory_order_relaxed);
                const std::span<const std::byte> bytes{buffer.data(), info.size};
                if (tag == kAudio)
                {
                    if (role != cue_.load(std::memory_order_acquire))
                        continue;
                    if (touch && touch->receive(bytes, info.from, at))
                        audio.sendTo(info.from, ports_.peerTouch, TouchMixer::handover());
                    if (player && local(info.from))
                    {
                        if (player->reply(bytes, info.from, at, reply))
                        {
                            sendFailed = ! audio.sendTo(info.from, ports_.peerTouch, reply);
                            linkState_.store(sendFailed ? State::Unavailable : player->state());
                        }
                        else if (! sendFailed)
                            linkState_.store(player->state());
                    }
                    continue;
                }
                const Packet p = parse(bytes, kRoles[tag]);
                if (ours(p, info.from))
                    continue;
                if (touch && local(info.from))
                    touch->observe(p, info.from, at);
                if (player && local(info.from))
                    player->observe(p, info.from, at);
                changed = f.onPacket(p, at) || changed;
            }
        }
        const auto now = monotonicNs();
        const bool automatic = following_.load(std::memory_order_relaxed) &&
                               static_cast<MasterChoice>(master_.load(std::memory_order_relaxed)) == MasterChoice::Auto;
        if (player && now >= next && cue_.load(std::memory_order_acquire) == Input::LinkSend)
        {
            const auto previous = player->number();
            player->tick(now);
            next = now + TouchPlayer::kStatus;
            const bool advertise = now >= announce || player->number() != previous;
            if (advertise)
            {
                interfaces = networkInterfaces();
                announce = now + TouchMixer::kAnnounce;
            }
            const auto target = player->mixer();
            if (const auto* nic = local(target); nic && player->number())
            {
                // A preview source has no tempo or deck to announce to the other players, but AUTO needs their status.
                if (advertise && automatic)
                    broadcast(*nic, target, player->presence(*nic));
                else if (advertise)
                    sockets[0].sendTo(target, ports_.peerAnnounce, player->presence(*nic));
                sockets[2].sendTo(target, ports_.peerStatus, player->status());
            }
            cueSource_.store(static_cast<int>(player->number()));
            if (player->state() != State::Preview)
                sendFailed = false;
            linkState_.store(sendFailed ? State::Unavailable : player->state());
        }
        if (touch && now >= next && cue_.load(std::memory_order_acquire) == Input::Link)
        {
            const auto periods = 1 + (now - next) / TouchMixer::kPeriod;
            next += periods * TouchMixer::kPeriod;
            touch->tick(now, static_cast<std::uint32_t>(periods));
            if (now >= announce)
            {
                interfaces = networkInterfaces();
                announce = now + TouchMixer::kAnnounce;
                // One keep-alive per subnet with a known player. A second mixer must also see
                // our number. Audio timing and handovers always go directly to the player.
                if (! touch->conflict())
                    for (const auto& nic : interfaces)
                    {
                        const auto& peers = touch->peers();
                        const auto peer = std::find_if(peers.begin(), peers.end(), [&](const TouchMixer::Peer& p)
                                                       { return p.seen > now && local(p.address) == &nic; });
                        if (peer == peers.end())
                            continue;
                        broadcast(nic, peer->address, touch->presence(nic));
                    }
            }
            if (touch->ready())
                timing(true);
            else
                next = std::min(announce, now + 100'000'000);
            cueSource_.store(touch->audible());
            linkState_.store(touch->conflict()  ? State::MixerPresent
                             : touch->audible() ? State::Preview
                             : touch->ready()   ? State::Ready
                                                : State::Waiting);
        }
        if (! automatic)
            hello = self = 0;
        else if (hello == 0)
            hello = now + kListenNs;
        else if (now >= hello)
        {
            hello = now + TouchMixer::kAnnounce;
            interfaces = networkInterfaces();
            const auto taken = [&](int number)
            { return std::ranges::any_of(f.devices(), [&](const Device& d) { return d.number == number; }); };
            // LINK CUE's mixer and LINK SEND's player are announced already. The players answer those as well.
            if ((touch && ! touch->conflict()) || (player && player->number() != 0 && local(player->mixer())))
                self = 0;
            else if (self == 0 || taken(self))
            {
                // From a random start, so that two units that took the same number do not move on together.
                const int offset = static_cast<int>(now / 1000 % kNumbers);
                self = 0;
                for (int i = 0; i < kNumbers && self == 0; ++i)
                    if (const int number = kFirstNumber + (offset + i) % kNumbers; ! taken(number))
                        self = number;
            }
            if (self != 0)
                for (const auto& nic : interfaces)
                {
                    const auto devices = f.devices();
                    const auto known = std::ranges::find_if(devices, [&](const Device& d) { return local({d.ip}) == &nic; });
                    if (known != devices.end())
                        broadcast(nic, {known->ip}, keepAlive(Announce::Player, self, 1 + static_cast<int>(devices.size()),
                                                              nic.mac, nic.address.octets));
                }
        }
        changed = f.tick(now) || changed;
        if (changed)
            publish();
        else
            followed_.store(f.master(), std::memory_order_relaxed);
    }
    closeCue();
}
} // namespace pdjl

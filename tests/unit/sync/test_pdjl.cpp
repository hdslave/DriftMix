// sync/ProDjLink (plan §9.3, A p.71–73): packet parsing on synthetic fixtures built from the documented layout
// (sync/PdjlPackets.h; no captured device data), master selection, the beat grid, the listener over UDP loopback and
// the engine following the published grid.
#include "base/os/Socket.h"
#include "base/os/Time.h"
#include "base/threads/ThreadMap.h"
#include "sync/ProDjLink.h"
#include "unit/engine/VoiceHarness.h"
#include "unit/midi/MidiRig.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

using engine::midi_rt::BeatGrid;
using pdjl::MasterChoice;
using pdjl::Packet;
using pdjl::PacketKind;

namespace
{
constexpr std::int64_t kMs = 1'000'000;

struct Fixture
{
    std::vector<std::byte> b;
    explicit Fixture(std::size_t size, std::uint8_t kind) : b(size)
    {
        for (std::size_t i = 0; i < pdjl::kMagic.size(); ++i)
            b[i] = std::byte {pdjl::kMagic[i]};
        u8(0x0a, kind);
    }
    void u8(std::size_t at, unsigned v) { b[at] = static_cast<std::byte>(v & 0xff); }
    void u16(std::size_t at, unsigned v)
    {
        u8(at, v >> 8);
        u8(at + 1, v);
    }
    void u32(std::size_t at, std::uint32_t v)
    {
        u16(at, v >> 16);
        u16(at + 2, v & 0xffff);
    }
    void name(std::size_t at, const std::string& n)
    {
        for (std::size_t i = 0; i < n.size(); ++i)
            u8(at + i, static_cast<unsigned char>(n[i]));
    }
};

Fixture keepAlive(int device, const std::string& name)
{
    Fixture f(0x36, 0x06);
    f.name(0x0c, name);
    f.u8(0x24, static_cast<unsigned>(device));
    for (unsigned i = 0; i < 4; ++i)
        f.u8(0x2c + i, i == 0 ? 169 : (i == 1 ? 254 : i));
    return f;
}
Fixture beat(int device, const std::string& name, unsigned bpm100, std::uint32_t pitch, int beatInBar)
{
    Fixture f(0x60, 0x28);
    f.name(0x0b, name);
    f.u8(0x21, static_cast<unsigned>(device));
    f.u32(0x24, 468);
    f.u32(0x2c, 1406);
    f.u32(0x54, pitch);
    f.u16(0x5a, bpm100);
    f.u8(0x5c, static_cast<unsigned>(beatInBar));
    f.u8(0x5f, static_cast<unsigned>(device));
    return f;
}
Fixture cdjStatus(int device, const std::string& name, std::uint8_t flags, unsigned bpm100, std::uint32_t pitch)
{
    Fixture f(0xd4, 0x0a);
    f.name(0x0b, name);
    f.u8(0x21, static_cast<unsigned>(device));
    f.u8(0x89, flags);
    f.u32(0x8c, pitch);
    f.u16(0x92, bpm100);
    f.u32(0xa0, 77);
    f.u8(0xa6, 2);
    return f;
}
Fixture mixerStatus(int device, std::uint8_t flags, unsigned bpm100)
{
    Fixture f(0x38, 0x29);
    f.name(0x0b, "DJM-900NXS2");
    f.u8(0x21, static_cast<unsigned>(device));
    f.u8(0x27, flags);
    f.u32(0x28, pdjl::kPitchNormal);
    f.u16(0x2e, bpm100);
    f.u8(0x37, 3);
    return f;
}
Packet parse(const Fixture& f, std::uint16_t port) { return pdjl::parse(f.b, port); }

constexpr std::uint8_t kMasterPlaying = pdjl::flags::kMaster | pdjl::flags::kPlaying;
} // namespace

TEST_CASE("pdjl packets: keep-alive, beat, CDJ status, mixer status")
{
    auto p = parse(keepAlive(2, "CDJ-2000NXS2"), pdjl::kPortAnnounce);
    CHECK(p.kind == PacketKind::KeepAlive);
    CHECK(p.device == 2);
    CHECK(p.deviceName() == "CDJ-2000NXS2");
    CHECK(p.ip[0] == 169);
    CHECK(p.ip[1] == 254);

    p = parse(beat(3, "CDJ-3000", 12800, pdjl::kPitchNormal + pdjl::kPitchNormal / 50, 4), pdjl::kPortBeat);
    CHECK(p.kind == PacketKind::Beat);
    CHECK(p.device == 3);
    CHECK(p.beatInBar == 4);
    CHECK(p.nextBeatMs == 468);
    CHECK(p.nextBarMs == 1406);
    CHECK(p.bpm100 == 12800);
    CHECK(std::fabs(p.effectiveBpm() - 128.0 * 1.02) < 1e-3); // +2 % pitch (the integer pitch rounds)

    p = parse(cdjStatus(1, "XDJ-1000MK2", kMasterPlaying, 17400, pdjl::kPitchNormal), pdjl::kPortStatus);
    CHECK(p.kind == PacketKind::CdjStatus);
    CHECK(p.master());
    CHECK(p.playing());
    CHECK(p.beatNumber == 77);
    CHECK(p.beatInBar == 2);
    CHECK(p.effectiveBpm() == 174.0);

    p = parse(mixerStatus(33, pdjl::flags::kMaster, 12000), pdjl::kPortStatus);
    CHECK(p.kind == PacketKind::MixerStatus);
    CHECK(p.device == 33);
    CHECK(p.master());
    CHECK(p.beatInBar == 3);
}

TEST_CASE("pdjl packets: wrong magic, short, wrong port, no track")
{
    auto f = beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1);
    CHECK(parse(f, pdjl::kPortStatus).kind == PacketKind::None); // a beat is only a beat on 50001
    auto bad = f;
    bad.u8(0, 0x00);
    CHECK(parse(bad, pdjl::kPortBeat).kind == PacketKind::None);
    auto shorter = f;
    shorter.b.resize(0x50);
    CHECK(parse(shorter, pdjl::kPortBeat).kind == PacketKind::None);
    CHECK(pdjl::parse({}, pdjl::kPortBeat).kind == PacketKind::None);
    auto none = beat(1, "CDJ-3000", pdjl::kNoBpm, pdjl::kPitchNormal, 1);
    CHECK(parse(none, pdjl::kPortBeat).effectiveBpm() == 0.0);
}

TEST_CASE("pdjl follower: AUTO follows the player that flags itself master, its beats place the grid")
{
    pdjl::ProDjLinkFollower f;
    std::int64_t t = 1000 * kMs;
    CHECK_FALSE(f.onPacket(parse(cdjStatus(1, "CDJ-3000", pdjl::flags::kPlaying, 12800, pdjl::kPitchNormal),
                                 pdjl::kPortStatus), t));
    f.onPacket(parse(cdjStatus(2, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), t);
    CHECK(f.master() == 2);
    CHECK_FALSE(f.grid().valid); // BAR SYNC: no beat yet
    CHECK_FALSE(f.onPacket(parse(beat(1, "CDJ-3000", 12800, pdjl::kPitchNormal, 1), pdjl::kPortBeat), t + kMs));
    REQUIRE(f.onPacket(parse(beat(2, "CDJ-3000", 12000, pdjl::kPitchNormal, 3), pdjl::kPortBeat), t + 2 * kMs));
    CHECK(f.grid().valid);
    CHECK(f.grid().beatNs == t + 2 * kMs);
    CHECK(f.grid().beatInBar == 3);
    CHECK(f.grid().bpm == 120.0);
    CHECK(f.grid().mode == BeatGrid::Bar);
    CHECK_FALSE(f.onPacket(parse(keepAlive(2, "CDJ-3000"), pdjl::kPortAnnounce), t + 3 * kMs));
    CHECK(f.grid().valid);
    CHECK(f.grid().beatNs == t + 2 * kMs);
    // A pitch move between beats updates the tempo.
    REQUIRE(f.onPacket(parse(cdjStatus(2, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal / 2 * 3),
                             pdjl::kPortStatus),
                       t + 100 * kMs));
    CHECK(f.grid().bpm == 180.0);
    // Network latency compensation.
    f.setLatencyNs(3 * kMs);
    f.onPacket(parse(beat(2, "CDJ-3000", 12000, pdjl::kPitchNormal, 4), pdjl::kPortBeat), t + 500 * kMs);
    CHECK(f.grid().beatNs == t + 497 * kMs);
}

TEST_CASE("pdjl follower: master handoff, MASTER PLAYER n, the master's silence")
{
    pdjl::ProDjLinkFollower f;
    std::int64_t t = 0;
    f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), t);
    f.onPacket(parse(beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1), pdjl::kPortBeat), t);
    REQUIRE(f.grid().valid);
    // Player 2 takes over: the grid waits for its first beat.
    f.onPacket(parse(cdjStatus(1, "CDJ-3000", pdjl::flags::kPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus),
               t + 10 * kMs);
    f.onPacket(parse(cdjStatus(2, "CDJ-3000", kMasterPlaying, 12500, pdjl::kPitchNormal), pdjl::kPortStatus),
               t + 20 * kMs);
    CHECK(f.master() == 2);
    CHECK_FALSE(f.grid().valid);
    f.onPacket(parse(beat(2, "CDJ-3000", 12500, pdjl::kPitchNormal, 2), pdjl::kPortBeat), t + 30 * kMs);
    CHECK(f.grid().valid);
    CHECK(f.grid().bpm == 125.0);
    // MASTER PLAYER 1: player 1 whatever the flags.
    f.setMaster(MasterChoice::Player1);
    f.onPacket(parse(beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1), pdjl::kPortBeat), t + 40 * kMs);
    CHECK(f.master() == 1);
    CHECK(f.grid().bpm == 120.0);
    f.setMaster(MasterChoice::Player4); // not on the network: nothing followed
    CHECK(f.tick(t + 50 * kMs));
    CHECK(f.master() == 0);
    CHECK_FALSE(f.grid().valid);
    // Without status or beats, the grid expires even if keep-alives continue.
    f.setMaster(MasterChoice::Auto);
    f.onPacket(parse(beat(2, "CDJ-3000", 12500, pdjl::kPitchNormal, 2), pdjl::kPortBeat), t + 60 * kMs);
    REQUIRE(f.grid().valid);
    CHECK_FALSE(f.tick(t + 60 * kMs + pdjl::ProDjLinkFollower::kLossNs / 2));
    CHECK_FALSE(f.onPacket(parse(keepAlive(2, "CDJ-3000"), pdjl::kPortAnnounce),
                           t + 60 * kMs + pdjl::ProDjLinkFollower::kLossNs / 2));
    CHECK(f.tick(t + 61 * kMs + pdjl::ProDjLinkFollower::kLossNs));
    CHECK_FALSE(f.grid().valid);
}

TEST_CASE("pdjl follower: AUTO needs every player on the compatibility list")
{
    pdjl::ProDjLinkFollower f;
    f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), 0);
    CHECK(f.autoAvailable());
    CHECK(f.master() == 1);
    f.onPacket(parse(cdjStatus(2, "CDJ-850", pdjl::flags::kPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), 1);
    CHECK_FALSE(f.autoAvailable());
    CHECK(f.master() == 0);
    f.setMaster(MasterChoice::Player1); // a fixed master still works
    f.onPacket(parse(beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1), pdjl::kPortBeat), 2);
    CHECK(f.master() == 1);
    CHECK(f.grid().valid);
    // The mixer is not a player: it does not block AUTO.
    pdjl::ProDjLinkFollower g;
    g.onPacket(parse(mixerStatus(33, 0, 12000), pdjl::kPortStatus), 0);
    g.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), 0);
    CHECK(g.autoAvailable());
    CHECK(g.master() == 1);
}

TEST_CASE("pdjl follower: BPM SYNC follows the tempo from status alone; BEAT / BAR wait for a beat")
{
    pdjl::ProDjLinkFollower f;
    f.setMode(BeatGrid::Bpm);
    REQUIRE(f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 13000, pdjl::kPitchNormal), pdjl::kPortStatus), 0));
    CHECK(f.grid().valid);
    CHECK(f.grid().bpm == 130.0);
    CHECK(f.grid().mode == BeatGrid::Bpm);
    f.setMode(BeatGrid::Beat);
    CHECK(f.tick(1));
    CHECK(f.grid().mode == BeatGrid::Beat);
}

TEST_CASE("pdjl follower: a tempo no player can have is ignored")
{
    pdjl::ProDjLinkFollower f;
    f.setMaster(MasterChoice::Player1);
    REQUIRE(f.onPacket(parse(beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1), pdjl::kPortBeat), 0));
    const auto before = f.grid();
    CHECK_FALSE(f.onPacket(parse(beat(1, "CDJ-3000", 12000, 0xffffffffu, 2), pdjl::kPortBeat), 10 * kMs));
    CHECK_FALSE(f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 65000, pdjl::kPitchNormal * 2),
                                 pdjl::kPortStatus), 20 * kMs));
    CHECK(f.grid().valid);
    CHECK(f.grid().bpm == before.bpm);
    CHECK(f.grid().beatNs == before.beatNs);
    CHECK(f.tick(pdjl::ProDjLinkFollower::kLossNs + kMs)); // nor does such a packet stand for the master
    CHECK_FALSE(f.grid().valid);
    // The fastest a player goes: 200 % pitch. The slowest: the pitch down to a stop, which holds the last tempo.
    REQUIRE(f.onPacket(parse(beat(1, "CDJ-3000", 30000, pdjl::kPitchNormal * 2, 1), pdjl::kPortBeat), 3000 * kMs));
    CHECK(f.grid().bpm == 600.0);
    CHECK(f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal / 100),
                           pdjl::kPortStatus), 3010 * kMs));
    CHECK_FALSE(f.grid().valid);
}

TEST_CASE("pdjl follower: AUTO lets a master go when its status packets stop")
{
    pdjl::ProDjLinkFollower f;
    f.onPacket(parse(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12000, pdjl::kPitchNormal), pdjl::kPortStatus), 0);
    std::int64_t t = 0;
    for (; t < 5000 * kMs; t += 500 * kMs) // beats alone keep the player on the list, not its role
    {
        f.onPacket(parse(beat(1, "CDJ-3000", 12000, pdjl::kPitchNormal, 1), pdjl::kPortBeat), t);
        f.tick(t);
        if (t <= 2000 * kMs)
            CHECK(f.master() == 1);
    }
    CHECK(f.master() == 0);
    CHECK_FALSE(f.grid().valid);
    // Another player has taken over meanwhile.
    f.onPacket(parse(cdjStatus(2, "CDJ-3000", kMasterPlaying, 12800, pdjl::kPitchNormal), pdjl::kPortStatus), t);
    CHECK(f.master() == 2);
}

TEST_CASE("pdjl packets: our keep-alive names the port it came from")
{
    const std::array<std::uint8_t, 6> mac {0xc8, 0x3d, 0xfc, 1, 2, 3};
    const std::array<std::uint8_t, 4> ip {169, 254, 9, 9};
    const auto a = pdjl::keepAlive(pdjl::Announce::Player, 9, 3, mac, ip);
    const auto p = pdjl::parse(a, pdjl::kPortAnnounce);
    CHECK(p.kind == PacketKind::KeepAlive);
    CHECK(p.device == 9);
    CHECK(p.deviceName() == "DriftMix");
    CHECK(p.mac == mac);
    CHECK(p.ip == ip);
    CHECK_FALSE(p.protectedLink);
    CHECK(a[0x25] == std::byte {1});
    CHECK(a[0x30] == std::byte {3});
    CHECK(a[0x34] == std::byte {1});
    CHECK(a[0x35] == std::byte {0x64}); // a CDJ-3000 set to player 5 or 6 stays on the network
    CHECK(pdjl::keepAlive(pdjl::Announce::Mixer, 33, 1, mac, ip)[0x34] == std::byte {2});
}

TEST_CASE("pdjl listener: AUTO announces the unit so that players say who the master is, PLAYER n stays silent")
{
    using namespace base::os;
    const auto ip = Ipv4::loopback();
    auto player = UdpSocket::bind(ip, 0);
    REQUIRE(player.ok());
    const auto port = player->localPort();
    engine::midi_rt::MidiHub hub;
    const auto map = base::threads::desktopThreadMap();
    pdjl::ProDjLinkListener l(hub, map);
    l.setFollowing(true);
    REQUIRE(l.start(ip, {0, 0, 0, 0, port, port, port}).ok());
    auto hello = keepAlive(1, "CDJ-3000");
    hello.u32(0x2c, 0x7f000001);
    // The number of the next announcement within `ms`, 0 = none.
    const auto heard = [&](std::int64_t ms)
    {
        std::array<std::byte, 256> bytes {};
        Datagram info;
        for (const auto until = monotonicNs() + ms * kMs; monotonicNs() < until; sleepForNs(kMs))
            if (player->receive(bytes, info) && info.size == 54)
                return pdjl::parse(std::span(bytes).first(info.size), pdjl::kPortAnnounce).device;
        return 0;
    };
    CHECK(heard(2600) == 0); // nobody on the link: nothing to say
    REQUIRE(player->sendTo(ip, l.boundPorts()[0], hello.b));
    const int number = heard(4000);
    CHECK(number >= 7);
    CHECK(number <= 15);
    // As a player does, answer the announcement with the status that names the master.
    REQUIRE(player->sendTo(ip, l.boundPorts()[2], cdjStatus(1, "CDJ-3000", kMasterPlaying, 12600, pdjl::kPitchNormal).b));
    for (const auto until = monotonicNs() + 1000 * kMs; l.followedMaster() != 1 && monotonicNs() < until;)
        sleepForNs(kMs);
    CHECK(l.followedMaster() == 1);
    // Another device with our number: we move.
    hello.u8(0x24, static_cast<unsigned>(number));
    REQUIRE(player->sendTo(ip, l.boundPorts()[0], hello.b));
    const int moved = heard(4000);
    CHECK(moved >= 7);
    CHECK(moved <= 15);
    CHECK(moved != number);
    l.setMaster(MasterChoice::Player1);
    heard(300); // one may be on its way
    CHECK(heard(2000) == 0);
}

TEST_CASE("pdjl listener: packets over UDP reach the hub's grid")
{
    engine::midi_rt::MidiHub hub;
    const auto map = base::threads::desktopThreadMap();
    pdjl::ProDjLinkListener l(hub, map);
    REQUIRE(l.start(base::os::Ipv4::loopback(), pdjl::ListenerPorts {0, 0, 0}).ok());
    const auto ports = l.boundPorts();
    auto tx = base::os::UdpSocket::bind(base::os::Ipv4::loopback(), 0);
    REQUIRE(tx.ok());
    const auto seq0 = hub.gridSeq();
    const auto send = [&](const Fixture& f, std::uint16_t port) { REQUIRE(tx.value().sendTo(base::os::Ipv4::loopback(), port, f.b)); };
    send(keepAlive(1, "CDJ-3000"), ports[0]);
    send(cdjStatus(1, "CDJ-3000", kMasterPlaying, 12600, pdjl::kPitchNormal), ports[2]);
    const std::int64_t statusUntil = base::os::monotonicNs() + 2000 * kMs;
    while ((l.packets() < 2 || l.followedMaster() != 1) && base::os::monotonicNs() < statusUntil)
        base::os::sleepForNs(kMs);
    REQUIRE(l.followedMaster() == 1);
    const std::int64_t sent = base::os::monotonicNs();
    send(beat(1, "CDJ-3000", 12600, pdjl::kPitchNormal, 2), ports[1]);
    const std::int64_t until = base::os::monotonicNs() + 2000 * kMs;
    while ((hub.gridSeq() == seq0 || ! hub.grid().valid) && base::os::monotonicNs() < until)
        base::os::sleepForNs(kMs);
    const auto g = hub.grid();
    REQUIRE(g.valid);
    CHECK(g.bpm == 126.0);
    CHECK(g.beatInBar == 2);
    CHECK(g.beatNs >= sent);
    CHECK(g.beatNs - sent < 500 * kMs);
    CHECK(l.followedMaster() == 1);
    CHECK(l.packets() == 3);
    l.stop();
    CHECK_FALSE(hub.grid().valid);
}

TEST_CASE("pdjl: the engine follows the published grid (BEAT SYNC) through the MIDI stage")
{
    miditest::Rig r;
    r.midi().setSyncSource(engine::midi_rt::SyncSource::ProDjLink);
    r.play(120.0);
    r.blocks(10);
    BeatGrid g;
    g.valid = true;
    g.beatNs = static_cast<std::int64_t>(30000.0 * 1.0e9 / base::kEngineRate); // a beat at frame 30,000
    g.bpm = 124.0;
    g.mode = BeatGrid::Beat;
    r.midi().hub().publishGrid(g);
    r.blocks(static_cast<int>(2.0 * base::kEngineRate / engine::kBlockFrames));
    CHECK(std::fabs(r.e->transport().effectiveBpm() - 124.0) < 0.5);
    const double beats = (static_cast<double>(r.frame()) - 30000.0) * 124.0 / (60.0 * base::kEngineRate);
    CHECK(std::fabs(std::remainder(r.e->transport().ppq() - beats, 1.0)) < 0.002);
}

namespace
{
Fixture touchData(unsigned player, std::uint32_t count, bool engage = false)
{
    Fixture a(0x56c, 0x1e);
    a.name(11, "CDJ-3000");
    a.u8(31, 1);
    a.u8(32, 6);
    a.u8(33, player);
    a.u16(34, 0x56c);
    a.u8(36, engage ? 1 : 0);
    a.u32(40, count);
    if (! engage)
        for (std::size_t i = 44; i < a.b.size(); i += 4)
        {
            a.u8(i, 1);
            a.u8(i + 1, 0x40);
            a.u8(i + 3, 0xe0);
        }
    return a;
}

Fixture touchStatus(int player)
{
    auto f = cdjStatus(player, "CDJ-3000", 0, 12500, pdjl::kPitchNormal);
    f.u8(0xcd, 0x20);
    return f;
}
} // namespace

TEST_CASE("pdjl Link Cue accepts a known Touch player and honours mixer ownership", "[driftmix]")
{
    using Mixer = pdjl::TouchMixer;
    Mixer::Cue buffer;
    buffer.prepare(44100);
    Mixer mixer(buffer);
    const auto player = parse(keepAlive(1, "CDJ-3000"), pdjl::kPortAnnounce);
    const Mixer::Address from{player.ip}, other{{169, 254, 2, 7}};
    Mixer::Interface eth;
    eth.up = true;
    eth.address = {{169, 254, 2, 10}};
    eth.netmask = {{255, 255, 0, 0}};
    eth.broadcastAddress = {{169, 254, 255, 255}};
    CHECK(Mixer::local(eth, from));
    CHECK_FALSE(Mixer::local(eth, eth.broadcastAddress));
    CHECK_FALSE(Mixer::local(eth, Mixer::Address::loopback()));
    const auto status = parse(touchStatus(1), pdjl::kPortStatus);
    REQUIRE(status.touchAudio);
    mixer.observe(player, from, 0);
    mixer.observe(status, other, 0);
    mixer.tick(0);
    CHECK_FALSE(mixer.ready());
    mixer.observe(status, from, 0);
    mixer.tick(0);
    REQUIRE(mixer.ready());
    const auto presence = pdjl::parse(mixer.presence(eth), pdjl::kPortAnnounce);
    CHECK(presence.ip == eth.address.octets);
    CHECK(presence.device == 33);
    CHECK(presence.deviceName() == "DriftMix");
    const auto clock = mixer.timing(true);
    CHECK(clock[10] == std::byte{0x20});
    CHECK(clock[33] == std::byte{33});
    CHECK(clock[35] == std::byte{6});
    CHECK(clock[39] == std::byte{2});
    CHECK(clock[40] == std::byte{1});
    CHECK(clock[41] == std::byte{0});
    auto request = touchData(1, 2, true);
    CHECK_FALSE(mixer.receive(request.b, other, 0));
    CHECK_FALSE(mixer.receive(touchData(1, 2).b, from, 0));
    CHECK_FALSE(mixer.receive(touchData(1, 3, true).b, from, 0));
    CHECK_FALSE(mixer.receive(touchData(19, 2, true).b, from, 0));
    CHECK_FALSE(mixer.receive(std::span(request.b).first(44), from, 0));
    request.u16(34, 45);
    CHECK_FALSE(mixer.receive(request.b, from, 0));
    REQUIRE(mixer.elected() == 0);
    REQUIRE(mixer.receive(touchData(1, 2, true).b, from, 0));
    CHECK(mixer.handover()[10] == std::byte{0x1f});
    CHECK(mixer.timing(true)[41] == std::byte{1});
    CHECK(mixer.timing(false)[40] == std::byte{0});
    mixer.tick(7 * kMs);
    const auto a = touchData(1, 3);
    mixer.receive(a.b, from, 7 * kMs);
    mixer.receive(a.b, from, 7 * kMs);
    REQUIRE(mixer.audible() == 1);
    std::array<float, base::kBlockFrames> left{}, right{};
    buffer.mix(left.data(), right.data(), true);
    CHECK(left.back() == 0); // duplicate doesn't prime the buffer
    mixer.tick(14 * kMs);
    mixer.receive(touchData(1, 4).b, from, 14 * kMs);
    buffer.mix(left.data(), right.data(), true);
    CHECK(left.back() == 16385.0f / 32768.0f);
    CHECK(right.back() == -0.25f);

    auto second = player;
    second.device = 2;
    second.ip = other.octets;
    mixer.observe(second, other, 14 * kMs);
    mixer.observe(parse(touchStatus(2), pdjl::kPortStatus), other, 14 * kMs);
    mixer.tick(21 * kMs);
    REQUIRE(mixer.receive(touchData(2, 5, true).b, other, 21 * kMs));
    CHECK_FALSE(mixer.receive(touchData(1, 4, true).b, from, 22 * kMs)); // late touch from the old player
    mixer.receive(touchData(1, 5).b, from, 21 * kMs);
    CHECK(mixer.elected() == 2);
    CHECK(mixer.audible() == 0);
    left.fill(0);
    buffer.mix(left.data(), right.data(), true);
    CHECK(left.back() == 0); // old cue fades in one block
    mixer.tick(120 * kMs, 14);
    CHECK(mixer.elected() == 0);
    mixer.observe(parse(mixerStatus(33, 0, 12300), pdjl::kPortStatus), other, 121 * kMs);
    mixer.tick(122 * kMs);
    CHECK(mixer.conflict());
    CHECK_FALSE(mixer.ready());
    CHECK_FALSE(mixer.receive(touchData(1, 20, true).b, from, 122 * kMs));
    mixer.tick(7000 * kMs);
    CHECK_FALSE(mixer.conflict());
    CHECK_FALSE(mixer.ready()); // expired peers need fresh announcements and status
    mixer.observe(player, from, 7000 * kMs);
    mixer.observe(status, from, 7000 * kMs);
    mixer.tick(7001 * kMs);
    CHECK(mixer.ready());
    auto locked = keepAlive(1, "CDJ-3000");
    locked.u8(0x35, 0x80);
    mixer.observe(parse(locked, pdjl::kPortAnnounce), from, 7002 * kMs);
    CHECK_FALSE(mixer.ready());
}

TEST_CASE("pdjl Link Cue loopback negotiates, plays and releases without stopping beat sync", "[driftmix]")
{
    using namespace base::os;
    engine::midi_rt::MidiHub hub;
    engine::mix::LinkCue buffer;
    buffer.prepare(44100);
    const auto map = base::threads::desktopThreadMap();
    pdjl::ProDjLinkListener listener(hub, map, &buffer);
    const auto ip = Ipv4::loopback();
    auto player = UdpSocket::bind(ip, 0);
    REQUIRE(player.ok());
    const auto port = player->localPort();
    REQUIRE(listener.start(ip, {0, 0, 0, 0, port, port}).ok());
    REQUIRE(listener.touchPort() == 0);
    listener.setLinkCue(true);
    const auto deadline = monotonicNs() + 5000 * kMs;
    while (! listener.touchPort() && monotonicNs() < deadline)
        sleepForNs(kMs);
    REQUIRE(listener.touchPort() != 0);
    auto ka = keepAlive(1, "CDJ-3000");
    ka.u32(0x2c, 0x7f000001);
    REQUIRE(player->sendTo(ip, listener.boundPorts()[0], ka.b));
    bool announced = false, handover = false, elected = false, requested = false;
    int sent = 0;
    std::array<std::byte, 128> data{};
    Datagram d;
    while (monotonicNs() < deadline && (sent < 3 || listener.cueSource() != 1))
    {
        if (! player->receive(data, d))
        {
            sleepForNs(kMs);
            continue;
        }
        if (d.size == 54 && data[10] == std::byte{6})
        {
            announced = true;
            REQUIRE(player->sendTo(ip, listener.boundPorts()[2], touchStatus(1).b));
        }
        if (d.size == 36 && data[10] == std::byte{0x1f})
            handover = true;
        if (d.size != 42 || data[10] != std::byte{0x20} || data[40] != std::byte{1})
            continue;
        elected = data[41] == std::byte{1};
        if (requested && ! elected)
            continue;
        auto reply = touchData(1, 0, ! elected);
        std::copy_n(data.begin() + 36, 4, reply.b.begin() + 40);
        REQUIRE(player->sendTo(ip, listener.touchPort(), reply.b));
        requested = true;
        if (elected)
            ++sent;
    }
    REQUIRE(announced);
    REQUIRE(handover);
    REQUIRE(elected);
    REQUIRE(listener.cueSource() == 1);
    std::array<float, base::kBlockFrames> l{}, r{};
    buffer.mix(l.data(), r.data(), true);
    CHECK(l.back() > 0.49f);
    CHECK(r.back() == -0.25f);
    listener.setLinkCue(false);
    const auto until = monotonicNs() + 1000 * kMs;
    while (listener.linkState() != base::LinkState::Off && monotonicNs() < until)
        sleepForNs(kMs);
    CHECK(listener.touchPort() == 0);
    CHECK(listener.cueSource() == 0);
    CHECK(listener.running());
    REQUIRE(player->sendTo(ip, listener.boundPorts()[2],
                           cdjStatus(1, "CDJ-3000", kMasterPlaying, 12600, pdjl::kPitchNormal).b));
    while (listener.followedMaster() != 1 && monotonicNs() < until)
        sleepForNs(kMs);
    CHECK(listener.followedMaster() == 1);
}

TEST_CASE("pdjl Link Cue reports a busy audio port and retries independently of sync", "[driftmix]")
{
    using namespace base::os;
    engine::midi_rt::MidiHub hub;
    engine::mix::LinkCue buffer;
    const auto map = base::threads::desktopThreadMap();
    pdjl::ProDjLinkListener listener(hub, map, &buffer);
    const auto ip = Ipv4::loopback();
    auto occupied = UdpSocket::bind(ip, 0, false);
    REQUIRE(occupied.ok());
    const auto port = occupied->localPort();
    listener.setLinkCue(true);
    CHECK_FALSE(listener.start(ip, {port, 0, 0, 0}).ok());
    CHECK(listener.linkState() == base::LinkState::Unavailable);
    REQUIRE(listener.start(ip, {0, 0, 0, port}).ok());
    const auto waitFor = [&](base::LinkState state)
    {
        const auto until = monotonicNs() + 1000 * kMs;
        while (listener.linkState() != state && monotonicNs() < until)
            sleepForNs(kMs);
        REQUIRE(listener.linkState() == state);
    };
    waitFor(base::LinkState::Unavailable);
    CHECK(listener.running());
    listener.setLinkCue(false);
    waitFor(base::LinkState::Off);
    occupied.value() = UdpSocket{};
    listener.setLinkCue(true);
    waitFor(base::LinkState::Waiting);
    CHECK(listener.touchPort() == port);
    listener.stop();
    CHECK(listener.touchPort() == 0);
    CHECK(listener.linkState() == base::LinkState::Off);
}

TEST_CASE("pdjl Link Send routes a section only on its mixer's clock and yields to a new player", "[driftmix]")
{
    using namespace pdjl;
    const TouchMixer::Address from{{169, 254, 2, 3}}, other{{169, 254, 2, 4}};
    std::vector<float> left(4096, 0.125f), right(4096, -0.125f);
    std::fill_n(left.data(), 1024, -0.5f);
    voicetest::TestBuffer clip(left, right);
    LinkAudition source;
    source.setGain(1.0f);
    REQUIRE(source.submit({clip.get(), 1024, 4096, false, true}));
    TouchPlayer player(source);
    TouchMixer::Cue cue;
    TouchMixer mixer(cue);
    TouchPlayer::Audio packet;
    player.observe(parse(keepAlive(1, "CDJ-3000"), kPortAnnounce), from, 0);
    player.tick(0);
    CHECK(player.state() == base::LinkState::Waiting);
    player.observe(parse(keepAlive(33, "DJM"), kPortAnnounce), from, 0);
    player.tick(0);
    REQUIRE(player.number() == 2);
    CHECK(player.state() == base::LinkState::Negotiating);
    TouchMixer::Interface nic;
    nic.address = other;
    mixer.observe(pdjl::parse(player.presence(nic), kPortAnnounce), other, 0);
    const auto status = pdjl::parse(player.status(), kPortStatus);
    CHECK(status.device == 2);
    CHECK(status.touchAudio);
    CHECK_FALSE(status.master());
    CHECK_FALSE(status.playing());
    mixer.observe(status, other, 0);
    mixer.tick(0);
    REQUIRE(mixer.ready());
    CHECK_FALSE(player.reply(mixer.timing(true), other, 0, packet));
    player.reply(mixer.timing(false), from, 0, packet);
    CHECK(player.state() == base::LinkState::MixerOff);
    mixer.tick(7 * kMs);
    REQUIRE(player.reply(mixer.timing(true), from, 7 * kMs, packet));
    CHECK(packet[36] == std::byte{1});
    REQUIRE(mixer.receive(packet, other, 7 * kMs));
    CHECK_FALSE(player.reply(mixer.timing(true), from, 7 * kMs, packet));
    for (int t = 2; t <= 4; ++t)
    {
        mixer.tick(t * 7 * kMs);
        REQUIRE(player.reply(mixer.timing(true), from, t * 7 * kMs, packet));
        mixer.receive(packet, other, t * 7 * kMs);
        CHECK(player.state() == base::LinkState::Preview);
        CHECK(mixer.audible() == 2);
    }
    std::array<float, base::kBlockFrames> l{}, r{};
    cue.prepare(44100);
    mixer.tick(35 * kMs);
    REQUIRE(player.reply(mixer.timing(true), from, 35 * kMs, packet));
    mixer.receive(packet, other, 35 * kMs);
    mixer.tick(42 * kMs);
    REQUIRE(player.reply(mixer.timing(true), from, 42 * kMs, packet));
    mixer.receive(packet, other, 42 * kMs);
    cue.mix(l.data(), r.data(), true);
    // The 44.1 kHz preview is resampled before quantization on the 48 kHz wire.
    constexpr double oneStep = 1.0 / 32768.0;
    CHECK(l.back() == Catch::Approx(0.125).margin(oneStep));
    CHECK(r.back() == Catch::Approx(-0.125).margin(oneStep));
    for (int i = 0; i < 3; ++i)
    {
        mixer.tick(49 * kMs + i * 7 * kMs);
        auto takeover = mixer.timing(true);
        takeover[41] = std::byte{3};
        CHECK_FALSE(player.reply(takeover, from, 49 * kMs + i * 7 * kMs, packet));
    }
    source.stop();
    CHECK(clip.get()->refs.load() == 0);
    player.tick(300 * kMs);
    CHECK(player.state() == base::LinkState::Negotiating);
    player.tick(7000 * kMs);
    CHECK(player.state() == base::LinkState::Waiting);
}

TEST_CASE("pdjl Link Send requires a new audition after late timing, ID loss or a takeover", "[driftmix]")
{
    using namespace pdjl;
    const TouchMixer::Address from{{169, 254, 2, 3}};
    std::vector<float> samples(12000, 0.25f);
    voicetest::TestBuffer clip(samples, samples);
    LinkAudition source;
    REQUIRE(source.submit({clip.get(), 0, 12000, false, true}));
    TouchPlayer player(source);
    TouchPlayer::Audio out;
    TouchMixer::Cue ring;
    TouchMixer mixer(ring);
    player.observe(parse(keepAlive(33, "DJM-900NXS2"), kPortAnnounce), from, 0);
    player.tick(0);
    REQUIRE(player.number() == 1);
    const auto clock = [&](int who, bool on = true) {
        mixer.tick(0);
        auto timing = mixer.timing(on);
        timing[41] = std::byte(who);
        return timing;
    };
    REQUIRE(player.reply(clock(0), from, 0, out));
    CHECK(out[36] == std::byte{1});
    REQUIRE(player.reply(clock(1), from, 7 * kMs, out));
    REQUIRE(player.state() == base::LinkState::Preview);
    const auto silent = [&] {
        return std::all_of(out.begin() + 44, out.end(), [](std::byte b) { return b == std::byte{}; });
    };
    REQUIRE_FALSE(silent());
    SECTION("clock gap shorter than the status polling interval")
    {
        const bool sent = player.reply(clock(1), from, 170 * kMs, out);
        CHECK((! sent || silent()));
        CHECK_FALSE(source.generation());
    }
    SECTION("another device takes our number")
    {
        player.observe(parse(keepAlive(1, "CDJ-3000"), kPortAnnounce), from, 10 * kMs);
        player.tick(20 * kMs);
        CHECK(player.number() == 2);
        CHECK_FALSE(source.generation());
        const bool sent = player.reply(clock(2), from, 21 * kMs, out);
        CHECK((! sent || silent()));
    }
    SECTION("a different player wins and the mixer later selects our number")
    {
        CHECK_FALSE(player.reply(clock(2), from, 14 * kMs, out));
        const bool sent = player.reply(clock(1), from, 21 * kMs, out);
        CHECK((! sent || silent()));
        REQUIRE(source.submit({clip.get(), 0, 12000, false, true}));
        REQUIRE(player.reply(clock(0), from, 28 * kMs, out));
        CHECK(out[36] == std::byte{1});
        CHECK(silent());
        REQUIRE(player.reply(clock(1), from, 35 * kMs, out));
        CHECK_FALSE(silent());
    }
    SECTION("mixer cue off suspends audio and resumes only when enabled")
    {
        CHECK_FALSE(player.reply(clock(1, false), from, 14 * kMs, out));
        REQUIRE(player.reply(clock(1, false), from, 21 * kMs, out));
        CHECK(out[35] == std::byte{44});
        CHECK(silent());
        REQUIRE(player.reply(clock(1), from, 28 * kMs, out));
        CHECK_FALSE(silent());
    }
    source.stop();
}

TEST_CASE("pdjl Link Send DJM timing fixture elects, clocks and releases a stereo audition", "[driftmix]")
{
    using namespace pdjl;
    // Synthetic timing from the published layout, independent of our mixer encoder.
    const TouchMixer::Address from{{169, 254, 2, 3}};
    const auto hello = keepAlive(33, "DJM-900NXS2");
    LinkAudition source;
    TouchPlayer player(source);
    player.observe(parse(hello, kPortAnnounce), from, 0);
    TouchPlayer busy(source);
    busy.observe(parse(hello, kPortAnnounce), from, 0);
    for (int id = 1; id <= 6; ++id)
        busy.observe(parse(keepAlive(id, "CDJ"), kPortAnnounce), from, 0);
    busy.tick(0);
    CHECK(busy.state() == base::LinkState::NoSlot);
    auto unavailable = hello;
    unavailable.u8(53, 0x80);
    busy.observe(parse(unavailable, kPortAnnounce), from, kMs);
    CHECK(busy.state() == base::LinkState::Waiting);

    player.tick(0);
    REQUIRE(player.number() == 1);
    const auto status = player.status();
    CHECK(status[0xcd] == std::byte{0x20});
    CHECK(status[0x89] == std::byte{0});
    Fixture clock(42, 0x20);
    clock.name(11, "DJM-900NXS2");
    clock.u8(31, 1);
    clock.u8(33, 33);
    clock.u16(34, 6);
    clock.u8(40, 1);
    TouchPlayer::Audio out{};
    std::vector<float> left(230000, 0.25f), right(left.size(), -0.125f);
    voicetest::TestBuffer clip(left, right);
    source.setGain(1);
    REQUIRE(source.submit({clip.get(), 0, 230000, false, true}));
    clock.u32(36, 0xfffffffeu);
    REQUIRE(player.reply(clock.b, from, 0, out));
    CHECK(out[36] == std::byte{1});
    const auto silent = [&] {
        return std::all_of(out.begin() + 44, out.end(), [](std::byte b) { return b == std::byte{}; });
    };
    CHECK(silent());
    clock.u8(41, 1);
    for (unsigned tick = 1; tick <= 720; ++tick)
    {
        clock.u32(36, 0xfffffffeu + tick);
        const auto now = tick * 7 * kMs;
        REQUIRE(player.reply(clock.b, from, now, out));
        REQUIRE(player.state() == base::LinkState::Preview);
        REQUIRE(out.size() == 1388);
        REQUIRE(out[10] == std::byte{0x1e});
        REQUIRE(out[33] == std::byte{1});
        REQUIRE(out[34] == std::byte{5});
        REQUIRE(out[35] == std::byte{0x6c});
        REQUIRE(out[36] == std::byte{0});
        REQUIRE(std::equal(out.begin() + 40, out.begin() + 44, clock.b.begin() + 36));
        // Signed 16-bit little endian. Allow one quantization step after resampling 44.1 to 48 kHz.
        const auto word = [&](int offset) {
            return std::to_integer<int>(out[offset]) + (std::to_integer<int>(out[offset + 1]) << 8);
        };
        REQUIRE(std::abs(word(1384) - 0x2000) <= 1);
        REQUIRE(std::abs(word(1386) - 0xf000) <= 1);
        REQUIRE_FALSE(player.reply(clock.b, from, now, out));
    }
    source.stop();
    clock.u32(36, 719);
    REQUIRE(player.reply(clock.b, from, 721 * 7 * kMs, out));
    CHECK(silent());
    CHECK(player.state() == base::LinkState::Ready);
    CHECK(clip.get()->refs.load() == 0);
    // Re-engage a new section while the DJM still identifies this player as the owner.
    REQUIRE(source.submit({clip.get(), 1024, 230000, false, true}));
    clock.u32(36, 720);
    REQUIRE(player.reply(clock.b, from, 722 * 7 * kMs, out));
    CHECK(out[36] == std::byte{1});
    CHECK(silent());
    clock.u32(36, 721);
    REQUIRE(player.reply(clock.b, from, 723 * 7 * kMs, out));
    CHECK(out[36] == std::byte{0});
    CHECK_FALSE(silent());
    source.stop();
}

TEST_CASE("pdjl Link Send hands browser audio to an elected mixer over UDP", "[driftmix]")
{
    using namespace base::os;
    const auto ip = Ipv4::loopback();
    auto peer = UdpSocket::bind(ip, 0);
    REQUIRE(peer.ok());
    const auto port = peer->localPort();
    const auto map = base::threads::desktopThreadMap();
    engine::midi_rt::MidiHub hub;
    std::vector<float> l(8192, 0.25f), r(8192, -0.125f);
    voicetest::TestBuffer clip(l, r);
    pdjl::ProDjLinkListener listener(hub, map, nullptr);
    listener.setLinkCue(true, true);
    REQUIRE(listener.start(ip, {0, 0, 0, 0, port, port, port}).ok());
    const auto until = monotonicNs() + 6000 * kMs;
    while (! listener.touchPort() && monotonicNs() < until)
        sleepForNs(kMs);
    REQUIRE(listener.touchPort());
    listener.audition().setGain(1.0f);
    REQUIRE(listener.audition().submit({clip.get(), 0, 8192, false, true}));
    pdjl::TouchMixer::Cue cue;
    pdjl::TouchMixer mixer(cue);
    pdjl::TouchMixer::Interface nic;
    nic.address = ip;
    REQUIRE(peer->sendTo(ip, listener.boundPorts()[0], mixer.presence(nic)));
    std::array<std::byte, 1500> bytes{};
    Datagram info;
    int replies = 0;
    bool elected = false;
    while (monotonicNs() < until && replies < 3)
    {
        if (! peer->receive(bytes, info))
        {
            sleepForNs(kMs);
            continue;
        }
        const std::span<const std::byte> packet{bytes.data(), info.size};
        if (info.size == 54 || info.size == 0xd4)
        {
            mixer.observe(pdjl::parse(packet, info.size == 54 ? pdjl::kPortAnnounce : pdjl::kPortStatus), ip,
                          monotonicNs());
            if (elected)
                continue;
        }
        else
        {
            REQUIRE(info.size == pdjl::TouchPlayer::Audio{}.size());
            if (mixer.receive(packet, ip, monotonicNs()))
                elected = true;
            else if (mixer.audible())
                ++replies;
        }
        mixer.tick(monotonicNs());
        if (mixer.ready())
            REQUIRE(peer->sendTo(ip, listener.touchPort(), mixer.timing(true)));
    }
    REQUIRE(elected);
    REQUIRE(replies == 3);
    CHECK(listener.cueSource() == 1);
    CHECK(listener.linkState() == base::LinkState::Preview);
    CHECK(listener.followedMaster() != 1);
    // Stop clocking the player. A cable reconnection must not resume a stale section.
    const auto loss = monotonicNs() + 1000 * kMs;
    while (listener.audition().generation() && monotonicNs() < loss)
        sleepForNs(kMs);
    CHECK_FALSE(listener.audition().generation());
    REQUIRE(listener.audition().submit({clip.get(), 0, 8192, false, true}));
    listener.stop(); // a service restart must release any pending preview too
    CHECK_FALSE(listener.audition().generation());
    listener.setLinkCue(false);
    CHECK(clip.get()->refs.load() == 0);
}

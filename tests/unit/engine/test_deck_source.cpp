// The DECK track's player (engine/sources/DeckSource.h) in the engine: play, pause, seek and TEMPO over a song window
// that the test fills by hand, the pad as PLAY, the ends of a song, a late streamer, two decks and a scene change; and
// what makes it a DJ's player: the hand, CUE and hot cues, SYNC, the key and the XY pad.
#include "base/rt/RealtimeContract.h"
#include "dsp/CueCache.h"
#include "dsp/SongWindow.h"
#include "engine/Engine.h"
#include "engine/bridge/EngineBridge.h"
#include "engine/fx/XyFx.h"
#include "engine/sources/DeckSource.h"
#include "engine/sources/SourceBank.h"
#include "model/Enums.h"
#include "model/Pattern.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

using engine::Engine;
using engine::kBlockFrames;
using engine::sources::DeckSource;

namespace
{
constexpr double kPi = 3.14159265358979;

// The song and its streamer in one: serve() does what services/decks/DeckStreamer does.
struct Song
{
    Song(std::int64_t length, double songRate, std::function<double(std::int64_t)> wave, int bits = 16)
        : frames(length), rate(songRate), value(std::move(wave)), window(std::make_shared<dsp::SongWindow>(bits)),
          grid(std::make_shared<dsp::SongGrid>()), deck(new DeckSource(window, length, songRate, grid))
    {
    }
    ~Song() { deck->release(); }
    Song(const Song&) = delete;
    Song& operator= (const Song&) = delete;

    void serve(std::int64_t upTo = INT64_MAX)
    {
        std::int64_t frame = 0;
        std::uint32_t serial = 0;
        if (window->asked(frame, serial))
        {
            at = std::clamp<std::int64_t>(frame, 0, frames);
            window->restart(at, serial);
            ++restarts;
        }
        while (at < std::min(frames, upTo) && window->ahead() < window->capacity() / 4 * 3)
        {
            const auto n = std::min<std::int64_t>({1024, frames - at, upTo - at});
            std::vector<std::int16_t> piece;
            for (std::int64_t i = 0; i < n; ++i)
            {
                const auto v = static_cast<std::int16_t>(std::lround(value(at + i) * 32767.0));
                piece.push_back(v);
                piece.push_back(v);
            }
            if (! window->append(piece.data(), n))
                break;
            at += n;
        }
        if (at >= frames)
            window->finish();
    }

    std::int64_t frames;
    double rate;
    std::function<double(std::int64_t)> value;
    std::shared_ptr<dsp::SongWindow> window;
    std::shared_ptr<dsp::SongGrid> grid;
    DeckSource* deck;
    std::int64_t at = 0;
    int restarts = 0;
};

std::function<double(std::int64_t)> tone(double hz, double rate = 44100, double level = 0.5)
{
    return [=](std::int64_t f) { return level * std::sin(2.0 * kPi * hz * static_cast<double>(f) / rate); };
}

// The player alone, block by block, on a thread that may not allocate.
struct Player
{
    explicit Player(Song& s) : song(s) {}
    std::vector<float> run(int blocks, bool serve = true)
    {
        std::vector<float> out;
        for (int b = 0; b < blocks; ++b)
        {
            if (serve)
                song.serve();
            engine::StereoBlock block;
            block.clear();
            bool sounds = false;
            {
                base::rt::ScopedRealtimeThread rt;
                sounds = song.deck->render(ctx, block.l, block.r);
            }
            if (! sounds)
                block.clear();
            out.insert(out.end(), block.l, block.l + kBlockFrames);
            ctx.beats += ctx.bpm * kBlockFrames / (60.0 * ctx.sampleRate);
            if (ctx.playing)
                ctx.ppqStart += ctx.bpm * kBlockFrames / (60.0 * ctx.sampleRate);
        }
        return out;
    }
    void pad(engine::notes::DeckPad what, int value)
    {
        engine::notes::NoteEvent e;
        e.source = engine::notes::NoteSource::Pad;
        e.deck = what;
        (what == engine::notes::DeckPad::Key ? e.semitones : e.pad) = static_cast<std::int8_t>(value);
        song.deck->push(e);
    }
    Song& song;
    engine::BlockContext ctx;
};

float peak(const std::vector<float>& x, std::size_t from = 0)
{
    float p = 0.0f;
    for (auto i = from; i < x.size(); ++i)
        p = std::max(p, std::fabs(x[i]));
    return p;
}

// The largest jump between neighbours: a click.
float worstStep(const std::vector<float>& x)
{
    float w = 0.0f;
    for (std::size_t i = 1; i < x.size(); ++i)
        w = std::max(w, std::fabs(x[i] - x[i - 1]));
    return w;
}

double frequency(const std::vector<float>& x, std::size_t from)
{
    int crossings = 0;
    std::size_t first = 0, last = 0;
    for (auto i = from + 1; i < x.size(); ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
        {
            if (crossings++ == 0)
                first = i;
            last = i;
        }
    return crossings < 2 ? 0.0 : (crossings - 1) * 44100.0 / static_cast<double>(last - first);
}
} // namespace

TEST_CASE("deck: it plays the song's own samples at tempo 0, from the start, after a short fade", "[engine][deck]")
{
    Song song(200000, 44100, tone(300));
    Player player(song);
    CHECK(peak(player.run(20)) == 0.0f); // loaded, not started
    CHECK_FALSE(song.deck->state().playing);
    CHECK(song.deck->state().position == 0);

    song.deck->setPlaying(true);
    const auto out = player.run(100);
    CHECK(song.deck->state().playing);
    CHECK_FALSE(song.deck->state().waiting);
    CHECK(song.deck->state().position == 6400);
    bool same = true;
    for (std::size_t i = DeckSource::kFadeFrames; i < out.size(); ++i)
        same = same && std::fabs(out[i] - static_cast<float>(song.value(static_cast<std::int64_t>(i)))) < 1.0e-4f;
    CHECK(same);
    CHECK(std::fabs(out[10]) < std::fabs(static_cast<float>(song.value(10))));
}

TEST_CASE("deck: pause fades out and play goes on from the same place", "[engine][deck]")
{
    Song song(400000, 44100, tone(200));
    Player player(song);
    song.deck->setPlaying(true);
    auto all = player.run(200);
    song.deck->setPlaying(false);
    auto stop = player.run(20);
    CHECK_FALSE(song.deck->state().playing);
    const auto held = song.deck->state().position;
    CHECK(held == 200 * kBlockFrames + DeckSource::kFadeFrames);
    CHECK(peak(stop, DeckSource::kFadeFrames) == 0.0f);
    CHECK(song.deck->state().position == held);
    all.insert(all.end(), stop.begin(), stop.end());
    song.deck->setPlaying(true);
    const auto on = player.run(100);
    CHECK(song.deck->state().position == held + 6400);
    all.insert(all.end(), on.begin(), on.end());
    CHECK(worstStep(all) < 0.02f); // a 200 Hz tone at half scale moves 0.0142 a frame
}

TEST_CASE("deck: TEMPO changes speed and pitch together, up to half and one and a half", "[engine][deck]")
{
    for (const double tempo : {-50.0, -8.0, 4.0, 50.0})
    {
        CAPTURE(tempo);
        Song song(400000, 44100, tone(1000));
        Player player(song);
        song.deck->setTempo(tempo);
        song.deck->setPlaying(true);
        const auto out = player.run(1000);
        CHECK(frequency(out, 1000) == Catch::Approx(1000.0 * (1.0 + tempo / 100.0)).epsilon(0.001));
        CHECK(static_cast<double>(song.deck->state().position) ==
              Catch::Approx(64000.0 * (1.0 + tempo / 100.0)).epsilon(0.001));
        CHECK(peak(out) == Catch::Approx(0.5).margin(0.02));
    }
    // A turn while it plays has no click.
    Song song(400000, 44100, tone(200));
    Player player(song);
    song.deck->setPlaying(true);
    auto out = player.run(100);
    song.deck->setTempo(20.0);
    const auto more = player.run(100);
    out.insert(out.end(), more.begin(), more.end());
    CHECK(worstStep(out) < 0.025f);
}

TEST_CASE("deck: a file of another rate plays at its own pitch", "[engine][deck]")
{
    for (const double rate : {48000.0, 22050.0, 96000.0, 192000.0})
    {
        CAPTURE(rate);
        Song song(600000, rate, tone(1000, rate), 18);
        Player player(song);
        song.deck->setPlaying(true);
        const auto out = player.run(400);
        CHECK(frequency(out, 1000) == Catch::Approx(1000.0).epsilon(0.002));
        CHECK(peak(out) == Catch::Approx(0.5).margin(0.02));
    }
}

TEST_CASE("deck: a seek inside the decoded part is immediate, and has no click", "[engine][deck]")
{
    Song song(400000, 44100, tone(200));
    Player player(song);
    song.deck->setPlaying(true);
    auto out = player.run(100);
    REQUIRE(song.restarts == 1);
    song.deck->seek(20000);
    CHECK(song.deck->state().position == 20000); // at once, before the audio thread took it
    const auto more = player.run(50, false);
    CHECK(song.restarts == 1);
    CHECK(song.deck->state().position == 20000 + 50 * kBlockFrames - DeckSource::kFadeFrames);
    CHECK(peak(more, 2 * DeckSource::kFadeFrames) > 0.45f);
    out.insert(out.end(), more.begin(), more.end());
    CHECK(worstStep(out) < 0.02f);

    song.deck->seek(19000); // a little back
    (void) player.run(20, false);
    CHECK(song.deck->state().position == 19000 + 20 * kBlockFrames - DeckSource::kFadeFrames);
}

TEST_CASE("deck: a seek elsewhere waits, silent, for the song to be decoded there", "[engine][deck]")
{
    Song song(1000000, 44100, tone(200));
    Player player(song);
    song.deck->setPlaying(true);
    (void) player.run(50);
    song.deck->seek(700000);
    const auto dry = player.run(30, false); // the streamer is late
    CHECK(peak(dry, DeckSource::kFadeFrames) == 0.0f);
    CHECK(song.deck->state().playing);
    CHECK(song.deck->state().waiting);
    CHECK(song.deck->state().position == 700000);
    const auto wet = player.run(30);
    CHECK_FALSE(song.deck->state().waiting);
    CHECK(song.deck->state().position == 700000 + 30 * kBlockFrames);
    CHECK(wet.back() == Catch::Approx(song.value(700000 + 30 * kBlockFrames - 1)).margin(1.0e-3));

    // Two seeks before the streamer answers: the last one counts.
    song.deck->seek(100000);
    (void) player.run(10, false);
    song.deck->seek(400000);
    (void) player.run(10, false);
    (void) player.run(10);
    CHECK(song.deck->state().position >= 400000);
    CHECK(song.deck->state().position < 400000 + 10 * kBlockFrames + 1);

    // Paused: the place is kept, and PLAY starts there.
    song.deck->setPlaying(false);
    (void) player.run(10);
    song.deck->seek(12345);
    CHECK(peak(player.run(10)) == 0.0f);
    CHECK(song.deck->state().position == 12345);
    song.deck->setPlaying(true);
    (void) player.run(10);
    CHECK(song.deck->state().position == 12345 + 10 * kBlockFrames);
}

TEST_CASE("deck: when the decoded part runs out it fades, waits and goes on without losing its place", "[engine][deck]")
{
    Song song(400000, 44100, tone(200));
    Player player(song);
    song.serve(30000);
    song.deck->setPlaying(true);
    std::vector<float> out;
    const auto add = [&](const std::vector<float>& x) { out.insert(out.end(), x.begin(), x.end()); };
    add(player.run(600, false));
    const auto at = song.deck->state().position;
    CHECK(song.deck->state().waiting);
    CHECK(song.deck->state().playing);
    CHECK(at > 29000);
    CHECK(at < 30000);
    CHECK(out.back() == 0.0f);
    add(player.run(60));
    CHECK_FALSE(song.deck->state().waiting);
    CHECK(song.deck->state().position == at + 60 * kBlockFrames);
    CHECK(worstStep(out) < 0.02f);
}

TEST_CASE("deck: at the song's end it stops, and PLAY starts it from the top", "[engine][deck]")
{
    Song song(30000, 44100, [](std::int64_t) { return 0.25; });
    Player player(song);
    song.deck->setPlaying(true);
    const auto out = player.run(600);
    CHECK_FALSE(song.deck->state().playing);
    CHECK(song.deck->state().position == 30000);
    CHECK(out[29999] != 0.0f); // the last frame is played
    CHECK(peak(out, 30000) == 0.0f);
    song.deck->setPlaying(true);
    const auto again = player.run(100);
    CHECK(song.deck->state().playing);
    CHECK(song.deck->state().position == 6400);
    CHECK(peak(again) == Catch::Approx(0.25).margin(0.001));

    // A seek to the very end stops there too; a song shorter than the start-up reserve plays.
    song.deck->seek(30000);
    (void) player.run(20);
    CHECK_FALSE(song.deck->state().playing);
    Song tiny(500, 44100, [](std::int64_t) { return 0.25; });
    Player small(tiny);
    tiny.deck->setPlaying(true);
    const auto blip = small.run(20);
    CHECK(peak(blip) > 0.2f);
    CHECK(tiny.deck->state().position == 500);
}

namespace
{
struct Rig
{
    std::unique_ptr<Engine> e = std::make_unique<Engine>();
    std::unique_ptr<engine::bridge::EngineBridge> bridge;
    std::vector<Song*> songs;

    Rig()
    {
        e->prepare(engine::EngineConfig {});
        bridge = std::make_unique<engine::bridge::EngineBridge>(*e);
    }
    void type(int scene, int track, model::TrackType t)
    {
        e->router().setTrackParam(scene, track, engine::notes::TrackField::Type, static_cast<float>(t));
    }
    std::vector<float> run(int blocks)
    {
        std::vector<float> out, l(kBlockFrames), r(kBlockFrames);
        for (int b = 0; b < blocks; ++b)
        {
            for (auto* s : songs)
                s->serve();
            std::array<float*, Engine::kOutputs> to {};
            to[0] = l.data();
            to[1] = r.data();
            engine::AudioIO io;
            io.out = to.data();
            io.numOut = Engine::kOutputs;
            io.frames = kBlockFrames;
            {
                base::rt::ScopedRealtimeThread rt;
                e->process(io);
            }
            out.insert(out.end(), l.begin(), l.end());
        }
        return out;
    }
    void pad(int track, int velocity)
    {
        engine::notes::LiveNote n;
        n.track = static_cast<std::uint8_t>(track);
        n.pad = static_cast<std::int8_t>(track);
        n.velocity = static_cast<std::uint8_t>(velocity);
        n.key = 60;
        REQUIRE(bridge->postNote(n));
    }
    void scene(int s)
    {
        REQUIRE(bridge->post(
            engine::bridge::SwitchMsg {engine::bridge::SwitchOp::Request, static_cast<std::uint8_t>(s), 0}));
        for (int k = 0; k < 4 && e->currentScene() != s; ++k)
            run(1);
        REQUIRE(e->currentScene() == s);
    }
};
} // namespace

TEST_CASE("deck: two decks play on their tracks; the pad plays and pauses", "[engine][deck]")
{
    Song a(400000, 44100, tone(300)), b(400000, 48000, tone(500, 48000));
    {
        Rig rig;
        rig.songs = {&a, &b};
        rig.type(0, 2, model::TrackType::Deck);
        rig.type(0, 3, model::TrackType::Deck);
        REQUIRE(a.deck->installInto(*rig.bridge, 0, 2));
        REQUIRE(b.deck->installInto(*rig.bridge, 0, 3));
        rig.run(20);
        rig.pad(2, 100);
        rig.run(4);
        CHECK(a.deck->state().playing);
        CHECK_FALSE(b.deck->state().playing);
        rig.pad(2, 0); // the lift changes nothing
        const auto one = rig.run(100);
        CHECK(a.deck->state().playing);
        CHECK(frequency(one, 1000) == Catch::Approx(300.0).epsilon(0.01));
        rig.pad(3, 100);
        const auto two = rig.run(100);
        CHECK(b.deck->state().playing);
        CHECK(peak(two, 3000) > 1.3f * peak(one, 3000));
        rig.pad(2, 100);
        const auto left = rig.run(100);
        CHECK_FALSE(a.deck->state().playing);
        CHECK(frequency(left, 3000) == Catch::Approx(500.0).epsilon(0.01));

        // Another type: it pauses, and nothing sounds after the fade.
        rig.type(0, 3, model::TrackType::Sample);
        const auto gone = rig.run(100);
        CHECK_FALSE(b.deck->state().playing);
        CHECK(peak(gone, 3000) < 1.0e-4f);
    }
}

TEST_CASE("deck: a song goes on over a change to a scene that has it on the same track, else it pauses",
          "[engine][deck][scene]")
{
    Song a(800000, 44100, tone(300));
    {
        Rig rig;
        rig.songs = {&a};
        for (const int s : {0, 1})
        {
            rig.type(s, 3, model::TrackType::Deck);
            REQUIRE(a.deck->installInto(*rig.bridge, s, 3));
        }
        rig.run(10);
        a.deck->setPlaying(true);
        rig.run(100);
        const auto before = a.deck->state().position;
        rig.scene(1);
        const auto over = rig.run(100);
        CHECK(a.deck->state().playing);
        CHECK(a.deck->state().position > before + 90 * kBlockFrames);
        CHECK(peak(over) > 0.1f);
        rig.scene(2);
        rig.run(20);
        CHECK_FALSE(a.deck->state().playing);
        const auto held = a.deck->state().position;
        rig.run(20);
        CHECK(a.deck->state().position == held);
        rig.scene(0);
        rig.run(20);
        CHECK_FALSE(a.deck->state().playing); // it waits for PLAY
        CHECK(a.deck->state().position == held);
    }
}

namespace
{
using engine::notes::DeckPad;

// How far the song is from DriftOS's beats, in beats.
double off(const Player& p, const dsp::BeatGrid& g, double masterBeats)
{
    const double d = g.beatsAt(static_cast<double>(p.song.deck->state().position)) - masterBeats;
    return d - std::round(d);
}
} // namespace

TEST_CASE("deck: a hand holds, scratches and lets go", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, tone(200), 18);
    Player player(song);
    auto& deck = *song.deck;
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(1500); // 2.2 s
    const auto before = deck.state().position;

    // Held: the song stands still within a moment, and is silent.
    deck.grab(true);
    (void) player.run(150);
    CHECK(deck.state().held);
    CHECK(deck.state().playing);
    const auto still = deck.state().position;
    CHECK(std::abs(still - before) < 1500);
    CHECK(peak(player.run(50)) < 1.0e-3f);

    // It follows the finger to the frame, forwards and back past the grab; what is heard is the song at that speed.
    const auto held = deck.state().position;
    std::vector<float> out;
    for (int i = 1; i <= 200; ++i) // forwards, twice as fast as it plays
    {
        deck.drag(i * 2.0 * kBlockFrames);
        const auto one = player.run(1);
        out.insert(out.end(), one.begin(), one.end());
    }
    CHECK(frequency(out, 6400) == Catch::Approx(400.0).epsilon(0.02));
    (void) player.run(200);
    CHECK(std::abs(deck.state().position - held - 25600) < 1600); // (the grab's own few frames)
    out.clear();
    for (int i = 1; i <= 300; ++i)
    {
        deck.drag(25600 - i * 2.0 * kBlockFrames);
        const auto one = player.run(1);
        out.insert(out.end(), one.begin(), one.end());
    }
    CHECK(frequency(out, 6400) == Catch::Approx(400.0).epsilon(0.02)); // backwards
    (void) player.run(200);
    CHECK(std::abs(deck.state().position - held + 12800) < 1600);
    CHECK(song.restarts == 1); // nothing had to be decoded again

    // Let go: it plays on from there, at its own speed.
    deck.grab(false);
    (void) player.run(300);
    CHECK_FALSE(deck.state().held);
    const auto from = deck.state().position;
    const auto on = player.run(100);
    CHECK(deck.state().position == from + 6400);
    CHECK(frequency(on, 0) == Catch::Approx(200.0).epsilon(0.01));

    // Paused, it can be moved too, and stays where it is left.
    deck.setPlaying(false);
    (void) player.run(20);
    deck.grab(true);
    deck.drag(5000);
    CHECK(peak(player.run(60)) > 0.2f);
    (void) player.run(200);
    deck.grab(false);
    (void) player.run(100);
    CHECK_FALSE(deck.state().held);
    const auto left = deck.state().position;
    CHECK(peak(player.run(50)) == 0.0f);
    CHECK(deck.state().position == left);

    // Not before the start; far back, where nothing is decoded any more, it waits for that and goes on.
    deck.grab(true);
    deck.drag(-9.0e6);
    (void) player.run(400);
    CHECK(deck.state().position == 0);
    deck.grab(false);
    (void) player.run(100);
    Song small(400000, 44100, tone(200), 14); // a ring of 16,384 frames
    Player other(small);
    small.deck->seek(200000);
    (void) other.run(20);
    small.deck->grab(true);
    small.deck->drag(-50000);
    (void) other.run(3000);
    CHECK(std::abs(small.deck->state().position - 150000) < 100);
    CHECK(small.restarts > 1);
}

TEST_CASE("deck: NUDGE bends the speed while the finger moves, and never stops the song", "[engine][deck][nudge]")
{
    Song song(2000000, 44100, tone(200), 18);
    Player player(song);
    auto& deck = *song.deck;
    deck.setNudge(true);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(300);
    // A finger that moves `speed` times as fast as the song plays, for `blocks`; how far that took the song.
    const auto drag = [&](double speed, int blocks, std::vector<float>& out) {
        const auto from = deck.state().position;
        deck.grab(true);
        for (int i = 1; i <= blocks; ++i)
        {
            deck.drag(i * speed * kBlockFrames);
            const auto one = player.run(1);
            out.insert(out.end(), one.begin(), one.end());
            CHECK_FALSE(deck.state().held); // no hand
        }
        return static_cast<double>(deck.state().position - from);
    };
    const auto settle = [&] {
        deck.grab(false);
        (void) player.run(300);
        CHECK(deck.state().bend == 0.0);
        const auto from = deck.state().position;
        const auto on = player.run(100);
        CHECK(deck.state().position == from + 6400); // its own speed again
        CHECK(frequency(on, 0) == Catch::Approx(200.0).epsilon(0.01));
    };
    for (const double way : {1.0, -1.0})
    {
        CAPTURE(way);
        std::vector<float> out;
        const double gone = drag(way, 700, out); // a second
        CHECK(deck.state().bend == Catch::Approx(way / 16).epsilon(0.01));
        CHECK(deck.state().speed == 1.0); // what the page calls TEMPO and BPM stays
        CHECK(gone == Catch::Approx(700.0 * kBlockFrames * (1.0 + way / 16)).epsilon(0.005));
        CHECK(frequency(out, 12000) == Catch::Approx(200.0 * (1.0 + way / 16)).epsilon(0.005));
        CHECK(worstStep(out) < 0.02f); // no click
        settle();
        out.clear();
        (void) drag(way * 9.0, 200, out); // as far as it goes
        CHECK(deck.state().bend == Catch::Approx(way * DeckSource::kMostBend));
        CHECK(worstStep(out) < 0.02f);
        settle();
    }

    // A finger that rests bends nothing, and a whole drag leaves the song a sixteenth of it further.
    std::vector<float> out;
    const auto from = deck.state().position;
    deck.grab(true);
    deck.drag(1600);
    (void) player.run(700);
    CHECK(static_cast<double>(deck.state().position - from) == Catch::Approx(700.0 * kBlockFrames + 100).margin(3));
    CHECK(std::abs(deck.state().bend) < 1.0e-4);

    // PAUSE under the finger pauses.
    deck.setPlaying(false);
    (void) player.run(20);
    deck.drag(-4000);
    CHECK(peak(player.run(50)) == 0.0f);
    deck.grab(false);

    // The song's end is met at any speed.
    deck.seek(1900000);
    deck.setPlaying(true);
    (void) player.run(100);
    deck.grab(true);
    for (int i = 1; i <= 2500 && deck.state().playing; ++i)
    {
        deck.drag(i * 9.0 * kBlockFrames);
        (void) player.run(1);
    }
    CHECK_FALSE(deck.state().playing);
}

TEST_CASE("deck: NUDGE places a paused song, finer than a hand, and PLAY goes on from there", "[engine][deck][nudge]")
{
    Song song(2000000, 44100, tone(200), 18);
    Player player(song);
    auto& deck = *song.deck;
    deck.setNudge(true);
    (void) player.run(10);
    deck.seek(100000);
    (void) player.run(10);
    deck.grab(true);
    deck.drag(8000);
    CHECK(peak(player.run(40)) > 0.1f); // it is heard
    (void) player.run(300);
    CHECK(deck.state().held);
    CHECK(std::abs(deck.state().position - 102000) < 20);

    deck.setPlaying(true); // the finger stays down: it bends from now on
    (void) player.run(300);
    CHECK_FALSE(deck.state().held);
    CHECK(std::abs(deck.state().position - 102000 - 300 * kBlockFrames) < 200);
    CHECK(deck.state().bend == 0.0);
    for (int i = 1; i <= 300; ++i)
    {
        deck.drag(8000 + i * kBlockFrames);
        (void) player.run(1);
    }
    CHECK(deck.state().bend == Catch::Approx(1.0 / 16).epsilon(0.02));
    deck.grab(false);

    // What the finger does is settled when it comes down.
    deck.setNudge(false);
    (void) player.run(300);
    deck.grab(true);
    deck.setNudge(true);
    (void) player.run(150);
    CHECK(deck.state().held);
}

TEST_CASE("deck: a seek or a cue takes the song out of the hand", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, tone(200));
    Player player(song);
    (void) player.run(10);
    song.deck->setPlaying(true);
    (void) player.run(500);
    song.deck->grab(true);
    (void) player.run(100);
    song.deck->seek(300000);
    (void) player.run(60);
    CHECK_FALSE(song.deck->state().held);
    CHECK(song.deck->state().position > 300000);
    song.deck->drag(-20000); // the finger is still down
    const auto from = song.deck->state().position;
    (void) player.run(100);
    CHECK(song.deck->state().position == from + 6400);
}

TEST_CASE("deck: CUE sets its point, returns to it, and plays while it is held", "[engine][deck][cue]")
{
    Song song(2000000, 44100, tone(200));
    Player player(song);
    auto& deck = *song.deck;
    DeckSource::Mark mark;
    (void) player.run(10);
    deck.seek(50000);
    (void) player.run(20);

    deck.cue(true); // paused elsewhere: here
    (void) player.run(4);
    deck.cue(false);
    (void) player.run(4);
    CHECK(deck.state().cue == 50000);
    REQUIRE(deck.nextMark(mark));
    CHECK(mark.hotCue == -1);
    CHECK(mark.frame == 50000);
    CHECK_FALSE(deck.nextMark(mark));
    CHECK_FALSE(deck.state().playing);

    deck.cue(true); // on it: plays while held
    (void) player.run(100);
    CHECK(deck.state().playing);
    CHECK(deck.state().cueing);
    CHECK(deck.state().position > 55000);
    deck.cue(false);
    (void) player.run(20);
    CHECK_FALSE(deck.state().playing);
    CHECK(deck.state().position == 50000);

    deck.cue(true);
    (void) player.run(50);
    deck.setPlaying(true); // PLAY meanwhile: it goes on
    (void) player.run(4);
    deck.cue(false);
    (void) player.run(100);
    CHECK(deck.state().playing);
    CHECK_FALSE(deck.state().cueing);

    deck.cue(true); // playing: back, paused
    (void) player.run(20);
    CHECK_FALSE(deck.state().playing);
    CHECK(deck.state().position == 50000);
    deck.cue(false);
    (void) player.run(20);
    CHECK(deck.state().position == 50000);
    CHECK(deck.state().cue == 50000);
    CHECK_FALSE(deck.nextMark(mark));
}

TEST_CASE("deck: SLICE pads set, play and clear hot cues, on the beat with QUANTIZE", "[engine][deck][cue]")
{
    Song song(2000000, 44100, tone(200));
    Player player(song);
    auto& deck = *song.deck;
    DeckSource::Mark mark;
    (void) player.run(10);
    deck.seek(80000);
    (void) player.run(20);
    player.pad(DeckPad::HotCue, 3);
    (void) player.run(2);
    REQUIRE(deck.nextMark(mark));
    CHECK(mark.hotCue == 3);
    CHECK(mark.frame == 80000);
    CHECK_FALSE(deck.state().playing);

    deck.seek(200000);
    (void) player.run(20);
    player.pad(DeckPad::HotCue, 3); // it plays from there at once
    (void) player.run(50);
    CHECK(deck.state().playing);
    CHECK(deck.state().position > 80000);
    CHECK(deck.state().position < 84000);
    CHECK_FALSE(deck.nextMark(mark));

    // Beats of 22,050 frames from 1,000 on: the next one lands on one.
    song.grid->publish({22050, 1000});
    deck.setHotCue(5, 123456); // the project's own
    deck.seek(1000 + 4 * 22050 + 700);
    deck.setPlaying(false);
    (void) player.run(20);
    player.pad(DeckPad::HotCue, 0);
    (void) player.run(2);
    REQUIRE(deck.nextMark(mark));
    CHECK(mark.frame == 1000 + 4 * 22050);
    deck.setQuantize(false);
    player.pad(DeckPad::HotCue, 1);
    (void) player.run(2);
    REQUIRE(deck.nextMark(mark));
    CHECK(mark.frame == 1000 + 4 * 22050 + 700);

    player.pad(DeckPad::ClearHotCue, 5);
    player.pad(DeckPad::ClearHotCue, 9); // an empty one
    (void) player.run(2);
    REQUIRE(deck.nextMark(mark));
    CHECK(mark.hotCue == 5);
    CHECK(mark.frame == DeckSource::kNoCue);
    CHECK_FALSE(deck.nextMark(mark));
}

TEST_CASE("deck: SYNC takes DriftOS's tempo and beats", "[engine][deck][sync]")
{
    Song song(6000000, 44100, tone(200));
    const dsp::BeatGrid grid {44100 * 60.0 / 120.0, 5000}; // 120 BPM
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.bpm = 128;
    player.ctx.playing = true;
    player.ctx.ppqStart = 17.3;
    deck.setSync(true);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(200);
    CHECK(deck.state().speed == Catch::Approx(1.0)); // its beats are not known yet

    song.grid->publish(grid);
    (void) player.run(300);
    CHECK(deck.state().speed == Catch::Approx(128.0 / 120.0).epsilon(0.002));
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
    const auto from = deck.state().position;
    (void) player.run(2000);
    CHECK(static_cast<double>(deck.state().position - from) == Catch::Approx(128000.0 * 128 / 120).epsilon(0.001));
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.002);

    // TEMPO is not heard meanwhile; another tempo, a locate, a jump and a scratch are met again.
    deck.setTempo(20);
    player.ctx.bpm = 110;
    (void) player.run(1000);
    CHECK(deck.state().speed == Catch::Approx(110.0 / 120.0).epsilon(0.002));
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
    player.ctx.ppqStart += 0.37;
    (void) player.run(60);
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
    deck.seek(1234567);
    (void) player.run(60);
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
    CHECK(std::abs(deck.state().position - 1234567) < 15000 + 60 * kBlockFrames);
    deck.grab(true);
    deck.drag(-7000);
    (void) player.run(100);
    deck.grab(false);
    (void) player.run(400);
    CHECK_FALSE(deck.state().held);
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);

    // Half and twice the tempo.
    player.ctx.bpm = 230;
    (void) player.run(1000);
    CHECK(deck.state().speed == Catch::Approx(115.0 / 120.0).epsilon(0.002));
    player.ctx.bpm = 62;
    (void) player.run(4000);
    CHECK(deck.state().speed == Catch::Approx(124.0 / 120.0).epsilon(0.002));

    // The transport stands still: the engine's own beat, which a second deck shares.
    player.ctx.bpm = 120;
    player.ctx.playing = false;
    (void) player.run(1000);
    CHECK(std::abs(off(player, grid, player.ctx.beats)) < 0.005);

    deck.setSync(false);
    (void) player.run(200);
    CHECK(deck.state().speed == Catch::Approx(1.2).epsilon(0.001));
}

TEST_CASE("deck: a nudge moves a synced song off the beat and leaves it there", "[engine][deck][sync][nudge]")
{
    Song song(6000000, 44100, tone(200));
    const dsp::BeatGrid grid {44100 * 60.0 / 120.0, 5000};
    song.grid->publish(grid);
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.bpm = 124;
    player.ctx.playing = true;
    deck.setSync(true);
    deck.setNudge(true);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(1500);
    const auto offNow = [&] { return off(player, grid, player.ctx.ppqStart); };
    REQUIRE(std::abs(offNow()) < 0.003);

    const auto nudge = [&](double frames) {
        deck.grab(true);
        for (int i = 1; i <= 600; ++i) // slowly enough to bend by less than it may
        {
            deck.drag(frames * i / 600);
            (void) player.run(1);
        }
        (void) player.run(300);
        deck.grab(false);
        (void) player.run(3000); // it is not pulled back
    };
    const double beat = grid.beat;
    nudge(0.04 * beat * 16);
    CHECK(offNow() == Catch::Approx(0.04).margin(0.004));
    CHECK(deck.state().speed == Catch::Approx(124.0 / 120.0).epsilon(0.001)); // the tempo stays DriftOS's
    nudge(-0.2 * beat * 16); // further than SYNC lets anything else be off
    CHECK(offNow() == Catch::Approx(-0.16).margin(0.006));

    // SYNC again, a jump and a start are on the beat.
    SECTION("SYNC off and on")
    {
        deck.setSync(false);
        (void) player.run(4);
        deck.setSync(true);
    }
    SECTION("SYNC off and on, a little beside it")
    {
        nudge(0.1 * beat * 16);
        CHECK(offNow() == Catch::Approx(-0.06).margin(0.006));
        deck.setSync(false);
        (void) player.run(4);
        deck.setSync(true);
        (void) player.run(60); // at once
        CHECK(std::abs(offNow()) < 0.004);
    }
    SECTION("a jump") { deck.seek(2000000); }
    SECTION("a start")
    {
        deck.setPlaying(false);
        (void) player.run(40);
        deck.setPlaying(true);
    }
    (void) player.run(1500);
    CHECK(std::abs(offNow()) < 0.004);
}

TEST_CASE("deck: SCALE pads move the pitch and leave the tempo", "[engine][deck][key]")
{
    Song song(4000000, 44100, tone(300));
    Player player(song);
    auto& deck = *song.deck;
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(200);
    for (const int key : {15, 12, 7, -5, -12, -15})
    {
        CAPTURE(key);
        player.pad(DeckPad::Key, key);
        (void) player.run(60);
        const auto from = deck.state().position;
        const auto out = player.run(400);
        CHECK(deck.state().key == key);
        CHECK(deck.state().position == from + 25600);
        CHECK(frequency(out, 0) == Catch::Approx(300.0 * std::exp2(key / 12.0)).epsilon(0.015));
        CHECK(peak(out) > 0.4f);
        CHECK(peak(out) < 0.65f);
    }
    player.pad(DeckPad::Key, 17); // one octave of it is out of reach: the same note below
    (void) player.run(4);
    CHECK(deck.state().key == 5);

    // Back at 0 it is the song itself again, to the sample.
    player.pad(DeckPad::Key, 0);
    (void) player.run(60);
    const auto from = deck.state().position;
    const auto out = player.run(4);
    for (std::size_t i = 0; i < out.size(); i += 17)
        REQUIRE(out[i] == Catch::Approx(song.value(from + static_cast<std::int64_t>(i))).margin(1.0e-4));
    // A jump and TEMPO with the key moved.
    player.pad(DeckPad::Key, 5);
    deck.setTempo(10);
    deck.seek(1000000);
    (void) player.run(100);
    const auto fast = player.run(400);
    CHECK(frequency(fast, 0) == Catch::Approx(330.0 * std::exp2(5 / 12.0)).epsilon(0.015));
}

TEST_CASE("deck: with the key moved the song stays at its playhead when the speed changes", "[engine][deck][key]")
{
    // A hit every half second: each has to sound when the playhead passes it.
    constexpr std::int64_t kEvery = 22050;
    Song song(4000000, 44100, [](std::int64_t f) {
        const auto t = static_cast<double>(f % kEvery);
        return 0.02 * std::sin(0.03 * static_cast<double>(f)) + 0.8 * std::exp(-t / 300.0) * std::cos(0.5 * t);
    });
    Player player(song);
    auto& deck = *song.deck;
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(20);
    for (const int key : {5, -7, 15, -15})
    {
        player.pad(DeckPad::Key, key);
        double tempo = 0;
        for (const double percent : {0.0, 10.0, -10.0, 10.0, -10.0, 0.0})
        {
            CAPTURE(key, percent);
            for (; tempo != percent; tempo += tempo < percent ? 0.5 : -0.5) // turned, not switched
            {
                deck.setTempo(tempo);
                (void) player.run(3);
            }
            deck.setTempo(percent);
            (void) player.run(500);
            int hits = 0;
            std::int64_t quiet = 0;
            for (int block = 0; block < 1400; ++block)
            {
                const auto from = deck.state().position;
                const auto out = player.run(1);
                const auto passed = static_cast<double>(deck.state().position - from) / kBlockFrames;
                for (std::size_t i = 0; i < out.size(); ++i, ++quiet)
                    if (std::abs(out[i]) > 0.3f)
                    {
                        const double place = static_cast<double>(from) + passed * static_cast<double>(i);
                        if (quiet > 9000)
                        {
                            ++hits;
                            CHECK(std::abs(std::remainder(place, static_cast<double>(kEvery))) < 44.0); // a millisecond
                        }
                        quiet = 0;
                    }
            }
            CHECK(hits >= 3);
        }
    }
}

TEST_CASE("deck: XY uses the master pad's Velvet response and releases to dry", "[engine][deck][xyfx]")
{
    using engine::fxbank::XyField;
    Song song(200000, 44100, tone(1000));
    Player player(song);
    song.deck->setPlaying(true);
    (void) player.run(100);
    const float dry = peak(player.run(20));
    REQUIRE(dry > 0.4f);
    REQUIRE(song.deck->pad(XyField::Effect, static_cast<float>(engine::fxbank::xyIndexOf("FILTER"))));
    song.deck->pad(XyField::Mix, 100);
    song.deck->pad(XyField::X, static_cast<float>(std::log(50.0) / std::log(1000.0)));
    song.deck->pad(XyField::Y, 1.0f);
    song.deck->pad(XyField::Touch, 1);
    for (int slope : {0, 1})
    {
        song.deck->pad(XyField::Option, static_cast<float>(slope), 1);
        (void) player.run(100);
        REQUIRE(song.deck->state().padActive);
        CHECK(peak(player.run(20)) / dry == Catch::Approx(slope == 0 ? 1.02862 : 0.97076).margin(0.003));
    }
    song.deck->pad(XyField::Touch, 0);
    (void) player.run(200);
    CHECK_FALSE(song.deck->state().padActive);
    CHECK(peak(player.run(20)) == Catch::Approx(dry).margin(0.001));
}

TEST_CASE("deck: its XY pad plays the song only while it is touched", "[engine][deck][xy]")
{
    using engine::fxbank::XyField;
    Song song(4000000, 44100, tone(300)), twin(4000000, 44100, tone(300));
    Player player(song), dry(twin);
    for (auto* p : {&player, &dry})
    {
        (void) p->run(10);
        p->song.deck->setPlaying(true);
        (void) p->run(100);
    }
    REQUIRE(song.deck->pad(XyField::Effect, static_cast<float>(engine::fxbank::xyIndexOf("DISTORTION"))));
    REQUIRE(song.deck->pad(XyField::Mix, 100));
    CHECK(player.run(100) == dry.run(100)); // untouched: the song, bit for bit
    song.deck->pad(XyField::X, 0.9f);
    song.deck->pad(XyField::Y, 0.8f);
    song.deck->pad(XyField::Touch, 1);
    const auto wet = player.run(100), plain = dry.run(100);
    CHECK(song.deck->state().padActive);
    CHECK(song.deck->state().padX == Catch::Approx(0.9f));
    double apart = 0;
    for (std::size_t i = 3000; i < wet.size(); ++i)
        apart = std::max(apart, std::abs(static_cast<double>(wet[i] - plain[i])));
    CHECK(apart > 0.05);
    song.deck->pad(XyField::Touch, 0);
    (void) player.run(200);
    (void) dry.run(200);
    CHECK_FALSE(song.deck->state().padActive);
    CHECK(player.run(50) == dry.run(50));

    // An echo goes on after a pause; a scene change ends it.
    song.deck->pad(XyField::Effect, static_cast<float>(engine::fxbank::xyIndexOf("ECHO OUT")));
    song.deck->pad(XyField::Hold, 1);
    song.deck->pad(XyField::X, 0.5f);
    song.deck->pad(XyField::Y, 0.9f);
    song.deck->pad(XyField::Touch, 1);
    (void) player.run(400);
    song.deck->pad(XyField::Touch, 0);
    song.deck->setPlaying(false);
    (void) player.run(20);
    CHECK(peak(player.run(700)) > 0.01f);
    CHECK(song.deck->sounding());
    song.deck->allNotesOff(0);
    (void) player.run(100);
    CHECK_FALSE(song.deck->sounding());
}

TEST_CASE("deck: SLICE and SCALE pads reach the selected DECK track through the router", "[engine][deck][cue][key]")
{
    Song a(800000, 14100, tone(300));
    {
        Rig rig;
        rig.songs = {&a};
        rig.type(0, 1, model::TrackType::Deck);
        REQUIRE(a.deck->installInto(*rig.bridge, 0, 1));
        rig.run(10);
        auto& router = rig.e->router();
        router.setSelected(1);
        router.setPadMode(engine::notes::PadMode::Slice);
        a.deck->seek(30000);
        rig.run(20);
        rig.pad(0, 100);
        rig.pad(0, 0);
        rig.run(4);
        DeckSource::Mark mark;
        REQUIRE(a.deck->nextMark(mark));
        CHECK(mark.hotCue == 0);
        CHECK(mark.frame == 30000);
        CHECK_FALSE(a.deck->state().playing);
        rig.pad(0, 100);
        rig.run(10);
        CHECK(a.deck->state().playing);

        router.setShift(true);
        rig.pad(0, 100);
        rig.run(4);
        REQUIRE(a.deck->nextMark(mark));
        CHECK(mark.frame == DeckSource::kNoCue);
        CHECK(a.deck->state().playing);

        // In the other modes SHIFT + pad pauses, as it does a track of any kind; a choke group is not for songs.
        router.setPadMode(engine::notes::PadMode::Play);
        rig.pad(1, 100);
        rig.pad(1, 0);
        rig.run(20);
        CHECK_FALSE(a.deck->state().playing);
        a.deck->setPlaying(true);
        router.setShift(false);
        router.setChoke(0, 1, 3);
        router.setChoke(0, 2, 3);
        rig.pad(2, 100);
        rig.pad(2, 0);
        rig.run(20);
        CHECK(a.deck->state().playing);

        router.setPadMode(engine::notes::PadMode::Scale);
        rig.pad(3, 100);
        rig.run(4);
        CHECK(a.deck->state().playing);
        const int three = a.deck->state().key;
        rig.pad(2, 100);
        rig.run(4);
        CHECK(a.deck->state().key != three);
        // Each of the sixteen pads is a key of its own: -4 to +11 around the song's, which is pad 5, and with SHIFT +4 to
        // -11.
        for (const bool shift : {false, true})
        {
            router.setShift(shift);
            for (int pad = 0; pad < base::kPads; ++pad)
            {
                CAPTURE(shift, pad);
                rig.pad(pad, 100);
                rig.pad(pad, 0);
                rig.run(4);
                CHECK(a.deck->state().key == (shift ? 4 - pad : pad - 4));
            }
        }
        router.setShift(false);
        CHECK(a.deck->state().playing);
        // In PLAY pads 5-16 have no channel.
        router.setPadMode(engine::notes::PadMode::Play);
        rig.pad(8, 100);
        rig.pad(8, 0);
        rig.run(4);
        CHECK(a.deck->state().key == -11);
        CHECK(a.deck->state().playing);
        CHECK_FALSE(a.deck->nextMark(mark));

        // In SLICE each of the sixteen is a hot cue of its own: set where the song is, played from, and cleared.
        router.setPadMode(engine::notes::PadMode::Slice);
        a.deck->setPlaying(false);
        rig.run(20);
        const auto press = [&](int pad) {
            rig.pad(pad, 100);
            rig.pad(pad, 0);
            rig.run(4);
        };
        for (int pad = 0; pad < base::kPads; ++pad)
        {
            CAPTURE(pad);
            a.deck->seek(20000 + 1000 * pad);
            rig.run(20);
            press(pad);
            REQUIRE(a.deck->nextMark(mark));
            CHECK(mark.hotCue == pad);
            CHECK(mark.frame == 20000 + 1000 * pad);
            CHECK_FALSE(a.deck->nextMark(mark));
        }
        a.deck->seek(400000);
        rig.run(20);
        press(15);
        CHECK(a.deck->state().playing);
        CHECK(a.deck->state().position < 100000); // back at the sixteenth, 35000
        CHECK_FALSE(a.deck->nextMark(mark));
        router.setShift(true);
        for (int pad = 0; pad < base::kPads; ++pad)
        {
            CAPTURE(pad);
            press(pad);
            REQUIRE(a.deck->nextMark(mark));
            CHECK(mark.hotCue == pad);
            CHECK(mark.frame == DeckSource::kNoCue);
        }
        CHECK(a.deck->state().playing);
    }
}

// ---- what several of these do at the same time ----

namespace
{
// A decoder that takes its time: so many frames a block.
std::vector<float> slowly(Player& p, int blocks, std::int64_t perBlock)
{
    std::vector<float> out;
    for (int b = 0; b < blocks; ++b)
    {
        std::int64_t frame = 0;
        std::uint32_t serial = 0;
        if (p.song.window->asked(frame, serial))
            p.song.at = frame; // serve() starts there
        p.song.serve(p.song.at + perBlock);
        const auto one = p.run(1, false);
        out.insert(out.end(), one.begin(), one.end());
    }
    return out;
}

// How often it falls silent after it has sounded.
int gaps(const std::vector<float>& x)
{
    int n = 0;
    bool sounded = false;
    std::size_t quiet = 0;
    for (const float v : x)
    {
        quiet = v == 0.0f ? quiet + 1 : 0;
        sounded = sounded || v != 0.0f;
        n += sounded && quiet == 200 ? 1 : 0;
    }
    return n;
}
} // namespace

TEST_CASE("deck: a seek, a cue or PLAY while the hand moves the song slowly", "[engine][deck][scratch]")
{
    // The hand's level is any number: the fade from it has to end on 0 or 1 all the same.
    for (const double speed : {0.03, 0.05, 0.08, 0.11, 0.14})
    {
        CAPTURE(speed);
        Song song(2000000, 44100, tone(200));
        Player player(song);
        auto& deck = *song.deck;
        (void) player.run(10);
        deck.setPlaying(true);
        (void) player.run(200);
        deck.grab(true);
        for (int i = 1; i <= 200; ++i)
        {
            deck.drag(i * speed * kBlockFrames);
            (void) player.run(1);
        }
        deck.seek(300000);
        const auto out = player.run(400);
        CHECK(peak(out) < 0.51f);
        CHECK(peak(out, 6400) > 0.49f);
        CHECK(deck.state().position ==
              Catch::Approx(300000 + 400 * kBlockFrames).margin(DeckSource::kFadeFrames + kBlockFrames));

        // NUDGE places the paused song, and PLAY comes under the moving finger.
        deck.grab(false);
        deck.setPlaying(false);
        deck.setNudge(true);
        (void) player.run(40);
        deck.grab(true);
        for (int i = 1; i <= 200; ++i)
        {
            deck.drag(i * 4 * speed * kBlockFrames);
            (void) player.run(1);
        }
        deck.setPlaying(true);
        const auto on = player.run(400);
        CHECK(peak(on) < 0.51f);
        CHECK(peak(on, 6400) > 0.49f);
    }
}

TEST_CASE("deck: STOP and PLAY of DriftOS leave a synced song where it is until the beats move", "[engine][deck][sync]")
{
    Song a(6000000, 44100, tone(300));
    const dsp::BeatGrid grid {44100 * 60.0 / 120.0, 5000};
    a.grid->publish(grid);
    {
        Rig rig;
        rig.songs = {&a};
        rig.type(0, 2, model::TrackType::Deck);
        REQUIRE(a.deck->installInto(*rig.bridge, 0, 2));
        a.deck->setSync(true);
        rig.run(137); // the engine's own beat is anywhere by now
        REQUIRE(rig.bridge->transport(engine::TransportCmd::Play));
        rig.run(10);
        a.deck->setPlaying(true);
        rig.run(1500);
        const auto before = a.deck->state().position;
        REQUIRE(rig.bridge->transport(engine::TransportCmd::Stop));
        const auto out = rig.run(1000);
        CHECK_FALSE(rig.e->transport().playing());
        CHECK(a.deck->state().position == Catch::Approx(before + 1000 * kBlockFrames * a.deck->state().speed).margin(40));
        CHECK(gaps(out) == 0);
        CHECK(worstStep(out) < 0.05f);
    }
}

TEST_CASE("deck: a synced song that had to wait for its file starts on the beat", "[engine][deck][sync]")
{
    const dsp::BeatGrid grid {44100 * 60.0 / 84.0, 5000};
    for (const std::int64_t place : {700000, 1300000, 2900000, 3333333, 4100000})
    {
        CAPTURE(place);
        Song song(6000000, 44100, tone(200));
        song.grid->publish(grid);
        Player player(song);
        auto& deck = *song.deck;
        player.ctx.bpm = 84;
        player.ctx.playing = true;
        player.ctx.ppqStart = 3.17;
        deck.setSync(true);
        (void) player.run(10);
        deck.setPlaying(true);
        (void) player.run(300);
        deck.seek(place);
        const auto out = slowly(player, 200, 1024); // sixteen times as fast as it plays
        CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.004);
        const std::vector<float> later(out.begin() + 64 * 5, out.end());
        CHECK(gaps(later) <= 1); // it starts once
    }
}

TEST_CASE("deck: another key asks for no more of the song than it reads", "[engine][deck][key]")
{
    for (const double tempo : {-30.0, 0.0, 40.0})
        for (const int key : {-15, -12, 5, 12, 15})
        {
            CAPTURE(tempo, key);
            Song song(2000000, 44100, tone(200)), whole(2000000, 44100, tone(200));
            Player player(song), other(whole);
            for (auto* p : {&player, &other})
            {
                p->song.deck->setTempo(tempo);
                (void) p->run(1);
            }
            (void) player.run(4, false);
            // A quarter of a second of it is enough to start …
            song.deck->seek(1000000);
            whole.deck->seek(1000000);
            song.deck->setKey(key);
            whole.deck->setKey(key);
            song.deck->setPlaying(true);
            whole.deck->setPlaying(true);
            (void) player.run(1, false);
            (void) other.run(4);
            std::int64_t frame = 0;
            std::uint32_t serial = 0;
            REQUIRE(song.window->asked(frame, serial));
            song.serve(1000000 + 11100);
            const auto out = player.run(25, false);
            CHECK(peak(out) > 0.4f);
            // … and what it plays then has no hole in it.
            CHECK(gaps(out) == 0);
            CHECK(worstStep(out) < 0.05f);
        }

    // A key while little is decoded ahead: it plays on.
    Song song(2000000, 44100, tone(200), 18);
    Player player(song);
    song.serve(60000);
    song.deck->setPlaying(true);
    (void) player.run(650, false); // 18,400 frames are left
    song.deck->setKey(4);
    const auto out = player.run(100, false);
    CHECK(gaps(out) == 0);
    CHECK(worstStep(out) < 0.04f);
}

TEST_CASE("deck: with the key moved the hand comes and goes without a click", "[engine][deck][scratch][key]")
{
    for (const int key : {-15, -7, 3, 12, 15})
    {
        CAPTURE(key);
        Song song(2000000, 44100, tone(150));
        Player player(song);
        auto& deck = *song.deck;
        deck.setKey(key);
        (void) player.run(10);
        deck.setPlaying(true);
        std::vector<float> out;
        const auto add = [&](int blocks) {
            const auto x = player.run(blocks);
            out.insert(out.end(), x.begin(), x.end());
        };
        for (int round = 0; round < 6; ++round)
        {
            add(200 + 7 * round);
            deck.grab(true);
            for (int i = 1; i <= 40; ++i)
            {
                deck.drag(i * 1.0 * kBlockFrames);
                add(1);
            }
            deck.grab(false);
        }
        add(300);
        CHECK(worstStep(out) < 0.05f); // 150 Hz an octave up moves 0.021 a frame
        CHECK(peak(out) < 0.8f);
    }
}

TEST_CASE("deck: another key is heard at once, without a click", "[engine][deck][key]")
{
    Song song(2000000, 44100, tone(300));
    Player player(song);
    (void) player.run(10);
    song.deck->setPlaying(true);
    (void) player.run(100);
    const auto steepest = [](int key) { return static_cast<float>(0.5 * 2.0 * kPi * 300.0 / 44100.0 * std::exp2(key / 12.0)); };
    int was = 0;
    for (const int key : {7, -5, 12, -12, 3, 0, -7, 15, -15})
    {
        CAPTURE(was, key);
        auto all = player.run(3);
        player.pad(DeckPad::Key, key);
        const auto out = player.run(32);
        // 6 ms after the pad it is all there …
        const std::vector<float> then(out.begin() + 256, out.begin() + 1600);
        CHECK(frequency(then, 0) == Catch::Approx(300.0 * std::exp2(key / 12.0)).epsilon(0.05));
        // … and the one went over into the other.
        all.insert(all.end(), out.begin(), out.end());
        CHECK(worstStep(all) < 1.3f * std::max(steepest(was), steepest(key)));
        CHECK(gaps(all) == 0);
        was = key;
        (void) player.run(50);
    }
    // Faster than any of them gets there.
    std::vector<float> out;
    for (int i = 0; i < 60; ++i)
    {
        player.pad(DeckPad::Key, std::array {5, -3, 12, 0, -12, 1}[static_cast<std::size_t>(i % 6)]);
        const auto x = player.run(1 + i % 3);
        out.insert(out.end(), x.begin(), x.end());
    }
    CHECK(worstStep(out) < 1.3f * steepest(12));
    CHECK(gaps(out) == 0);
}

TEST_CASE("deck: a synced start is on the beat with the NUDGE finger down", "[engine][deck][sync][nudge]")
{
    Song song(6000000, 44100, tone(200));
    const dsp::BeatGrid grid {44100 * 60.0 / 120.0, 5000};
    song.grid->publish(grid);
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.bpm = 124;
    player.ctx.playing = true;
    deck.setSync(true);
    deck.setNudge(true);
    (void) player.run(10);
    deck.seek(400000);
    (void) player.run(20);
    deck.grab(true);
    for (int i = 1; i <= 100; ++i)
    {
        deck.drag(i * 100.0);
        (void) player.run(1);
    }
    (void) player.run(200);
    deck.setPlaying(true);
    (void) player.run(200);
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
    deck.seek(900000); // … and so is a jump
    (void) player.run(200);
    CHECK(std::abs(off(player, grid, player.ctx.ppqStart)) < 0.005);
}

TEST_CASE("deck: the tempo it tells is the one it is synced to, not the pull to the beat", "[engine][deck][sync]")
{
    Song song(6000000, 44100, tone(200));
    const dsp::BeatGrid grid {44100 * 60.0 / 120.0, 5000};
    song.grid->publish(grid);
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.bpm = 126;
    player.ctx.playing = true;
    deck.setSync(true);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(1000);
    player.ctx.ppqStart += 0.08; // less than it jumps for
    for (int i = 0; i < 400; ++i)
    {
        const auto from = deck.state().position;
        (void) player.run(1);
        REQUIRE(deck.state().speed == Catch::Approx(126.0 / 120.0).epsilon(1.0e-5));
        if (i > 20 && i < 100)
            CHECK(static_cast<double>(deck.state().position - from) / kBlockFrames ==
                  Catch::Approx(deck.state().speed + deck.state().bend).margin(0.02));
    }
}

TEST_CASE("deck: a tempo between half and twice the song's does not flip to and fro", "[engine][deck][sync]")
{
    Song song(6000000, 44100, tone(200));
    song.grid->publish({44100 * 60.0 / 124.0, 5000});
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.playing = true;
    deck.setSync(true);
    player.ctx.bpm = 124;
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(200);
    int flips = 0;
    double last = 0;
    for (int i = 0; i < 400; ++i) // a clock from outside that is never quite steady
    {
        player.ctx.bpm = 124 * 1.41421 + (i % 2 == 0 ? 0.4 : -0.4);
        (void) player.run(2);
        const double now = deck.state().speed;
        flips += last > 0 && std::abs(now - last) > 0.2 ? 1 : 0;
        last = now;
    }
    CHECK(flips <= 1);
}

TEST_CASE("deck: the hand's level is that of the song's own speed", "[engine][deck][scratch]")
{
    // Slow files played slowly: letting go is no step in level.
    Song song(400000, 8000, [](std::int64_t) { return 0.25; });
    Player player(song);
    auto& deck = *song.deck;
    deck.setTempo(-45);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(200);
    deck.grab(true);
    (void) player.run(200);
    deck.grab(false);
    const auto out = player.run(400);
    CHECK(out.back() == Catch::Approx(0.25).margin(0.001));
    CHECK(worstStep(out) < 0.02f);
}

namespace
{
// The song under a finger that reports 333 times a second, its reports handed over a screen frame at a time.
struct Finger
{
    static constexpr double kFrame = 1.0 / 59.5, kReport = 1.0 / 333.0;
    Finger(Song& song, bool withTimes, DeckSource::Grip grip = DeckSource::Grip::Panel)
        : player(song), timed(withTimes)
    {
        player.ctx.timeNs = kStart;
        (void) player.run(8);
        song.deck->seek(400000);
        run(30);
        song.deck->grab(true, grip);
        run(200);
    }
    std::vector<float> run(int blocks)
    {
        std::vector<float> out;
        for (int i = 0; i < blocks; ++i)
        {
            player.ctx.timeNs = kStart + static_cast<std::int64_t>(blocksDone++ * kBlockFrames * 1.0e9 / 44100);
            const auto one = player.run(1);
            out.insert(out.end(), one.begin(), one.end());
        }
        return out;
    }
    // … where it is after so many seconds, for so long.
    std::vector<float> follow(const std::function<double(double)>& place, double seconds,
                              std::vector<std::int64_t>* path = nullptr, double report = kReport,
                              bool grouped = false, bool live = false)
    {
        std::vector<float> out;
        const auto begin = kStart + static_cast<std::int64_t>(blocksDone * kBlockFrames * 1.0e9 / 44100);
        // Live MIDI arrives independently of the screen, in 192-frame
        // device periods. UI confirmation still comes 59.5 times a second.
        struct Turn
        {
            double time, frames;
            std::int64_t stamp;
            std::uint32_t serial;
        };
        std::vector<Turn> turns;
        std::size_t confirmed = 0;
        constexpr double count = 0.0009 * 44100;
        int ticks = 0;
        if (live)
        {
            motion.enable(true);
            const auto touch = motion.append(begin, {0x90, 54, 127});
            motion.publish();
            player.song.deck->drag(0, begin, {&motion, touch, 0xb022, 0x8036, count});
        }
        double next = report; // the next report
        for (int i = 0; i * kBlockFrames < seconds * 44100; ++i)
        {
            const double screen = std::floor(i * kBlockFrames / 44100.0 / kFrame) * kFrame;
            const auto read = live ? (i / 3) * (3.0 * kBlockFrames / 44100) : screen;
            for (; next <= read; next += report)
            {
                const auto stamp = begin + static_cast<std::int64_t>((grouped ? screen : next) * 1.0e9);
                if (! live)
                    player.song.deck->drag(place(next), timed ? stamp : 0);
                else if (const int now = static_cast<int>(std::lround(place(next) / count)); now != ticks)
                {
                    // The mixer can move at the same time as the platter.
                    motion.append(stamp, {0xb6, 31, 65});
                    const auto serial = motion.append(stamp, {0xb0, 34, static_cast<std::uint8_t>(64 + now - ticks)});
                    turns.push_back({next, count * now, stamp, serial});
                    ticks = now;
                }
            }
            if (live)
            {
                motion.publish();
                while (confirmed < turns.size() && turns[confirmed].time <= screen)
                {
                    const auto& turn = turns[confirmed++];
                    player.song.deck->drag(turn.frames, turn.stamp, {&motion, turn.serial, 0xb022, 0x8036, count});
                }
            }
            const auto one = run(1);
            if (path != nullptr)
                path->push_back(player.song.deck->state().position);
            out.insert(out.end(), one.begin(), one.end());
        }
        return out;
    }

    static constexpr std::int64_t kStart = 5'000'000'000;
    engine::midi_rt::SurfaceMotion motion;
    Player player;
    bool timed;
    int blocksDone = 0;
};

// How evenly a tone's cycles follow each other: the spread of their lengths, a share of the mean.
double unevenness(const std::vector<float>& x, std::size_t from)
{
    std::vector<double> at;
    for (auto i = from + 1; i < x.size(); ++i)
        if (x[i - 1] < 0.0f && x[i] >= 0.0f)
            at.push_back(static_cast<double>(i) - static_cast<double>(x[i] / (x[i] - x[i - 1])));
    REQUIRE(at.size() > 10);
    const double mean = (at.back() - at.front()) / static_cast<double>(at.size() - 1);
    double sum = 0.0;
    for (std::size_t i = 1; i < at.size(); ++i)
        sum += (at[i] - at[i - 1] - mean) * (at[i] - at[i - 1] - mean);
    return std::sqrt(sum / static_cast<double>(at.size() - 1)) / mean;
}
} // namespace

TEST_CASE("deck: a scratch follows the finger's own movement, not the screen's frames", "[engine][deck][scratch]")
{
    double spread[2] = {};
    for (const bool timed : {false, true})
    {
        Song song(2000000, 44100, tone(400), 18);
        Finger finger(song, timed);
        const auto out = finger.follow([](double t) { return 1.7 * 44100 * t; }, 1.2);
        CHECK(frequency(out, 20000) == Catch::Approx(680.0).epsilon(0.01));
        spread[timed] = unevenness(out, 20000);
        // As late as ever: 1.7 times the speed, and less than 40 ms behind.
        const double late = 1.2 - static_cast<double>(song.deck->state().position - 400000) / (1.7 * 44100);
        CHECK(late < 0.040);
    }
    CAPTURE(spread[0], spread[1]);
    CHECK(spread[1] < 0.03);
    CHECK(spread[1] < 0.3 * spread[0]);
}

TEST_CASE("deck: a small pitch bend keeps the top end and fast play still rejects aliases", "[deck][nudge][key]")
{
    const auto level = [](double hz, double tempo, int key) {
        Song song(150000, 44100, tone(hz), 18);
        Player player(song);
        song.deck->setTempo(tempo);
        song.deck->setKey(key);
        song.deck->setPlaying(true);
        (void) player.run(100);
        const auto out = player.run(128);
        double energy = 0;
        for (float x : out)
            energy += static_cast<double>(x) * static_cast<double>(x);
        return std::sqrt(energy / static_cast<double>(out.size()));
    };
    const double normal = level(15500, 0, 0);
    CHECK(level(15500, 0.1, 0) > 0.95 * normal);
    CHECK(level(15500, 4, 0) > 0.9 * normal);
    CHECK(level(15500, 0, 1) > 0.85 * normal);
    CHECK(level(16700, 50, 0) < 0.005 * normal);
    CHECK(level(16700, 0, 7) < 0.005 * normal);
}

TEST_CASE("deck: grabbing a playing record brakes without playing a backwards tail", "[deck][scratch]")
{
    Song song(150000, 44100, tone(400));
    Player player(song);
    song.deck->setPlaying(true);
    (void) player.run(120);
    auto last = song.deck->state().position;
    const auto start = last;
    song.deck->grab(true);
    for (int i = 0; i < 50; ++i)
    {
        (void) player.run(1);
        const auto now = song.deck->state().position;
        CHECK(now >= last);
        last = now;
    }
    CHECK(last - start < 256);
    CHECK(peak(player.run(8)) == 0.0f);
}

TEST_CASE("deck: timed scratch strokes stay in tune through batched and stepped input", "[deck][scratch]")
{
    for (const double speed : {1.06, -0.25})
        for (const double ticks : {0.0, 120.0})
        {
            CAPTURE(speed, ticks);
            Song song(2000000, 44100, tone(800), 18);
            Finger finger(song, true);
            const auto out = finger.follow([=](double t) {
                const double at = speed * t;
                return 44100 * (ticks == 0 ? at : std::round(at * ticks) / ticks);
            }, 1.2);
            CHECK(frequency(out, 20000) == Catch::Approx(800 * std::abs(speed)).epsilon(0.01));
            CHECK(unevenness(out, 20000) < (ticks == 0 ? 0.005 : 0.08));
        }
}

TEST_CASE("deck: a regular jog with an occasional extra tick keeps a steady pitch", "[deck][scratch]")
{
    // Long runs of equal tick counts interspersed with one more or one less.
    struct Drag
    {
        double speed, interval = Finger::kReport, maxSpread = 0.015;
        bool live = false;
    };
    constexpr Drag drags[] = {{1.225}, {-1.51}, {1.795}, {1.51, 1.0 / 125, 0.007},
                              {-1.51, Finger::kReport, 0.012, true}, {1.51, 1.0 / 125, 0.007, true}};
    for (const auto& drag : drags)
    {
        const auto speed = drag.speed;
        CAPTURE(speed, drag.interval, drag.live);
        // Keep the whole stroke resident, including the long backward drag.
        Song song(600000, 44100, tone(400), 20);
        Finger finger(song, true, DeckSource::Grip::Platter);
        const int restarts = song.restarts;
        const auto out = finger.follow([=](double t) {
            constexpr double tick = 0.0009;
            return 44100 * tick * std::round(t * speed / tick);
        }, 1.2, nullptr, drag.interval, false, drag.live);
        CHECK(song.restarts == restarts);
        CHECK(frequency(out, 20000) == Catch::Approx(400 * std::abs(speed)).epsilon(0.01));
        CHECK(unevenness(out, 20000) < drag.maxSpread);
        if (drag.live)
        {
            // Check the onset as well. A brief pitch wobble can disappear
            // completely before the sustained pitch check starts.
            REQUIRE(out.size() >= 17640);
            const std::vector<float> opening(out.begin(), out.begin() + 17640);
            CHECK(unevenness(opening, 1764) < 0.06);
        }
    }
}

TEST_CASE("deck: sparse live counts at a steady speed keep their pitch on the first push", "[deck][scratch]")
{
    // Rounding and an occasional missing tick can look like acceleration.
    // Check the opening for wobble and the settled pitch once up to speed.
    constexpr double tick = 0.0009;
    for (const double speed : {-0.25, 0.25})
    {
        CAPTURE(speed);
        Song song(600000, 44100, tone(800), 20);
        Finger finger(song, true, DeckSource::Grip::Platter);
        const auto out = finger.follow([=](double t) { return 44100 * tick * std::round(t * speed / tick); },
                                       1.2, nullptr, 1.0 / 250, false, true);
        REQUIRE(out.size() > 20000);
        const std::vector<float> opening(out.begin(), out.begin() + 17640);
        CHECK(unevenness(opening, 1764) < 0.08);
        CHECK(frequency(out, 20000) == Catch::Approx(200).epsilon(0.01));
    }
}

TEST_CASE("deck: a scratch follows the hand through slow and quick reversals", "[deck][scratch]")
{
    // Measure phase and travel over complete cycles after the initial grab.
    // The UI still delivers the original timestamps one screen update at a time.
    struct Stroke
    {
        double travel, tick, maxDelay, minAmplitude;
        bool grouped = false; // several counts in one MIDI read
        bool live = false;
        double hz = 5.0;
        double report = Finger::kReport;
        double firstPush = 0.022;
    };
    constexpr Stroke strokes[] = {{0.014, 0, 0.034, 0.96}, {0.048, 0, 0.034, 0.96},
                                  {0.048, 1.0 / 120, 0.050, 0.89}, {0.048, 0.0009, 0.036, 0.97},
                                  {0.014, 0.0009, 0.037, 0.97}, {0.005, 0.0009, 0.047, 0.95},
                                  {0.002, 0.0009, 0.060, 0.78}, {0.014, 0.0009, 0.050, 0.94, true},
                                  {0.048, 0.0009, 0.009, 0.97, false, true, 5.0, Finger::kReport, 0.019},
                                  {0.014, 0.0009, 0.009, 0.97, false, true, 5.0, Finger::kReport, 0.0187},
                                  {0.048, 0.0009, 0.009, 0.93, false, true, 10.0, Finger::kReport, 0.017},
                                  {0.014, 0.0009, 0.009, 0.93, false, true, 10.0, Finger::kReport, 0.0188},
                                  {0.005, 0.0009, 0.009, 0.98, false, true},
                                  {0.005, 0.0009, 0.009, 0.90, false, true, 10.0},
                                  {0.005, 0.0009, 0.009, 0.95, false, true, 5.0, 1.0 / 125, 0.036},
                                  // Just four or five counts from one end to the other.
                                  {0.002, 0.0009, 0.009, 0.92, false, true, 5.0, Finger::kReport, 0.026},
                                  {0.002, 0.0009, 0.009, 0.88, false, true, 10.0, Finger::kReport, 0.026}};
    for (const auto& stroke : strokes)
    {
        const double omega = 2.0 * kPi * stroke.hz;
        Song song(2000000, 44100, tone(400), 18);
        using Grip = DeckSource::Grip;
        Finger finger(song, true, stroke.tick == 0.0009 ? Grip::Platter : Grip::Panel);
        std::vector<std::int64_t> path;
        (void) finger.follow([&](double t) {
            const double at = stroke.travel * (1.0 - std::cos(omega * t));
            return 44100 * (stroke.tick == 0 ? at : std::round(at / stroke.tick) * stroke.tick);
        }, 2.4, &path, stroke.report, stroke.grouped, stroke.live);
        double inPhase = 0, quadrature = 0;
        int count = 0;
        for (std::size_t i = 0; i < path.size(); ++i)
        {
            const double t = static_cast<double>((i + 1) * kBlockFrames) / 44100;
            if (t <= 0.4 || t > 2.4)
                continue;
            const double offset = 1.0 - static_cast<double>(path[i] - 400000) / (44100 * stroke.travel);
            inPhase += offset * std::cos(omega * t);
            quadrature += offset * std::sin(omega * t);
            ++count;
        }
        REQUIRE(count > 1000);
        const double delay = std::atan2(quadrature, inPhase) / omega;
        const double amplitude = 2.0 * std::hypot(inPhase, quadrature) / count;
        CAPTURE(stroke.travel, stroke.hz, stroke.tick, stroke.grouped, stroke.live, stroke.report, delay, amplitude);
        CHECK(delay >= 0.0);
        CHECK(delay < stroke.maxDelay);
        CHECK(amplitude > stroke.minAmplitude);
        CHECK(amplitude < 1.01);
        if (stroke.live)
        {
            // Check the first push and pull separately. The settled phase
            // measurement would miss a sluggish start, first return or handoff.
            const auto middle = 400000.0 + 44100.0 * stroke.travel;
            for (int pass = 0; pass < 3; ++pass)
            {
                const double crossing = (0.25 + 0.5 * pass) / stroke.hz;
                const double limit = pass == 0 ? stroke.firstPush : pass == 1 ? 0.009 : 0.010;
                // Interpolate between block ends. Rounding up would hide
                // almost another 1.5 ms of lag on a very short scratch.
                const double deadline = (crossing + limit) * 44100 / kBlockFrames;
                const auto block = static_cast<std::size_t>(deadline);
                REQUIRE(block > 0);
                REQUIRE(block < path.size());
                const double before = static_cast<double>(path[block - 1]);
                const double after = static_cast<double>(path[block]);
                const double at = before + (deadline - static_cast<double>(block)) * (after - before);
                CAPTURE(pass, before, after, at);
                CHECK((pass == 1 ? -1.0 : 1.0) * (at - middle) > 0.0);
            }
            // Remaining position variation after removing the mean and the
            // fitted sinusoid. A jerky staircase can pass a phase test alone.
            double sum = 0, energy = 0;
            for (std::size_t i = 0; i < path.size(); ++i)
            {
                const double t = static_cast<double>((i + 1) * kBlockFrames) / 44100;
                if (t <= 0.4 || t > 2.4)
                    continue;
                const double offset = 1.0 - static_cast<double>(path[i] - 400000) / (44100 * stroke.travel);
                const double residual = offset - amplitude * std::cos(omega * (t - delay));
                sum += residual;
                energy += residual * residual;
            }
            const double mean = sum / count;
            const double variation = std::sqrt(std::max(0.0, energy / count - mean * mean));
            CHECK(variation < (stroke.travel < 0.003 ? 0.05 : 0.03));
            (void) finger.run(200);
            CHECK(peak(finger.run(40)) == 0.0f);
            CHECK(song.deck->state().held);
        }
    }
}

TEST_CASE("deck: an abrupt hold on the first or a repeated live jog turn settles on the last count", "[deck][scratch]")
{
    for (const double travel : {0.002, 0.005, 0.014, 0.048})
        for (const double stop : {0.14, 0.17, 0.65, 0.75})
        {
            CAPTURE(travel, stop);
            Song song(2000000, 44100, tone(400), 18);
            Finger finger(song, true, DeckSource::Grip::Platter);
            double held = 0;
            const auto out = finger.follow([&](double t) {
                if (t < stop)
                    held = 44100 * 0.0009 * std::round(travel * (1.0 - std::cos(10 * kPi * t)) / 0.0009);
                return held;
            }, stop + 0.2, nullptr, Finger::kReport, false, true);
            const double settling = stop < 0.2 ? 0.045 : 0.065;
            CHECK(peak(out, static_cast<std::size_t>((stop + settling) * 44100)) < 0.0001f);
            CHECK(peak(out, static_cast<std::size_t>((stop + 0.09) * 44100)) == 0.0f);
            CHECK(std::abs(static_cast<double>(song.deck->state().position - 400000) - held) <= 1.0);
            CHECK(song.deck->state().held);
        }
}

TEST_CASE("deck: the live jog only continues an accepted touch", "[deck][scratch]")
{
    Song song(2000000, 44100, tone(400), 18);
    Finger finger(song, true, DeckSource::Grip::Platter);
    auto& deck = *song.deck;
    auto& motion = finger.motion;
    const auto here = deck.state().position;
    const auto now = finger.player.ctx.timeNs;
    motion.enable(true);
    const auto touch = motion.append(now, {0x90, 54, 127});
    motion.publish();
    deck.drag(0, now, {&motion, touch, 0xb022, 0x8036, 39.69});
    (void) finger.run(1);
    SECTION("published counts sound before the UI and never repeat")
    {
        const auto first = motion.append(now, {0xb0, 34, 70});
        const auto last = motion.append(now, {0xb0, 34, 68});
        CHECK(peak(finger.run(4)) == 0.0f);
        motion.publish();
        CHECK(peak(finger.run(18)) > 0.01f);
        (void) finger.run(100);
        CHECK(std::abs(deck.state().position - here - 397) < 3);
        deck.drag(6 * 39.69, now, {&motion, first, 0xb022, 0x8036, 39.69});
        deck.drag(10 * 39.69, now, {&motion, last, 0xb022, 0x8036, 39.69});
        CHECK(peak(finger.run(60)) == 0.0f);
        CHECK(std::abs(deck.state().position - here - 397) < 3);
        return;
    }
    SECTION("a held deck lifts on note off before the screen catches up")
    {
        motion.append(now, {0xb6, 31, 65});
        motion.append(now, {0x80, 54, 64});
        (void) finger.run(1);
        REQUIRE(deck.state().held); // not published
        motion.publish();
        (void) finger.run(1);
        CHECK_FALSE(deck.state().held);
        CHECK(deck.state().position == here);
        return;
    }
    SECTION("a velocity-zero lift respects the last tick and stops the live read")
    {
        const auto last = motion.append(now, {0xb0, 34, 70});
        motion.append(now, {0x90, 54, 0});
        motion.append(now, {0xb0, 34, 100});
        motion.publish();
        CHECK(peak(finger.run(12)) > 0.01f);
        (void) finger.run(220);
        REQUIRE_FALSE(deck.state().held);
        const auto stopped = deck.state().position;
        CHECK(stopped > here + 40);
        CHECK(stopped < here + 1000);
        deck.drag(6 * 39.69, now, {&motion, last, 0xb022, 0x8036, 39.69});
        deck.grab(false, DeckSource::Grip::Platter);
        CHECK(peak(finger.run(20)) == 0.0f);
        CHECK(deck.state().position == stopped);
        return;
    }
    SECTION("a future release waits for its audio block")
    {
        motion.append(now + 8'000'000, {0x80, 54, 0});
        motion.publish();
        (void) finger.run(3);
        CHECK(deck.state().held);
        (void) finger.run(5);
        CHECK_FALSE(deck.state().held);
        return;
    }
    SECTION("a note from another deck still blocks the early read")
    {
        motion.append(now, {0x81, 54, 0});
        motion.append(now, {0x80, 54, 0});
        motion.publish();
        (void) finger.run(10);
        CHECK(deck.state().held);
        return;
    }
    SECTION("the last absolute position survives a full queue")
    {
        for (int i = 1; i <= 160; ++i)
        {
            const auto serial = motion.append(now, {0xb0, 34, 65});
            deck.drag(i * 39.69, now, {&motion, serial, 0xb022, 0x8036, 39.69});
        }
        motion.publish();
        (void) finger.run(180);
        CHECK(std::abs(deck.state().position - here - 6350) < 4);
        return;
    }
    SECTION("a learned count cannot replay after resuming")
    {
        motion.enable(false);
        motion.append(now, {0xb0, 34, 70});
        motion.publish();
        motion.enable(true);
    }
    SECTION("a release in the same read stops further counts") { motion.append(now, {0x80, 54, 0}); }
    SECTION("the rim cannot become a scratch") { motion.append(now, {0xb0, 33, 71}); }
    SECTION("a damaged read or a reconnected port cannot continue the grab") { motion.interrupt(); }
    SECTION("learning suspends early delivery") { motion.enable(false); }
    SECTION("a wrapped history waits for the UI")
    {
        for (int i = 0; i < 64; ++i)
            motion.append(now, {0xb0, 34, 68});
    }
    SECTION("panel takeover discards late wheel movement") { deck.grab(true); }
    motion.append(now, {0xb0, 34, 70});
    motion.publish();
    CHECK(peak(finger.run(48)) == 0.0f);
    CHECK(deck.state().position == here);
}

TEST_CASE("deck: an immediate jog lift keeps the tap level in both directions", "[deck][scratch]")
{
    for (const int counts : {1, -1, 4, -4, 11, -11})
    {
        CAPTURE(counts);
        // DC measures the envelope independently of phase at the cue.
        Song song(900000, 44100, [](std::int64_t) { return 0.5; }, 18);
        Finger finger(song, true, DeckSource::Grip::Platter);
        auto& motion = finger.motion;
        auto& deck = *song.deck;
        motion.enable(true);
        const auto now = finger.player.ctx.timeNs;
        const auto touch = motion.append(now, {0x90, 54, 127});
        motion.publish();
        deck.drag(0, now, {&motion, touch, 0xb022, 0x8036, 39.69});
        (void) finger.run(1);
        const auto here = deck.state().position;
        const auto when = finger.player.ctx.timeNs;
        motion.append(when, {0xb0, 34, static_cast<std::uint8_t>(64 + counts)});
        motion.append(when, {0x80, 54, 0});
        motion.publish();
        const auto attack = peak(finger.run(4));
        CHECK(attack >= (std::abs(counts) == 1 ? 0.026f : std::abs(counts) == 4 ? 0.350f : 0.49f));
        CHECK(attack < 0.501f);
        CHECK(peak(finger.run(200)) < 0.501f);
        CHECK_FALSE(deck.state().held);
        CHECK((deck.state().position - here) * counts > 0);
        CHECK(peak(finger.run(8)) == 0.0f);
        if (counts == 1)
        {
            // A new held stroke starts with its ordinary gain curve.
            Song fresh(900000, 44100, [](std::int64_t) { return 0.5; }, 18);
            Finger reference(fresh, true, DeckSource::Grip::Platter);
            const auto oneTick = [](Finger& stroke)
            {
                auto& live = stroke.motion;
                auto& source = *stroke.player.song.deck;
                live.enable(true);
                const auto time = stroke.player.ctx.timeNs;
                const auto press = live.append(time, {0x90, 54, 127});
                live.publish();
                source.grab(true, DeckSource::Grip::Platter);
                source.drag(0, time, {&live, press, 0xb022, 0x8036, 39.69});
                (void) stroke.run(1);
                live.append(stroke.player.ctx.timeNs, {0xb0, 34, 65});
                live.publish();
                return peak(stroke.run(4));
            };
            const auto ordinary = oneTick(reference);
            REQUIRE(ordinary > 0.016f);
            CHECK(ordinary < attack);
            CHECK(oneTick(finger) == Catch::Approx(ordinary).margin(1e-6));
        }
    }
}

TEST_CASE("deck: a quick platter cut and its lift can share a MIDI batch", "[deck][scratch]")
{
    using Grip = DeckSource::Grip;
    Song song(2000000, 44100, tone(400), 18);
    Finger finger(song, true);
    auto& deck = *song.deck;
    const auto here = deck.state().position;
    const auto now = finger.player.ctx.timeNs;
    deck.grab(true, Grip::Platter);
    SECTION("the final counts sound, then the motor lets the paused song stop")
    {
        deck.drag(3 * 39.69, now);
        deck.drag(6 * 39.69, now);
        deck.grab(false, Grip::Platter);
        const auto cut = finger.run(24);
        CHECK(peak(cut) > 0.02f);
        CHECK(deck.state().position > here + 40);
        (void) finger.run(240);
        CHECK_FALSE(deck.state().held);
        CHECK(peak(finger.run(24)) == 0.0f);
    }
    SECTION("stopping after a short reversal settles on the last count in silence")
    {
        deck.drag(6 * 39.69, now);
        (void) finger.run(15);
        deck.drag(2 * 39.69, finger.player.ctx.timeNs);
        (void) finger.run(150);
        CHECK(deck.state().held);
        CHECK(std::abs(deck.state().position - here - 79) < 3);
        CHECK(peak(finger.run(24)) == 0.0f);
    }
    SECTION("the next hand owns its own position and release")
    {
        deck.drag(5000, now);
        deck.grab(false, Grip::Platter);
        deck.grab(true);
        deck.drag(-2000, now);
        (void) finger.run(200);
        CHECK(deck.state().held);
        CHECK(std::abs(deck.state().position - here + 2000) < 4);
    }
    SECTION("a full queue cannot strand a touch")
    {
        for (int i = 1; i <= 300; ++i)
            deck.drag(i * 39.69, now);
        deck.grab(false, Grip::Platter);
        (void) finger.run(240);
        CHECK_FALSE(deck.state().held);
    }
    SECTION("disconnect cancels immediately even with a lift pending")
    {
        deck.drag(1000, now);
        deck.grab(false, Grip::Platter);
        deck.grab(false);
        CHECK(peak(finger.run(30)) == 0.0f);
        CHECK_FALSE(deck.state().held);
        CHECK(deck.state().position == here);
    }
}

TEST_CASE("deck: a slow scratch changes direction without losing the stroke", "[deck][scratch]")
{
    Song song(2000000, 44100, tone(400), 18);
    Finger finger(song, true);
    constexpr double travel = 0.028 * 44100;
    for (int i = 1; i <= 10; ++i)
    {
        const double at = (i % 2 ? travel : 0.0);
        (void) finger.follow([=](double t) {
            return at + (travel - 2 * at) * 0.5 * (1 + std::cos(2 * kPi * 5 * t));
        }, 0.1);
        if (i > 1)
            CHECK(std::abs(static_cast<double>(song.deck->state().position - 400000) - at) < 0.45 * travel);
    }
}

TEST_CASE("deck: a scratch is heard soon after the finger sets off", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, [](std::int64_t) { return 0.5; }, 18);
    Finger finger(song, true);
    for (int again = 0; again < 3; ++again) // from rest each time, whichever way
    {
        const auto out = finger.follow([&](double t) { return (again % 2 == 0 ? 2.0 : -2.0) * 44100 * t; }, 0.1);
        const auto heard = std::find_if(out.begin(), out.end(), [](float x) { return x > 0.25f; });
        CHECK(static_cast<double>(heard - out.begin()) / 44100 < 0.031); // a screen frame of it is the reports' own way
        song.deck->grab(false);
        (void) finger.run(100);
        song.deck->grab(true);
        (void) finger.run(100);
    }
}

TEST_CASE("deck: a fast scratch brings back no tones from beyond the highest", "[engine][deck][scratch]")
{
    for (const auto& [speed, hz] : {std::pair {2.6, 11800.0}, {3.5, 9000.0}, {5.0, 6200.0}, {8.0, 3900.0}, {12.0, 3000.0}})
    {
        CAPTURE(speed, hz);
        for (const double sign : {1.0, -1.0})
        {
            Song song(2000000, 44100, tone(hz), 19);
            Player player(song);
            auto& deck = *song.deck;
            (void) player.run(8);
            deck.seek(400000);
            (void) player.run(30);
            deck.grab(true);
            for (int i = 1; i <= 260; ++i)
            {
                deck.drag(i * sign * speed * kBlockFrames);
                const auto out = player.run(1);
                if (i > 180)
                    CHECK(peak(out) < 0.002f); // it lies above 30 kHz now: −48 dB of it at most
            }
        }
        // … and what can be heard still is: a tone that ends up at 5 kHz.
        Song song(2000000, 44100, tone(5000 / speed), 19);
        Player player(song);
        auto& deck = *song.deck;
        (void) player.run(8);
        deck.seek(400000);
        (void) player.run(30);
        deck.grab(true);
        std::vector<float> out;
        for (int i = 1; i <= 260; ++i)
        {
            deck.drag(i * speed * kBlockFrames);
            const auto one = player.run(1);
            out.insert(out.end(), one.begin(), one.end());
        }
        CHECK(frequency(out, 180 * kBlockFrames) == Catch::Approx(5000).epsilon(0.005));
        CHECK(peak(out, 180 * kBlockFrames) == Catch::Approx(0.5).margin(0.02));
    }
}

TEST_CASE("deck: slowing down to a stop and turning, the hand's level has no step", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, [](std::int64_t) { return 0.5; }, 18);
    Finger finger(song, true);
    // To and fro three times a second: at each turn it is silent for a moment.
    const auto out = finger.follow([](double t) { return 4410 * (1.0 - std::cos(2.0 * kPi * 3.0 * t)); }, 2.0);
    CHECK(peak(out, 4000) == Catch::Approx(0.5).margin(0.001));
    CHECK(worstStep(out) < 0.006f);
    float corner = 0.0f; // where the level starts to fall or rise it bends, within a piece's 16 frames
    for (std::size_t i = 32; i < out.size(); ++i)
        corner = std::max(corner, std::fabs((out[i] - out[i - 16]) - (out[i - 16] - out[i - 32])));
    CHECK(corner < 0.05f);
}

TEST_CASE("deck: a finger's reports: too many at once, and the last grab's", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, tone(200), 18);
    Finger finger(song, true);
    auto& deck = *song.deck;
    const auto now = [&] { return finger.player.ctx.timeNs; };
    const auto from = deck.state().position;
    for (int i = 1; i <= 1000; ++i) // more than the queue holds
        deck.drag(i * 10, now() + i * 1000);
    (void) finger.run(300);
    CHECK(std::abs(deck.state().position - from - 10000) < 30);

    // Reports whose time has not come when the finger is lifted are not the next grab's.
    deck.drag(90000, now());
    deck.grab(false);
    deck.grab(true);
    (void) finger.run(300);
    CHECK(std::abs(deck.state().position - from - 10000) < 300);
    // … and the next grab's own count from it, whether the grab was seen before them or not.
    deck.grab(false);
    (void) finger.run(100);
    const auto next = deck.state().position;
    deck.grab(true);
    deck.drag(5000, now());
    (void) finger.run(300);
    CHECK(std::abs(deck.state().position - next - 5000) < 30);
    // A time from another clock, long gone or to come: at once.
    for (const std::int64_t strange : {std::int64_t {1}, now() + 3'600'000'000'000})
    {
        const auto at = deck.state().position;
        deck.drag(static_cast<double>(at - next) + 2000, strange);
        (void) finger.run(300);
        CHECK(std::abs(deck.state().position - at - 2000) < 30);
    }
}

TEST_CASE("deck: a hand on a paused song's cue can pull it back at once", "[engine][deck][scratch]")
{
    Song song(2000000, 44100, tone(200), 18);
    Player player(song);
    auto& deck = *song.deck;
    (void) player.run(8);
    deck.seek(700000);
    (void) player.run(30);
    const int restarts = song.restarts;
    deck.grab(true);
    (void) player.run(20);
    std::vector<float> out;
    for (int i = 1; i <= 100; ++i)
    {
        deck.drag(-i * 2.0 * kBlockFrames);
        const auto one = player.run(1);
        out.insert(out.end(), one.begin(), one.end());
    }
    CHECK(song.restarts == restarts);
    CHECK(frequency(out, 3200) == Catch::Approx(400).epsilon(0.03));
    CHECK(deck.state().position < 700000 - 9000);
}

TEST_CASE("deck: dragged back past what is kept, the song fades and goes on when it is decoded", "[engine][deck][scratch]")
{
    Song song(400000, 44100, [](std::int64_t) { return 0.25; }, 14); // a ring of 16,384 frames
    Player player(song);
    auto& deck = *song.deck;
    deck.seek(200000);
    (void) player.run(10);
    deck.setPlaying(true);
    (void) player.run(200);
    deck.grab(true);
    std::vector<float> out;
    for (int i = 1; i <= 400; ++i)
    {
        deck.drag(-i * 1.5 * kBlockFrames);
        const auto one = player.run(1);
        out.insert(out.end(), one.begin(), one.end());
    }
    CHECK(song.restarts > 2);
    CHECK(worstStep(out) < 0.02f);
}

TEST_CASE("deck: jumping to a cached hot cue plays immediately on block 0 and hands off seamlessly to SongWindow",
          "[engine][deck][cuecache]")
{
    constexpr std::int64_t kFrames = 120000;
    constexpr std::int64_t kCue = 50000;
    constexpr std::int64_t kPreTaps = 8;
    constexpr double kRate = 44100.0;
    const auto wave = tone(440.0, kRate, 0.5);

    auto window = std::make_shared<dsp::SongWindow>(15);
    auto grid = std::make_shared<dsp::SongGrid>();
    auto cueCache = std::make_shared<dsp::CueCache>();
    std::vector<std::int16_t> pcm(static_cast<std::size_t>(dsp::CueCache::kSlotFrames) * 2);
    const std::int64_t start = kCue - kPreTaps;
    for (int i = 0; i < dsp::CueCache::kSlotFrames; ++i)
    {
        const auto s = static_cast<std::int16_t>(std::lround(wave(start + i) * 32767.0));
        pcm[static_cast<std::size_t>(i) * 2] = s;
        pcm[static_cast<std::size_t>(i) * 2 + 1] = s;
    }
    cueCache->write(1, start, pcm.data(), dsp::CueCache::kSlotFrames);

    auto* deck = new DeckSource(window, kFrames, kRate, grid, cueCache);
    deck->setHotCue(0, kCue);
    deck->setQuantize(false);

    // Seed SongWindow at frame 0 so frame kCue is outside the window.
    window->want(0);
    std::int64_t askedFrame = 0;
    std::uint32_t serial = 0;
    REQUIRE(window->asked(askedFrame, serial));
    window->restart(0, serial);
    std::vector<std::int16_t> head(2048 * 2);
    for (int i = 0; i < 2048; ++i)
    {
        const auto s = static_cast<std::int16_t>(std::lround(wave(i) * 32767.0));
        head[static_cast<std::size_t>(i) * 2] = s;
        head[static_cast<std::size_t>(i) * 2 + 1] = s;
    }
    REQUIRE(window->append(head.data(), 2048));

    engine::BlockContext ctx;
    ctx.sampleRate = kRate;
    ctx.frames = kBlockFrames;
    ctx.bpm = 120.0;

    // Trigger hot cue 0 while paused (gain == 0): block 0 jumps immediately into CueCache while SongWindow is unready.
    deck->hotCue(0);
    engine::StereoBlock b0;
    b0.clear();
    bool sounds0 = false;
    {
        base::rt::ScopedRealtimeThread rt;
        sounds0 = deck->render(ctx, b0.l, b0.r);
    }
    REQUIRE(sounds0);
    CHECK_FALSE(window->ready());
    CHECK_FALSE(deck->state().waiting);
    CHECK(deck->state().playing);

    // Verify block 0 is bit-exact against CueCache scaled by DeckSource's linear fade-in ramp.
    constexpr float kSlope = 1.0f / DeckSource::kFadeFrames;
    constexpr float kScale = 1.0f / 32768.0f;
    for (int i = 0; i < kBlockFrames; ++i)
    {
        const float expected = static_cast<float>(pcm[static_cast<std::size_t>(kPreTaps + i) * 2]) * kScale *
                               std::clamp(kSlope * static_cast<float>(i + 1), 0.0f, 1.0f);
        CHECK(b0.l[i] == Catch::Approx(expected).margin(1e-6f));
        CHECK(b0.r[i] == Catch::Approx(expected).margin(1e-6f));
    }

    // Play several blocks from CueCache, then catch up SongWindow and continue well past kSlotFrames.
    std::int64_t at = 0;
    const auto serveWindow = [&] {
        std::int64_t f = 0;
        std::uint32_t s = 0;
        if (window->asked(f, s))
        {
            at = f;
            window->restart(at, s);
        }
        while (at < kFrames && window->ahead() < window->capacity() / 4 * 3)
        {
            const auto n = std::min<std::int64_t>({1024, kFrames - at});
            std::vector<std::int16_t> chunk(static_cast<std::size_t>(n) * 2);
            for (std::int64_t i = 0; i < n; ++i)
            {
                const auto v = static_cast<std::int16_t>(std::lround(wave(at + i) * 32767.0));
                chunk[static_cast<std::size_t>(i) * 2] = v;
                chunk[static_cast<std::size_t>(i) * 2 + 1] = v;
            }
            if (! window->append(chunk.data(), n))
                break;
            at += n;
        }
        if (at >= kFrames)
            window->finish();
    };

    std::vector<float> all(b0.l, b0.l + kBlockFrames);
    for (int b = 1; b < 250; ++b) // 250 * 64 = 16000 frames > kSlotFrames (11025)
    {
        if (b >= 8)
            serveWindow();
        engine::StereoBlock blk;
        blk.clear();
        bool sounds = false;
        {
            base::rt::ScopedRealtimeThread rt;
            sounds = deck->render(ctx, blk.l, blk.r);
        }
        REQUIRE(sounds);
        all.insert(all.end(), blk.l, blk.l + kBlockFrames);
    }

    CHECK(window->ready());
    CHECK_FALSE(deck->state().waiting);
    CHECK(deck->state().position > kCue + dsp::CueCache::kSlotFrames);
    CHECK(worstStep(all) < 0.05f);
    deck->release();
}

TEST_CASE("deck: manual loop stays pinned across ring rollover and reloops after exit", "[engine][deck][driftmix]")
{
    Song song(800000, 44100, tone(207));
    Player player(song);
    auto& d = *song.deck;
    using A = base::LoopAction;
    d.setPlaying(true);
    player.run(1020);
    d.loop(A::In);
    player.run(501);
    REQUIRE(d.state().loop.pending());
    d.loop(A::Out);
    const auto seam = player.run(3000);
    auto s = d.state();
    REQUIRE(s.loop.active);
    CHECK(s.loop.in == 1020 * kBlockFrames);
    CHECK(s.loop.out == 1521 * kBlockFrames);
    CHECK(s.position == s.loop.in + (3000 % 501) * kBlockFrames);
    CHECK(song.restarts == 1);
    CHECK(worstStep(seam) < 0.07f);
    CHECK(peak(seam) > 0.45f);
    d.loop(A::Double);
    player.run(1);
    CHECK(d.state().loop.error == base::LoopError::Long);
    CHECK(d.state().loop.out == s.loop.out);
    d.loop(A::Reloop);
    player.run(1300);
    CHECK_FALSE(d.state().loop.active);
    CHECK(d.state().position > s.loop.out);
    d.loop(A::Reloop);
    player.run(20);
    CHECK(d.state().loop.active);
    CHECK_FALSE(d.state().waiting);
    CHECK(d.state().position >= s.loop.in);
    CHECK(d.state().position < s.loop.out);
    CHECK(song.restarts == 2);
}

TEST_CASE("deck: STOP clears a slipping loop and PLAY resumes at the marked cue", "[engine][driftmix]")
{
    Song song(1000000, 44100, tone(301), 19);
    Player player(song);
    auto& d = *song.deck;
    player.run(4);
    d.seek(22050);
    player.run(4);
    d.cue(true);
    d.cue(false);
    player.run(4);
    REQUIRE(d.state().cue == 22050);
    song.grid->publish({22050, 0});
    d.transport(true);
    player.run(100);
    d.loop(base::LoopAction::Slip);
    d.loop(base::LoopAction::Auto, 32);
    player.run(40);
    REQUIRE(d.state().loop.active);
    d.transport(false);
    player.run(60);
    CHECK_FALSE(d.state().playing);
    CHECK_FALSE(d.state().loop.active);
    CHECK(d.state().position == 22050);
    d.transport(true);
    player.run(10);
    CHECK(d.state().position == 22050 + 10 * kBlockFrames);
    d.transport(false);
    d.cue(true);
    d.transport(false);
    d.cue(false);
    player.run(8);
    CHECK_FALSE(d.state().playing);
    CHECK_FALSE(d.state().cueing);
    CHECK(d.state().position == 22050);
}

TEST_CASE("deck: an auto loop after a cold seek never needs a second seek", "[driftmix][loop-start]")
{
    Song song(1000000, 44100, [](std::int64_t) { return 0.25; }, 17);
    song.grid->publish({22050, 0});
    Player player(song);
    auto& d = *song.deck;
    d.setPlaying(true);
    player.run(24);
    d.seek(180000); // just past a beat, earlier than the start of the new decode window
    player.run(40);
    REQUIRE(d.state().playing);
    REQUIRE_FALSE(d.state().waiting);
    REQUIRE(d.state().position > 176400);
    REQUIRE(d.state().position < 187425);
    const auto seeks = song.restarts;
    d.loop(base::LoopAction::Auto, 8);
    const auto audio = player.run(1300, false); // already buffered, no decoder assistance
    REQUIRE(d.state().loop.active);
    CHECK(d.state().loop.in == 198450);
    CHECK_FALSE(d.state().waiting);
    CHECK(*std::min_element(audio.begin(), audio.end()) > 0.24f);
    song.serve();
    CHECK(song.restarts == seeks);
}

TEST_CASE("deck: a fully buffered loop keeps sounding during a read stall at its end", "[driftmix][loop-start]")
{
    Song song(1000000, 44100, [](std::int64_t) { return 0.25; }, 17);
    song.grid->publish({22050, 0});
    Player player(song);
    song.serve(22050 + 32); // enough interpolation taps, less than the ordinary fade reserve
    song.deck->setPlaying(true);
    player.run(60, false);
    song.deck->loop(base::LoopAction::Auto, 8);
    const auto audio = player.run(1120, false);
    CHECK(song.deck->state().loop.active);
    CHECK_FALSE(song.deck->state().waiting);
    CHECK(*std::min_element(audio.begin(), audio.end()) > 0.24f);
}

TEST_CASE("deck: beat loops preserve fractional time through resizing and slip", "[engine][deck][driftmix]")
{
    Song song(1000000, 44100, tone(301), 19);
    Player player(song);
    auto& d = *song.deck;
    using A = base::LoopAction;
    d.setPlaying(true);
    player.run(360);
    d.loop(A::Auto, 32);
    player.run(1);
    CHECK(d.state().loop.error == base::LoopError::Grid);
    song.grid->publish({22050.25, 100});
    d.loop(A::Slip);
    d.loop(A::Auto, 32);
    const auto audio = player.run(2069);
    auto s = d.state();
    REQUIRE(s.loop.active);
    CHECK(s.loop.in == 22150);
    CHECK(s.loop.out == 110351);
    CHECK(s.loop.returning == 2430 * kBlockFrames);
    CHECK(s.position == s.loop.returning - 88201);
    CHECK(worstStep(audio) < 0.09f);
    d.loop(A::Half);
    player.run(1);
    CHECK(d.state().loop.out == 66250);
    CHECK(d.state().position == 2431 * kBlockFrames - 132302);
    d.loop(A::Double);
    player.run(1);
    CHECK(d.state().loop.out == s.loop.out);
    d.loop(A::Auto, 1);
    player.run(2200);
    s = d.state();
    CHECK(s.position >= s.loop.in);
    CHECK(s.position < s.loop.out + 1);
    CHECK(s.loop.returning == 4632 * kBlockFrames);
    d.loop(A::Reloop);
    player.run(1);
    CHECK_FALSE(d.state().loop.active);
    CHECK(d.state().position == 4633 * kBlockFrames);
    CHECK(d.state().loop.returning == -1);
    CHECK(song.restarts == 1);
}

TEST_CASE("deck: slip returns from pause, scratch and a held hot cue", "[engine][deck][driftmix]")
{
    Song song(300000, 44100, tone(215), 18);
    Player player(song);
    auto& d = *song.deck;
    d.loop(base::LoopAction::Slip);
    d.setPlaying(true);
    player.run(200);
    d.setPlaying(false);
    player.run(200);
    CHECK_FALSE(d.state().playing);
    CHECK(d.state().loop.returning == 400 * kBlockFrames);
    d.setPlaying(true);
    player.run(100);
    CHECK(d.state().position == 500 * kBlockFrames);
    d.grab(true);
    player.run(100);
    d.grab(false);
    player.run(1);
    CHECK_FALSE(d.state().held);
    CHECK(d.state().position == 601 * kBlockFrames);
    d.setHotCue(3, 11000);
    d.holdHotCue(3, true);
    player.run(100);
    CHECK(d.state().position == 11000 + 100 * kBlockFrames);
    d.holdHotCue(3, false);
    player.run(1);
    CHECK(d.state().position == 702 * kBlockFrames);
}

TEST_CASE("deck: slip returns on the beat to a place that is no longer decoded", "[engine][deck][driftmix][slip-return]")
{
    enum Detour { Pause, Scratch, HotCue, Loop };
    const auto detour = GENERATE(Pause, Scratch, HotCue, Loop);
    CAPTURE(detour);
    Song song(120 * 20672, 44100, tone(200), 17); // three seconds of it are kept
    Player player(song);
    song.grid->publish({20671.3, 100});
    auto& d = *song.deck;
    const auto place = [&] { return static_cast<double>(d.state().position); };
    d.setHotCue(3, 1500000);
    d.loop(base::LoopAction::Slip);
    d.setPlaying(true);
    player.run(700);
    double expected = place();
    const auto run = [&](int blocks, bool serve = true) {
        const auto out = player.run(blocks, serve);
        expected += blocks * kBlockFrames;
        return peak(out, out.size() - kBlockFrames);
    };
    const auto leave = [&](Detour how) {
        if (how == Pause)
            d.setPlaying(false);
        else if (how == Scratch)
            d.grab(true);
        else if (how == HotCue)
            d.holdHotCue(3, true);
        else
            d.loop(base::LoopAction::Auto, 8);
    };
    const auto comeBack = [&](Detour how) {
        if (how == Pause)
            d.setPlaying(true);
        else if (how == Scratch)
            d.grab(false);
        else if (how == HotCue)
            d.holdHotCue(3, false);
        else
            d.loop(base::LoopAction::Reloop);
    };
    const auto isBack = [&] {
        CHECK(run(50) > 0.4f);
        CHECK(d.state().playing);
        CHECK_FALSE(d.state().waiting);
        const double late = expected - place();
        CAPTURE(late / 44.1); // ms
        CHECK(std::abs(late) <= 1.0);
    };
    for (int round = 0; round < 2; ++round)
    {
        CAPTURE(round);
        leave(detour);
        run(3000);
        CHECK(std::abs(static_cast<double>(d.state().loop.returning) - expected) <= 1.0);
        comeBack(detour);
        CHECK(run(200, false) == 0.0f); // the stick takes 0.3 s
        CHECK(d.state().waiting);
        CHECK(std::abs(place() - expected) <= 1.0);
        isBack();
    }

    // Away again before it is back: it still returns to where the song would be.
    for (const auto again : {Pause, Scratch, HotCue})
    {
        CAPTURE(again);
        leave(detour);
        run(3000);
        comeBack(detour);
        run(20, false);
        leave(again);
        run(60, false);
        comeBack(again);
        run(200, false);
        isBack();
    }

    // The song ends while it is read.
    d.seek(song.frames - 3400 * kBlockFrames);
    player.run(300);
    leave(detour);
    run(3000);
    comeBack(detour);
    run(200, false);
    run(50);
    CHECK_FALSE(d.state().playing);
    CHECK(d.state().position == song.frames);
}

TEST_CASE("deck: with SYNC slip returns on the sequencer's beat after a read", "[engine][deck][driftmix][slip-return]")
{
    Song song(6000000, 44100, tone(200), 17);
    const dsp::BeatGrid grid {22050.5, 5000};
    song.grid->publish(grid);
    Player player(song);
    auto& d = *song.deck;
    player.ctx.bpm = 124;
    player.ctx.playing = true;
    d.setHotCue(3, 4000000);
    d.setSync(true);
    d.loop(base::LoopAction::Slip);
    player.run(10);
    d.setPlaying(true);
    player.run(1500);
    const auto offNow = [&] { return off(player, grid, player.ctx.ppqStart); };
    REQUIRE(std::abs(offNow()) < 0.003);
    const auto from = grid.beatsAt(static_cast<double>(d.state().position));
    const auto began = player.ctx.ppqStart;
    d.holdHotCue(3, true);
    player.run(3000);
    d.holdHotCue(3, false);
    player.run(200, false);
    player.run(50);
    CHECK_FALSE(d.state().waiting);
    CHECK(std::abs(offNow()) < 0.005);
    CHECK(grid.beatsAt(static_cast<double>(d.state().position)) - from ==
          Catch::Approx(player.ctx.ppqStart - began).margin(0.005));
}

TEST_CASE("deck: a command flood cannot strand a held hot cue", "[engine][deck][driftmix][ddj]")
{
    Song song(300000, 44100, tone(215), 18);
    Player player(song);
    auto& deck = *song.deck;
    deck.loop(base::LoopAction::Slip);
    deck.setPlaying(true);
    player.run(20);
    deck.setHotCue(3, 11000);
    deck.holdHotCue(3, true);
    player.run(10);
    REQUIRE(deck.state().position == 11000 + 10 * kBlockFrames);
    for (int i = 0; i < 40; ++i)
        deck.setKey(0);
    deck.holdHotCue(3, false);
    player.run(1);
    CHECK(deck.state().position == 31 * kBlockFrames);
}

TEST_CASE("deck: quantized PLAY matches the nearest bar of the internal clock", "[engine][deck][driftmix][sync][bar-start]")
{
    Song song(400000, 44100, [](std::int64_t) { return 0.5; }, 18);
    Player player(song);
    auto& d = *song.deck;
    constexpr int beat = 22050;
    song.grid->publish({beat, 0});
    d.setSync(true);
    player.ctx.internalDeckClock = player.ctx.playing = true;
    player.ctx.ppqStart = 5.25;
    SECTION("Enter the master's bar and beat on the first frame and keep the stored cue")
    {
        d.transport(true);
        const auto out = player.run(1);
        REQUIRE(out.front() > 0);
        CHECK_FALSE(d.state().waiting);
        CHECK(d.state().position == Catch::Approx(5.25 * beat + kBlockFrames).margin(1));
        d.transport(false);
        player.run(7);
        CHECK(d.state().position == 0);
    }
    SECTION("Choose the nearest occurrence in either direction across phrase boundaries")
    {
        const bool back = GENERATE(true, false);
        d.seek((back ? 7 : 14) * beat);
        player.ctx.ppqStart = back ? 33.5 : 32.25;
        d.transport(true);
        player.run(5);
        CHECK_FALSE(d.state().waiting);
        CHECK(d.state().position == Catch::Approx((back ? 1.5 : 16.25) * beat + 5 * kBlockFrames).margin(1));
    }
    SECTION("Use a playable occurrence at each end of the song")
    {
        const bool end = GENERATE(true, false);
        d.seek(end ? song.frames - 1 : 0);
        player.ctx.ppqStart = end ? 3 : 15;
        d.transport(true);
        player.run(5);
        CHECK(d.state().position == (end ? 3 : 15) * beat + 5 * kBlockFrames);
    }
    SECTION("A one-bar loop keeps its boundaries and matches the beat within it")
    {
        d.loop(base::LoopAction::Auto, 32);
        d.transport(true);
        player.run(2);
        REQUIRE(d.state().loop.active);
        CHECK(d.state().loop.in == 0);
        CHECK(d.state().loop.out == 4 * beat);
        CHECK(d.state().position == Catch::Approx(1.25 * beat + 2 * kBlockFrames).margin(1));
    }
    SECTION("Half and double speed grids use the master's quarters")
    {
        song.grid->publish({GENERATE(11025.0, 44100.0), 0});
        d.transport(true);
        player.run(2);
        CHECK(d.state().position == Catch::Approx(5.25 * beat + 2 * kBlockFrames).margin(1));
    }
    SECTION("A cold read advances with the master and needs only one seek")
    {
        player.run(1);
        const int before = song.restarts;
        player.ctx.ppqStart = 13.25;
        d.transport(true);
        CHECK(peak(player.run(8, false)) == 0);
        REQUIRE(d.state().waiting);
        player.ctx.deckStartBars = 0;
        CHECK(peak(player.run(2)) > 0);
        CHECK(song.restarts == before + 1);
        CHECK(d.state().position == Catch::Approx(13.25 * beat + 10 * kBlockFrames).margin(1));
    }
    SECTION("A clock stop cancels BAR before the first audio arrives")
    {
        d.transport(true);
        REQUIRE(peak(player.run(2, false)) == 0);
        REQUIRE(d.state().waiting);
        player.ctx.playing = false;
        CHECK(peak(player.run(10)) == 0);
        CHECK_FALSE(d.state().playing);
        CHECK(d.state().position == 0);
    }
    SECTION("A clock stop leaves a buffering free or BEAT deck alone")
    {
        if (GENERATE(true, false))
            d.setSync(false);
        else
            player.ctx.deckStartBars = 0;
        d.transport(true);
        REQUIRE(peak(player.run(1, false)) == 0);
        player.ctx.playing = false;
        CHECK(peak(player.run(2)) > 0);
        CHECK(d.state().playing);
    }
    SECTION("A slow decoder keeps the SYNC START setting from the press")
    {
        const bool bar = GENERATE(true, false);
        player.ctx.deckStartBars = bar ? 4 : 0;
        d.transport(true);
        REQUIRE(peak(player.run(1, false)) == 0);
        REQUIRE(d.state().waiting);
        player.ctx.deckStartBars = bar ? 0 : 4;
        CHECK(peak(player.run(2)) > 0);
        CHECK(d.state().position == Catch::Approx((bar ? 5.25 : 0.25) * beat + 3 * kBlockFrames).margin(1));
    }
    SECTION("STOP and PLAY during a fade use the counter when the fade ends")
    {
        player.ctx.ppqStart = 0;
        d.transport(true);
        REQUIRE(peak(player.run(8)) > 0);
        player.ctx.ppqStart = 5.25;
        d.transport(false);
        d.transport(true);
        const auto out = player.run(7);
        CHECK(peak(out, DeckSource::kFadeFrames) > 0);
        CHECK_FALSE(d.state().waiting);
        CHECK(d.state().position == Catch::Approx(5.25 * beat + 7 * kBlockFrames).margin(1));
    }
    SECTION("An external clock or QUANTIZE off still joins the nearest beat immediately")
    {
        if (GENERATE(true, false))
            player.ctx.internalDeckClock = false;
        else
            d.setQuantize(false);
        d.setPlaying(true);
        CHECK(peak(player.run(1)) > 0);
        CHECK(d.state().position == Catch::Approx(0.25 * beat + kBlockFrames).margin(1));
    }
}

TEST_CASE("DriftMix plug-in SYNC follows a free song at its playing speed", "[engine][deck][driftmix][sync][plugin-sync]")
{
    struct Instrument final : engine::sources::InstrumentSource
    {
        engine::BlockContext last {};
        double first = -1;
        int starts = 0, notes = 0, frame = -1;
        void push(const engine::notes::NoteEvent& e) noexcept override
        {
            if (e.kind == engine::notes::NoteKind::On)
            {
                ++notes;
                frame = e.frame;
            }
        }
        void allNotesOff(int) noexcept override {}
        bool sounding() const noexcept override { return false; }
        bool render(const engine::BlockContext& ctx, float*, float*) noexcept override
        {
            if (ctx.playing && ! last.playing)
            {
                ++starts;
                first = ctx.ppqStart;
            }
            last = ctx;
            return false;
        }
    } a, b;
    Song song(600000, 44100, tone(220), 18), other(600000, 48000, tone(330, 48000), 18);
    Rig rig;
    rig.songs = {&song, &other};
    const dsp::BeatGrid grid {21000.0, 1000.0}; // 126 BPM
    other.grid->publish({24000.0, 0.0});
    rig.type(0, 2, model::TrackType::Deck);
    rig.type(0, 0, model::TrackType::Deck);
    REQUIRE(song.deck->installInto(*rig.bridge, 0, 2));
    REQUIRE(other.deck->installInto(*rig.bridge, 0, 0));
    using engine::bridge::InstallKind;
    model::Pattern pattern;
    pattern.length = 16;
    for (int t : {1, 3})
    {
        rig.type(0, t, model::TrackType::Plugin);
        REQUIRE(rig.bridge->installRaw(InstallKind::Instrument, 0, t, t == 1 ? &a : &b, [](const void*) noexcept {}));
        for (auto& cell : pattern.cells[static_cast<std::size_t>(t)])
            cell.trig = model::Trig::Full;
    }
    REQUIRE(rig.bridge->installRaw(InstallKind::Pattern, 0, 0, engine::seq::buildPattern(pattern),
                                   &engine::seq::destroyPattern));
    rig.e->setPluginSync(2);
    rig.run(3);
    auto& d = *song.deck;
    SECTION("CUE and a missing grid do not start the clock. Analysis can finish during playback")
    {
        d.cue(true);
        rig.run(8);
        REQUIRE(d.state().cueing);
        CHECK_FALSE(a.last.playing);
        d.cue(false);
        rig.run(10);
        d.setPlaying(true);
        rig.run(200);
        CHECK_FALSE(a.last.playing);
        CHECK(d.state().position > 0);
        song.grid->publish(grid);
        rig.run(3);
        CHECK(a.last.playing);
        CHECK(a.last.ppqEnd == Catch::Approx(grid.beatsAt(static_cast<double>(d.state().position))));
        CHECK(a.last.bpm == Catch::Approx(126));
    }
    // Song-to-song tests bring the pattern in after the second song. An
    // instrument listening to transport alone has no place in the order.
    const auto steps = [&](bool on) {
        model::Pattern blank;
        REQUIRE(rig.bridge->installRaw(InstallKind::PatternEdit, 0, 0,
                                       engine::seq::buildPattern(on ? pattern : blank), &engine::seq::destroyPattern));
    };
    SECTION("A successor waiting for its grid keeps the clock even when analysis finishes")
    {
        steps(false);
        other.deck->transport(true);
        rig.run(12);
        REQUIRE(a.last.playing);
        d.transport(true);
        rig.run(4);
        steps(true);
        rig.run(4);
        const double at = a.last.ppqEnd;
        other.deck->transport(false);
        rig.run(8);
        CHECK(rig.e->uiFeed().clockLeader == 2);
        CHECK(a.last.playing);
        song.grid->publish(grid);
        rig.run(20);
        CHECK(a.starts == 1);
        CHECK(a.last.bpm == Catch::Approx(120));
        CHECK(a.last.ppqEnd == Catch::Approx(at + 28 * kBlockFrames / 22050.0));
    }
    song.grid->publish(grid);
    rig.run(2);
    SECTION("A song ending naturally hands off just before the four-bar downbeat")
    {
        const bool synced = GENERATE(false, true);
        const bool songNext = GENERATE(false, true);
        const bool both = GENERATE(false, true);
        CAPTURE(synced, songNext, both);
        const int bpm = synced ? 120 : 126;
        const double beat = synced ? 22050.0 : 21000.0;
        // Place the next downbeat 80 song frames beyond EOF. The player
        // must end by itself, without a STOP or pause request.
        constexpr int period = 21000;
        const auto downbeat = song.frames + 80;
        song.grid->publish({period, static_cast<double>(downbeat - 16 * period)});
        if (songNext)
            steps(false);
        rig.run(2);
        d.setSync(synced);
        d.seek(downbeat - period);
        d.transport(true);
        rig.run(28);
        REQUIRE(d.state().playing);
        REQUIRE(rig.e->uiFeed().clockLeader == 2);
        if (songNext || both)
        {
            other.deck->setSync(true);
            other.deck->transport(true);
            rig.run(15);
            REQUIRE(other.deck->state().playing);
        }
        if (songNext && both)
            steps(true);
        rig.run(15);
        const double at = a.last.ppqEnd;
        const auto starts = a.starts;
        REQUIRE(at > 15);
        REQUIRE(at < 16);
        int elapsed = 0;
        while (d.state().playing && elapsed < 500)
        {
            rig.run(1);
            ++elapsed;
        }
        REQUIRE_FALSE(d.state().playing);
        REQUIRE(d.state().position >= song.frames - 1);
        const double end = a.last.ppqEnd;
        CHECK(end == Catch::Approx(at + elapsed * kBlockFrames / beat));
        REQUIRE(end < 16);
        const auto notes = a.notes;
        const int frames = static_cast<int>(std::lround((16 - end) * beat));
        rig.run(1);
        CHECK(rig.e->uiFeed().clockLeader == (songNext ? 0 : 1));
        CHECK_FALSE(a.last.locatedThisBlock);
        CHECK_FALSE(a.last.startedThisBlock);
        CHECK(a.last.ppqStart == Catch::Approx(end));
        rig.run(5);
        if (both || ! songNext)
        {
            CHECK(a.notes == notes + 1);
            CHECK(a.frame == frames % kBlockFrames);
        }
        rig.run(1500);
        const auto f = rig.e->uiFeed();
        CHECK(f.playing);
        CHECK(f.clockLeader == (songNext ? 0 : 1));
        CHECK(f.heardPpq == Catch::Approx(end + 1506 * kBlockFrames / beat));
        CHECK(f.bpm == bpm);
        CHECK(a.starts == starts);
        if (songNext || both)
            CHECK(other.deck->state().playing);
    }
    SECTION("Starting on bar three plays the drum event on step 33 of a four-bar pattern")
    {
        model::Pattern drums;
        drums.length = 64;
        drums.cells[1][32].trig = model::Trig::Full;
        // A length edit updates the switcher as well as the sequencer's cells.
        REQUIRE(rig.bridge->installRaw(InstallKind::PatternEdit, 0, 0, engine::seq::buildPattern(drums),
                                       &engine::seq::destroyPattern));
        rig.run(2);
        REQUIRE(rig.e->switcher().patternLength(0, 0) == drums.length);
        d.setSync(true);
        d.seek(1000 + 8 * 21000);
        d.transport(true);
        rig.run(10);
        REQUIRE(a.first == Catch::Approx(8));
        CHECK(a.notes == 1);
        CHECK(a.frame == 0);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(20);
        CHECK(a.starts == 1);
        CHECK(a.notes == 1);
        CHECK(other.deck->state().position == Catch::Approx(a.last.ppqEnd * 24000).margin(1));
    }
    SECTION("A song starts the drums at its exact bar and beat and the next song follows that count")
    {
        const int bars = GENERATE(4, 8);
        rig.e->setDeckBarStart(true, bars);
        d.setSync(true);
        d.seek(1000 + 21 * 21000 + 5250);
        d.transport(true);
        rig.run(20);
        REQUIRE(a.first == Catch::Approx(21.25)); // bar 6, beat 2 plus a quarter beat
        REQUIRE(a.last.playing);
        CHECK(d.state().position == Catch::Approx(grid.frameOf(a.last.ppqEnd)).margin(1));
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(10);
        REQUIRE_FALSE(other.deck->state().waiting);
        const double target = a.last.ppqEnd - (bars == 4 ? 16 : 0);
        CHECK(other.deck->state().position == Catch::Approx(target * 24000).margin(1));
        CHECK(d.state().position == Catch::Approx(grid.frameOf(a.last.ppqEnd)).margin(1));
        CHECK(a.starts == 1);
    }
    SECTION("Drums first keep the counter and a synced song enters the same bar immediately")
    {
        rig.e->transport().command({engine::TransportCmd::Play, 0.0});
        rig.run(1500); // bar two, partway through beat one
        REQUIRE(a.starts == 1);
        const double at = a.last.ppqEnd;
        REQUIRE(at > 4);
        REQUIRE(at < 5);
        d.setSync(true);
        d.seek(1000);
        d.transport(true);
        rig.run(1);
        CHECK_FALSE(d.state().waiting);
        CHECK(d.state().position == Catch::Approx(grid.frameOf(a.last.ppqEnd)).margin(1));
        CHECK(a.last.ppqEnd == Catch::Approx(at + kBlockFrames / 22050.0));
        CHECK(a.starts == 1);
        d.transport(false);
        rig.run(6);
        CHECK(a.last.playing);
    }
    SECTION("Stopping the drums first leaves the deck counter running through the next bar")
    {
        rig.e->transport().setTempo(126);
        rig.e->transport().command({engine::TransportCmd::Play, 0.0});
        rig.run(1280);
        d.setSync(true);
        d.seek(1000);
        d.transport(true);
        rig.run(20);
        const auto at = a.last.ppqEnd;
        REQUIRE(at < 4);
        rig.e->transport().command({engine::TransportCmd::Stop, 1.0});
        rig.run(40);
        const auto feed = rig.e->uiFeed();
        CHECK_FALSE(feed.playing);
        CHECK(feed.bpm == 126);
        CHECK(feed.deckBeats == Catch::Approx(at + 40 * kBlockFrames / 21000.0));
        CHECK(feed.deckBeats > 4);
        CHECK(d.state().position == Catch::Approx(grid.frameOf(feed.deckBeats)).margin(1));
    }
    SECTION("A song and a plug-in inherit in play order on either side of a four-bar wrap")
    {
        const bool songNext = GENERATE(true, false);
        const bool synced = GENERATE(true, false);
        CAPTURE(songNext, synced);
        using Cmd = engine::TransportCmd;
        const auto strip = [&](Cmd::Kind kind, int t) {
            REQUIRE(rig.bridge->post(Cmd {kind, 1.0, t}));
            rig.run(1);
        };
        rig.e->transport().setTempo(126);
        rig.e->transport().command({Cmd::Play, 0.0});
        rig.e->transport().command({Cmd::Locate, 15.0});
        rig.run(12);
        strip(Cmd::Stop, 3);
        REQUIRE(a.last.playing);
        REQUIRE_FALSE(b.last.playing);
        if (! songNext)
            strip(Cmd::Pause, 3); // PLAY rejoins a stopped strip
        other.deck->setSync(synced);
        other.deck->transport(true);
        rig.run(25);
        REQUIRE(other.deck->state().playing);
        if (songNext)
            strip(Cmd::Pause, 3);
        REQUIRE(b.last.playing);
        const int frames = static_cast<int>(std::lround((16 - b.last.ppqEnd) * 21000));
        rig.run(frames / kBlockFrames);
        const auto at = b.last.ppqEnd;
        const auto position = other.deck->state().position;
        const auto notes = b.notes;
        const auto starts = b.starts;
        REQUIRE(at < 16);
        CHECK(rig.e->uiFeed().clockLeader == 1);
        strip(Cmd::Stop, 1);
        CHECK(rig.e->uiFeed().clockLeader == (songNext ? 0 : 3));
        CHECK_FALSE(a.last.playing);
        CHECK_FALSE(b.last.locatedThisBlock);
        CHECK(b.last.ppqStart == at);
        CHECK(b.notes == notes + 1);
        CHECK(b.frame == frames % kBlockFrames);
        rig.run(600);
        CHECK(b.starts == starts);
        CHECK(b.last.ppqEnd == Catch::Approx(at + 601 * kBlockFrames / 21000.0));
        CHECK(rig.e->uiFeed().bpm == 126);
        const double rate = synced ? 24000.0 / 21000 : 48000.0 / 44100;
        CHECK(other.deck->state().position == Catch::Approx(position + 601 * kBlockFrames * rate).margin(1));
        strip(Cmd::Pause, 1); // the original master now goes to the back
        CHECK(rig.e->uiFeed().clockLeader == (songNext ? 0 : 3));
        if (songNext)
        {
            other.deck->transport(false);
            rig.run(8);
            CHECK(rig.e->uiFeed().clockLeader == 3);
            strip(Cmd::Stop, 3);
        }
        else
        {
            strip(Cmd::Stop, 3);
            CHECK(rig.e->uiFeed().clockLeader == 0);
            other.deck->transport(false);
            rig.run(8);
        }
        CHECK(rig.e->uiFeed().clockLeader == 1);
        CHECK(a.last.playing);
        CHECK(a.last.ppqEnd == Catch::Approx(at + 611 * kBlockFrames / 21000.0));
        CHECK(rig.e->uiFeed().bpm == 126);
    }
    SECTION("Four decks pass an inherited tempo to an older pattern before a newer song")
    {
        using Cmd = engine::TransportCmd;
        d.seek(1000 + 6 * 21000);
        d.transport(true);
        rig.run(16); // song 3 at 126 BPM, then the armed pattern on strip 2
        REQUIRE(rig.e->uiFeed().clockLeader == 2);
        REQUIRE(a.last.playing);
        REQUIRE_FALSE(b.last.playing);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(24);
        rig.e->setPluginSync(10);
        rig.run(8);
        REQUIRE(b.last.playing);
        const double at = b.last.ppqEnd;
        d.transport(false);
        rig.run(10);
        CHECK(rig.e->uiFeed().clockLeader == 1);
        d.transport(true); // now last, even with the original free tempo
        rig.run(12);
        CHECK(rig.e->uiFeed().clockLeader == 1);
        REQUIRE(rig.bridge->post(Cmd {Cmd::Stop, 1.0, 1}));
        rig.run(4);
        CHECK(rig.e->uiFeed().clockLeader == 0);
        other.deck->transport(false);
        rig.run(8);
        CHECK(rig.e->uiFeed().clockLeader == 3);
        CHECK(b.starts == 1);
        CHECK(b.last.ppqEnd == Catch::Approx(at + 34 * kBlockFrames / 21000.0));
        REQUIRE(rig.bridge->post(Cmd {Cmd::Stop, 1.0, 3}));
        rig.run(10);
        const auto feed = rig.e->uiFeed();
        CHECK_FALSE(feed.playing);
        CHECK(feed.clockLeader == 2);
        CHECK(feed.bpm == 126);
        CHECK(feed.deckBeats == Catch::Approx(at + 44 * kBlockFrames / 21000.0));
        d.transport(false);
        rig.run(8);
        CHECK(rig.e->uiFeed().clockLeader == -1);
        CHECK(rig.e->uiFeed().bpm == 120);
    }
    SECTION("Disarming the last leading plug-in leaves the synced song on the inherited count")
    {
        d.transport(true);
        rig.run(20);
        d.transport(false);
        rig.run(10);
        REQUIRE(rig.e->uiFeed().clockLeader == 1);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(30);
        const auto at = a.last.ppqEnd;
        rig.e->setPluginSync(0);
        rig.run(10);
        const auto feed = rig.e->uiFeed();
        CHECK_FALSE(feed.playing);
        CHECK(feed.clockLeader == 0);
        CHECK(feed.bpm == 126);
        CHECK(feed.deckBeats == Catch::Approx(at + 10 * kBlockFrames / 21000.0));
    }
    SECTION("A full restart with no surviving song uses the selected pattern and the project tempo")
    {
        using Cmd = engine::TransportCmd;
        d.seek(1000);
        d.transport(true);
        rig.run(30);
        d.transport(false);
        rig.run(10);
        REQUIRE(rig.e->uiFeed().bpm == 126);
        rig.e->router().setSelected(3);
        REQUIRE(rig.bridge->transport(Cmd::Stop, 1.0));
        REQUIRE(rig.bridge->transport(Cmd::Play));
        rig.run(1);
        CHECK(rig.e->uiFeed().clockLeader == 3);
        CHECK(rig.e->uiFeed().bpm == 120);
        CHECK(b.last.ppqStart == 0.0);
        CHECK(b.last.playing);
        rig.run(12);
        CHECK(rig.e->uiFeed().clockLeader == 3);
    }
    SECTION("A local STOP after a fresh PLAY in the same block wins before step one")
    {
        using Cmd = engine::TransportCmd;
        const bool restart = GENERATE(false, true);
        CAPTURE(restart);
        rig.e->router().setSelected(3);
        if (restart)
        {
            REQUIRE(rig.bridge->transport(Cmd::Play));
            rig.run(4);
            REQUIRE(rig.bridge->transport(Cmd::Stop, 1.0));
        }
        const int before = b.notes;
        REQUIRE(rig.bridge->post(Cmd {Cmd::Play, 0.0, 3}));
        REQUIRE(rig.bridge->post(Cmd {Cmd::Stop, 1.0, 3}));
        rig.run(1);
        CHECK(a.last.playing);
        CHECK_FALSE(b.last.playing);
        CHECK(b.notes == before);
        CHECK(rig.e->uiFeed().clockLeader == 1);
        rig.run(4);
        CHECK_FALSE(b.last.playing);
        REQUIRE(rig.bridge->post(Cmd {Cmd::Play, 0.0, 3}));
        rig.run(1);
        CHECK(b.last.playing);
        CHECK_FALSE(a.last.startedThisBlock);
        CHECK(rig.e->uiFeed().clockLeader == 1);
    }
    SECTION("Simultaneous patterns favour the selected strip and a same-block restart goes last")
    {
        using Cmd = engine::TransportCmd;
        rig.e->router().setSelected(3);
        rig.e->transport().command({Cmd::Play, 0.0});
        rig.run(12);
        REQUIRE(rig.e->uiFeed().clockLeader == 3);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(12);
        REQUIRE(rig.bridge->post(Cmd {Cmd::Stop, 1.0, 3}));
        REQUIRE(rig.bridge->post(Cmd {Cmd::Pause, 1.0, 3}));
        rig.run(4);
        CHECK(rig.e->uiFeed().clockLeader == 1);
        REQUIRE(rig.bridge->post(Cmd {Cmd::Stop, 1.0, 1}));
        rig.run(4);
        CHECK(rig.e->uiFeed().clockLeader == 0);
        CHECK(b.last.playing);
    }
    SECTION("One plug-in stops on the four-bar downbeat while the other inherits the live tempo")
    {
        const bool pause = GENERATE(false, true);
        const bool swap = GENERATE(false, true);
        CAPTURE(pause, swap);
        auto& leaving = swap ? b : a;
        auto& remaining = swap ? a : b;
        const int track = swap ? 3 : 1;
        model::Pattern drums;
        drums.length = 64;
        drums.cells[1][0].trig = model::Trig::Full;
        drums.cells[3][0].trig = model::Trig::Full;
        REQUIRE(rig.bridge->installRaw(InstallKind::PatternEdit, 0, 0, engine::seq::buildPattern(drums),
                                       &engine::seq::destroyPattern));
        rig.e->setPluginSync(10);
        d.seek(1000 + 15 * 21000);
        d.transport(true);
        rig.run(30);
        d.transport(false);
        rig.run(10);
        REQUIRE(a.last.playing);
        REQUIRE(b.last.playing);
        const int frames = static_cast<int>(std::lround((16 - remaining.last.ppqEnd) * 21000));
        rig.run(frames / kBlockFrames);
        const double at = remaining.last.ppqEnd;
        REQUIRE(at < 16);
        REQUIRE(rig.bridge->post(engine::TransportCmd {pause ? engine::TransportCmd::Pause : engine::TransportCmd::Stop,
                                                        1.0, track}));
        rig.run(1);
        CHECK_FALSE(leaving.last.playing);
        CHECK(leaving.notes == 0);
        REQUIRE(remaining.last.playing);
        CHECK_FALSE(remaining.last.startedThisBlock);
        CHECK_FALSE(remaining.last.stoppedThisBlock);
        CHECK_FALSE(remaining.last.locatedThisBlock);
        CHECK(remaining.last.ppqStart == at);
        CHECK(remaining.notes == 1);
        CHECK(remaining.frame == frames % kBlockFrames);
        rig.run(1500);
        CHECK(remaining.last.ppqEnd == Catch::Approx(at + 1501 * kBlockFrames / 21000.0));
        CHECK(remaining.starts == 1);
        CHECK(rig.e->uiFeed().bpm == 126);
        CHECK(rig.e->uiFeed().heardPpq == Catch::Approx(remaining.last.ppqEnd));
        CHECK(rig.e->pluginSync() == 10);
        CHECK_FALSE(leaving.last.playing);
        REQUIRE(rig.bridge->post(engine::TransportCmd {engine::TransportCmd::Pause, 1.0, track}));
        rig.run(1);
        CHECK(leaving.last.playing);
        CHECK(leaving.last.ppqStart == remaining.last.ppqStart);
        CHECK(remaining.starts == 1);
        CHECK(remaining.last.bpm == Catch::Approx(126));
        REQUIRE(rig.bridge->post(engine::TransportCmd {engine::TransportCmd::Stop, 1.0, track}));
        REQUIRE(rig.bridge->post(engine::TransportCmd {engine::TransportCmd::Stop, 1.0, swap ? 1 : 3}));
        rig.run(3);
        CHECK_FALSE(rig.e->uiFeed().playing);
        CHECK(rig.e->uiFeed().bpm == 120);
        CHECK(rig.e->mixer().stoppedPlugins() == 0);
    }
    SECTION("Stopping the plug-in master hands its live clock back to a song across bar four")
    {
        const bool synced = GENERATE(true, false);
        const bool pause = GENERATE(false, true);
        CAPTURE(synced, pause);
        d.seek(1000 + 15 * 21000);
        d.transport(true);
        rig.run(30);
        d.transport(false);
        rig.run(10);
        REQUIRE(a.last.playing);
        REQUIRE(a.last.bpm == Catch::Approx(126));
        other.deck->setSync(synced);
        other.deck->transport(true);
        const int frames = static_cast<int>(std::lround((16 - a.last.ppqEnd) * 21000));
        rig.run(frames / kBlockFrames);
        REQUIRE(other.deck->state().playing);
        const auto position = other.deck->state().position;
        const double at = a.last.ppqEnd;
        REQUIRE(at < 16);
        REQUIRE(at + kBlockFrames / 21000.0 > 16);
        rig.e->transport().command({pause ? engine::TransportCmd::Pause : engine::TransportCmd::Stop, 1.0});
        const double rate = synced ? 24000.0 / 21000 : 48000.0 / 44100;
        int blocks = 0;
        for (int advance : {1, 512})
        {
            rig.run(advance);
            blocks += advance;
            const auto feed = rig.e->uiFeed();
            CHECK_FALSE(feed.playing);
            CHECK_FALSE(a.last.playing);
            CHECK(feed.bpm == 126);
            CHECK(feed.deckBeats == Catch::Approx(at + blocks * kBlockFrames / 21000.0));
            CHECK(other.deck->state().position == Catch::Approx(position + blocks * kBlockFrames * rate).margin(1));
        }
        CHECK(rig.e->transport().bpm() == 120);
        other.deck->transport(false);
        rig.run(4);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("Synced PLAY and the drums rejoin the song that took over from the plug-in")
    {
        const bool rearm = GENERATE(false, true);
        d.seek(1000 + 5 * 21000);
        d.transport(true);
        rig.run(30);
        d.transport(false);
        rig.run(10);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(30);
        const auto at = a.last.ppqEnd;
        REQUIRE(at > 5);
        REQUIRE(at < 6);
        rig.e->transport().command({engine::TransportCmd::HardStop, 0.0});
        rig.run(30);
        REQUIRE_FALSE(a.last.playing);
        REQUIRE(other.deck->state().playing);
        rig.e->setPluginSync(0);
        d.setSync(true);
        d.seek(1000);
        d.transport(true);
        rig.run(30);
        const auto beat = at + 60 * kBlockFrames / 21000.0;
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->uiFeed().deckBeats == Catch::Approx(beat));
        CHECK(d.state().position == Catch::Approx(grid.frameOf(beat)).margin(1));
        CHECK(other.deck->state().position == Catch::Approx(beat * 24000).margin(1));
        if (rearm)
            rig.e->setPluginSync(2);
        else
            rig.e->transport().command({engine::TransportCmd::Play, 0.0});
        rig.run(8);
        REQUIRE(a.last.playing);
        CHECK(a.first == Catch::Approx(beat));
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.last.ppqEnd == Catch::Approx(beat + 8 * kBlockFrames / 21000.0));
        CHECK(a.starts == 2);
    }
    SECTION("A plug-in following the first free deck keeps that master when SYNC joins")
    {
        d.seek(1000 + 5 * 21000);
        d.transport(true);
        rig.run(40);
        REQUIRE(a.last.bpm == Catch::Approx(126));
        const double at = a.last.ppqEnd;
        other.deck->setSync(true); // lower track number, different rate
        other.deck->transport(true);
        rig.run(1600);
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.last.ppqEnd == Catch::Approx(at + 1600 * kBlockFrames / 21000.0));
        CHECK(other.deck->state().position == Catch::Approx(a.last.ppqEnd * 24000).margin(1));
        CHECK(a.starts == 1);
        d.transport(false);
        rig.run(12);
        CHECK(a.last.playing);
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.starts == 1);
        CHECK(rig.e->uiFeed().bpm == 126);
        CHECK(rig.e->transport().bpm() == 120);
        const auto before = a.last.ppqEnd;
        other.deck->transport(false);
        rig.run(4);
        CHECK(a.last.playing);
        CHECK(a.last.ppqEnd == Catch::Approx(before + 4 * kBlockFrames / 21000.0));
        CHECK(a.last.bpm == Catch::Approx(126));
        rig.e->transport().command({engine::TransportCmd::Stop, 1.0});
        rig.run(2);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("The last song hands the four-bar downbeat to a running plug-in without restarting it")
    {
        const bool synced = GENERATE(false, true);
        const bool pause = GENERATE(false, true);
        const int beat = synced ? 22050 : 21000;
        const int bpm = synced ? 120 : 126;
        CAPTURE(synced, pause);
        model::Pattern drums;
        drums.length = 64;
        drums.cells[1][0].trig = model::Trig::Full; // silent on the handoff block until the downbeat
        drums.cells[3][0].trig = model::Trig::Full;
        REQUIRE(rig.bridge->installRaw(InstallKind::PatternEdit, 0, 0, engine::seq::buildPattern(drums),
                                       &engine::seq::destroyPattern));
        rig.e->setPluginSync(0);
        d.setSync(synced);
        d.seek(1000 + 15 * 21000);
        d.transport(true);
        rig.run(24);
        if (! synced)
            rig.e->setPluginSync(2); // plug-in joins the free song after it starts
        rig.run(8);
        REQUIRE(a.last.playing);
        REQUIRE(a.last.bpm == Catch::Approx(bpm));
        const int frames = static_cast<int>(std::lround((16 - a.last.ppqEnd) * beat));
        rig.run(frames / kBlockFrames - 1);
        if (pause)
            d.setPlaying(false);
        else
            d.transport(false);
        rig.run(1);
        const auto at = a.last.ppqEnd;
        REQUIRE(a.notes == 0);
        rig.run(1);
        REQUIRE(a.last.playing);
        CHECK_FALSE(a.last.startedThisBlock);
        CHECK_FALSE(a.last.stoppedThisBlock);
        CHECK_FALSE(a.last.locatedThisBlock);
        CHECK(a.last.ppqStart == at);
        CHECK(a.notes == 1);
        CHECK(a.frame == frames % kBlockFrames);
        CHECK(b.notes == (synced ? 1 : 0));
        rig.run(1500);
        CHECK(a.last.ppqEnd == Catch::Approx(at + 1501 * kBlockFrames / static_cast<double>(beat)));
        CHECK(a.last.bpm == Catch::Approx(bpm));
        CHECK(rig.e->uiFeed().bpm == bpm);
        CHECK(rig.e->uiFeed().heardPpq == Catch::Approx(a.last.ppqEnd));
        CHECK(rig.e->transport().bpm() == 120);
        CHECK(a.starts == 1);
        CHECK(b.last.playing == synced);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(10);
        CHECK(other.deck->state().position == Catch::Approx((a.last.ppqEnd - 16) * 24000).margin(1));
        CHECK(a.last.bpm == Catch::Approx(bpm));
        other.deck->transport(false);
        rig.run(10);
        CHECK(a.last.ppqEnd == Catch::Approx(at + 1521 * kBlockFrames / static_cast<double>(beat)));
        CHECK(a.starts == 1);
        rig.e->transport().command({engine::TransportCmd::Stop, 1.0});
        rig.run(4);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("An installed plug-in without a running pattern does not keep the transport alive")
    {
        const bool synced = GENERATE(false, true);
        model::Pattern empty;
        if (! synced)
            empty.cells[3][0].trig = model::Trig::Full; // only the unarmed strip has steps
        REQUIRE(rig.bridge->installRaw(InstallKind::PatternEdit, 0, 0, engine::seq::buildPattern(empty),
                                       &engine::seq::destroyPattern));
        d.setSync(synced);
        d.transport(true);
        rig.run(12);
        REQUIRE(a.last.playing);
        d.transport(false);
        rig.run(4);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("The next song inherits the running clock across the four-bar downbeat")
    {
        const bool firstSync = GENERATE(false, true);
        const bool nextSync = GENERATE(false, true);
        const int beat = firstSync ? 22050 : 21000;
        const int bpm = firstSync ? 120 : 126;
        CAPTURE(firstSync, nextSync);
        steps(false);
        d.setSync(firstSync);
        d.seek(1000 + 15 * 21000);
        d.transport(true);
        rig.run(50);
        REQUIRE(a.first == Catch::Approx(15));
        other.deck->setSync(nextSync);
        other.deck->transport(true);
        rig.run(4);
        steps(true);
        const int frames = static_cast<int>(std::lround((16 - a.last.ppqEnd) * beat));
        rig.run(frames / kBlockFrames - 1);
        REQUIRE(a.last.bpm == Catch::Approx(bpm));
        const auto position = other.deck->state().position;
        const int notes = a.notes;
        d.transport(false);
        rig.run(1); // the deck renders its stop, leaving the downbeat in the next block
        const double at = a.last.ppqEnd;
        REQUIRE(at == Catch::Approx(15 + (beat / kBlockFrames) * kBlockFrames / static_cast<double>(beat)));
        rig.run(1);
        CHECK_FALSE(a.last.locatedThisBlock);
        CHECK(a.last.ppqStart == Catch::Approx(at));
        CHECK(a.last.bpm == Catch::Approx(bpm));
        CHECK(a.notes == notes + 1);
        CHECK(a.frame == beat % kBlockFrames);
        rig.run(1500); // a later correction must not pull the clock back to the incoming grid
        CHECK(a.starts == 1);
        CHECK(a.last.ppqEnd == Catch::Approx(at + 1501 * kBlockFrames / static_cast<double>(beat)));
        CHECK(rig.e->uiFeed().bpm == bpm);
        CHECK(rig.e->uiFeed().heardPpq == Catch::Approx(a.last.ppqEnd));
        CHECK(rig.e->uiFeed().clockLeader == 0);
        const double rate = nextSync ? 24000.0 / beat : 48000.0 / 44100;
        CHECK(other.deck->state().position == Catch::Approx(position + 1502 * kBlockFrames * rate).margin(1));
    }
    SECTION("A held successor inherits the live tempo until a deliberate tempo edit")
    {
        d.seek(1000);
        d.transport(true);
        rig.run(30);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(30);
        other.deck->grab(true);
        rig.run(8);
        const auto before = a.last.ppqEnd;
        d.transport(false);
        rig.run(10);
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.last.ppqEnd == Catch::Approx(before + 10 * kBlockFrames / 21000.0));
        other.deck->grab(false);
        rig.run(8);
        CHECK(a.starts == 1);
        const int tempo = GENERATE(120, 128);
        rig.e->transport().setTempo(tempo);
        const auto at = a.last.ppqEnd;
        rig.run(1);
        CHECK(a.last.bpm == tempo);
        CHECK(a.last.ppqStart == at);
        CHECK(rig.e->uiFeed().bpm == tempo);
    }
    SECTION("Handoffs follow play order through a third song and a restarted deck")
    {
        steps(false);
        Song third(300000, 44100, tone(440), 18);
        third.grid->publish({22050, 0});
        rig.songs.push_back(&third);
        rig.type(0, 3, model::TrackType::Deck);
        REQUIRE(third.deck->installInto(*rig.bridge, 0, 3));
        d.seek(1000);
        d.transport(true);
        rig.run(30);
        third.deck->transport(true);
        rig.run(30);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(30);
        const auto at = a.last.ppqEnd;
        d.transport(false);
        rig.run(10);
        CHECK(rig.e->uiFeed().clockLeader == 3);
        d.transport(true);
        rig.run(10);
        CHECK(rig.e->uiFeed().clockLeader == 3);
        third.deck->transport(false);
        rig.run(10);
        CHECK(rig.e->uiFeed().clockLeader == 0);
        other.deck->transport(false);
        rig.run(10);
        CHECK(rig.e->uiFeed().clockLeader == 2);
        CHECK(a.last.ppqEnd == Catch::Approx(at + 40 * kBlockFrames / 21000.0));
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.starts == 1);
        rig.e->setPluginSync(0);
        rig.run(4);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("Arming plug-in SYNC after two songs picks the first played, even on deck three")
    {
        rig.e->setPluginSync(0);
        d.seek(1000);
        d.transport(true);
        rig.run(30);
        other.deck->transport(true);
        rig.run(30);
        REQUIRE_FALSE(a.last.playing);
        const double at = grid.beatsAt(static_cast<double>(d.state().position));
        rig.e->setPluginSync(2);
        rig.run(3);
        CHECK(a.first == Catch::Approx(at));
        CHECK(a.last.bpm == Catch::Approx(126));
    }
    SECTION("STOP and PLAY between audio blocks rejoin the song without resetting the bar")
    {
        using Cmd = engine::TransportCmd;
        const bool songFirst = GENERATE(false, true);
        const bool synced = GENERATE(false, true);
        CAPTURE(songFirst, synced);
        const auto bpm = songFirst && ! synced ? 126 : 120;
        d.setSync(synced);
        d.seek(1000 + 6 * 21000);
        if (! songFirst)
        {
            rig.e->transport().command({Cmd::Play, 0.0});
            rig.e->transport().command({Cmd::Locate, 6.0});
            rig.run(12);
        }
        d.transport(true);
        rig.run(40);
        REQUIRE(d.state().playing);
        REQUIRE(a.last.playing);
        const auto at = a.last.ppqEnd;
        REQUIRE(at > 6);
        const auto position = d.state().position;
        REQUIRE(rig.bridge->transport(Cmd::Stop, 1.0));
        REQUIRE(rig.bridge->transport(Cmd::Play));
        rig.run(1);
        CHECK(a.last.startedThisBlock);
        CHECK(a.last.ppqStart == Catch::Approx(at));
        CHECK(a.last.startPpq == Catch::Approx(at));
        CHECK(rig.e->uiFeed().clockLeader == 2);
        rig.run(200);
        CHECK(rig.e->uiFeed().bpm == bpm);
        CHECK(rig.e->uiFeed().heardPpq == Catch::Approx(at + 201 * kBlockFrames * bpm / (44100.0 * 60)));
        const double rate = synced ? 120.0 / 126 : 1.0;
        CHECK(d.state().position == Catch::Approx(position + 201 * kBlockFrames * rate).margin(1));
    }
    SECTION("Internal PLAY and Continue rejoin a synced song without pulling it to a new beat")
    {
        const bool pause = GENERATE(false, true);
        d.setSync(true);
        d.seek(1000 + 8 * 21000);
        d.transport(true);
        rig.run(101);
        REQUIRE(a.last.playing);
        REQUIRE(a.first == Catch::Approx(8));
        rig.e->transport().command({pause ? engine::TransportCmd::Pause : engine::TransportCmd::Stop, 1.0});
        rig.run(432);
        REQUIRE_FALSE(a.last.playing);
        const auto at = d.state().position;
        const double expected = grid.beatsAt(static_cast<double>(at));
        rig.e->transport().command({pause ? engine::TransportCmd::Continue : engine::TransportCmd::Play, 0.0});
        rig.run(12);
        CAPTURE(pause, expected);
        CHECK(a.starts == 2);
        CHECK(a.first == Catch::Approx(expected).margin(1.0 / grid.beat));
        CHECK(a.last.ppqEnd == Catch::Approx(grid.beatsAt(static_cast<double>(d.state().position))).margin(1.0 / grid.beat));
        CHECK(d.state().position == Catch::Approx(at + 12 * kBlockFrames * 120.0 / 126.0).margin(1));
    }
    SECTION("BEAT joins the nearest beat immediately and leaves the sequencer running")
    {
        rig.e->setDeckBarStart(false);
        d.setSync(true);
        d.seek(1000);
        d.transport(true);
        rig.run(431);
        REQUIRE(a.last.ppqEnd > 1.2);
        REQUIRE(a.last.ppqEnd < 1.3);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(1);
        CHECK_FALSE(other.deck->state().waiting);
        CHECK(other.deck->state().position == Catch::Approx((a.last.ppqEnd - 1.0) * 24000).margin(1));
        CHECK(a.starts == 1);
    }
    SECTION("A second deck joins mid-bar and crosses the downbeat with the drum pattern")
    {
        const int lead = GENERATE(0, 1); // a single source frame puts the next beat between output samples
        d.setSync(true);
        d.seek(1000 + lead);
        d.transport(true);
        rig.run(431);
        REQUIRE(a.last.playing);
        REQUIRE(a.last.ppqEnd > 1.2);
        REQUIRE(a.last.ppqEnd < 1.3);
        other.deck->setSync(true);
        other.deck->transport(true);
        rig.run(1);
        REQUIRE_FALSE(other.deck->state().waiting);
        CHECK(other.deck->state().position == Catch::Approx(a.last.ppqEnd * 24000).margin(1));
        rig.run(947);
        engine::sources::DeckClock before;
        REQUIRE(other.deck->deckPlaying(&before, false));
        const int notes = a.notes;
        rig.run(1);
        REQUIRE(a.notes == notes + 1);
        REQUIRE(a.frame == (lead ? 6 : 8));
        CHECK_FALSE(other.deck->state().waiting);
        // Compare the fractional crossing before truncation. The 48 kHz
        // resampler's fixed-point increments can straddle an exact integer.
        const double crossing = (4.0 - before.songBeat) * 22050;
        CHECK(crossing == Catch::Approx(8.0 - lead * 22050.0 / grid.beat).margin(0.0001));
        CHECK(other.deck->state().position == Catch::Approx(a.last.ppqEnd * 24000).margin(1));
        rig.run(51);
        const auto position = other.deck->state().position;
        CAPTURE(position, a.last.ppqEnd);
        CHECK(a.starts == 1);
        CHECK(a.last.ppqEnd == Catch::Approx(lead / grid.beat + 1430 * kBlockFrames / 22050.0));
        CHECK(position == Catch::Approx(a.last.ppqEnd * 24000).margin(1));
    }
    SECTION("A plug-in joins at the current fraction of the beat and receives the next step on its exact frame")
    {
        rig.e->setPluginSync(0);
        d.setPlaying(true);
        rig.run(90);
        CHECK_FALSE(a.last.playing);
        const auto at = d.state().position;
        rig.e->setPluginSync(2);
        rig.run(1);
        REQUIRE(a.last.playing);
        CHECK(a.first == Catch::Approx(grid.beatsAt(static_cast<double>(at))));
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(d.state().position == at + kBlockFrames);
        CHECK(rig.e->transport().bpm() == 120);
        const int until = 1000 + 5250 - static_cast<int>(d.state().position);
        REQUIRE(until > 0);
        rig.run(until / kBlockFrames);
        CHECK(a.notes == 0);
        rig.run(1);
        CHECK(a.notes == 1);
        CHECK(a.frame == until % kBlockFrames);
        CHECK_FALSE(b.last.playing);
        CHECK(b.notes == 0);
        rig.e->setPluginSync(10);
        rig.run(100);
        CHECK(b.last.ppqStart == a.last.ppqStart);
        CHECK(b.notes > 0);
        rig.e->setPluginSync(8);
        rig.run(1);
        CHECK_FALSE(a.last.playing);
        CHECK(b.last.playing);
        rig.e->setPluginSync(0);
        rig.run(1);
        CHECK_FALSE(b.last.playing);
        CHECK(d.state().playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("Intro, tempo glide, seek and repeated short loops")
    {
        d.setPlaying(true);
        rig.run(2);
        REQUIRE(a.last.playing);
        CHECK(a.first == Catch::Approx(32.0 - 1000.0 / 21000));
        CHECK(a.last.ppqEnd == Catch::Approx(a.first + kBlockFrames / 21000.0));
        rig.run(28);
        CHECK(a.last.ppqEnd > 32);
        d.setTempo(10);
        rig.run(500);
        CHECK(a.last.bpm == Catch::Approx(138.6).margin(0.001));
        CHECK(a.last.ppqEnd == Catch::Approx(32 + grid.beatsAt(static_cast<double>(d.state().position))).margin(0.0001));
        d.seek(130000);
        rig.run(25);
        REQUIRE(a.last.playing);
        CHECK(a.starts == 1);
        CHECK(a.last.ppqEnd == Catch::Approx(grid.beatsAt(static_cast<double>(d.state().position))).margin(0.0001));
        d.loop(base::LoopAction::Auto, 4);
        rig.run(200);
        REQUIRE(d.state().loop.active);
        const auto ppq = a.last.ppqEnd;
        const int starts = a.starts;
        rig.run(8000);
        CHECK(a.starts == starts);
        CHECK(a.last.ppqEnd == Catch::Approx(ppq + 8000 * kBlockFrames * 1.1 / 21000).margin(0.001));
        d.setPlaying(false);
        rig.run(4);
        CHECK(a.last.playing);
        CHECK(a.last.bpm == Catch::Approx(138.6).margin(0.001));
        rig.e->setPluginSync(0);
        rig.run(2);
        CHECK_FALSE(a.last.playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("Another free song inherits the clock on pause even after the leader seeks")
    {
        d.setPlaying(true);
        rig.run(100);
        other.deck->setPlaying(true);
        rig.run(100);
        CHECK(a.last.bpm == Catch::Approx(126));
        d.seek(350000); // beyond the current window, with a lower-numbered song still playing
        rig.run(20);
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.last.ppqEnd == Catch::Approx(grid.beatsAt(static_cast<double>(d.state().position))).margin(0.0001));
        const double before = a.last.ppqEnd;
        d.setPlaying(false);
        rig.run(6);
        CHECK(a.last.bpm == Catch::Approx(126));
        CHECK(a.last.ppqEnd == Catch::Approx(before + 6 * kBlockFrames / 21000.0));
        CHECK(a.starts == 1);
        rig.e->transport().command({engine::TransportCmd::Stop, 1.0});
        rig.run(12);
        CHECK_FALSE(a.last.playing);
        rig.e->setPluginSync(0);
        rig.run(1);
        rig.e->setPluginSync(2);
        rig.run(2);
        CHECK(a.last.playing);
    }
    SECTION("Changing the clock source ends a song-only run and restores the stored tempo")
    {
        d.setPlaying(true);
        rig.run(20);
        REQUIRE(a.last.playing);
        rig.e->midi().setSyncSource(engine::midi_rt::SyncSource::DinMidi);
        rig.run(4);
        CHECK_FALSE(a.last.playing);
        CHECK_FALSE(b.last.playing);
        CHECK(d.state().playing);
        CHECK(rig.e->transport().effectiveBpm() == 120);
    }
    SECTION("Manual transport and an external master keep control")
    {
        rig.e->transport().command({engine::TransportCmd::Play, 0.0});
        d.setPlaying(true);
        rig.run(8);
        CHECK(a.first == 0);
        CHECK(a.last.bpm == 120);
        CHECK(b.last.playing);
        rig.e->transport().command({engine::TransportCmd::Stop, 1.0});
        rig.e->midi().setSyncSource(engine::midi_rt::SyncSource::DinMidi);
        rig.run(8);
        CHECK_FALSE(a.last.playing);
    }
    SECTION("Holding a synced song keeps the project clock ahead of a free song")
    {
        other.deck->setSync(true);
        other.deck->setPlaying(true);
        rig.run(12);
        d.setPlaying(true);
        rig.run(80);
        REQUIRE(a.last.bpm == 120);
        REQUIRE(b.last.playing);
        const double ppq = a.last.ppqEnd;
        other.deck->grab(true);
        rig.run(10);
        CHECK(a.last.bpm == 120);
        CHECK(b.last.playing);
        CHECK(a.last.ppqEnd == Catch::Approx(ppq + 10 * kBlockFrames / 22050.0));
        other.deck->grab(false);
        rig.run(16);
        CHECK(b.starts == 1);
        const auto before = a.last.ppqEnd;
        other.deck->setPlaying(false);
        rig.run(8);
        CHECK(a.last.bpm == Catch::Approx(120));
        CHECK(a.last.ppqEnd == Catch::Approx(before + 8 * kBlockFrames / 22050.0));
        CHECK(rig.e->uiFeed().clockLeader == 1); // both patterns started before the free song
        CHECK(b.last.playing);
        CHECK(b.starts == 1);
    }
    SECTION("Deck SYNC still starts the whole project at the project tempo")
    {
        d.setSync(true);
        d.setPlaying(true);
        rig.run(8);
        CHECK(a.last.playing);
        CHECK(b.last.playing);
        CHECK(a.last.bpm == 120);
        CHECK(a.last.ppqStart == b.last.ppqStart);
    }
}

TEST_CASE("deck: four independent loop transports share one audio callback", "[engine][deck][driftmix]")
{
    using A = base::LoopAction;
    std::array<std::unique_ptr<Song>, base::kDecks> songs;
    Rig rig;
    for (std::size_t i = 0; i < songs.size(); ++i)
    {
        auto& s = songs[i];
        s = std::make_unique<Song>(400000, 44100, tone(215), 19);
        rig.songs.push_back(s.get());
        rig.type(0, static_cast<int>(i), model::TrackType::Deck);
        REQUIRE(s->deck->installInto(*rig.bridge, 0, static_cast<int>(i)));
        s->grid->publish({22050, 0});
        s->deck->setPlaying(true);
        if (i % 2 == 0)
            s->deck->loop(A::Slip);
        s->deck->loop(A::Auto, 8 << i);
    }
    const auto audio = rig.run(3000);
    CHECK(peak(audio) > 0.15f);
    for (std::size_t i = 0; i < songs.size(); ++i)
    {
        const auto s = songs[i]->deck->state();
        CHECK(s.loop.active);
        CHECK(s.loop.slip == (i % 2 == 0));
        CHECK(s.loop.out == (22050 << i));
        CHECK(s.position == 3000 * kBlockFrames % (22050 << i));
        CHECK_FALSE(s.waiting);
    }
    songs[0]->deck->loop(A::Reloop);
    rig.run(1);
    CHECK_FALSE(songs[0]->deck->state().loop.active);
    CHECK(songs[0]->deck->state().position == 3001 * kBlockFrames);
    CHECK(songs[1]->deck->state().loop.active);
}

TEST_CASE("deck: retained loop history is not counted as a playback reserve", "[engine][deck][driftmix]")
{
    dsp::SongWindow ring(12);
    std::array<std::int16_t, 2 * 3072> pcm {};
    REQUIRE(ring.append(pcm.data(), 3072));
    REQUIRE(ring.hold(0, 2048));
    CHECK(ring.ahead() == 3072);
    CHECK(ring.playableAhead() == 1024);
    CHECK_FALSE(ring.append(pcm.data(), 1500));
    REQUIRE(ring.hold(2048));
    CHECK(ring.playableAhead() == 1024);
    CHECK(ring.append(pcm.data(), 1500));
}

TEST_CASE("deck: slip at file end stops on exit, a loop can finish on the last sample", "[engine][deck][driftmix]")
{
    using A = base::LoopAction;
    Song song(44100, 44100, tone(300), 18); // both trial lengths fit the ring, only one fits the song
    Player player(song);
    auto& d = *song.deck;
    song.grid->publish({22050, 0});
    d.loop(A::Slip);
    d.loop(A::Auto, 16);
    player.run(10);
    d.setPlaying(true);
    player.run(1000);
    CHECK(d.state().playing);
    CHECK(d.state().position == 1000 * kBlockFrames - 44100);
    CHECK(d.state().loop.returning == 44100);
    d.loop(A::Double);
    player.run(1);
    CHECK(d.state().loop.error == base::LoopError::End);
    CHECK(d.state().loop.active);
    d.loop(A::Reloop);
    player.run(1);
    CHECK_FALSE(d.state().playing);
    CHECK(d.state().position == 44100);
    d.setPlaying(true);
    player.run(10);
    CHECK(d.state().position == 10 * kBlockFrames);
}

TEST_CASE("deck: auto loops and straight playback recover a shared beat after long play", "[engine][deck][driftmix][sync]")
{
    using Action = base::LoopAction;
    const dsp::BeatGrid a {22050.25, 1200}, b {20700.40, 3200};
    Song looped(9000000, 44100, tone(300), 19), straight(9000000, 44100, tone(175), 18);
    Player loop(looped), song(straight);
    looped.grid->publish(a);
    straight.grid->publish(b);
    auto& d = *looped.deck;
    auto& other = *straight.deck;
    loop.ctx.bpm = song.ctx.bpm = 124;
    loop.ctx.playing = song.ctx.playing = true;
    loop.ctx.ppqStart = song.ctx.ppqStart = 1867.3;
    const auto run = [&](int blocks) {
        loop.run(blocks);
        song.run(blocks);
    };
    d.setPlaying(true);
    other.setPlaying(true);
    d.setSync(true);
    other.setSync(true);
    run(650);
    d.loop(Action::Auto, 32);
    run(30);
    REQUIRE(d.state().loop.active);
    const auto start = d.state().loop.in;
    const auto together = [&](const dsp::BeatGrid& grid, double unit) {
        const auto t = loop.ctx.playing ? loop.ctx.ppqStart : loop.ctx.beats;
        const auto x = off(loop, grid, t), y = off(song, b, t);
        CAPTURE(x, y, t, unit);
        CHECK(std::abs(y) < 0.004);
        CHECK(std::abs(std::remainder(x - y, unit)) < 0.005);
        const auto s = d.state();
        CHECK(s.loop.active);
        CHECK(s.loop.in == start);
        CHECK(s.position >= s.loop.in);
        CHECK(s.position <= s.loop.out);
        CHECK_FALSE(s.waiting);
    };
    together(a, 1);
    // A clock relocation while one player keeps repeating. Both must follow the same phase.
    loop.ctx.ppqStart += 0.34;
    song.ctx.ppqStart += 0.34;
    run(70);
    together(a, 1);
    d.setSync(false);
    d.setTempo(-5);
    run(810);
    d.setSync(true);
    run(100);
    together(a, 1);
    // A song started later and a loop that is re-entered off the beat.
    other.setPlaying(false);
    d.loop(Action::Reloop);
    run(130);
    d.loop(Action::Reloop);
    run(75);
    other.setPlaying(true);
    run(100);
    together(a, 1);
    // The decoder may refine the grid while the loop is active.
    const dsp::BeatGrid refined {21950.7, 3800};
    looped.grid->publish(refined);
    run(2400);
    together(refined, 1);
    CHECK(std::abs(static_cast<double>(d.state().loop.out - start) - refined.beat * 4) < 1.0);
    d.loop(Action::Slip);
    d.loop(Action::Auto, 4);
    loop.ctx.playing = song.ctx.playing = false;
    run(120);
    together(refined, 0.5);
    d.loop(Action::Half);
    loop.ctx.beats += 0.118;
    song.ctx.beats += 0.118;
    run(4500);
    together(refined, 0.25);
    d.loop(Action::Double);
    run(2500);
    together(refined, 0.5);
    d.loop(Action::Reloop);
    run(2000);
    CHECK_FALSE(d.state().loop.active);
    CHECK(std::abs(off(loop, refined, loop.ctx.beats)) < 0.005);
}

TEST_CASE("deck: auto loops and straight playback hold 16 beats for five minutes on the internal clock",
          "[engine][deck][driftmix][sync]")
{
    using Action = base::LoopAction;
    const auto signal = [](std::int64_t) { return 0.125; };
    Song looped(18000000, 44100, signal, dsp::SongWindow::kDefaultBits), straight(18000000, 44100, signal, 18);
    Player loop(looped), song(straight);
    const dsp::BeatGrid initial {22050.25, 1200}, refined {22042.3, 1220}, b {20700.40, 3200};
    looped.grid->publish(initial);
    straight.grid->publish(b);
    auto& d = *looped.deck;
    auto& other = *straight.deck;
    loop.ctx.playing = song.ctx.playing = false; // internal beats continue when the MIDI sequencer is stopped
    loop.ctx.bpm = song.ctx.bpm = 124;
    loop.ctx.beats = song.ctx.beats = 1867.3;
    const auto run = [&](int blocks) {
        loop.run(blocks);
        song.run(blocks);
    };
    d.setSync(true);
    other.setSync(true);
    d.setPlaying(true);
    other.setPlaying(true);
    run(650);
    d.loop(Action::Auto, 128);
    run(30);
    REQUIRE(d.state().loop.active);
    const auto start = d.state().loop.in;
    const int seeks = looped.restarts;
    const int tenSeconds = 10 * base::kEngineRate / kBlockFrames;
    for (int i = 0; i < 30; ++i)
    {
        if (i == 4)
            looped.grid->publish(refined);
        if (i == 12)
        {
            d.setSync(false);
            d.setTempo(-5);
            run(810);
            d.setSync(true);
        }
        if (i == 17)
        {
            other.setPlaying(false);
            run(941);
            other.setPlaying(true);
        }
        if (i == 21)
        {
            other.setSync(false);
            other.setTempo(3);
            run(1110);
            other.setSync(true);
        }
        run(tenSeconds);
        const auto& grid = i < 4 ? initial : refined;
        const auto x = off(loop, grid, loop.ctx.beats), y = off(song, b, song.ctx.beats);
        CAPTURE(i, x, y);
        const auto s = d.state();
        REQUIRE(s.loop.active);
        CHECK(s.loop.in == start);
        CHECK(std::abs(static_cast<double>(s.loop.out - start) - grid.beat * 16) < 1.0);
        CHECK(std::abs(x) < 0.004);
        CHECK(std::abs(y) < 0.004);
        CHECK(std::abs(x - y) < 0.005);
        CHECK_FALSE(s.waiting);
    }
    CHECK(looped.restarts == seeks);
}

TEST_CASE("deck: a synced loop keeps its pitch as the beat estimate settles", "[engine][deck][driftmix][sync]")
{
    Song song(3000000, 44100, tone(440), 20);
    Player player(song);
    auto& deck = *song.deck;
    const dsp::BeatGrid initial {22050, 1200};
    song.grid->publish(initial, dsp::SongGrid::Stage::Estimate);
    player.ctx.playing = true;
    player.ctx.bpm = 120;
    deck.setSync(true);
    deck.setPlaying(true);
    player.run(700);
    deck.loop(base::LoopAction::Auto, 128);
    player.run(12000); // already twice around the loop
    REQUIRE(deck.state().loop.active);
    const auto start = deck.state().loop.in;

    // A fixed clock and a steady tone, while the estimated kick times and beat length vary.
    for (const double move : {220.0, -255.0, 130.0, -191.0})
    {
        song.grid->publish({initial.beat + move / 10.0, initial.downbeat + move}, dsp::SongGrid::Stage::Estimate);
        const auto out = player.run(120);
        CAPTURE(move);
        CHECK(deck.beatGrid() == initial);
        CHECK(frequency(out, 0) == Catch::Approx(440.0).margin(0.5));
        CHECK(std::abs(deck.state().bend) < 0.001);
        player.run(560);
    }
    const dsp::BeatGrid final {22052.5, 1320};
    song.grid->publish(final);
    player.run(120);
    CHECK(std::abs(deck.state().bend) < 0.00051);
    player.run(6900);
    const auto state = deck.state();
    CHECK(state.loop.in == start);
    CHECK(deck.beatGrid() == final);
    CHECK(state.loop.out - start == std::llround(16 * final.beat));
    CHECK(std::abs(off(player, final, player.ctx.ppqStart)) < 0.001);
    CHECK_FALSE(state.waiting);
}

TEST_CASE("deck: only continuous synced playback holds an unfinished grid", "[engine][deck][driftmix][sync]")
{
    using Stage = dsp::SongGrid::Stage;
    Song song(500000, 44100, tone(440), 18);
    Player player(song);
    auto& deck = *song.deck;
    player.ctx.bpm = 120;
    deck.setTempo(-10);
    deck.setSync(true);
    deck.setPlaying(true);
    player.run(100);
    CHECK(deck.state().speed == Catch::Approx(0.9));
    song.grid->publish({22050, 0}, Stage::Estimate);
    player.run(200);
    REQUIRE(deck.state().speed == Catch::Approx(1.0));
    song.grid->publish({}, Stage::Estimate); // a scan with no answer must not drop to the manual tempo
    player.run(120);
    CHECK(deck.state().speed == Catch::Approx(1.0));
    song.grid->publish({21000, 0}, Stage::Estimate);
    player.run(120);
    CHECK(deck.state().speed == Catch::Approx(1.0));
    SECTION("pause")
    {
        deck.setPlaying(false);
        player.run(20);
        deck.setPlaying(true);
    }
    SECTION("sync off and back on")
    {
        deck.setSync(false);
        player.run(120);
        CHECK(deck.state().speed == Catch::Approx(0.9));
        deck.setSync(true);
    }
    SECTION("mark beat one")
    {
        deck.setBeatOne(21000);
    }
    player.run(200);
    CHECK(deck.beatGrid().beat == 21000);
    CHECK(deck.state().speed == Catch::Approx(120.0 / 126.0));
    song.grid->publish({}); // a final rejection still counts
    player.run(120);
    CHECK(deck.state().speed == Catch::Approx(0.9));
}

TEST_CASE("deck: a dotted beat loop never fights the internal clock on a wrap", "[engine][deck][driftmix][sync]")
{
    using Action = base::LoopAction;
    Song song(300000, 44100, tone(440), 18);
    Player player(song);
    auto& deck = *song.deck;
    song.grid->publish({24000, 0});
    player.ctx.playing = true;
    player.ctx.bpm = 110.25; // 24000 frames per beat, including an integral half-loop
    deck.setSync(true);
    deck.setPlaying(true);
    deck.loop(Action::Auto, 12); // 1.5 beats
    const auto check = [&](int length) {
        for (int i = 1; i <= 6; ++i)
        {
            player.run(375); // one clock beat, back at the start after all six
            const auto state = deck.state();
            CAPTURE(length, i);
            REQUIRE(state.loop.active);
            CHECK(state.loop.out - state.loop.in == length);
            CHECK(state.position == (i * 24000) % length);
            CHECK(std::abs(state.bend) < 1e-6);
        }
    };
    check(36000);
    deck.loop(Action::Half);
    check(18000);
    deck.loop(Action::Double);
    check(36000);
}

TEST_CASE("deck: four 32-beat loops wrap in the normal song windows at 44.1 and 48 kHz", "[engine][deck][driftmix][sync]")
{
    using A = base::LoopAction;
    std::array<std::unique_ptr<Song>, base::kDecks> songs;
    Rig rig;
    for (std::size_t i = 0; i < songs.size(); ++i)
    {
        const int rate = i % 2 == 0 ? 44100 : 48000;
        auto& s = songs[i];
        s = std::make_unique<Song>(rate * 60, rate, [](std::int64_t) { return 0.125; }, dsp::SongWindow::kDefaultBits);
        rig.songs.push_back(s.get());
        rig.type(0, static_cast<int>(i), model::TrackType::Deck);
        REQUIRE(s->deck->installInto(*rig.bridge, 0, static_cast<int>(i)));
        s->grid->publish({rate * 0.5, 0});
        s->deck->setSync(true);
        s->deck->setPlaying(true);
        s->deck->loop(A::Auto, 256);
    }
    const auto audio = rig.run(13000);
    CHECK(peak(audio) > 0.05f);
    double phase = 0;
    for (const auto& s : songs)
    {
        const auto status = s->deck->state();
        REQUIRE(status.loop.active);
        CHECK(status.loop.in == 0);
        CHECK(status.loop.out == static_cast<std::int64_t>(s->rate * 16));
        CHECK_FALSE(status.waiting);
        CHECK(s->restarts == 1);
        const double seconds = static_cast<double>(status.position) / s->rate;
        if (s == songs.front())
            phase = seconds;
        CHECK(seconds > 0);
        CHECK(seconds < 8);
        CHECK(std::abs(seconds - phase) < 0.001);
        s->deck->loop(A::Double);
    }
    rig.run(1);
    for (const auto& s : songs)
    {
        const auto status = s->deck->state();
        CHECK(status.loop.error == base::LoopError::Long);
        CHECK(status.loop.active);
        CHECK(status.loop.out == static_cast<std::int64_t>(s->rate * 16));
    }
}

TEST_CASE("deck: grid changes respect the window limit and free loop marks", "[engine][deck][driftmix]")
{
    using A = base::LoopAction;
    Song song(500000, 44100, tone(210), 17);
    Player player(song);
    auto& d = *song.deck;
    song.grid->publish({16000, 0});
    d.loop(A::Auto, 32);
    d.setPlaying(true);
    player.run(100);
    REQUIRE(d.state().loop.out == 64000);
    song.grid->publish({16700, 0}); // four beats would exceed the 65536-frame limit
    player.run(1);
    CHECK(d.state().loop.error == base::LoopError::Long);
    CHECK(d.state().loop.active);
    CHECK(d.state().loop.out == 64000);
    d.loop(A::Auto, 16);
    player.run(1);
    REQUIRE(d.state().loop.out == 33400);
    d.setQuantize(false);
    d.loop(A::In);
    player.run(101);
    d.loop(A::Out);
    player.run(1);
    const auto manual = d.state().loop;
    REQUIRE(manual.active);
    REQUIRE(manual.out - manual.in == 101 * kBlockFrames);
    d.setSync(true);
    song.grid->publish({17100.25, 520});
    player.run(850);
    CHECK(d.state().loop.in == manual.in);
    CHECK(d.state().loop.out == manual.out);
    CHECK(d.state().loop.active);
    CHECK_FALSE(d.state().waiting);
}

TEST_CASE("deck: joined audio workers can exchange a deck with live mixer commands", "[driftmix][deck][deck-handoff]")
{
    Song song(44100, 44100, tone(330));
    Player player(song);
    song.serve();
    song.deck->setPlaying(true);
    for (int i = 0; i < 4; ++i)
    {
        song.deck->hotCue(i);
        REQUIRE(song.deck->pad(engine::fxbank::XyField::X, 0.1f * static_cast<float>(i)));
        std::vector<float> out;
        const auto render = [&] { out = player.run(2, false); };
        if ((i & 1) == 0)
            render();
        else
        {
            std::thread helper(render);
            helper.join();
        }
        REQUIRE(peak(out) > 0.01f);
        DeckSource::Mark mark;
        REQUIRE(song.deck->nextMark(mark));
        CHECK(mark.hotCue == i);
        CHECK_FALSE(song.deck->nextMark(mark));
    }
}

TEST_CASE("deck: a jump by beats keeps the song's place in the beat, inside the file", "[engine][deck][driftmix][beat-jump]")
{
    constexpr double kBeat = 20671.3;
    Song song(30 * 20672, 44100, tone(200), dsp::SongWindow::kDefaultBits);
    Player player(song);
    song.grid->publish({kBeat, 100});
    auto& d = *song.deck;
    const auto place = [&] { return static_cast<double>(d.state().position); };
    d.setPlaying(true);
    auto out = player.run(700);
    REQUIRE(place() == 700 * kBlockFrames);
    double expected = place();
    for (const int beats : {4, 16, -4, -16, 1})
    {
        CAPTURE(beats);
        d.jumpBeats(beats);
        const auto more = player.run(50);
        out.insert(out.end(), more.begin(), more.end());
        expected += beats * kBeat + 50 * kBlockFrames;
        CHECK(std::abs(place() - expected) <= 1.0);
        CHECK(d.state().playing);
        CHECK(song.restarts == 1);
    }
    CHECK(worstStep(out) < 0.06f); // 32 frames from one place of the wave to another

    // Before the start and past the end there is nothing: as far as whole beats go.
    d.jumpBeats(-128);
    player.run(1);
    CHECK(place() >= kBlockFrames);
    CHECK(place() < kBeat + kBlockFrames);
    d.jumpBeats(128);
    player.run(1);
    CHECK(d.state().playing);
    CHECK(place() > static_cast<double>(song.frames) - kBeat - 1);

    // It ends a loop; paused, the song stays paused.
    d.jumpBeats(-20);
    d.loop(base::LoopAction::Auto, 8);
    player.run(4);
    REQUIRE(d.state().loop.active);
    d.jumpBeats(1);
    player.run(4);
    CHECK_FALSE(d.state().loop.active);
    d.setPlaying(false);
    player.run(10);
    expected = place() + 2 * kBeat;
    d.jumpBeats(2);
    CHECK(peak(player.run(4)) == 0.0f);
    CHECK(std::abs(place() - expected) <= 1.0);
    CHECK_FALSE(d.state().playing);

    song.grid->publish({});
    player.run(1);
    d.jumpBeats(4);
    player.run(1);
    CHECK(std::abs(place() - expected) <= 1.0);
}

TEST_CASE("deck: a jump by beats beyond the decoded part comes in on the beat", "[engine][deck][driftmix][beat-jump]")
{
    constexpr double kBeat = 20671.3;
    Song song(120 * 20672, 44100, tone(200), 17); // three seconds of it are kept
    Player player(song);
    song.grid->publish({kBeat, 100});
    auto& d = *song.deck;
    const auto place = [&] { return static_cast<double>(d.state().position); };
    d.setPlaying(true);
    auto out = player.run(700);
    double expected = place();
    const auto run = [&](int blocks, bool serve = true) {
        const auto more = player.run(blocks, serve);
        out.insert(out.end(), more.begin(), more.end());
        expected += blocks * kBlockFrames;
        return peak(more, more.size() - kBlockFrames);
    };
    int restarts = song.restarts;
    for (const int beats : {64, -32})
    {
        CAPTURE(beats);
        d.jumpBeats(beats);
        expected += beats * kBeat;
        CHECK(run(200, false) == 0.0f); // the stick takes 0.3 s
        CHECK(d.state().waiting);
        CHECK(std::abs(place() - expected) <= 1.0);
        CHECK(run(50) > 0.4f);
        CHECK_FALSE(d.state().waiting);
        CHECK(std::abs(place() - expected) <= 1.0);
        CHECK(song.restarts == ++restarts);
    }
    CHECK(worstStep(out) < 0.02f); // it faded out and in

    // Again before it is there: both count.
    d.jumpBeats(32);
    run(2, false);
    d.jumpBeats(8);
    expected += 40 * kBeat;
    run(60, false);
    run(50);
    CHECK_FALSE(d.state().waiting);
    CHECK(std::abs(place() - expected) <= 1.0);

    // A stick so slow that the song has gone further than the ring is long: it still comes back.
    d.jumpBeats(-32);
    expected -= 32 * kBeat;
    run(2500, false);
    CHECK(d.state().waiting);
    run(200);
    CHECK_FALSE(d.state().waiting);
    CHECK(std::abs(place() - expected) <= 1.0);

    // Another place asked for meanwhile is played from there, and a paused song waits where it was put.
    d.jumpBeats(32);
    run(20, false);
    d.seek(100000);
    player.run(30, false);
    CHECK(place() == 100000);
    player.run(50);
    CHECK(place() == 100000 + 50 * kBlockFrames);
    d.setPlaying(false);
    player.run(10);
    expected = place() + 64 * kBeat;
    d.jumpBeats(64);
    player.run(30, false);
    player.run(30);
    CHECK_FALSE(d.state().playing);
    CHECK(std::abs(place() - expected) <= 1.0);
}

TEST_CASE("deck: with SYNC a jump by beats stays where the song is beside the beat", "[engine][deck][driftmix][beat-jump]")
{
    const int bits = GENERATE(16, 21); // the place jumped to is decoded, or not
    CAPTURE(bits);
    Song song(6000000, 44100, tone(200), bits);
    const dsp::BeatGrid grid {22050.5, 5000};
    song.grid->publish(grid);
    Player player(song);
    auto& d = *song.deck;
    player.ctx.bpm = 124;
    player.ctx.playing = true;
    d.setSync(true);
    d.setNudge(true);
    player.run(10);
    d.setPlaying(true);
    player.run(1500);
    const auto offNow = [&] { return off(player, grid, player.ctx.ppqStart); };
    REQUIRE(std::abs(offNow()) < 0.003);
    for (const bool nudged : {false, true})
    {
        CAPTURE(nudged);
        if (nudged)
        {
            d.grab(true);
            for (int i = 1; i <= 600; ++i)
            {
                d.drag(0.04 * grid.beat * 16 * i / 600);
                player.run(1);
            }
            player.run(300);
            d.grab(false);
            player.run(3000);
            REQUIRE(offNow() > 0.03);
        }
        for (const int beats : {16, -8, 1})
        {
            CAPTURE(beats);
            const auto from = grid.beatsAt(static_cast<double>(d.state().position));
            const auto began = player.ctx.ppqStart;
            const auto beside = offNow();
            d.jumpBeats(beats);
            player.run(30, false);
            player.run(170);
            CHECK_FALSE(d.state().waiting);
            CHECK(std::abs(offNow() - beside) < 0.001);
            CHECK(grid.beatsAt(static_cast<double>(d.state().position)) - from ==
                  Catch::Approx(beats + player.ctx.ppqStart - began).margin(0.001));
        }
    }
}

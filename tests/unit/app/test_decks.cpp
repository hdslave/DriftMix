// DECK tracks in the application's wiring (app/DeckHost.h): BROWSE puts a song on the track in one undo step, the
// host opens it on a worker, streams it and installs its player; the model is followed over undo, scenes, a track
// exchange and another project; four songs can play at once; and the TRACK MENU of a DECK track plays and seeks it.
#include "app/ControllerHost.h"
#include "app/MidiHost.h"
#include "app/DeckHost.h"
#include "app/Document.h"
#include "SongArtworkFixture.h"
#include "unit/app/StickPlatform.h"
#include "unit/services/CompressedFixtures.h"
#include "services/library/OpeningKey.h"
#include "services/library/SongArtwork.h"
#include "app/EngineHost.h"
#include "app/ExtAudioHost.h"
#include "app/GuiHost.h"
#include "app/PluginHost.h"
#include "app/SampleHost.h"
#include "app/SettingsValues.h"
#include "app/SurfaceHost.h"
#include "app/UtilitySync.h"
#include "app/UiRouter.h"
#include "app/XyPad.h"
#include "app/views/Areas.h"
#include "app/views/FileOrder.h"
#include "gui/core/Popup.h"
#include "services/library/SongIndex.h"
#include "platform/shared/display/MemorySurface.h"
#include "platform/shared/input/QueuedPanel.h"
#include "platform/shared/midi/LoopbackMidi.h"

#include "base/XyTracks.h"
#include "base/threads/ThreadMap.h"
#include "base/os/Event.h"
#include "base/os/Memory.h"
#include "base/os/Time.h"
#include "domain/FxEdits.h"
#include "domain/SampleEdits.h"
#include "domain/SceneOps.h"
#include "edit/CommandBus.h"
#include "edit/Commands.h"
#include "engine/Engine.h"
#include "engine/sources/InstrumentSource.h"
#include "engine/parallel/ForkJoin.h"
#include "gui/core/Shell.h"
#include "gui/core/Layout.h"
#include "gui/widgets/BarCounter.h"
#include "gui/widgets/ContextBar.h"
#include "gui/core/Touch.h"
#include "gui/widgets/BrowseScroll.h"
#include "gui/screens/browse/BrowseView.h"
#include "gui/screens/effects/FxView.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/utility/SongDataView.h"
#include "gui/screens/utility/SettingsList.h"
#include "gui/screens/utility/UtilityView.h"
#include "gui/screens/xfader/XfaderView.h"
#include "hal/DdjAudio.h"
#include "model/Project.h"
#include "services/decks/SongScan.h"
#include "services/store/ModelCodec.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Load = app::DeckStatus::Load;

namespace
{
void put32(std::ofstream& f, std::uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); }
void put16(std::ofstream& f, std::uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); }

// Mono 16-bit WAV (little-endian host).
template<typename Sample>
void writeSignal(const fs::path& file, int frames, Sample sample, int rate = 44100)
{
    std::ofstream f(file, std::ios::binary);
    f.write("RIFF", 4);
    put32(f, static_cast<std::uint32_t>(36 + frames * 2));
    f.write("WAVEfmt ", 8);
    put32(f, 16);
    put16(f, 1);
    put16(f, 1);
    put32(f, rate);
    put32(f, rate * 2);
    put16(f, 2);
    put16(f, 16);
    f.write("data", 4);
    put32(f, static_cast<std::uint32_t>(frames * 2));
    for (int i = 0; i < frames; ++i)
        put16(f, static_cast<std::uint16_t>(static_cast<std::int16_t>(sample(i))));
}

void writeTone(const fs::path& file, int frames, double hz)
{
    writeSignal(file, frames, [hz](int i) { return 16000.0 * std::sin(2.0 * 3.14159265358979 * hz * i / 44100.0); });
}

void tagTone(const fs::path& path, int i, bool withKey = true)
{
    const auto tag = testart::id3(i, i % 2 == 1, withKey);
    std::ofstream file(path, std::ios::binary | std::ios::in | std::ios::out);
    REQUIRE(file);
    file.seekp(0, std::ios::end);
    file.write("id3 ", 4);
    put32(file, static_cast<std::uint32_t>(tag.size()));
    file.write(tag.data(), static_cast<std::streamsize>(tag.size()));
    if (tag.size() % 2)
        file.put(0);
    const auto size = static_cast<std::uint32_t>(file.tellp());
    file.seekp(4);
    put32(file, size - 8);
}

fs::path folder(const char* name)
{
    const auto lib = fs::path(APP_ARTIFACT_DIR) / "app" / name;
    fs::remove_all(lib);
    fs::create_directories(lib / "Samples");
    writeTone(lib / "Samples" / "one.wav", 220500, 220); // 5 s
    writeTone(lib / "Samples" / "two.wav", 441000, 330);
    writeTone(lib / "Samples" / "four.wav", 220500, 550);
    writeTone(lib / "Samples" / "three.wav", 132300, 440);
    std::ofstream(lib / "Samples" / "broken.wav", std::ios::binary) << "RIFF____WAVE, or so it says";
    return lib;
}

void checkConsoleEdges(const platform::shared::MemorySurface& screen)
{
    const auto headerKey = [&](int first, int last) {
        CAPTURE(first, last);
        const auto bg = screen.pixel(0, 55);
        CHECK(screen.pixel(first - 1, 55) == bg);
        CHECK(screen.pixel(first, 55) != bg);
        CHECK(screen.pixel(last, 55) != bg);
        CHECK(screen.pixel(last + 1, 55) == bg);
    };
    headerKey(10, 84);
    headerKey(88, 206);
    headerKey(210, 299); // HP / LINK CUE
    for (int i = 0; i < 4; ++i)
        headerKey(303 + 88 * i, 387 + 88 * i);
    headerKey(655, 720); // SYNC I/O
    headerKey(724, 789); // Utility
    // All seven keys share a top edge. SOURCE and SEQ leave space for the DECK tab.
    const auto background = screen.pixel(0, 374);
    int first = 10;
    for (int width : {87, 87, 87, 222, 105, 87, 87})
    {
        CAPTURE(first, width);
        CHECK(screen.pixel(first - 3, 374) == background);
        CHECK(screen.pixel(first - 2, 374) == background);
        CHECK(screen.pixel(first - 1, 374) == background);
        CHECK(screen.pixel(first, 374) != background);
        CHECK(screen.pixel(first + width - 1, 374) != background);
        CHECK(screen.pixel(first + width, 374) == background);
        const int centre = first + width / 2;
        CHECK(screen.pixel(centre, 349) == background);
        CHECK(screen.pixel(centre, 350) != background);
        const int bottom = first < 190 ? 408 : 410;
        CHECK(screen.pixel(centre, bottom - 1) != background);
        CHECK(screen.pixel(centre, bottom) == background);
        CHECK(screen.pixel(centre, bottom + 1) == background);
        first += width + 3;
    }
    CHECK(first - 3 == 790);
    // SEQ and the DECK indicator follow the same slope with two clear rows between them.
    for (int row = 0; row < 8; ++row)
    {
        CAPTURE(row);
        CHECK(screen.pixel(100 + row, 400 + row) == background);
        CHECK(screen.pixel(101 + row, 400 + row) != background);
    }
    // The label has a clear row above and below its ink.
    for (int x = 10; x < 47; ++x)
    {
        CHECK(screen.pixel(x, 410) == screen.pixel(66, 410));
        CHECK(screen.pixel(x, 419) == screen.pixel(66, 419));
    }
    for (int row = 0; row < 10; ++row)
    {
        CAPTURE(row);
        const int edge = 108 + row, y = 410 + row;
        // Row 419 crosses the divider. Compare to the same scanline outside the tab.
        const auto outside = screen.pixel(200, y);
        CHECK(screen.pixel(edge - 1, y) != outside);
        CHECK(screen.pixel(edge, y) == outside);
        CHECK((outside == background) == (y < 419));
    }
    // The four deck cards retain their physical edges above the action row.
    for (int left : {10, 206, 403, 599})
    {
        CAPTURE(left);
        const auto margin = screen.pixel(0, 111);
        CHECK(screen.pixel(left - 1, 111) == margin);
        CHECK(screen.pixel(left, 111) != margin);
        CHECK(screen.pixel(left + 190, 111) != margin);
        CHECK(screen.pixel(left + 191, 111) == margin);
        // Only the horizontal divider separates the BPM readout from the EQ.
        const auto bg = screen.pixel(left + 61, 195);
        const auto divider = screen.pixel(left + 100, 193);
        CHECK(divider != bg);
        for (int x : {59, 100, 160, 187})
        {
            CHECK(screen.pixel(left + x, 191) == bg);
            CHECK(screen.pixel(left + x, 192) != bg);
            CHECK(screen.pixel(left + x, 193) == divider);
            CHECK(screen.pixel(left + x, 194) == bg);
        }
        for (int y : {192, 193, 194, 202, 214, 221})
            CHECK(screen.pixel(left + 58, y) == bg);
        // Both rows divide the 132-pixel lane equally, without a dot at the crossing.
        const auto rule = screen.pixel(left + 100, 285);
        for (int y : {224, 284, 285, 330})
        {
            CAPTURE(y);
            CHECK(screen.pixel(left + 124, y) == rule);
            CHECK(screen.pixel(left + 125, y) == rule);
        }
    }
}

struct Rig
{
    explicit Rig(const char* name, int inputs = 0, bool unitAudio = false,
                 services::library::StreamScheduler* scheduler = nullptr)
        : lib(folder(name)), samples(base::threads::ThreadMap {}, lib, [] { return fs::path {}; }),
          engine(unitAudio ? 10 : 2, inputs, 44100, unitAudio ? app::EngineHost::ChannelMap::UnitCodecs
                                                         : app::EngineHost::ChannelMap::Desktop),
          decks(std::make_unique<app::DeckHost>(bus, engine.bridge(), samples.workers(), base::threads::ThreadMap {},
                                                [this] { return samples.tracks().roots(); }, app::DeckHost::Occupied {},
                                                lib / "Songs", scheduler ? scheduler : &samples.scheduler()))
    {
        samples.attach(engine);
        bus.setApplyHook([this](const edit::ChangeSet& c, const model::Project& p) { engine.sync().apply(c, p); });
        engine.sync().addExchangeHook([this](int s, int a, int b) { decks->exchange(s, a, b); });
        engine.sync().installProject(bus.project());
        run(16);
    }
    ~Rig()
    {
        bus.setApplyHook({});
        decks.reset();
        samples.detach();
    }
    // UI frames with one device period each; the peak of MAIN L.
    float run(int frames, bool clocked = false)
    {
        float peak = 0;
        for (int i = 0; i < frames; ++i)
        {
            const auto f = engine.feed();
            decks->follow(f.scene, f.pendingScene);
            decks->install();
            float* outs[] = {left.data(), right.data()};
            hal::AudioIO io;
            const float* ins[] = {inputL.data(), inputR.data()};
            io.inputs = std::span<const float* const>(ins, static_cast<std::size_t>(engine.inputChannels()));
            io.outputs = std::span<float* const>(outs, 2);
            io.frames = 256;
            if (clocked)
                io.wakeNs = base::os::monotonicNs();
            engine.process(io);
            engine.collect();
            samples.frame();
            for (float v : left)
                peak = std::max(peak, std::abs(v));
        }
        return peak;
    }
    // No faster than the SP-16 plays: the song is decoded at the pace of a machine that does.
    void play(int frames)
    {
        for (int i = 0; i < frames; ++i)
        {
            run(1);
            std::this_thread::sleep_for(std::chrono::microseconds(5805));
        }
    }
    template <typename Done> bool wait(Done done)
    {
        // The song reader rests between its pieces of work, for as long on a fast computer as on a slow one, while the
        // turns of this loop get shorter: turns alone gave up on two songs of 10 s.
        const auto until = std::chrono::steady_clock::now() + std::chrono::seconds(30);
        for (int i = 0; i < 3000 || std::chrono::steady_clock::now() < until; ++i)
        {
            samples.workers().drain();
            run(1);
            if (done())
                return true;
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
        return false;
    }
    const model::Track& track(int scene, int t) const
    {
        return bus.project().scenes[static_cast<std::size_t>(scene)].tracks[static_cast<std::size_t>(t)];
    }
    app::DeckStatus status(int t, int scene = 0) const { return decks->status(scene, t); }
    bool ready(int t, int scene = 0)
    {
        return wait([&] { return status(t, scene).load == Load::Ready && ! status(t, scene).waiting; });
    }
    // DECK tracks of scene 1 (and more scenes) as a project that has them already.
    void project(const std::vector<std::pair<int, std::string>>& songs, int scenes = 1)
    {
        auto p = std::make_unique<model::Project>(bus.project());
        for (const auto& [t, name] : songs)
        {
            if (p->sample("song:" + name) == nullptr)
                p->samples.push_back({"song:" + name, "$Lib/Samples/" + name + ".wav", name, {}});
            for (int s = 0; s < scenes; ++s)
            {
                auto& x = p->scenes[static_cast<std::size_t>(s)].tracks[static_cast<std::size_t>(t)];
                x.type = model::TrackType::Deck;
                x.deck.song = "song:" + name;
            }
        }
        bus.replaceProject(std::move(p));
    }
    void scene(int s)
    {
        REQUIRE(engine.bridge().post(
            engine::bridge::SwitchMsg {engine::bridge::SwitchOp::Request, static_cast<std::uint8_t>(s), 0}));
        REQUIRE(wait([&] { return engine.feed().scene == s; }));
    }

    fs::path lib;
    app::SampleHost samples; // before the engine: the pool outlives the engine's references
    app::EngineHost engine;
    edit::CommandBus bus;
    std::unique_ptr<app::DeckHost> decks;
    std::array<float, 256> inputL {}, inputR {};
    std::vector<float> left = std::vector<float>(256), right = std::vector<float>(256);
};
} // namespace

TEST_CASE("app: correct a bar starting on beat three without moving any song", "[app][deck][driftmix]")
{
    const dsp::BeatGrid detected {22050, 45200}; // 120 BPM, automatic downbeat is two beats late
    const auto marked = detected.anchored(1100 + 4 * 22050 + 950);
    CHECK(marked.beat == detected.beat);
    CHECK(marked.downbeat == 1100);
    CHECK(detected.anchored(-1) == detected);
    CHECK_FALSE(dsp::BeatGrid {}.anchored(1100).known());
    gui::screens::DeckView panel;
    panel.state = gui::screens::DeckView::State::Ready;
    CHECK(panel.beatOfBar(0) == -1);
    panel.beat = marked.beat / 44100;
    panel.downbeat = detected.downbeat / 44100;
    CHECK(panel.beatOfBar(1100.0 / 44100) == 2);
    panel.downbeat = marked.downbeat / 44100;
    CHECK(panel.beatOfBar(0) == 3);
    for (int n = 0; n < 20; ++n)
        CHECK(panel.beatOfBar((1100.0 + 22050 * n) / 44100) == n % 4);

    Rig rig("decks-bar");
    REQUIRE_FALSE(rig.decks->markBeatOne(0, 0, false));
    rig.decks->load(0, 0, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.wait([&] { return rig.status(0).analysed; }));
    rig.run(70);
    rig.samples.workers().drain();
    const auto id = rig.track(0, 0).deck.song;
    auto store = rig.decks->songs();
    auto data = store->read(id);
    REQUIRE(data);
    REQUIRE(data->analysed);
    // Rig::project copies the current song assignments. Start empty so a background
    // reload cannot publish the previous grid while the fixture replaces the stored one.
    const auto emptyProject = [&] {
        rig.bus.replaceProject(model::newProject());
        REQUIRE(rig.wait([&] { return rig.status(0).load == Load::Empty && rig.status(1).load == Load::Empty; }));
        rig.samples.workers().drain();
    };
    emptyProject();
    data->grid = detected;
    REQUIRE(store->write(id, *data, nullptr, store->turn()));
    auto load = [&](int i) {
        rig.decks->load(0, i, rig.lib / "Samples" / "two.wav", {});
        REQUIRE(rig.ready(i));
    };
    load(0);
    load(1);
    REQUIRE(rig.status(0).grid == detected);
    rig.decks->seek(0, 0, 89300);
    // A seek publishes its target before the decoder necessarily has the audio there.
    REQUIRE(rig.wait([&] { return rig.status(0).position == 89300 && ! rig.status(0).waiting; }));
    REQUIRE(rig.decks->markBeatOne(0, 0, false));
    CHECK(rig.status(0).position == 89300);
    CHECK(rig.status(0).grid == marked);
    CHECK(rig.status(1).grid == marked);
    rig.run(70);
    rig.samples.workers().drain();
    emptyProject();
    load(2);
    CHECK(rig.status(2).grid == marked);
    REQUIRE(rig.decks->markBeatOne(0, 2, true));
    CHECK(rig.status(2).grid == detected);
}

TEST_CASE("app: a song is loaded onto a DECK track in one undo step, and plays", "[app][deck]")
{
    Rig rig("decks-load");
    auto p = std::make_unique<model::Project>(rig.bus.project());
    p->scenes[0].tracks[2].type = model::TrackType::Deck;
    rig.bus.replaceProject(std::move(p));
    rig.run(4);
    CHECK(rig.status(2).load == Load::Empty);

    std::string why;
    const auto load = [&](const char* name) {
        rig.decks->load(0, 2, rig.lib / "Samples" / name, [&](const base::Error& e) { why = e.message; });
        rig.samples.workers().drain();
    };
    load("one.wav");
    REQUIRE(rig.ready(2));
    CHECK(why.empty());
    const auto id = rig.track(0, 2).deck.song;
    CHECK(id.starts_with("song:"));
    REQUIRE(rig.bus.project().sample(id) != nullptr);
    CHECK(rig.bus.project().sample(id)->path == "$Lib/Samples/one.wav");
    CHECK(rig.status(2).name == "one");
    CHECK(rig.status(2).frames == 220500);
    CHECK(rig.run(20) < 1e-6f); // loaded, not started

    rig.decks->setPlaying(0, 2, true);
    CHECK(rig.run(40) > 0.05f);
    CHECK(rig.status(2).playing);
    CHECK(rig.status(2).position > 9000);

    // A file that is no song leaves the one that plays alone.
    load("broken.wav");
    CHECK_FALSE(why.empty());
    CHECK(rig.track(0, 2).deck.song == id);
    CHECK(rig.run(20) > 0.05f);

    // Never publish a replacement just because its header was readable.
    const auto sampleDir = rig.lib / "Samples";
    writeTone(sampleDir / "partial.wav", 44100, 220);
    fs::resize_file(sampleDir / "partial.wav", 4096);
    std::ofstream(sampleDir / "partial.flac", std::ios::binary)
        .write(reinterpret_cast<const char*>(compressed_test::flac), sizeof(compressed_test::flac) / 2);
    std::ofstream(sampleDir / "empty.mp3", std::ios::binary).write("ID3\4\0\0\0\0\0\0", 10);
    for (const auto* bad : {"partial.wav", "partial.flac", "empty.mp3"})
    {
        CAPTURE(bad);
        why.clear();
        const auto before = rig.status(2).position;
        load(bad);
        REQUIRE_FALSE(why.empty());
        CHECK(rig.track(0, 2).deck.song == id);
        CHECK(rig.run(20) > 0.05f);
        CHECK(rig.status(2).position > before);
        CHECK(rig.status(2).playing);
    }

    // The next song takes its place, stopped at its start; undo brings the first back, and once more an empty deck.
    load("two.wav");
    REQUIRE(rig.wait([&] { return rig.status(2).name == "two" && rig.status(2).load == Load::Ready; }));
    CHECK_FALSE(rig.status(2).playing);
    CHECK(rig.status(2).position == 0);
    rig.run(20);
    CHECK(rig.run(10) < 1e-6f);
    REQUIRE(rig.bus.undo());
    CHECK(rig.track(0, 2).deck.song == id);
    REQUIRE(rig.ready(2));
    CHECK(rig.status(2).name == "one");
    REQUIRE(rig.bus.undo());
    rig.run(4);
    CHECK(rig.status(2).load == Load::Empty);
    CHECK_FALSE(rig.bus.canUndo());
    CHECK(rig.engine.sync().stats().failed == 0);
}

TEST_CASE("app: of two songs chosen in a row for a deck the last one is loaded", "[app][deck]")
{
    Rig rig("decks-race");
    auto p = std::make_unique<model::Project>(rig.bus.project());
    p->scenes[0].tracks[2].type = model::TrackType::Deck;
    rig.bus.replaceProject(std::move(p));
    for (const auto* name : {"two.wav", "one.wav", "three.wav"})
        rig.decks->load(0, 2, rig.lib / "Samples" / name, {});
    REQUIRE(rig.wait([&] { return rig.status(2).load == Load::Ready; }));
    CHECK(rig.status(2).name == "three");
    REQUIRE(rig.bus.undo());
    CHECK_FALSE(rig.bus.canUndo()); // the others never reached the project
}

TEST_CASE("app: TEMPO follows the parameter, and a seek waits for nothing in the interface", "[app][deck]")
{
    Rig rig("decks-tempo");
    rig.project({{0, "two"}});
    REQUIRE(rig.ready(0));
    rig.decks->setPlaying(0, 0, true);
    rig.play(50);
    const auto a = rig.status(0).position;
    rig.play(50);
    const auto normal = rig.status(0).position - a;
    CHECK(normal == 50 * 256);
    REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(params::ParamId::DeckTempo,
                                               base::Scope::ofTrack(base::SceneIndex(0), base::TrackIndex(0)), 50.0)));
    rig.play(20); // the glide
    const auto b = rig.status(0).position;
    rig.play(50);
    CHECK(static_cast<double>(rig.status(0).position - b) == Catch::Approx(1.5 * 50 * 256).epsilon(0.01));
    rig.decks->seek(0, 0, 300000);
    CHECK(rig.status(0).position == 300000);
    REQUIRE(rig.wait([&] { return rig.status(0).position > 300000; }));
}

TEST_CASE("DriftMix plays four independent songs and refuses a fifth", "[app][deck][driftmix]")
{
    Rig rig("driftmix-four");
    for (const auto& scene : rig.bus.project().scenes)
        for (int t = 0; t < base::kDecks; ++t)
            REQUIRE(scene.tracks[static_cast<std::size_t>(t)].type == model::TrackType::Deck);
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}, {4, "one"}});
    for (int t = 0; t < base::kDecks; ++t)
        REQUIRE(rig.ready(t));
    rig.decks->setPlaying(0, 4, true);
    CHECK(rig.status(4).load == Load::Empty);
    CHECK(rig.run(8) < 1e-6f);
    for (int t = 0; t < base::kDecks; ++t)
        rig.decks->setPlaying(0, t, true);
    REQUIRE(rig.run(50) > 0.05f);
    const auto fourth = rig.status(3).position;
    for (int t = 0; t < base::kDecks; ++t)
    {
        CHECK(rig.status(t).playing);
        CHECK(rig.status(t).position > 10000);
    }
    rig.decks->setPlaying(0, 1, false);
    rig.run(8);
    CHECK_FALSE(rig.status(1).playing);
    CHECK(rig.status(3).position > fourth);
    CHECK(rig.status(0).playing);
    CHECK(rig.status(2).playing);
}

TEST_CASE("app: a song goes on into a scene that has it too; a scene's own songs take the places", "[app][deck][scene]")
{
    Rig rig("decks-scenes");
    rig.project({{1, "one"}}, 2);
    {
        auto p = std::make_unique<model::Project>(rig.bus.project());
        p->samples.push_back({"song:two", "$Lib/Samples/two.wav", "two", {}});
        p->samples.push_back({"song:three", "$Lib/Samples/three.wav", "three", {}});
        p->scenes[2].tracks[1].type = p->scenes[2].tracks[2].type = model::TrackType::Deck;
        p->scenes[2].tracks[1].deck.song = "song:two";
        p->scenes[2].tracks[2].deck.song = "song:three";
        rig.bus.replaceProject(std::move(p));
    }
    REQUIRE(rig.ready(1));
    rig.decks->setPlaying(0, 1, true);
    rig.run(50);
    const auto before = rig.status(1).position;
    rig.scene(1);
    CHECK(rig.run(20) > 0.05f);
    CHECK(rig.status(1, 1).playing);
    CHECK(rig.status(1, 1).position > before);
    rig.scene(2); // needs both places: the first song is closed
    REQUIRE(rig.ready(1, 2));
    REQUIRE(rig.ready(2, 2));
    CHECK(rig.status(1, 2).name == "two");
    CHECK_FALSE(rig.status(1, 2).playing);
    rig.run(20);
    CHECK(rig.run(10) < 1e-6f);
}

TEST_CASE("app: a deck follows a move, ignores sampler conversion and leaves on eject or project change", "[app][deck]")
{
    Rig rig("decks-follow");
    rig.project({{1, "one"}});
    REQUIRE(rig.ready(1));
    rig.decks->setPlaying(0, 1, true);
    rig.run(50);
    const auto at = rig.status(1).position;
    REQUIRE(rig.bus.execute(domain::scenes::exchangeTracks(rig.bus.project(), 0, 1, 3)));
    CHECK(rig.run(20) > 0.05f); // the song plays on, on deck 4
    CHECK(rig.status(1).load == Load::Empty);
    CHECK(rig.status(3).playing);
    CHECK(rig.status(3).position > at);

    const auto type = [&](model::TrackType t) {
        return rig.bus.execute(std::make_unique<edit::SetParam>(params::ParamId::TrackType,
                                                  base::Scope::ofTrack(base::SceneIndex(0), base::TrackIndex(3)),
                                                  static_cast<double>(t)));
    };
    REQUIRE(type(model::TrackType::Sample));
    rig.run(20);
    CHECK(rig.track(0, 3).type == model::TrackType::Sample);
    CHECK(rig.status(3).load == Load::Empty);
    CHECK(rig.run(10) < 1e-6f);
    REQUIRE(type(model::TrackType::Plugin));
    rig.run(20);
    CHECK(rig.track(0, 3).type == model::TrackType::Plugin);
    REQUIRE(type(model::TrackType::Deck));
    REQUIRE(rig.ready(3));
    REQUIRE(rig.decks->unload(0, 3));
    rig.run(20);
    CHECK(rig.run(10) < 1e-6f);
    CHECK(rig.status(3).load == Load::Empty);
    REQUIRE(rig.bus.undo());
    REQUIRE(rig.ready(3));

    rig.bus.replaceProject(model::newProject());
    rig.run(8);
    CHECK(rig.engine.engine().instrument(0, 3) == nullptr);
}

TEST_CASE("app: a song whose file is missing says so and is opened once it is back", "[app][deck]")
{
    Rig rig("decks-missing");
    const auto file = rig.lib / "Samples" / "one.wav";
    fs::rename(file, rig.lib / "away.wav");
    rig.project({{1, "one"}});
    REQUIRE(rig.wait([&] { return rig.status(1).load == Load::Failed; }));
    CHECK_FALSE(rig.status(1).error.empty());
    CHECK(rig.status(1).name == "one");
    rig.decks->retry(); // still away
    REQUIRE(rig.wait([&] { return rig.status(1).load == Load::Failed; }));
    fs::rename(rig.lib / "away.wav", file);
    rig.decks->retry();
    REQUIRE(rig.ready(1));
}

TEST_CASE("app: a deck says which stick it needs while its song is open", "[app][deck]")
{
    Rig r("deck_stick");
    CHECK_FALSE(r.decks->openFrom(r.lib));
    r.project({{2, "one"}});
    r.run(1);
    CHECK(r.decks->openFrom(r.lib)); // from the moment it is being opened
    REQUIRE(r.ready(2));
    CHECK(r.decks->openFrom(r.lib));
    CHECK_FALSE(r.decks->openFrom(r.lib / "Songs"));
    CHECK_FALSE(r.decks->openFrom(r.lib.parent_path() / "deck_sti")); // a folder, not the start of a name
    r.bus.replaceProject(std::make_unique<model::Project>());
    CHECK(r.wait([&] { return ! r.decks->openFrom(r.lib); }));
}

TEST_CASE("app: short touchscreen taps leave the playing deck at the same sample", "[app][deck][touch]")
{
    Rig rig("deck-taps");
    rig.project({{0, "two"}});
    REQUIRE(rig.ready(0));
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = host->shell();
    REQUIRE(shell.open(gui::screens::kDeckScreen));
    gui::DrawList dl;
    double now = 1000;
    shell.frame(dl, now);
    rig.decks->setPlaying(0, 0, true);
    REQUIRE(rig.wait([&] { return rig.status(0).playing && ! rig.status(0).waiting; }));
    rig.run(12);
    const auto start = rig.status(0).position;
    for (int tap = 0; tap < 48; ++tap)
    {
        CAPTURE(tap);
        const int x = 150 + tap * 10;
        const int drift = (tap % 2 ? -1 : 1) * (1 + tap % 15);
        using Kind = hal::TouchEvent::Kind;
        for (auto phase : {Kind::Down, Kind::Move, Kind::Up})
        {
            now += 17;
            host->touch({phase, phase == Kind::Down ? x : x + drift, 170}, now);
            dl.clear();
            shell.frame(dl, now);
            CHECK(rig.run(3) > 0.0f);
            CHECK_FALSE(rig.status(0).held);
        }
        REQUIRE(rig.status(0).position == start + (tap + 1) * 9 * 256);
    }
}

TEST_CASE("app: BROWSE loads the song, and the DECK track's screen plays it and jumps", "[app][deck][track-menu]")
{
    Rig rig("decks-screen");
    auto p = std::make_unique<model::Project>(rig.bus.project());
    p->scenes[0].tracks[0].type = model::TrackType::Deck;
    rig.bus.replaceProject(std::move(p));
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    // On the heap: with the hosts and the interface all on the stack, the exception of a failing check ended the program
    // instead of the test.
    const auto interface = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& host = *interface;
    auto& shell = host.shell();
    double now = 1000;
    gui::DrawList dl;
    const auto draw = [&] {
        rig.run(2);
        now += 300;
        dl.clear();
        shell.frame(dl, now);
    };
    const auto finger = [&](hal::TouchEvent::Kind kind, float x, float y) {
        host.touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                    static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
    };
    const auto tap = [&](float x, float y) {
        finger(hal::TouchEvent::Kind::Down, x, y);
        finger(hal::TouchEvent::Kind::Up, x, y);
        draw();
    };
    const auto drew = [&](std::string_view text) {
        return std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
            return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == text;
        });
    };
    const auto push = [&] {
        host.control({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush, 1}, ++now);
        draw();
    };

    REQUIRE(shell.open("track.menu"));
    draw();
    CHECK(drew("DECK"));
    CHECK(drew("NO SONG"));
    CHECK_FALSE(drew("SEQUENCE"));
    push(); // an empty deck asks for a song
    CHECK(shell.current().id == "track.browse");

    const auto row = [&](std::string_view name) {
        const auto* v = shell.viewAs<gui::screens::BrowseView>("browse");
        for (std::size_t i = 0; i < v->rows.size(); ++i)
            if (v->rows[i].name == name)
                return static_cast<int>(i);
        return -1;
    };
    REQUIRE(row("Library") >= 0);
    REQUIRE(shell.command({"browse.toggle", row("Library")})); // folders are read on a worker
    REQUIRE(rig.wait([&] { return row("Samples") >= 0; }));
    REQUIRE(shell.command({"browse.toggle", row("Samples")}));
    REQUIRE(rig.wait([&] { return row("one.wav") >= 0; }));
    REQUIRE(shell.command({"browse.load", 0, row("one.wav"), 0}));
    REQUIRE(rig.ready(0));

    REQUIRE(shell.open("track.menu"));
    draw();
    CHECK(drew("PAUSED"));
    CHECK_FALSE(drew("PLAY"));
    CHECK(drew("0:00.0"));
    CHECK(drew("-0:05.0"));
    tap(664, 204);
    draw();
    CHECK(rig.status(0).playing);
    CHECK(drew("PLAYING"));
    CHECK_FALSE(drew("PAUSE"));

    // A finger on the whole song aims, the lift jumps.
    constexpr float middle = 464, whole = 456, near = 350;
    finger(hal::TouchEvent::Kind::Down, 60, whole);
    finger(hal::TouchEvent::Kind::Move, middle, whole);
    draw();
    CHECK(rig.status(0).position < 60000);
    finger(hal::TouchEvent::Kind::Up, middle, whole);
    CHECK(rig.status(0).position == Catch::Approx(110250).margin(400));
    tap(664, 204); // PAUSE
    draw();
    CHECK_FALSE(rig.status(0).playing);

    // SEEK: a second a detent, a twentieth with SHIFT.
    const auto from = rig.status(0).position;
    host.control({hal::ControlEvent::Kind::Turn, hal::Control::Knob2, 1}, ++now);
    CHECK(rig.status(0).position == Catch::Approx(from + 44100).margin(2));

    // The song selected by a tap opens DECK by a second one, where a finger holds the song and moves it.
    tap(middle, near);
    CHECK(shell.current().id == "track.menu");
    tap(middle, near);
    REQUIRE(shell.current().id == gui::screens::kDeckScreen);
    REQUIRE(shell.command({gui::screens::kDeckRestart}));
    REQUIRE(rig.wait([&] { return ! rig.status(0).waiting; }));
    draw();
    finger(hal::TouchEvent::Kind::Down, 700, 270);
    rig.run(60);
    CHECK_FALSE(rig.status(0).held); // it may be a tap
    draw();
    rig.run(60);
    CHECK(rig.status(0).held); // it stayed
    draw();
    CHECK(drew("SCRATCH"));
    finger(hal::TouchEvent::Kind::Move, 700 - 12 - 96, 270); // it sets off, then 60 pixels, half a second
    rig.run(200);
    CHECK(rig.status(0).position == Catch::Approx(22080).margin(400));
    finger(hal::TouchEvent::Kind::Up, 700 - 12 - 96, 270);
    rig.run(60);
    draw();
    CHECK_FALSE(rig.status(0).held);

    // CUE and a hand end on the track they began on, also when one without a song is selected by then.
    for (const auto id : {gui::screens::kDeckGrab, gui::screens::kDeckCue})
    {
        CAPTURE(id);
        const auto on = [&] { return id == gui::screens::kDeckGrab ? rig.status(0).held : rig.status(0).cueing; };
        REQUIRE(shell.command({gui::screens::kDeckRestart}));
        rig.run(60);
        REQUIRE(rig.wait([&] { return ! rig.status(0).waiting; }));
        REQUIRE(shell.command({id, 1}));
        rig.run(60);
        CHECK(on());
        shell.state().selectedTrack = 9;
        CHECK_FALSE(shell.command({id, 1}));
        CHECK(shell.command({id, 0}));
        rig.run(60);
        CHECK_FALSE(on());
        shell.state().selectedTrack = 1;
    }

    // A hot cue and QUANTIZE by their keys: the project has them.
    tap(875, 172); // HOT CUES
    REQUIRE(drew("LOOPS"));
    tap(16 + 52, 553);
    draw();
    REQUIRE(rig.track(0, 0).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 0).deck.hotCues[0].pad == 0);
    const bool quantized = rig.track(0, 0).deck.quantize;
    tap(657, 494);
    CHECK(rig.track(0, 0).deck.quantize != quantized);
    tap(784, 494); // JOG: NUDGE
    CHECK(rig.track(0, 0).deck.nudge);
    tap(906, 494); // STRIP: SEARCH
    draw();
    CHECK(rig.decks->strip(0) == app::DeckHost::Strip::Search);

    // Its pad plays while a finger is on it, and lets go with it.
    finger(hal::TouchEvent::Kind::Down, 1100, 540);
    rig.run(8);
    CHECK(rig.status(0).padActive);
    finger(hal::TouchEvent::Kind::Up, 1100, 540);
    rig.run(200);
    CHECK_FALSE(rig.status(0).padActive);

    // Its name brings the pad's knobs, a second tap its page.
    tap(1000, 430);
    CHECK(drew("DRY / WET"));
    CHECK_FALSE(drew("SEEK"));
    tap(1000, 430);
    CHECK(shell.current().id == gui::screens::kDeckXyScreen);
}

TEST_CASE("app: SONG DATA lists what is kept and deletes it for good", "[app][deck]")
{
    Rig rig("decks-song-data");
    auto p = std::make_unique<model::Project>();
    for (const int t : {2, 3})
        p->scenes[0].tracks[static_cast<std::size_t>(t)].type = model::TrackType::Deck;
    rig.bus.replaceProject(std::move(p));
    rig.run(4);
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    const auto interface = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = interface->shell();
    using View = gui::screens::SongDataView;
    const auto view = [&]() -> const View& { return *shell.viewAs<View>(gui::screens::kSongDataView); };
    const auto listed = [&] {
        REQUIRE(shell.command({gui::screens::kSongDataRead}));
        return rig.wait([&] { return view().ready; });
    };
    REQUIRE(listed());
    CHECK(view().songs.empty());
    CHECK_FALSE(shell.command({gui::screens::kSongDataDelete}));

    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    rig.decks->load(0, 3, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.wait([&] { return rig.status(2).analysed && rig.status(3).analysed; }));
    rig.decks->hotCue(0, 3, 0);
    rig.run(8);
    rig.bus.replaceProject(std::make_unique<model::Project>()); // both are kept as they leave
    rig.run(4);
    rig.samples.workers().drain();
    fs::remove(rig.lib / "Samples" / "two.wav");
    REQUIRE(listed());
    REQUIRE(view().songs.size() == 2);
    const auto& one = view().songs[0];
    const auto& two = view().songs[1];
    CHECK((one.name == "one" && two.name == "two")); // though the project that named them is gone
    CHECK((one.found && ! one.loaded && one.hotCues == 0 && one.seconds == Catch::Approx(5.0)));
    CHECK((! two.found && two.hotCues == 1 && two.bytes > 1000));

    REQUIRE(shell.command({gui::screens::kSongDataMarkAll, View::NotFound}));
    CHECK((! one.marked && two.marked));
    REQUIRE(shell.command({gui::screens::kSongDataDelete}));
    REQUIRE(rig.wait([&] { return view().ready; }));
    REQUIRE(view().songs.size() == 1);
    CHECK(rig.decks->songs()->list().size() == 1);
    CHECK(rig.decks->songs()->list()[0].data.frames == 220500);
    const auto remaining = rig.decks->songs()->list().front().song.substr(5);
    CHECK(fs::exists(rig.lib / "Songs" / (remaining + ".song")));
    CHECK(fs::exists(rig.lib / "Songs" / (remaining + ".wave")));
    CHECK(fs::is_directory(rig.lib / "Songs" / "Index"));
    CHECK(std::distance(fs::directory_iterator(rig.lib / "Songs"), fs::directory_iterator {}) == 3);
}

namespace
{
// An empty project whose tracks 3 and 4 of scene 1 are decks.
void twoDecks(Rig& rig)
{
    auto p = std::make_unique<model::Project>();
    for (const int t : {2, 3})
        p->scenes[0].tracks[static_cast<std::size_t>(t)].type = model::TrackType::Deck;
    rig.bus.replaceProject(std::move(p));
    rig.run(4);
}
} // namespace

namespace
{
struct PadLights final : hal::Panel
{
    struct Light
    {
        hal::Rgb rgb {};
        int level = 0;
        // The panel's own 74 steps for red, green and blue.
        std::array<int, 3> steps() const
        {
            const auto step = [this](int c) { return static_cast<int>(std::lround(c * level * 74 / (255.0 * 255.0))); };
            return {step(rgb.r), step(rgb.g), step(rgb.b)};
        }
    };
    std::map<hal::Control, Light> lit;
    hal::PanelCaps caps() const noexcept override
    {
        hal::PanelCaps c;
        c.lamps = true;
        return c;
    }
    base::Result<void> start(hal::TriggerSink*) override { return {}; }
    void stop() override {}
    bool pop(hal::ControlEvent&) noexcept override { return false; }
    void setLamp(hal::Control c, hal::Rgb rgb, std::uint8_t level) noexcept override { lit[c] = {rgb, level}; }
    void commitLamps() noexcept override {}
};
} // namespace

// HOT CUE PAD COLOR (UTILITY › PADS & STRIP). PER CUE, the default: all sixteen pads have the colours the screen shows,
// and the first four, the ones used most, differ well at every brightness. DECK COLOR: every set cue in the deck's
// colour. An empty cue's pad stays dark in both.
TEST_CASE("app: hot cue pads light in sixteen different colours, or all in the deck's", "[app][deck][driftmix][colour]")
{
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    using gui::screens::DeckView;
    PadLights lights;
    auto native = hal::createPlatform({{"data_root", (fs::path(APP_ARTIFACT_DIR) / "app" / "cue-lights-root").string()}});
    REQUIRE(native.ok());
    StickPlatform platform(std::move(native.value()), {}, false, {});
    platform.attached = &lights;
    Rig rig("decks-cue-lights");
    rig.project({{0, "one"}});
    REQUIRE(rig.ready(0));
    const auto cues = [&](std::vector<model::DeckCue> set) {
        auto p = std::make_unique<model::Project>(rig.bus.project());
        p->scenes[0].tracks[0].deck.hotCues = std::move(set);
        rig.bus.replaceProject(std::move(p));
        rig.run(4);
    };
    std::vector<model::DeckCue> all;
    for (int i = 0; i < base::kPads; ++i)
        all.push_back({i, 1000 * (i + 1), {}});
    cues(all);
    app::SettingsValues settings;
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    context.platform = &platform;
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    host->shell().selectTrack(1);
    double now = 1000;
    host->control({K::Press, C::PadModeSlice, 100}, ++now);
    host->control({K::Release, C::PadModeSlice, 0}, ++now);
    const auto pads = [&] {
        host->surface().frame(now += 1000, nullptr); // the settings are read every 250 ms
        std::array<PadLights::Light, base::kPads> out;
        for (int i = 0; i < base::kPads; ++i)
            out[static_cast<std::size_t>(i)] = lights.lit[hal::pad(i + 1)];
        return out;
    };
    auto& values = host->shell().values();
    REQUIRE(values.spec("lamps.hotCuePadColour") != nullptr);
    CHECK(values.get("lamps.hotCuePadColour", 0) == 0); // PER CUE
    const auto rgbOf = [](std::uint32_t v) {
        return hal::Rgb {static_cast<std::uint8_t>(v >> 16), static_cast<std::uint8_t>(v >> 8), static_cast<std::uint8_t>(v)};
    };
    const auto cued = pads();
    for (int i = 0; i < base::kPads; ++i)
    {
        CHECK(cued[static_cast<std::size_t>(i)].level > 0);
        CHECK(cued[static_cast<std::size_t>(i)].rgb == rgbOf(surface::ledColour(DeckView::colourOf(i) - 1).dim));
        for (int other = 0; other < i; ++other)
            CHECK_FALSE(cued[static_cast<std::size_t>(i)].rgb == cued[static_cast<std::size_t>(other)].rgb);
    }

    for (const auto palette : {surface::PadPalette::Stock, surface::PadPalette::Soft})
        for (int brightness = 0; brightness < 4; ++brightness)
        {
            values.set("lamps.padPalette", 0, static_cast<float>(palette));
            values.set("lamps.brightness", 0, static_cast<float>(brightness));
            const auto now4 = pads();
            for (std::size_t a = 0; a < base::kDecks; ++a)
                for (std::size_t b = a + 1; b < base::kDecks; ++b)
                {
                    CAPTURE(static_cast<int>(palette), brightness, a, b);
                    const auto x = now4[a].steps(), y = now4[b].steps();
                    int apart = 0, strongest = 0;
                    for (std::size_t c = 0; c < x.size(); ++c)
                    {
                        apart = std::max(apart, std::abs(x[c] - y[c]));
                        strongest = std::max({strongest, x[c], y[c]});
                    }
                    REQUIRE(strongest > 0);
                    CHECK(2 * apart >= strongest); // a channel differs by at least half of the brighter light
                }
        }
    values.set("lamps.padPalette", 0, 0);
    values.set("lamps.brightness", 0, 0);

    rig.bus.checkpoint();
    values.set("lamps.hotCuePadColour", 0, 1); // DECK COLOR
    const auto deck = rgbOf(surface::ledColour(rig.track(0, 0).colour).dim);
    for (const auto& light : pads())
        CHECK(light.rgb == deck);
    values.set("lamps.slicePadColour", 0, 0); // PER SLICE is a SAMPLE channel's: the cues stay in the deck's colour
    for (const auto& light : pads())
        CHECK(light.rgb == deck);
    CHECK_FALSE(rig.bus.dirty());
    cues({{1, 2000, {}}});
    for (const float setting : {0.0f, 1.0f})
    {
        values.set("lamps.hotCuePadColour", 0, setting);
        const auto one = pads();
        for (std::size_t i = 0; i < one.size(); ++i)
            CHECK((one[i].level > 0) == (i == 1));
    }

    // The screen's sixteen cues all differ.
    std::uint32_t seen = 0;
    for (int i = 0; i < base::kPads; ++i)
        seen |= 1u << DeckView::colourOf(i);
    CHECK(seen == 0x1fffeu);
}

TEST_CASE("app: cues set on a deck are the project's, and the song has them wherever it is loaded", "[app][deck]")
{
    Rig rig("decks-cues");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.ready(2));
    rig.decks->seek(0, 2, 100000);
    rig.run(20);
    rig.decks->hotCue(0, 2, 3); // an empty one: set here
    rig.decks->cue(0, 2, true); // paused elsewhere than on the cue point: it moves here
    rig.decks->cue(0, 2, false);
    rig.run(8);
    const auto& deck = rig.track(0, 2).deck;
    REQUIRE(deck.hotCues.size() == 1);
    CHECK(deck.hotCues[0].pad == 3);
    CHECK(deck.hotCues[0].frame == 100000);
    CHECK(deck.cue == 100000);

    // Undo and redo reach the player.
    REQUIRE(rig.bus.undo());
    REQUIRE(rig.bus.undo());
    rig.run(4);
    CHECK(rig.track(0, 2).deck.hotCues.empty());
    rig.decks->seek(0, 2, 200000);
    rig.run(20);
    rig.decks->hotCue(0, 2, 3); // empty again: set, not played from
    rig.run(8);
    REQUIRE(rig.track(0, 2).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 2).deck.hotCues[0].frame == 200000);
    REQUIRE(rig.wait([&] { return rig.status(2).analysed; }));
    rig.run(70); // it is kept after about a second
    rig.samples.workers().drain();
    CHECK(rig.decks->songs()->list().size() == 1);

    // Another project, another track.
    twoDecks(rig);
    rig.decks->load(0, 3, rig.lib / "Samples" / "two.wav", {});
    rig.samples.workers().drain();
    rig.run(1);
    REQUIRE(rig.status(3).load == Load::Ready);
    CHECK(rig.status(3).analysed); // at once
    CHECK(rig.status(3).peaks->known() == rig.status(3).peaks->count());
    REQUIRE(rig.track(0, 3).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 3).deck.hotCues[0].frame == 200000);
    REQUIRE(rig.ready(3));
    rig.decks->hotCue(0, 3, 3); // … and played from
    rig.run(4);
    CHECK(rig.status(3).playing);
    CHECK(rig.status(3).position >= 200000);
    rig.decks->clearHotCue(0, 3, 3);
    CHECK(rig.track(0, 3).deck.hotCues.empty());
    REQUIRE(rig.bus.undo());
    REQUIRE(rig.bus.undo()); // the song and its cues are one step
    CHECK(rig.track(0, 3).deck.song.empty());
    CHECK(rig.track(0, 3).deck.hotCues.empty());
}

TEST_CASE("app: a deck starts at its cue point, and a project's cues win over the song's", "[app][deck]")
{
    Rig rig("decks-project-cues");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.ready(2));
    auto p = std::make_unique<model::Project>(rig.bus.project());
    p->scenes[0].tracks[2].deck.cue = 44100;
    p->scenes[0].tracks[2].deck.hotCues = {{0, 1000, {}}};
    rig.bus.replaceProject(std::move(p));
    REQUIRE(rig.ready(2));
    CHECK(rig.status(2).position == 44100);
    CHECK(rig.track(0, 2).deck.hotCues.size() == 1);
}

TEST_CASE("app: SYNC off leaves the song at its speed", "[app][deck]")
{
    Rig rig("decks-sync");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.ready(2));
    rig.decks->setSync(0, 2, true);
    rig.run(4);
    CHECK(rig.track(0, 2).deck.sync);
    CHECK(rig.status(2).speed == Catch::Approx(1.0)); // a tone has no beats: TEMPO goes on
    REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(params::ParamId::DeckTempo,
                                               base::Scope::ofTrack(base::SceneIndex(0), base::TrackIndex(2)), 8.0)));
    rig.decks->setPlaying(0, 2, true);
    rig.run(100);
    rig.decks->setSync(0, 2, false);
    CHECK_FALSE(rig.track(0, 2).deck.sync);
    CHECK(rig.track(0, 2).deck.tempo == Catch::Approx(8.0).margin(0.01));
}

TEST_CASE("app: a deck has an XY pad of its own, kept in the project", "[app][deck]")
{
    Rig rig("decks-pad");
    twoDecks(rig);
    CHECK(rig.decks->pad(0, 2) == nullptr);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    rig.decks->load(0, 3, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.ready(2));
    REQUIRE(rig.ready(3));
    auto* pad = rig.decks->pad(0, 2);
    REQUIRE(pad != nullptr);
    CHECK(pad->get("deck.xy.mix") == 100.0f);
    CHECK(pad->spec("deck.xy.output") == nullptr); // it plays the deck, nothing else
    CHECK(pad->spec("xy.mix") == nullptr);
    pad->set("deck.xy.mix", 0, 40.0f);
    pad->set("deck.xy.mix", 0, 50.0f);
    pad->set("deck.xy.effect", 0, 3.0f);
    REQUIRE(rig.track(0, 2).deck.pad.size() == 2);
    CHECK(rig.track(0, 2).deck.pad[0].key == "mix");
    CHECK(rig.track(0, 2).deck.pad[0].value == "50");
    CHECK(rig.track(0, 3).deck.pad.empty());
    CHECK(rig.decks->pad(0, 3)->get("deck.xy.mix") == 100.0f);
    REQUIRE(rig.bus.undo()); // the effect
    REQUIRE(rig.bus.undo()); // both turns of the mix
    rig.run(2);
    CHECK(pad->get("deck.xy.mix") == 100.0f);
    CHECK(rig.track(0, 2).deck.pad.empty());

    // Its place on the pad is not saved, and a finger is heard.
    rig.decks->setPlaying(0, 2, true);
    rig.run(40);
    pad->set("deck.xy.x", 0, 0.0f);
    pad->set("deck.xy.y", 0, 0.0f);
    CHECK(rig.track(0, 2).deck.pad.empty());
    const float open = rig.run(20);
    pad->set("deck.xy.touch", 0, 1.0f);
    rig.run(80);
    const float filtered = rig.run(20); // the first effect, a low-pass at its lowest
    INFO(open << " " << filtered);
    CHECK(filtered < 0.7f * open);
}

TEST_CASE("DriftMix console follows the selected deck without transferring a held strip", "[driftmix][deck][strip-follow]")
{
    using Strip = app::DeckHost::Strip;
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    namespace utility = gui::screens::utility;
    Rig rig("driftmix-strip-follow");
    rig.project({{0, "one"}, {1, "two"}});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.ready(1));
    const auto prefs = rig.lib / "strip.conf";
    fs::remove(prefs);
    app::SettingsValues settings(prefs);
    app::UtilitySync sync(rig.engine.bridge(), settings, &rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas", fs::path {}, context);
    auto& shell = host->shell();
    double now = 1000;
    const auto tap = [&](C key) {
        host->control({K::Press, key, 100}, ++now);
        host->control({K::Release, key, 0}, ++now);
    };
    const auto strip = [&](K kind, std::int16_t at) {
        host->control({kind, C::Strip, at}, ++now);
        rig.run(4);
    };
    auto& values = shell.values();
    const auto frame = [&] { host->surface().frame(now += 50, nullptr); };
    frame();
    CHECK(values.get("ribbon.followDeck", 0) == 0);
    values.set("ribbon.applyTo", 0, 2);
    rig.decks->setStrip(0, Strip::Search);
    shell.selectTrack(2);
    frame();
    CHECK(rig.decks->strip(0) == Strip::Search);
    utility::forgetUtilityFocus();
    REQUIRE(shell.open("utility.pads"));
    const auto rows = utility::rowLabels("utility.pads", values, nullptr);
    const auto row = std::ranges::find(rows, "FOLLOW SELECTED DECK");
    REQUIRE(row != rows.end());
    host->control({K::Turn, C::Selector, static_cast<std::int16_t>(row - rows.begin())}, ++now);
    tap(C::SelectorPush);
    host->control({K::Turn, C::Selector, 1}, ++now);
    CHECK(values.get("ribbon.followDeck", 0) == 0);
    tap(C::SelectorPush);
    frame();
    REQUIRE(values.get("ribbon.followDeck", 0) == 1);
    CHECK(app::SettingsValues(prefs).get("ribbon.followDeck", 0) == 1);
    CHECK(values.get("ribbon.applyTo", 0) == 1);
    sync.frame();
    rig.run(4);
    CHECK(rig.engine.engine().ribbon().repeatPriority() == model::ribbon::RepeatPriority::ModeOnly);
    REQUIRE(rig.decks->strip(1) == Strip::Search);
    CHECK(rig.decks->strip(0) == Strip::Off);
    platform::shared::MemorySurface display({800, 480});
    for (int i = 0; i < 6; ++i)
        host->frame(display, now += 50);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-strip-follow.ppm"));
    REQUIRE(shell.open("home"));
    strip(K::Touch, 64);
    CHECK(rig.status(1).position == 441000 * 64 / 127);
    CHECK(rig.status(0).position == 0);
    tap(C::PadModeTrack);
    tap(C::Pad1);
    REQUIRE(shell.state().selectedTrack == 1);
    REQUIRE(rig.decks->strip(0) == Strip::Search);
    strip(K::Value, 85);
    strip(K::Release, 85);
    CHECK(rig.status(0).position == 0);
    strip(K::Touch, 32);
    strip(K::Release, 32);
    CHECK(rig.status(0).position == rig.status(0).frames * 32 / 127);
    CHECK(rig.status(1).position == 441000 * 64 / 127);
    REQUIRE(rig.ready(0));
    rig.decks->setStrip(0, Strip::Jog);
    strip(K::Touch, 10);
    REQUIRE(rig.status(0).held);
    shell.selectTrack(2);
    strip(K::Value, 60); // no display frame between selection and input
    strip(K::Release, 60);
    CHECK_FALSE(rig.status(0).held);
    CHECK_FALSE(rig.status(1).held);
    CHECK(rig.decks->strip(1) == Strip::Jog);
    REQUIRE(rig.ready(1));
    strip(K::Touch, 10);
    CHECK(rig.status(1).held);
    strip(K::Release, 10);
    shell.selectTrack(3);
    frame();
    CHECK(rig.decks->stripPlace() == -1); // empty deck
    shell.selectTrack(1);
    frame();
    CHECK(rig.decks->strip(0) == Strip::Jog);
    rig.decks->setStrip(-1, Strip::Off); // XFADER or XY takes over
    shell.selectTrack(2);
    frame();
    CHECK(rig.decks->strip(1) == Strip::Off);
    strip(K::Touch, 80); // the normal pitch strip also follows, overriding the saved ALL scope
    CHECK(rig.engine.engine().ribbon().targetTracks() == 2);
    tap(C::Pad1);
    strip(K::Value, 90);
    CHECK(rig.engine.engine().ribbon().targetTracks() == 1);
    strip(K::Release, 90);
    values.set("ribbon.followDeck", 0, 0);
    frame();
    CHECK(app::SettingsValues(prefs).get("ribbon.applyTo", 0) == 2);
    sync.frame();
    rig.run(4);
    CHECK(rig.engine.engine().ribbon().repeatPriority() == model::ribbon::RepeatPriority::HeldFirst);
    rig.decks->setStrip(1, Strip::Search);
    shell.selectTrack(1);
    frame();
    CHECK(rig.decks->strip(1) == Strip::Search);
    utility::forgetUtilityFocus();
}

TEST_CASE("app: the touch strip searches and scratches a deck", "[app][deck]")
{
    using Strip = app::DeckHost::Strip;
    Rig rig("decks-strip");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "two.wav", {}); // 441,000 frames
    REQUIRE(rig.ready(2));
    CHECK_FALSE(rig.decks->stripSearchActive());
    CHECK_FALSE(rig.decks->stripMoved(64, true)); // the ribbon's
    CHECK(rig.decks->stripPlace() == -1);
    rig.decks->setStrip(3, Strip::Search); // a deck without a song leaves it there too
    CHECK_FALSE(rig.decks->stripMoved(64, true));

    rig.decks->setStrip(2, Strip::Search);
    CHECK(rig.decks->strip(2) == Strip::Search);
    CHECK(rig.decks->stripSearchActive());
    CHECK(rig.decks->strip(3) == Strip::Off); // one deck has it
    CHECK(rig.decks->stripMoved(127, true));
    CHECK(rig.decks->stripMoved(64, true));
    rig.run(8);
    CHECK(rig.status(2).position == 441000 * 64 / 127);
    CHECK(rig.decks->stripPlace() == 63);
    CHECK(rig.decks->stripMoved(64, false));
    REQUIRE(rig.wait([&] { return ! rig.status(2).waiting; }));

    rig.decks->setStrip(2, Strip::Jog);
    CHECK_FALSE(rig.decks->stripSearchActive());
    const auto from = rig.status(2).position;
    CHECK(rig.decks->stripMoved(20, true));
    rig.run(4);
    CHECK(rig.status(2).held);
    CHECK(std::abs(rig.status(2).position - from) < 100);
    CHECK(rig.decks->stripMoved(40, true));
    rig.run(200);
    CHECK(static_cast<double>(rig.status(2).position - from) ==
          Catch::Approx(1.8 * 44100 * 20 / 127).margin(200));
    CHECK(rig.decks->stripMoved(40, false));
    rig.run(60);
    CHECK_FALSE(rig.status(2).held);

    // JOG on NUDGE: the same finger bends the speed of the song, which plays on.
    auto deck = rig.track(0, 2).deck;
    deck.nudge = true;
    REQUIRE(domain::setDeck(rig.bus, 0, 2, deck, "JOG"));
    rig.decks->setPlaying(0, 2, true);
    REQUIRE(rig.wait([&] { return rig.status(2).playing && ! rig.status(2).waiting; }));
    CHECK(rig.decks->stripMoved(20, true));
    for (int i = 21; i < 60; ++i)
    {
        CHECK(rig.decks->stripMoved(i, true));
        rig.run(4);
    }
    CHECK_FALSE(rig.status(2).held);
    const double finger = 1.8 * 44100 / 127 / (4 * 256); // times the song's speed
    CHECK(rig.status(2).bend == Catch::Approx(finger / 16).epsilon(0.12)); // (it follows a little behind)
    CHECK(rig.status(2).speed == 1.0);
    CHECK(rig.decks->stripMoved(60, false));
    rig.run(300);
    CHECK(rig.status(2).bend == 0.0);
    CHECK(rig.status(2).playing);
    rig.decks->setStrip(2, Strip::Off);
    CHECK_FALSE(rig.decks->stripMoved(40, true));
}

TEST_CASE("app: a song on two decks is one song, and an edit on either changes only what it is about", "[app][deck]")
{
    Rig rig("decks-same-song");
    twoDecks(rig);
    for (const int t : {2, 3})
    {
        rig.decks->load(0, t, rig.lib / "Samples" / "two.wav", {});
        REQUIRE(rig.ready(t));
    }
    const auto set = [&](int track, int pad, std::int64_t frame) {
        rig.decks->seek(0, track, frame);
        rig.run(20);
        rig.decks->hotCue(0, track, pad);
        rig.run(8);
    };
    set(2, 3, 50000);
    set(3, 4, 60000);
    REQUIRE(rig.track(0, 2).deck.hotCues.size() == 1); // each track has its own …
    REQUIRE(rig.track(0, 3).deck.hotCues.size() == 1);
    REQUIRE(rig.wait([&] { return rig.status(2).analysed && rig.status(3).analysed; }));
    rig.run(70);
    rig.samples.workers().drain();
    const auto id = rig.track(0, 2).deck.song;
    auto kept = rig.decks->songs()->read(id);
    REQUIRE(kept);
    CHECK(kept->hotCues[3] == 50000); // … and the song has both
    CHECK(kept->hotCues[4] == 60000);
    CHECK(kept->analysed);

    // What one takes off is gone, the other's stays, also when both decks close.
    rig.decks->clearHotCue(0, 2, 3);
    rig.run(2);
    twoDecks(rig);
    rig.samples.workers().drain();
    kept = rig.decks->songs()->read(id);
    REQUIRE(kept);
    CHECK(kept->hotCues[3] == services::decks::SongData::kNoCue);
    CHECK(kept->hotCues[4] == 60000);
}

TEST_CASE("app: a finger that leaves a deck's pad lets go of the pad it came down on", "[app][deck]")
{
    Rig rig("decks-pad-touch");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    rig.decks->load(0, 3, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.ready(2));
    REQUIRE(rig.ready(3));
    rig.decks->touchPad(0, 2, true);
    rig.run(8);
    CHECK(rig.status(2).padActive);
    rig.decks->touchPad(0, 3, false); // the other track is selected by now
    rig.run(200);
    CHECK_FALSE(rig.status(2).padActive);
    CHECK_FALSE(rig.status(3).padActive);

    rig.decks->touchPad(0, 2, true);
    rig.run(8);
    REQUIRE(rig.status(2).padActive);
    rig.scene(1); // which has no decks
    rig.run(8);
    rig.scene(0);
    rig.run(200);
    CHECK_FALSE(rig.status(2).padActive);
    rig.decks->touchPad(0, 2, false);
}

TEST_CASE("app: a hand on the strip and one on the screen hold a song each", "[app][deck]")
{
    using Strip = app::DeckHost::Strip;
    Rig rig("decks-two-hands");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    rig.decks->load(0, 3, rig.lib / "Samples" / "two.wav", {});
    REQUIRE(rig.ready(2));
    REQUIRE(rig.ready(3));
    rig.decks->setStrip(2, Strip::Jog);
    CHECK(rig.decks->stripMoved(20, true));
    rig.decks->grab(0, 3, true);
    rig.run(8);
    CHECK(rig.status(2).held);
    CHECK(rig.status(3).held);
    CHECK(rig.decks->stripMoved(20, false));
    rig.run(60);
    CHECK_FALSE(rig.status(2).held);
    CHECK(rig.status(3).held);
    rig.decks->grab(0, 3, false);
    rig.run(60);
    CHECK_FALSE(rig.status(3).held);

    // Of one song the first hand has it, to its own end.
    CHECK(rig.decks->stripMoved(20, true));
    rig.decks->grab(0, 2, true);
    rig.decks->drag(0, 2, 40000);
    rig.run(100);
    CHECK(rig.status(2).position < 200);
    rig.decks->grab(0, 2, false);
    rig.run(60);
    CHECK(rig.status(2).held);
    CHECK(rig.decks->stripMoved(20, false));
    rig.run(60);
    CHECK_FALSE(rig.status(2).held);
}

TEST_CASE("app: XFADER and XY FX take the touch strip from a deck of whatever track", "[app][deck]")
{
    using Strip = app::DeckHost::Strip;
    Rig rig("decks-strip-shared");
    app::SettingsValues settings;
    app::AppContext context;
    context.bus = &rig.bus;
    context.settings = &settings;
    context.decks = rig.decks.get();
    app::UiRouter router;
    app::registerFrameArea(router, context);
    for (const auto* key : {"xf.strip", "xy.strip"})
    {
        CAPTURE(key);
        rig.decks->setStrip(3, Strip::Search); // not the selected track
        router.values().set(key, 0, 0.0f);
        CHECK(rig.decks->strip(3) == Strip::Search);
        router.values().set(key, 0, 1.0f);
        CHECK(rig.decks->strip(3) == Strip::Off);
        router.values().set(key, 0, 0.0f);
    }
}

TEST_CASE("app: a song that was missing opens when its file is chosen again, and one that moved keeps its cues",
          "[app][deck]")
{
    Rig rig("decks-moved");
    const auto file = rig.lib / "Samples" / "one.wav", moved = rig.lib / "Samples" / "elsewhere.wav";
    twoDecks(rig);
    rig.decks->load(0, 2, file, {});
    REQUIRE(rig.ready(2));
    auto deck = rig.track(0, 2).deck;
    deck.cue = 5000, deck.hotCues = {{1, 9000, {}}}, deck.tempo = 3;
    REQUIRE(domain::setDeck(rig.bus, 0, 2, deck, "CUE"));
    const auto had = std::make_shared<model::Project>(rig.bus.project());
    const auto openWithout = [&] {
        rig.bus.replaceProject(std::make_unique<model::Project>(*had));
        return rig.wait([&] { return rig.status(2).load == Load::Failed; });
    };
    twoDecks(rig);
    fs::rename(file, moved);
    REQUIRE(openWithout());

    // In its new place: the same song, one undo step that changes only where it is.
    rig.decks->load(0, 2, moved, {});
    REQUIRE(rig.ready(2));
    CHECK(rig.track(0, 2).deck == deck);
    REQUIRE(rig.bus.project().samples.size() == 1);
    CHECK(rig.bus.project().samples[0].path == "$Lib/Samples/elsewhere.wav");
    REQUIRE(rig.bus.undo());
    CHECK(rig.bus.project() == *had);
    CHECK_FALSE(rig.bus.canUndo());

    twoDecks(rig);
    REQUIRE(openWithout());
    fs::rename(moved, file);
    rig.decks->load(0, 2, file, {}); // the project knows it so: nothing to change, but it opens
    REQUIRE(rig.ready(2));
    CHECK_FALSE(rig.bus.canUndo());
    CHECK(rig.status(2).position == 5000);
}

TEST_CASE("app: another song under a song's name has its own data", "[app][deck]")
{
    Rig rig("decks-replaced");
    twoDecks(rig);
    const auto file = rig.lib / "Samples" / "one.wav";
    rig.decks->load(0, 2, file, {});
    REQUIRE(rig.wait([&] { return rig.status(2).analysed; }));
    rig.decks->seek(0, 2, 70000);
    rig.run(20);
    rig.decks->hotCue(0, 2, 0);
    rig.run(8);
    const auto id = rig.track(0, 2).deck.song;
    const auto had = std::make_shared<model::Project>(rig.bus.project());
    twoDecks(rig); // the song is kept as it leaves
    fs::copy_file(rig.lib / "Samples" / "two.wav", file, fs::copy_options::overwrite_existing);
    rig.bus.replaceProject(std::make_unique<model::Project>(*had));
    REQUIRE(rig.wait([&] { return rig.status(2).analysed; }));
    CHECK(rig.status(2).frames == 441000);
    CHECK(rig.status(2).peaks->count() > 1000); // its own picture, not the shorter song's
    rig.decks->seek(0, 2, 300000);
    rig.run(20);
    rig.decks->hotCue(0, 2, 7);
    rig.run(8);
    twoDecks(rig);
    rig.samples.workers().drain();
    const auto kept = rig.decks->songs()->read(id);
    REQUIRE(kept);
    CHECK(kept->frames == 220500);
    CHECK(kept->hotCues[0] == 70000);
    CHECK(kept->hotCues[7] == services::decks::SongData::kNoCue);
    REQUIRE(rig.decks->songs()->list().size() == 2);
    for (const auto& song : rig.decks->songs()->list())
        if (song.song != id)
            CHECK(song.data.hotCues[7] == 300000);
}

TEST_CASE("app: song data that could not be written is written once it can be", "[app][deck]")
{
    Rig rig("decks-unwritten");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.wait([&] { return rig.status(2).analysed; }));
    rig.run(70);
    rig.samples.workers().drain();
    const auto id = rig.track(0, 2).deck.song;
    REQUIRE(rig.decks->songs()->read(id));
    std::vector<std::string> said;
    rig.decks->setNotice([&said](const std::string& text) { said.push_back(text); });
    const auto songs = rig.lib / "Songs", away = rig.lib / "Songs away";
    fs::rename(songs, away);
    std::ofstream(songs) << "in the way";
    rig.decks->seek(0, 2, 30000);
    rig.run(20);
    rig.decks->hotCue(0, 2, 2);
    rig.run(70);
    rig.samples.workers().drain(); // tried, and failed
    CHECK(said == std::vector<std::string> {"Cues and beat grid not saved. Check the storage."});
    rig.decks->retry();
    rig.run(4);
    rig.samples.workers().drain(); // … again: that was said already
    CHECK(said.size() == 1);
    fs::remove(songs);
    fs::rename(away, songs);
    CHECK(rig.decks->songs()->read(id)->hotCues[2] == services::decks::SongData::kNoCue);
    SECTION("when a stick comes")
    {
        rig.decks->retry();
        rig.run(4);
    }
    SECTION("when the song goes") { twoDecks(rig); }
    rig.samples.workers().drain();
    const auto kept = rig.decks->songs()->read(id);
    REQUIRE(kept);
    CHECK(kept->hotCues[2] == 30000);
    CHECK(said.size() == 1);
}

TEST_CASE("app: saves that fail after one that worked are said again", "[app][deck]")
{
    Rig rig("decks-unwritten-again");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.wait([&] { return rig.status(2).analysed; }));
    rig.run(70);
    rig.samples.workers().drain();
    int said = 0;
    rig.decks->setNotice([&said](const std::string&) { ++said; });
    const auto songs = rig.lib / "Songs", away = rig.lib / "Songs away";
    int cue = 0;
    const auto mark = [&] {
        rig.decks->seek(0, 2, 20000 + 5000 * cue);
        rig.run(20);
        rig.decks->hotCue(0, 2, cue++);
        rig.run(70);
        rig.samples.workers().drain();
    };
    const auto block = [&] {
        fs::rename(songs, away);
        std::ofstream(songs) << "in the way";
    };
    mark();
    CHECK(said == 0);
    block();
    mark();
    mark();
    CHECK(said == 1);
    fs::remove(songs);
    fs::rename(away, songs);
    mark();
    CHECK(said == 1);
    block();
    mark();
    CHECK(said == 2);
    fs::remove(songs);
    fs::rename(away, songs);
}

TEST_CASE("app: a song that is replaced while it plays fades out", "[app][deck]")
{
    Rig rig("decks-fade");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.ready(2));
    rig.decks->setPlaying(0, 2, true);
    rig.run(60);
    float last = 0, step = 0;
    const auto listen = [&](int periods) {
        last = rig.left.back(), step = 0;
        for (int i = 0; i < periods; ++i)
        {
            rig.run(1);
            for (const float v : rig.left)
                step = std::max(step, std::abs(v - last)), last = v;
        }
        return step;
    };
    const float tone = listen(20);
    REQUIRE(tone > 0.002f);
    rig.decks->load(0, 2, rig.lib / "Samples" / "two.wav", {});
    rig.samples.workers().drain();
    CHECK(listen(40) < 1.5f * tone);
    CHECK(rig.status(2).name == "two");
    REQUIRE(rig.ready(2));
    rig.decks->setPlaying(0, 2, true);
    rig.run(60);
    const float higher = listen(20);
    REQUIRE(domain::assignSong(rig.bus, 0, 2, {})); // off the deck
    CHECK(listen(40) < 1.5f * higher);
    CHECK(rig.run(4) < 1e-6f);
    CHECK(rig.engine.engine().instrument(0, 2) == nullptr);
}

TEST_CASE("app: a song that is still being opened follows its track, and a cue belongs to the scene it was set in",
          "[app][deck]")
{
    Rig rig("decks-on-the-way");
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.bus.execute(domain::scenes::exchangeTracks(rig.bus.project(), 0, 2, 1)));
    REQUIRE(rig.wait([&] { return rig.status(1).load == Load::Ready; }));
    CHECK(rig.track(0, 2).deck.song.empty());

    REQUIRE(rig.ready(1));
    rig.decks->seek(0, 1, 12345);
    rig.run(20);
    rig.decks->hotCue(0, 1, 1);
    rig.run(1);               // the player has set it
    rig.decks->follow(1, -1); // the interface hears of it when another scene plays
    REQUIRE(rig.track(0, 1).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 1).deck.hotCues[0].frame == 12345);
    CHECK(rig.track(1, 1).deck.hotCues.empty());
}

TEST_CASE("DriftMix performance pads address only the four players", "[driftmix]")
{
    Rig rig("driftmix-pads");
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int i = 0; i < base::kDecks; ++i)
        REQUIRE(rig.ready(i));
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    platform::shared::LoopbackMidiSystem system(0);
    const auto map = base::threads::desktopThreadMap();
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus);
    rig.samples.setLinkAudition(midi.proDjLink().auditionTarget());
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    context.midi = &midi;
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    platform::shared::MemorySurface screen({800, 480});
    double now = 1000;
    const auto draw = [&] {
        rig.run(4);
        host->frame(screen, now += 50);
    };
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    platform::shared::QueuedPanel panel;
    REQUIRE(rig.engine.attachPanel(panel).ok());
    const auto send = [&](hal::ControlEvent event) {
        REQUIRE(panel.inject(event));
        REQUIRE(panel.pop(event));
        host->control(event, ++now);
    };
    const auto down = [&](C key) { send({K::Press, key, 100}); };
    const auto up = [&](C key) { send({K::Release, key, 0}); };
    const auto tap = [&](C key) {
        down(key);
        up(key);
        draw();
    };
    REQUIRE(shell.open("home"));
    draw();
    tap(C::PadModeTrack);
    down(C::Shift);
    tap(C::Play);
    CHECK(rig.engine.feed().playing);
    up(C::Shift);
    tap(C::Play);
    tap(C::Stop);
    CHECK_FALSE(rig.status(0).playing);
    CHECK(rig.engine.feed().playing);
    down(C::Shift);
    tap(C::Stop);
    up(C::Shift);
    CHECK_FALSE(rig.engine.feed().playing);
    for (int i = 1; i <= base::kDecks; ++i)
    {
        tap(hal::pad(i));
        CHECK(shell.state().selectedTrack == i);
        CHECK_FALSE(rig.status(i - 1).playing);
        tap(C::Play);
        CHECK(rig.status(i - 1).playing);
    }
    const auto played = rig.engine.triggers().hits();
    tap(C::Pad5);
    tap(C::Pad16);
    CHECK(rig.engine.triggers().hits() == played);
    CHECK(shell.state().selectedTrack == 4);
    down(C::Shift);
    tap(C::Pad3);
    up(C::Shift);
    CHECK(shell.state().selectedTrack == 3);
    CHECK(rig.status(2).playing);
    tap(C::Pad2);
    CHECK(rig.status(1).playing);
    tap(C::PadModeTrack); // back to PLAY
    tap(C::Pad2);
    CHECK_FALSE(rig.status(1).playing);
    CHECK(rig.status(0).playing);
    CHECK(rig.status(2).playing);
    CHECK(rig.status(3).playing);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-decks.ppm"));

    const auto lamps = [&](bool playing) {
        surface::LampFrame frame;
        host->surface().router().lamps(frame, {}, now);
        using L = surface::LampMode;
        CHECK(frame[C::Play].mode == (playing ? L::On : L::Off));
        CHECK(frame[C::Stop].mode == (playing ? L::Dim : L::On));
    };
    lamps(false);
    shell.selectTrack(4);
    lamps(true);
    shell.selectTrack(2);
    lamps(false);
    tap(C::Play);
    REQUIRE(rig.status(1).playing);
    lamps(true);
    const auto first = rig.status(1).position;
    tap(C::Play);
    CHECK(rig.status(1).position > first);
    CHECK_FALSE(rig.engine.feed().playing);
    tap(C::Stop);
    tap(C::Stop);
    CHECK_FALSE(rig.status(1).playing);
    CHECK(rig.status(1).position == rig.track(0, 1).deck.cue);
    lamps(false);
    REQUIRE(shell.command({gui::screens::kDeckCue, 1}));
    draw();
    CHECK(rig.status(1).cueing);
    lamps(false);
    tap(C::Play);
    REQUIRE(shell.command({gui::screens::kDeckCue, 0}));
    draw();
    CHECK(rig.status(1).playing);
    lamps(true);
    tap(C::Stop);
    for (int i : {0, 2, 3})
        CHECK(rig.status(i).playing);
    lamps(false);

    down(C::PadModeMute);
    tap(C::Pad1);
    up(C::PadModeMute);
    CHECK(rig.bus.project().scenes[0].patterns[0].trackMutes[0]);
    CHECK(shell.values().get("track.mute", 0) == 1);
    CHECK(shell.values().get("track.solo", 0) == 0);
    CHECK(rig.status(0).playing);
    tap(C::PadModeMute);
    tap(C::Pad1);
    CHECK(shell.values().get("track.mute", 0) == 0);
    CHECK(rig.status(0).playing);

    tap(C::PadModeSlice);
    tap(C::Pad3);
    REQUIRE(rig.track(0, 1).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 1).deck.hotCues.front().pad == 2);
    tap(C::Pad3);
    CHECK(rig.status(1).playing);
    down(C::Shift);
    tap(C::Pad3);
    up(C::Shift);
    CHECK(rig.track(0, 1).deck.hotCues.empty());
    tap(C::Pad16);
    REQUIRE(rig.track(0, 1).deck.hotCues.size() == 1);
    CHECK(rig.track(0, 1).deck.hotCues.front().pad == 15);
    down(C::Shift);
    tap(C::Pad16);
    up(C::Shift);
    CHECK(rig.track(0, 1).deck.hotCues.empty());
    CHECK(rig.status(1).playing);

    tap(C::PadModeScale);
    tap(C::Pad1);
    CHECK(rig.status(1).key == -4);
    tap(C::Pad8);
    CHECK(rig.status(1).key == 3);
    down(C::Shift);
    tap(C::Pad3);
    CHECK(rig.status(1).key == 2);
    tap(C::Pad5);
    CHECK(rig.status(1).key == 0); // the song's own, as without SHIFT
    tap(C::Pad16);
    up(C::Shift);
    CHECK(rig.status(1).key == -11);
    tap(C::Pad16);
    CHECK(rig.status(1).key == 11);
    down(C::Shift);
    tap(C::Pad13);
    up(C::Shift);
    CHECK(rig.status(1).key == -8);
    CHECK(rig.status(1).playing);
    CHECK(rig.status(2).key == 0);
    const auto capture = [&](std::string_view id, const char* path) {
        REQUIRE(shell.open(id));
        for (int frame = 0; frame < 7; ++frame)
            draw(); // follow the entry fade even on panels without animated meters
        REQUIRE(host->writeScreenshot(path));
    };
    capture(gui::screens::kDeckScreen, APP_ARTIFACT_DIR "/driftmix-player.ppm");
    tap(C::Pad5);
    CHECK(rig.status(1).key == 0);
    REQUIRE(shell.command({"mixer.filter", 5}));
    REQUIRE(shell.command({"afs.toggleActive"}));
    REQUIRE(shell.command({"mixer.setCue", 2, 0}));
    capture("mixer", APP_ARTIFACT_DIR "/driftmix-mixer.ppm");
    shell.state().rackSlot = base::FxSlot::Master;
    capture("mixer.busFx", APP_ARTIFACT_DIR "/driftmix-masterfx.ppm");
    capture("mixer.meter", APP_ARTIFACT_DIR "/driftmix-meter.ppm");
    capture("xyfx", APP_ARTIFACT_DIR "/driftmix-xy.ppm");
    REQUIRE(shell.command({"mixer.filter", 0}));
    engine::AudioTopology topology;
    topology.outputs = 31; // four stereo pairs and headphones
    rig.engine.engine().outputs().setTopology(topology);
    capture("mixer.cue", APP_ARTIFACT_DIR "/driftmix-cuelink.ppm");
    REQUIRE(shell.command({"mixer.setCue", 5, static_cast<int>(base::CueInput::Link)}));
    capture("mixer.cue", APP_ARTIFACT_DIR "/driftmix-cue.ppm");
    REQUIRE(shell.command({"mixer.setCue", 0, 0}));
    capture("mixer.sync", APP_ARTIFACT_DIR "/driftmix-sync.ppm");
    capture("xfader", APP_ARTIFACT_DIR "/driftmix-xfader.ppm");
    const auto pressAt = [&](int x, int y) {
        for (auto kind : {hal::TouchEvent::Kind::Down, hal::TouchEvent::Kind::Up})
            host->touch({kind, x, y}, ++now);
        draw();
    };
    pressAt(680, 285); // bottom left of the larger XFADER ON target on an 800x480 panel
    CHECK(shell.values().get("xf.enabled", 0) == 0);
    pressAt(680, 285);
    CHECK(shell.values().get("xf.enabled", 0) == 1);
    pressAt(570, 285);
    CHECK(shell.values().get("xf.strip", 0) == 1);
    panel.stop();
}

TEST_CASE("DriftMix EQ catches flat across encoder sweeps and follows the selected strip", "[driftmix][dj-eq]")
{
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    Rig rig("driftmix-eq");
    tagTone(rig.lib / "Samples" / "one.wav", 0);
    tagTone(rig.lib / "Samples" / "two.wav", 1);
    tagTone(rig.lib / "Samples" / "three.wav", 2);
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int t = 0; t < base::kDecks; ++t)
        REQUIRE(rig.ready(t));
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas", fs::path {}, context);
    auto& shell = host->shell();
    double now = 1000;
    const auto turn = [&](C knob, int n) {
        host->control({K::Turn, knob, static_cast<std::int16_t>(n)}, now += 5);
    };
    const auto shift = [&](bool down) {
        host->control({down ? K::Press : K::Release, C::Shift, static_cast<std::int16_t>(down)}, now += 5);
    };
    gui::DrawList dl;
    const auto frame = [&] {
        rig.run(3);
        dl.clear();
        shell.frame(dl, now += 10);
    };
    const auto drew = [&](std::string_view label) {
        return std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
            return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == label;
        });
    };
    REQUIRE(shell.open("home"));
    frame();
    for (auto label : {"EQ LOW", "EQ MID", "EQ HIGH", "0 dB", "TEMPO", "MASTER"})
        CHECK(drew(label));
    CHECK_FALSE(drew("PAN"));
    constexpr C knobs[] = {C::Knob2, C::Knob3, C::Knob4};
    constexpr std::string_view keys[] = {"track.eqLow", "track.eqMid", "track.eqHigh"};
    for (int t = 1; t <= base::kDecks; ++t)
    {
        shell.selectTrack(t);
        frame();
        const auto scope = shell.state().trackScope();
        for (int band = 0; band < 3; ++band)
        {
            CAPTURE(t, band);
            const auto k = knobs[band];
            const auto value = [&] { return shell.values().get(keys[band], scope); };
            REQUIRE(value() == 0);
            turn(k, -4);
            REQUIRE(value() == -2);
            turn(k, 18); // accelerated turn crosses flat
            CHECK(value() == 0);
            turn(k, 8);
            turn(k, 1);
            CHECK(value() == 0);
            turn(k, 1); // keep turning through the detent, with up to 2x panel acceleration
            CHECK(value() > 0);
            CHECK(value() <= 1);
            turn(k, -16);
            REQUIRE(value() == 0);
            turn(k, 1); // immediate reversal
            CHECK(value() == 0.5f);
            turn(k, -1);
            now += 160;
            turn(k, -1); // the next deliberate step works after a pause
            CHECK(value() == -0.5f);
            turn(k, 1);
            REQUIRE(value() == 0);
            frame();
        }
    }
    shell.selectTrack(1);
    turn(C::Knob4, 6); // no leftover detent from channel four
    turn(C::Knob2, -12);
    turn(C::Knob3, 3);
    frame();
    CHECK(drew("-6.0 dB"));
    CHECK(drew("+1.5 dB"));
    const std::array<float, 3> gains {-6, 1.5f, 3};
    const std::array<float, 3> flat {};
    CHECK(rig.engine.engine().mixer().strip(0, 0).eq == gains);
    CHECK(rig.engine.engine().mixer().strip(0, 3).eq == flat);
    platform::shared::MemorySurface display({800, 480});
    const auto capture = [&](std::string_view name) {
        for (int i = 0; i < 6; ++i)
            host->frame(display, now += 50);
        REQUIRE(host->writeScreenshot(std::string(APP_ARTIFACT_DIR "/driftmix-") + std::string(name) + ".ppm"));
    };
    // Tagged titles and artwork share the deck header. No cover leaves the whole lane for the filename.
    REQUIRE(rig.wait([&] {
        frame();
        return drew("Atlas") && drew("Cascade") && drew("Northern Lights") && drew("four");
    }));
    capture("channel-eq"); // load the actual 800 x 480 glyph atlas before checking title fit
    checkConsoleEdges(display);
    frame();
    constexpr std::array<float, 4> deckLeft{10, 206, 403, 599};
    int covers = 0, labels = 0, titles = 0;
    for (const auto& cmd : dl.commands())
    {
        const auto& r = cmd.rect;
        if (cmd.op == gui::DrawCmd::Op::Image && r.y == Catch::Approx(91 * gui::touch::kToCanvas))
        {
            REQUIRE(cmd.image);
            CHECK(cmd.image->width == base::SongInfo::kSize);
            CHECK(r.x == deckLeft.at(covers) * gui::touch::kToCanvas);
            CHECK(r.w == r.h);
            CHECK(r.w == 72);
            ++covers;
        }
        if (cmd.op != gui::DrawCmd::Op::Text || r.y < 145 || r.y >= 217)
            continue;
        CHECK_FALSE(dl.textOf(cmd).starts_with("DECK "));
        if (dl.textOf(cmd).size() == 1 && dl.textOf(cmd) != "A" && dl.textOf(cmd) != "B")
        {
            REQUIRE(labels < base::kDecks);
            CHECK(dl.textOf(cmd).front() == '1' + labels);
            CHECK(gui::baseTextStyle(cmd.style) == gui::TextStyleId::Value);
            ++labels;
        }
        else if (cmd.textClip.active())
        {
            const float x = deckLeft.at(titles) * gui::touch::kToCanvas;
            const auto style = dl.textOf(cmd) == "Northern Lights" ? gui::TextStyleId::Title : gui::TextStyleId::DeckTitle;
            CHECK(gui::baseTextStyle(cmd.style) == style);
            CHECK(cmd.textClip.left == x + (titles < 3 ? 77 : 8));
            CHECK(cmd.textClip.right < x + 138 * gui::touch::kToCanvas);
            ++titles;
        }
    }
    CHECK(covers == 3);
    CHECK(labels == 4);
    CHECK(titles == 4);
    shift(true);
    frame();
    for (auto label : {"PAN", "SEND A", "SEND B", "HEADPHONES"})
        CHECK(drew(label));
    capture("channel-sends");
    turn(C::Knob1, -9);
    turn(C::Knob2, 23);
    turn(C::Knob3, 47);
    turn(C::Knob4, -10);
    turn(C::Knob5, -7);
    turn(C::Knob6, -8);
    shift(false);
    frame();
    const auto& ch = rig.track(0, 0);
    CHECK(ch.pan == -9);
    CHECK(ch.send.amount == 23);
    CHECK(ch.sendB == 47);
    CHECK(rig.bus.project().settings.sendTrackVolume == 90);
    CHECK(rig.bus.project().settings.sendBVolume == 93);
    CHECK(rig.bus.project().settings.headphoneVolume == 92);
    CHECK(rig.engine.engine().mixer().strip(0, 0).eq == gains);
    CHECK(rig.track(0, 1).send.amount == 0);
    auto copy = model::newProject();
    services::store::DecodeReport report;
    services::store::fromCbor(services::store::toCbor(rig.bus.project()), *copy, report);
    CHECK(copy->scenes[0].tracks[0].eqLow == -6);
    CHECK(copy->scenes[0].tracks[0].eqMid == 1.5);
    CHECK(copy->scenes[0].tracks[0].eqHigh == 3);
    for (auto screen : {"waves.two", "waves.four", "mixer"})
    {
        REQUIRE(shell.open(screen));
        shell.selectTrack(2);
        frame();
        CHECK(drew("EQ LOW"));
        turn(C::Knob2, 2);
        frame();
        REQUIRE(rig.track(0, 1).eqLow == 1);
        turn(C::Knob2, -2);
        shift(true);
        frame();
        CHECK(drew("SEND A"));
        CHECK(drew("SEND B"));
        shift(false);
        frame();
    }

    // Keep the first channel's EQ in view after selecting another one. Exercise
    // both limits and a single half-step, with playing and paused channels together.
    shell.values().set(keys[0], shell.state().trackScope(2), -15);
    shell.values().set(keys[1], shell.state().trackScope(3), 0.5f);
    shell.values().set(keys[2], shell.state().trackScope(4), 15);
    for (int t : {0, 2})
        rig.decks->setPlaying(0, t, true);
    rig.run(48);
    REQUIRE(rig.status(0).playing);
    REQUIRE(rig.status(2).playing);
    capture("console-eq");
    constexpr int eqY = 214;
    const auto activeRail = display.pixel(80, eqY); // unlit portion of deck 1 LOW
    const auto flatRail = display.pixel(320, eqY);  // deck 2 MID
    const auto activeCentre = display.pixel(91, eqY);
    const auto flatCentre = display.pixel(331, eqY);
    const auto green = [](std::uint32_t pixel) { return (pixel >> 8) & 255u; };
    CHECK(green(flatRail) < green(activeRail));
    CHECK(green(flatCentre) < green(activeCentre));
    constexpr int widths[4][3] = {{-7, 2, 3}, {-17, 0, 0}, {0, 1, 0}, {0, 0, 17}};
    for (int t = 0; t < base::kDecks; ++t)
        for (int band = 0; band < 3; ++band)
        {
            CAPTURE(t, band);
            const int x = static_cast<int>(deckLeft[t]) + 81 + 44 * band;
            const int width = widths[t][band];
            const auto rail = width ? activeRail : flatRail;
            const auto centre = display.pixel(x, eqY);
            CHECK(centre == (width ? activeCentre : flatCentre));
            CHECK(centre != rail);
            CHECK(display.pixel(x, eqY - 5) == centre);
            CHECK(display.pixel(x, eqY + 4) == centre);
            if (width)
            {
                const int first = x + (width < 0 ? -2 : 1);
                CHECK(display.pixel(first, eqY - 4) == display.pixel(first, eqY));
                CHECK(display.pixel(first, eqY + 3) == display.pixel(first, eqY));
            }
            for (int n = 1; n <= 17; ++n)
            {
                CHECK((display.pixel(x - 1 - n, eqY) != rail) == (n <= -width));
                CHECK((display.pixel(x + n, eqY) != rail) == (n <= width));
            }
        }
    // Deck 3 MID should stand out at +0.5 dB, then fade as soon as it returns to zero.
    const auto midLabel = [&] {
        unsigned peak = 0;
        for (int y = 196; y < 209; ++y)
            for (int x = 515; x < 542; ++x)
                peak = std::max(peak, green(display.pixel(x, y)));
        return peak;
    };
    const auto raised = midLabel();
    shell.values().set(keys[1], shell.state().trackScope(3), 0);
    capture("console-eq-flat");
    CHECK(midLabel() < raised);
    CHECK(display.pixel(528, eqY) == flatCentre);
    CHECK(display.pixel(529, eqY) == flatRail);
}

TEST_CASE("DriftMix console recalls the filter group and ignores a legacy arrangement", "[driftmix]")
{
    Rig rig("driftmix-legacy");
    auto original = model::newProject();
    original->settings.playArrangement = true;
    original->arrangement.sections.push_back({2, 3, 1, 150.0, {}});
    auto& route = original->settings.afs;
    route.enabled = true;
    route.routeMode = model::AfsRouteMode::Post;
    route.sendTrack = 1;
    route.sendMode = 1;
    route.deckGroup = 10;
    original->scenes[0].afs = route;
    auto copy = model::newProject();
    services::store::DecodeReport report;
    services::store::fromCbor(services::store::toCbor(*original), *copy, report);
    REQUIRE(copy->settings.afs.deckGroup == 10);
    REQUIRE(copy->scenes[0].afs);
    CHECK(copy->scenes[0].afs->deckGroup == 10);
    REQUIRE(copy->arrangement.sections.size() == 1);
    rig.bus.replaceProject(std::move(copy));
    rig.run(16);
    const auto& filter = rig.engine.engine().analogFilter();
    CHECK(filter.deckGroup() == 10);
    CHECK(filter.active());
    const auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, app::AppContext {});
    auto& shell = host->shell();
    CHECK_FALSE(shell.command({"arranger.start", 0}));
    REQUIRE(shell.command({"scene.queue", 1, 2}));
    rig.run(16);
    CHECK(rig.engine.feed().scene == 1);
    CHECK(rig.engine.feed().pattern == 2);
}

TEST_CASE("DriftMix music sort uses numeric tempo and Camelot order", "[driftmix][music]")
{
    using services::library::SongIndex;
    using base::FileOrder;
    const auto a = SongIndex::parse(" 98.50 ", "Am");
    CHECK(a.tempo == 9850);
    CHECK(a.keyName() == "8A");
    CHECK(std::string_view(a.bpmLabel().data()) == "98.5 BPM");
    CHECK(SongIndex::parse("", "C").key == SongIndex::parse("", "8b").key);
    CHECK(SongIndex::parse("", "D minor").keyName() == "7A");
    CHECK(SongIndex::parse("", "F# min").keyName() == "11A");
    CHECK(SongIndex::parse("", "G♭m").keyName() == "11A");
    CHECK(SongIndex::parse("", "1d").keyName() == "8B");
    CHECK(SongIndex::parse("", "1m").keyName() == "8A");
    CHECK(SongIndex::parse("", "6m").keyName() == "1A");
    CHECK(SongIndex::parse("", "12d").keyName() == "7B");
    CHECK(SongIndex::parse("", "0m").key == 0);
    CHECK(SongIndex::parse("", "13d").key == 0);
    CHECK(SongIndex::parse("", "1mix").key == 0);
    const auto wheel = SongIndex::parse("", "1A");
    for (const auto* match : {"1A", "1B", "2A", "12A"})
        CHECK(wheel.compatibleWith(SongIndex::parse("", match).key));
    for (const auto* other : {"", "2B", "3A", "12B"})
        CHECK_FALSE(wheel.compatibleWith(SongIndex::parse("", other).key));
    CHECK_FALSE(base::SongTags{}.compatibleWith(1));
    CHECK(SongIndex::parse("100x", "13A").tempo == 0);
    CHECK(SongIndex::parse("0", "13A").key == 0);
    CHECK(SongIndex::parse("nan", "unknown").tempo == 0);
    CHECK(SongIndex::parse("501", "unknown").tempo == 0);
    app::FileOrderKey dir, low, high, unknown, tie;
    dir.folder = true;
    dir.name = "Z";
    unknown.name = "a";
    low.name = "Track 2";
    low.music = std::make_shared<base::SongTags>(SongIndex::parse("98.50", "2B"));
    high.name = "b";
    high.music = std::make_shared<base::SongTags>(SongIndex::parse("125.25", "10A"));
    tie = low;
    tie.name = "Track 10";
    for (auto order : {FileOrder::BpmUp, FileOrder::BpmDown, FileOrder::KeyUp, FileOrder::KeyDown})
    {
        CHECK(dir.compare(low, order) < 0);
        CHECK(low.compare(tie, order) < 0);
        CHECK(low.compare(unknown, order) < 0);
        CHECK(unknown.compare(high, order) > 0);
        const bool ascending = order == FileOrder::BpmUp || order == FileOrder::KeyUp;
        CHECK((low.compare(high, order) < 0) == ascending);
        CHECK((high.compare(low, order) > 0) == ascending);
    }
}

TEST_CASE("DriftMix estimates all 24 keys under a loud bass and rejects ambiguous audio", "[driftmix][music]")
{
    const auto file = folder("dj-pitch") / "Samples" / "test.wav";
    services::library::SongIndex index;
    constexpr double step = 6.283185307179586 / 44100;
    constexpr std::string_view major[] = {"8B", "3B", "10B", "5B", "12B", "7B", "2B", "9B", "4B", "11B", "6B", "1B"};
    constexpr std::string_view minor[] = {"5A", "12A", "7A", "2A", "9A", "4A", "11A", "6A", "1A", "8A", "3A", "10A"};
    for (int root = 0; root < 12; ++root)
        for (bool isMinor : {false, true})
        {
            CAPTURE(root, isMinor);
            // Detune the whole chord and place a much louder octave below it.
            const double pitch = step * 440 * std::exp2((root - 21 + (isMinor ? 0.3 : -0.3)) / 12);
            const double third = std::exp2((isMinor ? 3.0 : 4.0) / 12);
            const double fifth = std::exp2(7.0 / 12);
            writeSignal(file, 2 * 44100, [=](int i) {
                const double a = pitch * i;
                return 12000 * std::sin(a / 2) + 350 * (std::sin(a) + std::sin(a * third) + std::sin(a * fifth));
            });
            index.clear();
            const auto tags = index.read(file, true);
            CHECK(tags.estimatedKey);
            CHECK(tags.keyName() == (isMinor ? minor[root] : major[root]));
        }

    // The third and fifth harmonics of one note can resemble a major chord.
    writeSignal(file, 3 * 44100, [=](int i) {
        const double a = step * 220 * i;
        return 10000 * std::sin(a) + 5000 * std::sin(2 * a) + 3000 * std::sin(3 * a) + 2000 * std::sin(5 * a);
    });
    index.clear();
    CHECK(index.read(file, true).key == 0);
    writeSignal(file, 6 * 44100, [](int i) {
        const double t = (i % 22050) / 44100.0;
        return 16000 * std::exp(-15 * t) * std::sin(6.283185307 * (69 * t - 2 * std::exp(-38 * t)));
    });
    index.clear();
    CHECK(index.read(file, true).key == 0);
}

TEST_CASE("DriftMix recognizes a sustained triad with a prominent third or a low bass octave", "[driftmix][music]")
{
    const auto file = folder("driftmix-key-inversions") / "Samples" / "inversion.wav";
    for (const int root : {0, 5, 9})
        for (const bool minor : {false, true})
            for (const bool bass : {false, true})
            {
                CAPTURE(root, minor, bass);
                const double step = 6.283185307179586 / 44100 * 220 * std::exp2((root - 9) / 12.0);
                const double third = std::exp2((minor ? 3.0 : 4.0) / 12);
                const double fifth = std::exp2(7.0 / 12);
                writeSignal(file, 4 * 44100, [=](int i) {
                    const double a = step * i;
                    if (bass)
                        return 6100 * std::sin(0.5 * a) + 4600 * std::sin(2 * a) +
                               3900 * std::sin(2 * a * third) + 3000 * std::sin(a * fifth);
                    return 1650 * std::sin(a) + 10800 * std::sin(a * third) + 3000 * std::sin(a * fifth);
                });
                const auto tags = services::library::SongIndex().read(file, true);
                CHECK(tags.estimatedKey);
                CHECK(tags.key == base::SongTags::camelot(root, minor));
            }
}

TEST_CASE("DriftMix separates a quiet third from the harmonics of a loud bass", "[driftmix][music]")
{
    const auto file = folder("dj-key-bass") / "Samples" / "bass.wav";
    services::library::SongIndex index;
    for (int root = 0; root < 12; ++root)
        for (bool minor : {false, true})
        {
            CAPTURE(root, minor);
            const double step = 6.283185307179586 / 44100 * 440 * std::exp2((root - 33.2) / 12);
            const double third = std::exp2((minor ? 3.0 : 4.0) / 12);
            const double fifth = std::exp2(7.0 / 12);
            writeSignal(file, 3 * 44100, [=](int i) {
                const double a = i * step;
                const double bass = 16000 * std::sin(a) + 6200 * std::sin(2 * a) + 4100 * std::sin(3 * a);
                return bass + 830 * (std::sin(2 * a * third) + std::sin(2 * a * fifth));
            });
            index.clear();
            const auto tags = index.read(file, true);
            CHECK(tags.estimatedKey);
            CHECK(tags.key == base::SongTags::camelot(root, minor));
        }
    // A partial below the fifth harmonic is not the tempered major third above it.
    for (const double ratio : {std::exp2(7.0 / 12), 4.96, 5.0, 5.012})
    {
        writeSignal(file, 3 * 44100, [=](int i) {
            const double a = i * 6.283185307179586 * 82.41 / 44100;
            return 16000 * std::sin(a) + 6200 * std::sin(2 * a) + 4100 * std::sin(3 * a) + 900 * std::sin(ratio * a);
        });
        index.clear();
        CHECK(index.read(file, true).key == 0);
    }
    // A pitched kick with bursts of noise still has no major or minor third.
    std::minstd_rand random(7719);
    writeSignal(file, 12 * 44100, [&](int i) {
        const double t = (i % 22050) / 44100.0;
        const double kick = std::exp(-15 * t) * std::sin(6.283185307179586 * (69 * t - 1.4 * std::exp(-48 * t)));
        const double noise = 2.0 * random() / random.max() - 1;
        return 20000 * kick + (1500 + 4500 * std::exp(-25 * std::fmod(t, 0.25))) * noise;
    });
    index.clear();
    CHECK(index.read(file, true).key == 0);
}

TEST_CASE("DriftMix recovers the chord above a repeating off-key kick", "[driftmix][music]")
{
    const auto file = folder("dj-key-kick") / "Samples" / "kick.wav";
    services::library::SongIndex index;
    for (bool minor : {false, true})
    {
        CAPTURE(minor);
        const double third = std::exp2((minor ? 3.0 : 4.0) / 12);
        const double fifth = std::exp2(7.0 / 12);
        writeSignal(file, 4 * 44100, [=](int i) {
            const double t = i * (6.283185307179586 / 44100);
            const double kick = 18000 * std::sin(t * 95) * std::exp(-6.0 * (i % 22050) / 44100);
            const double a = t * 261.625565;
            return kick + 2000 * (std::sin(a) + std::sin(a * third) + std::sin(a * fifth));
        });
        index.clear();
        CHECK(index.read(file, true).key == base::SongTags::camelot(0, minor));
    }
}

TEST_CASE("DriftMix hears a quiet bass chord under a louder pulsing fifth in a short scan", "[driftmix][music]")
{
    const auto file = folder("dj-key-bass-chord") / "Samples" / "chord.wav";
    services::library::SongIndex index;
    for (bool minor : {false, true})
    {
        CAPTURE(minor);
        const double third = std::exp2((minor ? 3.0 : 4.0) / 12);
        const double fifth = std::exp2(7.0 / 12);
        writeSignal(file, 15 * 44100, [=](int i) {
            const double t = i * (6.283185307179586 / 44100);
            const double a = t * 110;
            const double bass = 1750 * (std::sin(a) + 0.84 * std::sin(a * third) + 0.78 * std::sin(a * fifth));
            const double e = 2 * a * fifth;
            return bass + 5000 * (1 + 0.72 * std::sin(4 * t)) * (std::sin(e) + 0.72 * std::sin(e * third));
        });
        index.clear();
        CHECK(index.read(file, true).key == base::SongTags::camelot(9, minor));
    }
}

TEST_CASE("DriftMix hears the sustained chord during gaps in a conflicting bass loop", "[driftmix][music]")
{
    const auto file = folder("dj-key-bass-loop") / "Samples" / "loop.wav";
    services::library::SongIndex index;
    std::atomic<float> progress {0};
    for (bool minor : {false, true})
    {
        CAPTURE(minor);
        const double third = std::exp2((minor ? 3.0 : 4.0) / 12);
        const double other = std::exp2((minor ? 4.0 : 3.0) / 12);
        const double fifth = std::exp2(7.0 / 12);
        writeSignal(file, 60 * 44100, [=](int i) {
            const double t = i * (6.283185307179586 / 44100);
            const double a = t * 261.625565;
            const double chord = 2700 * std::sin(a) + 1850 * std::sin(a * third) + 1600 * std::sin(a * fifth);
            // The low notes suggest the opposite mode for five seconds out of six.
            if (i / 44100 % 6 == 5)
                return chord;
            return chord + 10500 * (1 + 0.72 * std::sin(t * 4)) * std::sin(a / 2) + 5200 * std::sin(a * other / 2);
        });
        const auto tags = index.analyze(file, "$Lib/Samples/loop.wav", nullptr, progress, {});
        REQUIRE(tags);
        CHECK(tags.value().key == base::SongTags::camelot(0, minor));
    }
}

TEST_CASE("DriftMix favors the sustained minor chord after a relative major intro", "[driftmix][music]")
{
    const auto file = folder("dj-key-intro") / "Samples" / "intro.wav";
    services::library::SongIndex index;
    writeSignal(file, 8 * 44100, [](int i) {
        const double a = i * (6.283185307179586 / 44100);
        const double voice = i < 3 * 44100 ? 392.0 : 220.0;
        return 5000 * (std::sin(a * 261.63) + std::sin(a * 329.63) + std::sin(a * voice));
    });
    CHECK(index.read(file, true).keyName() == "8A");
}

TEST_CASE("DriftMix checks a long song past a held opening chord during full analysis", "[driftmix][music]")
{
    const auto file = folder("driftmix-full-intro") / "Samples" / "long.wav";
    writeSignal(file, 96 * 44100, [](int i) {
        const double a = i * 6.283185307179586 / 44100;
        if (i < 16 * 44100)
            return 5000 * (std::sin(a * 261.63) + std::sin(a * 329.63) + std::sin(a * 392.0));
        return 5000 * (std::sin(a * 220.0) + std::sin(a * 261.63) + std::sin(a * 329.63));
    });
    services::library::SongIndex index;
    std::atomic<float> progress {0};
    const auto tags = index.analyze(file, "$Lib/Samples/long.wav", nullptr, progress, {});
    REQUIRE(tags);
    CHECK(tags.value().estimatedKey);
    CHECK(tags.value().keyName() == "8A");
    CHECK(progress.load() == 1.0f);
}

TEST_CASE("DriftMix checks beyond a sparse opening and keeps the intro if the next section is silent", "[driftmix][music]")
{
    const auto root = folder("driftmix-key-excerpt");
    for (const bool inIntro : {false, true})
    {
        CAPTURE(inIntro);
        const auto file = root / "Samples" / (inIntro ? "early.wav" : "late.wav");
        // Either the only chord starts beyond the 24-second sequential
        // budget, or it occupies just a third of the opening scan.
        writeSignal(file, 100 * 44100, [=](int i) {
            if (inIntro ? i >= 5 * 44100 : (i < 25 * 44100 || i >= 31 * 44100))
                return 0.0;
            const double a = i * 6.283185307179586 / 44100;
            return 4800 * (std::sin(a * 261.63) + std::sin(a * 329.63) + std::sin(a * 392.0));
        });
        tagTone(file, 1, false); // tempo only
        auto load = std::make_shared<services::library::AnalysisLoad>();
        services::library::SongIndex index(load);
        int calls = 0;
        // Interrupt during the later section (2048 frames per read).
        const auto partial = index.read(file, true, [&] {
            if (++calls == 360)
                load->preview = true;
            return false;
        });
        REQUIRE(index.held());
        CHECK_FALSE(partial.checked);
        load->preview = false;
        const auto result = index.read(file, true);
        CHECK(result.checked);
        CHECK(result.tempo == 12400);
        CHECK_FALSE(result.estimatedTempo);
        CHECK(result.estimatedKey);
        CHECK(result.keyName() == "8B");
    }
}

TEST_CASE("DriftMix distinguishes a rival tonic from diffuse opening votes", "[driftmix][music]")
{
    using services::library::detail::OpeningVote;
    using services::library::detail::openingWinner;
    std::array<float, 24> scores {};
    CHECK(openingWinner(scores, 0).key == 0);
    scores[23] = 0.80f;
    CHECK(openingWinner(scores, 1).support == OpeningVote::Decisive);
    scores[0] = 0.32f;
    CHECK(openingWinner(scores, 1).support == OpeningVote::Strong);
    scores[0] = scores[1] = scores[2] = scores[3] = 0.25f;
    CHECK(openingWinner(scores, 1).key == base::SongTags::camelot(11, true));
    CHECK(openingWinner(scores, 1).support == OpeningVote::ClearPeak);
    // Same residual energy concentrated in a single rival.
    scores[0] = 0.50f;
    scores[1] = scores[2] = scores[3] = 0;
    CHECK(openingWinner(scores, 1).key == 0);
    scores[0] = 0;
    CHECK(openingWinner(scores, 2).key == 0);
    // Keep a softer winner available for comparison with the chord.
    scores[23] = 0.65f;
    scores[0] = 0.31f;
    scores[1] = -0.20f;
    CHECK(openingWinner(scores, 1).key == base::SongTags::camelot(11, true));
    CHECK(openingWinner(scores, 1).support == OpeningVote::ClearPeak);
    scores[23] = 0.62f;
    CHECK(openingWinner(scores, 1).support == OpeningVote::Weak);
    CHECK(openingWinner(scores, 1).key == base::SongTags::camelot(11, true));
    scores[23] = 0.65f;
    scores[0] = 0.33f;
    CHECK(openingWinner(scores, 1).key == 0);
    scores[0] = std::numeric_limits<float>::quiet_NaN();
    CHECK(openingWinner(scores, 1).key == 0);
    scores[0] = scores[1] = scores[2] = 0.35f;
    CHECK(openingWinner(scores, 1).key == 0);
}

TEST_CASE("DriftMix follows a bass change only with support beyond one note", "[driftmix][music]")
{
    using namespace services::library::detail;
    for (int root = 0; root < 12; ++root)
    {
        for (int step : {-1, 1})
        {
            CAPTURE(root, step);
            const auto shifted = (root + step + 12) % 12;
            PitchClasses low {}, high {};
            low[shifted] = 100;
            CHECK(bassChange(root, low, high) == 0);
            high[shifted] = 1;
            CHECK(bassChange(root, low, high) == 0);
            // A quiet upper octave can corroborate a move across B/C.
            low[(shifted + 10) % 12] = 100;
            low[(shifted + 3) % 12] = 100;
            low[(shifted + 7) % 12] = 100;
            high[(shifted + 10) % 12] = 1;
            high[(shifted + 3) % 12] = 1;
            high[(shifted + 7) % 12] = 1;
            CHECK(bassChange(root, low, high) == base::SongTags::camelot(shifted, true));
            CHECK(bassChange(shifted, low, high) == 0);
            high.fill(1);
            low.fill(1);
            CHECK(bassChange(root, low, high) == 0);
        }
    }
}

TEST_CASE("DriftMix rotates the opening vote with the chord and abstains on flat bands", "[driftmix][music]")
{
    using namespace services::library::detail;
    PitchClasses empty {}, chord {};
    OpeningBands bands;
    bands.fill(&chord);
    CHECK(openingKey(bands).key == 0);
    chord.fill(1);
    CHECK(openingKey(bands).key == 0);
    // A minor triad in all but the bass and low mids. Its transpositions
    // must have identical support even as the fifth wraps past B.
    bands[2] = bands[9] = &empty;
    for (int root = 0; root < 12; ++root)
    {
        CAPTURE(root);
        chord = {};
        chord[root] = 10;
        chord[(root + 3) % 12] = 8;
        chord[(root + 7) % 12] = 6;
        CHECK(openingKey(bands).key == base::SongTags::camelot(root, true));
    }
}

TEST_CASE("DriftMix separates a quiet chord tone from noise around one note", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-voices") / "Samples";
    for (const bool noise : {false, true})
    {
        CAPTURE(noise);
        const auto file = dir / (noise ? "single.wav" : "quiet.wav");
        std::uint32_t state = 1;
        writeSignal(file, 92 * 44100, [&](int i) {
            if (i >= 32 * 44100)
                return 0.0;
            const double t = i * 6.283185307179586 / 44100;
            if (noise)
            {
                state = 1664525u * state + 1013904223u;
                return 4700 * std::sin(220 * t) + 2200 * (state / 2147483648.0 - 1.0) +
                       14000 * std::sin(53 * t) * std::exp(-10 * std::fmod(t, 3.141592653589793));
            }
            const double pulse = i % 22050 < 11025 ? 1.0 : 0.25;
            return 6000 * (std::sin(261.63 * t) + 0.45 * std::sin(220 * t) + 0.15 * pulse * std::sin(329.63 * t));
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.checked);
        CHECK(tags.tempo == 12400);
        CHECK(tags.estimatedKey == ! noise);
        CHECK(tags.keyName() == (noise ? "" : "8A"));
    }
}


TEST_CASE("DriftMix checks beyond a held chord at different starting positions", "[driftmix][music]")
{
    const auto file = folder("driftmix-key-position") / "Samples" / "held.wav";
    for (const int offset : {0, 5333, 10667, 16333})
    {
        CAPTURE(offset);
        // A single E minor chord can agree across all bands. The rest of
        // the excerpt is in B minor. Vary the transition within an FFT window.
        writeSignal(file, 100 * 44100, [=](int i) {
            if (i >= 32 * 44100)
                return 0.0;
            const int j = i + offset;
            const double t = j * 6.283185307179586 / 44100;
            if (j < 15 * 44100)
                return 4800 * (std::sin(t * 329.628) + 0.84 * std::sin(t * 392.0) + 0.78 * std::sin(t * 493.883));
            return 5100 * (std::sin(t * 246.942) + 0.80 * std::sin(t * 293.665) + 0.70 * std::sin(t * 369.994));
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == "10A");
        CHECK(tags.tempo == 12400);
        CHECK_FALSE(tags.estimatedTempo);
    }
}

TEST_CASE("DriftMix keeps a recurring chord across gaps in a short scan", "[driftmix][music]")
{
    const auto file = folder("driftmix-key-gaps") / "Samples" / "gaps.wav";
    for (const int offset : {0, 1709, 5851, 9343})
    {
        CAPTURE(offset);
        // Fifteen A major stabs separated by rests. A brief D minor
        // passage at the quarter mark should not displace the repeated chord.
        writeSignal(file, 100 * 44100, [=](int i) {
            const int j = i + offset;
            const double t = j * 6.283185307179586 / 44100;
            if (j < 15 * 44100 && j % 44100 < 22050)
            {
                const double third = 220.0 * 1.25992105;
                return 4900 * (std::sin(220.0 * t) + 0.9 * std::sin(third * t) +
                               0.8 * std::sin(220.0 * 1.498307 * t) + 0.45 * std::sin(440.0 * t) +
                               0.3 * std::sin(2 * third * t));
            }
            if (j >= 24 * 44100 && j < 29 * 44100)
                return 4900 * (std::sin(146.832 * t) + 0.9 * std::sin(174.614 * t) + 0.8 * std::sin(220.0 * t));
            return 0.0;
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.checked);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == "11B");
        CHECK(tags.tempo == 12400);
        CHECK_FALSE(tags.estimatedTempo);
    }
}

TEST_CASE("DriftMix weighs the quieter note that separates relative keys in a long intro", "[driftmix][music]")
{
    const auto root = folder("driftmix-key-relative");
    for (const bool minor : {false, true})
    {
        CAPTURE(minor);
        const auto file = root / "Samples" / (minor ? "minor.wav" : "major.wav");
        // C and E dominate both versions. A below them completes A minor,
        // whereas G above them completes C major.
        writeSignal(file, 92 * 44100, [=](int i) {
            if (i >= 15 * 44100)
                return 0.0;
            const double a = i * 6.283185307179586 / 44100;
            return 6000 * (std::sin(a * 261.63) + 0.90 * std::sin(a * 329.63) +
                           0.45 * std::sin(a * (minor ? 220.0 : 392.0)));
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.keyName() == (minor ? "8A" : "8B"));
        CHECK(tags.estimatedKey);
        CHECK(tags.tempo == 12400);
        CHECK_FALSE(tags.estimatedTempo);
    }
}

TEST_CASE("DriftMix uses quieter scale notes below a loud third in a long intro", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-phrase") / "Samples";
    for (const bool minor : {false, true})
    {
        CAPTURE(minor);
        const auto file = dir / (minor ? "minor.wav" : "major.wav");
        // The third is the strongest pitch in both mixtures. Its relative
        // major can win a chord comparison in the minor case.
        writeSignal(file, 92 * 44100, [=](int i) {
            if (i >= 24 * 44100)
                return 0.0;
            const double a = 261.6255653 * 6.283185307179586 * i / 44100;
            const auto pitch = [a](int semitones) { return std::sin(a * std::exp2(semitones / 12.0)); };
            return 3600 * (pitch(0) + 1.4 * pitch(minor ? 3 : 4) + 0.85 * pitch(7) +
                           0.58 * pitch(2) + 0.63 * pitch(5) + 0.52 * pitch(minor ? 8 : 9) +
                           0.49 * pitch(minor ? 10 : 11));
        });
        if (minor)
            tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.checked);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == (minor ? "5A" : "8B"));
        if (minor)
        {
            CHECK(tags.tempo == 12400);
            CHECK_FALSE(tags.estimatedTempo);
        }
    }
}

TEST_CASE("DriftMix keeps a minor scale with a prominent third and no bass", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-minor-no-bass") / "Samples";
    constexpr int rate = 8000;
    for (const int root : {7, 8})
    {
        CAPTURE(root);
        const double hz = 261.6255653 * std::exp2(root / 12.0);
        const auto file = dir / (root == 7 ? "g.wav" : "ab.wav");
        // Repeat the same high-register mixture at a low sample rate.
        // A strong third makes the relative major sound plausible.
        writeSignal(file, 100 * rate, [=](int i) {
            const double a = hz * (i % (2 * rate)) * 6.283185307179586 / rate;
            const auto pitch = [a](int n) { return std::sin(a * std::exp2(n / 12.0)); };
            return 3600 * (pitch(0) + 0.85 * pitch(7) + 1.4 * pitch(3) + 0.58 * pitch(2) +
                           0.63 * pitch(5) + 0.52 * pitch(8) + 0.49 * pitch(10));
        }, rate);
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.tempo == 12400);
        CHECK(tags.estimatedKey);
        CHECK(tags.key == base::SongTags::camelot(root, true));
    }
}

TEST_CASE("DriftMix checks a bright intro against a later chord and survives a preview hold", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-bright") / "Samples";
    for (bool silent : {false, true})
    {
        CAPTURE(silent);
        const auto file = dir / (silent ? "silent.wav" : "chord.wav");
        writeSignal(file, 100 * 44100, [=](int i) {
            if (i < 15 * 44100)
            {
                const double d = 261.6255653 * std::exp2(2.0 / 12.0) * i * 6.283185307179586 / 44100;
                const auto pitch = [d](int n) { return std::sin(d * std::exp2(n / 12.0)); };
                return 4200 * (1.2 * pitch(0) + 0.99 * pitch(7) + 0.94 * pitch(4) +
                               0.35 * pitch(2) + 0.32 * pitch(8) + 0.36 * pitch(10));
            }
            if (silent || i < 50 * 44100 || i >= 60 * 44100)
                return 0.0;
            const double a = 110.0 * (i - 50 * 44100) * 6.283185307179586 / 44100;
            return 5000 * (std::sin(a) + 0.93 * std::sin(a * std::exp2(3.0 / 12.0)) +
                           0.81 * std::sin(a * std::exp2(7.0 / 12.0)));
        });
        tagTone(file, 1, false);
        auto load = std::make_shared<services::library::AnalysisLoad>();
        services::library::SongIndex index(load);
        int calls = 0;
        const auto partial = index.read(file, true, [&] {
            if (++calls == 360)
                load->preview = true;
            return false;
        });
        REQUIRE(index.held());
        CHECK_FALSE(partial.checked);
        load->preview = false;
        const auto tags = index.read(file, true);
        CHECK(tags.tempo == 12400);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == (silent ? "10B" : "8A"));
    }
}

TEST_CASE("DriftMix keeps the sustained low chord under quieter scale tones", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-registers") / "Samples";
    for (const bool minor : {false, true})
    {
        CAPTURE(minor);
        const auto file = dir / (minor ? "minor.wav" : "major.wav");
        // Keep the complete F sharp triad below 300 Hz when softer
        // notes in the next octave suggest the relative key.
        writeSignal(file, 92 * 44100, [minor](int i) {
            if (i >= 15 * 44100)
                return 0.0;
            const double a = 184.997211 * 6.283185307179586 * i / 44100;
            const auto pitch = [a](int semitones) { return std::sin(a * std::exp2(semitones / 12.0)); };
            return 4300 * (pitch(0) + 0.82 * pitch(minor ? 3 : 4) + 0.80 * pitch(7) +
                           0.5 * (pitch(14) + pitch(21) + (minor ? pitch(22) + pitch(17) : pitch(23))));
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == (minor ? "11A" : "2B"));
        CHECK(tags.tempo == 12400);
        CHECK_FALSE(tags.estimatedTempo);
    }
}

TEST_CASE("DriftMix checks the chord below a loud fifth in a short scan", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-dominant") / "Samples";
    for (const bool lowerChord : {false, true})
    {
        CAPTURE(lowerChord);
        const auto file = dir / (lowerChord ? "layered.wav" : "plain.wav");
        writeSignal(file, 92 * 44100, [=](int i) {
            if (i >= 15 * 44100)
                return 0.0;
            const double t = i * 6.283185307179586 / 44100;
            // The high F# minor chord stays louder in both mixes.
            const double high = 1.4 * std::sin(t * 739.989) + 1.2 * std::sin(t * 880) +
                                0.9 * std::sin(t * 1108.731);
            if (! lowerChord)
                return 2300 * high;
            // B and D now recur in two registers over a quieter B minor chord.
            const double low = std::sin(t * 246.942) + 0.9 * std::sin(t * 293.665) + 0.8 * std::sin(t * 184.997);
            return 2300 * (high + std::sin(t * 493.883) + 0.9 * std::sin(t * 587.330) + 0.4 * low);
        });
        tagTone(file, 1, false);
        const auto tags = services::library::SongIndex().read(file, true);
        CHECK(tags.estimatedKey);
        CHECK(tags.keyName() == (lowerChord ? "10A" : "11A"));
        CHECK(tags.tempo == 12400);
        CHECK_FALSE(tags.estimatedTempo);
    }
}

TEST_CASE("DriftMix keeps a sustained bass root below a loud upper fifth at different starts", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-upper-fifth") / "Samples";
    constexpr int rate = 44100;
    for (const bool minor : {false, true})
    {
        for (const int offset : {0, 5489})
        {
            CAPTURE(minor, offset);
            const auto file = dir / ((minor ? "minor-" : "major-") + std::to_string(offset) + ".wav");
            // G and D remain in the bass while the high D is louder than
            // the third. A and C make a competing interpretation plausible.
            const double hz = 110 * std::exp2(-2.0 / 12);
            writeSignal(file, 100 * rate, [=](int i) {
                if (i >= 24 * rate)
                    return 0.0;
                const double a = (i % (2 * rate) + offset) * 6.283185307179586 * hz / rate;
                const auto pitch = [a](int n) { return std::sin(a * std::exp2(n / 12.0)); };
                const double bass = pitch(0) + 0.8 * pitch(7) + 0.30 * pitch(-12);
                const double treble = 0.9 * pitch(minor ? 27 : 28) + 1.6 * pitch(31);
                return 3300 * (bass + treble + (0.45 * pitch(26) + 0.35 * pitch(29)));
            });
            tagTone(file, 1, false);
            const auto tags = services::library::SongIndex().read(file, true);
            CHECK(tags.estimatedKey);
            CHECK(tags.key == base::SongTags::camelot(7, minor));
            CHECK(tags.tempo == 12400);
            CHECK_FALSE(tags.estimatedTempo);
        }
    }
}

TEST_CASE("DriftMix keeps the minor tonic under a loud fourth in a partial intro", "[driftmix][music]")
{
    const auto dir = folder("driftmix-key-fourth") / "Samples";
    constexpr int rate = 44100;
    for (int root : {0, 5, 9})
        for (int offset : {0, 5489})
        {
            CAPTURE(root, offset);
            const auto file = dir / (std::to_string(root) + "-" + std::to_string(offset) + ".wav");
            const double hz = 440 * std::exp2((root - 9) / 12.0);
            // The fourth is louder than any of the triad notes. Leave
            // a gap so the second checkpoint hears only a partial phrase.
            writeSignal(file, 100 * rate, [=](int i) {
                if (i >= 10 * rate)
                    return 0.0;
                const double a = (i % (2 * rate) + offset) * 6.283185307179586 * hz / rate;
                const auto pitch = [a](int n) { return std::sin(a * std::exp2(n / 12.0)); };
                return 4100 * (pitch(0) + 0.74 * pitch(3) + 1.7 * pitch(5) + 0.88 * pitch(7));
            });
            tagTone(file, 1, false);
            const auto tags = services::library::SongIndex().read(file, true);
            CHECK(tags.estimatedKey);
            CHECK(tags.key == base::SongTags::camelot(root, true));
            CHECK(tags.tempo == 12400);
            CHECK_FALSE(tags.estimatedTempo);
        }
}

TEST_CASE("DriftMix analyses missing tags once and invalidates replaced files", "[driftmix][music]")
{
    const auto samples = folder("dj-index") / "Samples";
    const auto song = samples / "one.wav";
    services::library::SongIndex index;
    tagTone(song, 0);
    const auto fields = services::library::readSongInfo(song, false);
    CHECK(fields.pixels.empty());
    CHECK(fields.title.empty());
    CHECK(fields.key == "8A");
    const auto tagged = index.read(song, true);
    CHECK(tagged.keyName() == "8A");
    CHECK(tagged.tempo == 12200);
    CHECK_FALSE(tagged.estimatedTempo);
    CHECK_FALSE(tagged.estimatedKey);
    // A single C major chord gated twice a second.
    constexpr int frames = 44100 * 16;
    writeSignal(song, frames, [](int i) {
        const double t = 6.283185307 * i / 44100;
        const double signal = std::sin(t * 261.63) + std::sin(t * 329.63) + std::sin(t * 392.0);
        return (i % 22050 < 16000 ? 7000 : 0) * signal;
    });
    CHECK_FALSE(index.read(song, false).complete());
    int calls = 0;
    CHECK_FALSE(index.read(song, true, [&calls] { return ++calls >= 5; }).complete());
    CHECK_FALSE(index.read(song, false).complete());
    const auto measured = index.read(song, true);
    CHECK(measured.estimatedKey);
    CHECK(measured.keyName() == "8B");
    CHECK(measured.estimatedTempo);
    CAPTURE(measured.tempo);
    CHECK(std::abs(int(measured.tempo) - 12000) <= 50);
    CHECK(index.read(song, false).checked);
    index.clear();
    CHECK_FALSE(index.read(song, false).complete());
    tagTone(song, 1, false);
    const auto tempoOnly = index.read(song, true);
    CHECK(tempoOnly.tempo == 12400);
    CHECK_FALSE(tempoOnly.estimatedTempo);
    CHECK(tempoOnly.estimatedKey);
    CHECK(tempoOnly.keyName() == "8B");
    writeTone(song, 44100 * 4, 0);
    const auto silent = index.read(song, true);
    CHECK(silent.complete());
    CHECK(silent.tempo == 0);
    CHECK(silent.key == 0);
    CHECK(index.read(samples / "broken.wav", true).complete());
}

TEST_CASE("DriftMix intro cues follow the finished scan and respect deck edits", "[driftmix][music][deck]")
{
    Rig rig("driftmix-intro-cues");
    const auto song = rig.lib / "Samples" / "intro.wav";
    constexpr int first = 13230, full = first + 16 * 22050;
    writeSignal(song, 44100 * 26, [](int i) {
        if (i < first)
            return 0.0;
        const int beat = (i - first) / 22050;
        const double t = ((i - first) % 22050) / 44100.0;
        const double tick = 4200 * std::sin(6.283185307 * t * 580) * std::exp(-32 * t);
        const double kick = (beat % 4 == 0 ? 24500 : 16000) * std::sin(6.283185307 * t * 72) * std::exp(-14 * t);
        return tick + (i >= full ? kick : 0);
    });
    auto* store = rig.decks->songs();
    services::library::SongIndex index;
    std::atomic<float> progress {0};
    const auto analyze = [&] { return index.analyze(song, "$Lib/Samples/intro.wav", store, progress, {}); };
    SECTION("BROWSE prepares the two pads before loading")
    {
        REQUIRE(analyze());
        const auto songs = store->list();
        REQUIRE(songs.size() == 1);
        const auto& data = songs.front().data;
        REQUIRE(data.markers.first == Catch::Approx(first).margin(530));
        REQUIRE(data.markers.full == Catch::Approx(full).margin(530));
        CHECK(data.hotCues[0] == data.markers.first);
        CHECK(data.hotCues[1] == data.markers.full);
    }
    SECTION("a fresh deck adds them once, after the final grid")
    {
        REQUIRE(store->list().empty());
    }
    rig.decks->load(0, 0, song, {});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.wait([&] { return rig.status(0).analysed; }));
    rig.run(1);
    const auto& deck = rig.track(0, 0).deck;
    REQUIRE(deck.hotCues.size() == 2);
    CHECK(deck.cue == 0);
    CHECK(deck.hotCues[0].pad == 0);
    CHECK(deck.hotCues[0].frame == Catch::Approx(first).margin(530));
    CHECK(deck.hotCues[1].pad == 1);
    CHECK(deck.hotCues[1].frame == Catch::Approx(full).margin(530));
    CHECK_FALSE(rig.status(0).playing);
    rig.decks->hotCue(0, 0, 1);
    REQUIRE(rig.wait([&] { return rig.status(0).playing && ! rig.status(0).waiting; }));
    CHECK(rig.status(0).position == Catch::Approx(full).margin(2048));
    rig.decks->setPlaying(0, 0, false);
    REQUIRE(rig.wait([&] { return ! rig.status(0).playing; }));
    rig.decks->clearHotCue(0, 0, 0);
    rig.decks->clearHotCue(0, 0, 1);
    rig.run(2);
    rig.decks->seek(0, 0, 90000);
    REQUIRE(rig.wait([&] { return rig.status(0).position == 90000 && ! rig.status(0).waiting; }));
    rig.decks->hotCue(0, 0, 0);
    REQUIRE(rig.wait([&] { return rig.track(0, 0).deck.hotCues.size() == 1; }));
    const auto edited = rig.track(0, 0).deck.hotCues;
    REQUIRE(edited.front().frame > first + 22050);
    rig.run(75);
    rig.samples.workers().drain();
    REQUIRE(analyze());
    const auto saved = store->read(rig.track(0, 0).deck.song);
    REQUIRE(saved);
    CHECK(saved->hotCues[0] == edited.front().frame);
    CHECK(saved->hotCues[1] == services::decks::SongData::kNoCue);
    CHECK(saved->markers.full == Catch::Approx(full).margin(530));
    rig.decks->load(0, 1, song, {});
    REQUIRE(rig.ready(1));
    CHECK(rig.track(0, 1).deck.hotCues == edited);
}

TEST_CASE("DriftMix manual song analysis hears past the intro and preserves DJ edits", "[driftmix][music]")
{
    const auto root = folder("driftmix-offline-analysis");
    const auto song = root / "Samples" / "late.wav";
    writeSignal(song, 44100 * 43, [](int i) {
        const double t = 6.283185307 * i / 44100;
        return (i >= 44100 * 25 && i % 22050 < 16000 ? 7000 : 0) *
               (std::sin(t * 261.63) + std::sin(t * 329.63) + std::sin(t * 392.0));
    });
    services::library::SongIndex index;
    services::decks::SongStore store(root / "Songs");
    const auto bytes = fs::file_size(song);
    const auto stamp = fs::last_write_time(song);
    CHECK_FALSE(index.read(song, true).key);
    std::atomic<float> progress {0};
    const std::string alias = "$Lib/Samples/late.wav";
    CHECK_FALSE(index.analyze(song, alias, &store, progress, [&] { return progress.load() > 0.1f; }));
    CHECK(store.list().empty());
    CHECK_FALSE(index.read(song, false).key);
    const auto full = index.analyze(song, alias, &store, progress, {});
    REQUIRE(full);
    CHECK(progress.load() == 1.0f);
    CHECK(full->keyName() == "8B");
    CHECK(index.read(song, false) == full.value());
    const auto records = store.list();
    REQUIRE(records.size() == 1);
    const auto id = records.front().song;
    auto data = records.front().data;
    CHECK(data.analysed);
    CHECK(data.music == full.value());
    CHECK(data.frames == 44100 * 43);
    dsp::SongPeaks peaks(data.frames, data.framesPerColumn);
    REQUIRE(store.readWave(id, peaks));
    CHECK(peaks.knows(0));
    CHECK(peaks.knows(peaks.count() - 2));
    data.cue = 8333;
    data.hotCues[2] = 112233;
    data.beatOne = 13648;
    REQUIRE(store.write(id, data, nullptr, store.turn()));
    // Mark both sidecars with an old timestamp to catch redundant rewrites even on FAT.
    const auto songFile = root / "Songs" / (id.substr(5) + ".song");
    const auto waveFile = root / "Songs" / (id.substr(5) + ".wave");
    fs::last_write_time(songFile, stamp - std::chrono::hours(1));
    fs::last_write_time(waveFile, stamp - std::chrono::hours(1));
    const auto beforeSong = fs::last_write_time(songFile);
    const auto beforeWave = fs::last_write_time(waveFile);
    REQUIRE(index.analyze(song, alias, &store, progress, {}));
    CHECK((fs::last_write_time(songFile) == beforeSong));
    CHECK((fs::last_write_time(waveFile) == beforeWave));
    const auto again = store.read(id);
    REQUIRE(again);
    CHECK(again->cue == data.cue);
    CHECK(again->hotCues == data.hotCues);
    CHECK(again->beatOne == data.beatOne);
    CHECK(fs::file_size(song) == bytes);
    CHECK((fs::last_write_time(song) == stamp));
    std::ofstream(songFile, std::ios::trunc) << "unreadable";
    CHECK_FALSE(index.analyze(song, alias, &store, progress, {}));
    CHECK(fs::file_size(songFile) == 10);
    CHECK((fs::last_write_time(waveFile) == beforeWave));
}

TEST_CASE("DriftMix reads a saved song analysis back after a restart, wherever the song is", "[driftmix][music]")
{
    const auto root = folder("driftmix-saved-analysis");
    const auto song = root / "Samples" / "late.wav";
    // Silent for longer than the browser's own estimate listens: only the full analysis knows this song.
    writeSignal(song, 44100 * 43, [](int i) {
        const double t = 6.283185307 * i / 44100;
        return (i >= 44100 * 25 && i % 22050 < 16000 ? 7000 : 0) *
               (std::sin(t * 261.63) + std::sin(t * 329.63) + std::sin(t * 392.0));
    });
    const auto store = std::make_shared<services::decks::SongStore>(root / "Songs");
    std::atomic<float> progress {0};
    base::SongTags full;
    {
        services::library::SongIndex index;
        const auto done = index.analyze(song, "$Lib/Samples/late.wav", store.get(), progress, {});
        REQUIRE(done);
        full = done.value();
        REQUIRE(full.keyName() == "8B");
        REQUIRE(full.tempo != 0);
    }
    const auto moved = root / "Samples" / "renamed.wav";
    fs::rename(song, moved);
    {
        services::library::SongIndex index; // a restart
        index.setStore(store);
        CHECK_FALSE(index.read(moved, false).complete()); // the quick look at the tags asks nobody
        CHECK(index.read(moved, true) == full);
        CHECK(index.read(moved, false) == full);
        // Another song of that length has no part in it.
        writeTone(song, 44100 * 43, 0);
        CHECK(index.read(song, true).key == 0);
    }
    {
        services::library::SongIndex index; // … and none of the store
        CHECK(index.read(moved, true).key == 0);
    }
    // Cues saved from a deck leave it, and what was forgotten in SONG DATA is estimated again.
    const auto id = store->list().front().song;
    auto data = *store->read(id);
    data.music = {};
    data.cue = 4410;
    REQUIRE(store->write(id, data, nullptr, store->turn()));
    {
        services::library::SongIndex index;
        index.setStore(store);
        CHECK(index.read(moved, true) == full);
    }
    store->remove(id);
    services::library::SongIndex index;
    index.setStore(store);
    CHECK(index.read(moved, true).key == 0);
}

TEST_CASE("DriftMix refreshes an old key without losing the tempo, waveform or cues", "[driftmix][music]")
{
    const auto root = folder("driftmix-key-refresh");
    const auto file = root / "Samples" / "chord.wav";
    writeSignal(file, 4 * 44100, [](int i) {
        const double a = i * 6.283185307179586 / 44100;
        return 4800 * (std::sin(a * 261.63) + std::sin(a * 329.63) + std::sin(a * 392.0));
    });
    const auto store = std::make_shared<services::decks::SongStore>(root / "Songs");
    services::library::SongIndex index;
    index.setStore(store);
    std::atomic<float> progress {0};
    const auto analyze = [&] { return index.analyze(file, "$Lib/Samples/chord.wav", store.get(), progress, {}); };
    REQUIRE(analyze());
    const auto id = store->list().at(0).song;
    const auto record = root / "Songs" / (id.substr(5) + ".song");
    const auto wave = root / "Songs" / (id.substr(5) + ".wave");
    const auto before = fs::last_write_time(wave);
    // Existing song record with a good tempo and an obsolete key.
    std::ifstream in(record);
    std::string line, old;
    while (std::getline(in, line))
        if (! line.starts_with("key-version ") && ! line.starts_with("music "))
            old += line + "\n";
    in.close();
    std::ofstream(record) << old << "key-version 4\nmusic 12600 5\n";
    auto data = store->read(id);
    REQUIRE(data);
    REQUIRE(data->analysed);
    CHECK_FALSE(data->music.checked);
    CHECK(data->music.key == 0);
    data->hotCues[1] = 17500;
    data->beatOne = 12000;
    data->grid = {21000.0, 12000.0};
    REQUIRE(store->write(id, *data, nullptr, store->turn()));
    index.clear();
    const auto refreshed = index.read(file, true);
    CHECK(refreshed.tempo == 12600);
    CHECK(refreshed.keyName() == "8B");
    const auto cached = store->read(id);
    REQUIRE(cached);
    CHECK_FALSE(cached->music.checked);
    CHECK(cached->music.tempo == 12600);
    CHECK(cached->grid == data->grid);
    // A full ANALYZE recomputes the tempo and grid and keeps manual edits.
    REQUIRE(analyze());
    const auto saved = store->read(id);
    REQUIRE(saved);
    CHECK(saved->music.checked);
    CHECK(saved->music.keyName() == "8B");
    CHECK(saved->hotCues[1] == 17500);
    CHECK(saved->beatOne == 12000);
    CHECK(fs::last_write_time(wave) == before);
}

TEST_CASE("DriftMix keeps the BPM and key tags of a file over its saved analysis", "[driftmix][music]")
{
    const auto root = folder("driftmix-saved-tags");
    const auto song = root / "Samples" / "tagged.wav";
    writeTone(song, 44100 * 30, 440);
    tagTone(song, 1, false); // a BPM tag, no key
    const auto store = std::make_shared<services::decks::SongStore>(root / "Songs");
    std::atomic<float> progress {0};
    services::library::SongIndex first;
    const auto done = first.analyze(song, "$Lib/Samples/tagged.wav", store.get(), progress, {});
    REQUIRE(done);
    const auto id = store->list().front().song;
    auto data = *store->read(id);
    data.music = {.tempo = 9000, .key = 5, .estimatedTempo = true, .estimatedKey = true, .checked = true};
    REQUIRE(store->write(id, data, nullptr, store->turn()));
    services::library::SongIndex index;
    index.setStore(store);
    const auto tags = index.read(song, true);
    CHECK(tags.tempo == 12400);
    CHECK_FALSE(tags.estimatedTempo);
    CHECK(tags.key == 5);
    CHECK(tags.estimatedKey);

    // A PLAYS sort can identify a moved song before the regular tag lookup.
    const auto moved = root / "Samples" / "moved.wav";
    fs::rename(song, moved);
    const auto stamp = services::library::DriveIndex::key(moved);
    REQUIRE(index.restoreHistory(moved, stamp, {}));
    const auto sorted = index.read(moved, false);
    CHECK(sorted.tempo == 12400);
    CHECK_FALSE(sorted.estimatedTempo);
    CHECK(sorted.key == 5);
    CHECK(sorted.estimatedKey);

    // A fresh full scan of the sustained tone can't measure a key.
    // Keep the stored one in both the result and the new index entry.
    const auto again = root / "Samples" / "again.wav";
    fs::rename(moved, again);
    const auto scanned = index.analyze(again, "$Lib/Samples/again.wav", store.get(), progress, {});
    REQUIRE(scanned);
    CHECK(scanned.value().tempo == 12400);
    CHECK(scanned.value().key == 5);
    CHECK(index.read(again, false).key == 5);
}

TEST_CASE("DriftMix can park a song, play a sample and switch the channel back", "[driftmix][channel-source]")
{
    Rig rig("driftmix-source");
    rig.project({{0, "one"}, {1, "two"}});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.ready(1));
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = host->shell();
    const auto scope = shell.state().trackScope(1);
    const auto source = [&](model::TrackType type) {
        shell.values().set("track.type", scope, static_cast<float>(type));
        rig.run(8);
        CHECK(rig.track(0, 0).type == type);
        CHECK(rig.engine.engine().router().settings(0, 0).type == type);
    };
    double now = 1000;
    const auto mute = [&] {
        using C = hal::Control;
        using K = hal::ControlEvent::Kind;
        host->control({K::Press, C::PadModeMute, 1}, ++now);
        host->control({K::Press, C::Pad1, 100}, ++now);
        host->control({K::Release, C::Pad1, 0}, ++now);
        host->control({K::Release, C::PadModeMute, 0}, ++now);
        rig.run(2);
    };
    source(model::TrackType::Sample);
    mute();
    CHECK(shell.values().get("track.mute", scope) == 1);
    CHECK(shell.values().get("track.solo", scope) == 0);
    mute();
    REQUIRE(shell.open("track.browse"));
    REQUIRE(shell.command({"browse.resume", 0}));
    const auto row = [&](std::string_view name) {
        const auto* view = shell.viewAs<gui::screens::BrowseView>("browse");
        for (std::size_t i = 0; i < view->rows.size(); ++i)
            if (view->rows[i].name == name)
                return static_cast<int>(i);
        return -1;
    };
    REQUIRE(shell.command({"browse.toggle", row("Library")}));
    REQUIRE(rig.wait([&] { return row("Samples") >= 0; }));
    REQUIRE(shell.command({"browse.toggle", row("Samples")}));
    REQUIRE(rig.wait([&] { return row("three.wav") >= 0; }));
    REQUIRE(shell.command({"browse.load", 0, row("three.wav"), 0}));
    REQUIRE(rig.wait([&] { return ! rig.track(0, 0).playback.sample.empty(); }));
    const auto sample = rig.track(0, 0).playback.sample;
    CHECK(rig.run(8) < 0.0001f);
    engine::notes::LiveNote note;
    note.pad = 0;
    note.velocity = 127;
    REQUIRE(rig.engine.bridge().postNote(note));
    CHECK(rig.run(12) > 0.05f);
    source(model::TrackType::Plugin);
    mute();
    CHECK(shell.values().get("track.mute", scope) == 1);
    CHECK(shell.values().get("track.solo", scope) == 0);
    mute();
    CHECK_FALSE(shell.command({"browse.unload", 0}));
    CHECK(rig.track(0, 0).playback.sample == sample);
    CHECK_FALSE(shell.command({"browse.load", 0, row("one.wav"), 0}));
    CHECK_FALSE(shell.command({"browse.load", 4, row("one.wav"), 0}));
    source(model::TrackType::Deck);
    REQUIRE(rig.ready(0));
    CHECK(rig.track(0, 0).playback.sample == sample);
    CHECK(rig.track(0, 0).deck.song == "song:one");
    CHECK(rig.track(0, 1).deck.song == "song:two");
    CHECK(rig.run(12) < 0.0001f);
}

TEST_CASE("DriftMix keeps automatic measurements across launches and rejects a changed file",
          "[driftmix][music][browse-index]")
{
    namespace lib = services::library;
    const auto root = folder("saved-browse-estimates");
    const auto song = root / "Samples" / "chord.wav";
    writeSignal(song, 16 * 44100, [](int i) {
        const double a = i * 6.283185307179586 / 44100;
        return (i % 22050 < 16000 ? 4800 : 0) *
               (std::sin(a * 261.63) + std::sin(a * 329.63) + std::sin(a * 392.0));
    });
    base::SongTags heard;
    {
        lib::SongIndex first;
        first.setStore(std::make_shared<services::decks::SongStore>(root / "Songs"));
        heard = first.read(song, true);
        REQUIRE(heard.tempo);
        REQUIRE(heard.key);
    }
    // Simulate an incomplete last record. A new index must keep the valid prefix.
    std::ofstream(root / "Songs/Index/tracks.idx", std::ios::app) << "partial";
    lib::SongIndex next;
    next.setStore(std::make_shared<services::decks::SongStore>(root / "Songs"));
    CHECK(next.read(song, false) == heard);
    const auto time = fs::last_write_time(song);
    writeTone(song, 16 * 44100, 0);
    fs::last_write_time(song, time + std::chrono::seconds(4));
    CHECK_FALSE(next.read(song, false).complete());
    CHECK_FALSE(next.read(song, true).key);
}

TEST_CASE("DriftMix shows measurements saved after a blank browser lookup", "[driftmix][browse-index]")
{
    namespace lib = services::library;
    const auto root = folder("late-browse-estimates");
    const auto file = root / "Samples" / "one.wav";
    const auto stamp = lib::DriveIndex::key(file);
    auto songs = std::make_shared<services::decks::SongStore>(root / "Songs");
    lib::SongIndex index;
    index.setStore(songs);
    const auto blank = index.read(file, false);
    REQUIRE_FALSE(blank.tempo);
    REQUIRE_FALSE(blank.key);
    SECTION("tempo arrives first")
    {
        songs->index()->update(stamp, {123, {12650, 0, true}});
        CHECK(index.read(file, false).tempo == 12650);
    }
    SECTION("key arrives first")
    {
        songs->index()->update(stamp, {123, {0, 17, false, true}});
        CHECK(index.read(file, false).key == 17);
    }
}

TEST_CASE("DriftMix restores partial measurements and retries just the missing fields", "[driftmix][browse-index]")
{
    namespace lib = services::library;
    const auto root = folder("partial-browse-estimates");
    const auto file = root / "Samples" / "one.wav";
    const auto stamp = lib::DriveIndex::key(file);
    {
        lib::DriveIndex disk(root / "Songs" / "Index");
        disk.update(stamp, {0, {12650, 0, true, false, true}});
    }
    lib::SongIndex index;
    index.setStore(std::make_shared<services::decks::SongStore>(root / "Songs"));
    const auto tempo = index.read(file, false);
    CHECK(tempo.tempo == 12650);
    CHECK_FALSE(tempo.complete());
    CHECK(index.read(file, true).tempo == 12650);
    {
        lib::DriveIndex disk(root / "Songs" / "Index");
        disk.update(stamp, {0, {0, 17, false, true, true}}, true);
    }
    lib::SongIndex restored;
    restored.setStore(std::make_shared<services::decks::SongStore>(root / "Songs"));
    const auto both = restored.read(file, false);
    CHECK(both.tempo == 12650);
    CHECK(both.key == 17);
}

TEST_CASE("DriftMix saves nested directory listings and rechecks edits after restart", "[driftmix][browse-index]")
{
    namespace lib = services::library;
    const auto root = folder("saved-directory");
    const auto sub = root / "Samples" / "nested";
    fs::create_directories(sub);
    writeTone(sub / "loop.wav", 44100, 0);
    std::vector<lib::Location> locations {{"$Lib", root, "Library"}};
    auto disk = std::make_unique<lib::DriveIndex>(root / "Index");
    unsigned visits = 0;
    const auto list = [&] {
        return lib::SampleLibrary::listIn(locations, "$Lib/Samples/nested", lib::SortOrder::AToZ, {},
                                         {true, [&] { ++visits; }, disk.get()});
    };
    REQUIRE(list().size() == 1);
    REQUIRE(visits > 0);
    visits = 0;
    disk = std::make_unique<lib::DriveIndex>(root / "Index");
    REQUIRE(list().size() == 1);
    CHECK(visits == 0);
    const auto coarse = std::chrono::floor<std::chrono::seconds>(fs::last_write_time(sub));
    fs::last_write_time(sub, coarse);
    REQUIRE(list().size() == 1);
    visits = 0;
    fs::rename(sub / "loop.wav", sub / "replacement.wav");
    fs::last_write_time(sub, coarse);
    const auto renamed = list();
    REQUIRE(renamed.size() == 1);
    CHECK(renamed.front().name == "replacement.wav");
    CHECK(visits > 0);
    // Once a coarse timestamp is outside its two-second window, a repeat
    // search should not even enumerate raw names. Recheck after remount.
    fs::last_write_time(sub, coarse - std::chrono::seconds(10));
    REQUIRE(list().size() == 1);
    visits = 0;
    REQUIRE(list().size() == 1);
    CHECK(visits == 0);
    disk->resetFolders();
    REQUIRE(list().size() == 1);
    CHECK(visits == 1); // one raw name, no second pass for the saved listing
    visits = 0;
    for (const auto& file : fs::directory_iterator(root / "Index"))
        std::ofstream(file.path()) << "damaged";
    disk = std::make_unique<lib::DriveIndex>(root / "Index");
    visits = 0;
    REQUIRE(list().size() == 1);
    CHECK(visits > 0);
}

TEST_CASE("DriftMix indexes a nested song folder before BROWSE opens and yields to preview",
          "[driftmix][browse-index]")
{
    namespace lib = services::library;
    Rig rig("idle-library-index");
    const auto nested = rig.lib / "Samples" / "set" / "extra";
    fs::create_directories(nested);
    writeTone(nested / "one.wav", 44100, 220);
    auto& workers = rig.samples.workers();
    auto pressure = std::make_shared<lib::AnalysisLoad>();
    app::SongCards idle(pressure);
    idle.index()->setStore(rig.decks->songStore());
    const auto disk = idle.index()->drive();
    const auto tick = [&](double ms) {
        idle.indexFolders(workers, rig.samples.library(), ms);
        workers.drain();
    };
    workers.drain();
    tick(0);
    pressure->preview = true;
    tick(2000);
    CHECK_FALSE(disk->directory(rig.lib / "Samples", disk->folderKey(rig.lib / "Samples")));
    pressure->preview = false;
    for (int i = 0; i < 12; ++i)
        tick(4000 + 200 * i);
    const auto saved = disk->directory(nested, disk->folderKey(nested));
    REQUIRE(saved);
    REQUIRE(saved->size() == 1);
    CHECK(saved->front().name == "one.wav");
    // An indexed USB search visits no directory entries, even after a restart.
    const std::vector<lib::Location> usb {{"$Ext:Test", rig.lib / "Samples", "USB", true}};
    auto restarted = std::make_shared<lib::DriveIndex>(rig.lib / "Songs" / "Index");
    unsigned visits = 0;
    const auto search = [&](std::string_view text) {
        return lib::SampleLibrary::searchIn(usb, text, 100, {}, {true, [&] { ++visits; }, restarted.get()});
    };
    const auto hits = search("OnE");
    CHECK(visits == 0);
    REQUIRE(hits.size() == 2);
    CHECK(std::ranges::any_of(hits, [&](const auto& hit) { return hit.file == nested / "one.wav"; }));
    CHECK(search("missing").empty());
    CHECK(visits == 0);
    CHECK(std::ranges::none_of(hits, &lib::Entry::mayHaveSidecar));
    std::ofstream(nested / "one.wav.DAT") << "sidecar";
    // A copied folder can have a precise timestamp ahead of the unit clock.
    const auto ahead = std::chrono::floor<std::chrono::seconds>(fs::last_write_time(nested)) +
                       std::chrono::milliseconds(10500);
    fs::last_write_time(nested, ahead);
    const auto withData = search("one");
    REQUIRE(withData.size() == 2);
    CHECK(std::ranges::count_if(withData, &lib::Entry::mayHaveSidecar) == 1);
    visits = 0;
    CHECK(search("one").size() == 2);
    CHECK(visits > 0); // even unchanged metadata needs a name check while the clock is behind
    visits = 0;
    fs::rename(nested / "one.wav", nested / "other.wav");
    fs::last_write_time(nested, ahead);
    CHECK(search("one").size() == 1);
    CHECK(search("OTHER").size() == 1);
    CHECK(visits > 0);
}

TEST_CASE("DriftMix keeps a waveform completed between the last frame and a deck change", "[driftmix][browse-index]")
{
    const bool delayBeats = GENERATE(false, true);
    CAPTURE(delayBeats);
    services::library::StreamScheduler::Config config;
    config.thread = false;
    // One paced chunk per turn, independent of the host clock and CPU.
    config.aheadRate = config.busyAheadRate = config.backgroundRate = {1, 0, 1};
    services::library::StreamScheduler stream(base::threads::ThreadMap {}, config);
    Rig rig("last-deck-frame", 0, false, &stream);
    twoDecks(rig);
    rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
    REQUIRE(rig.wait([&] { return rig.status(2).load == Load::Ready; }));
    const auto song = rig.track(0, 2).deck.song;
    const auto store = rig.decks->songStore();
    // An overloaded mix parks the background scanner but still fills the
    // playback window. Allow both readers and cue prewarming their full turns.
    stream.setAudioLoad(delayBeats ? 1.1f : 0.0f);
    for (int i = 0; i < 512; ++i)
        stream.cycle(i);
    const auto deck = rig.status(2);
    REQUIRE(deck.peaks);
    REQUIRE(deck.peaks->known() == deck.peaks->count());
    CHECK_FALSE(deck.analysed);
    CHECK_FALSE(store->read(song));
    SECTION("unload")
    {
        REQUIRE(rig.decks->unload(0, 2));
        rig.run(1);
        rig.samples.workers().drain();
    }
    SECTION("shutdown") { rig.decks.reset(); }
    const auto saved = store->read(song);
    REQUIRE(saved);
    CHECK(saved->analysed == ! delayBeats);
    dsp::SongPeaks restored(saved->frames, saved->framesPerColumn);
    REQUIRE(store->readWave(song, restored));
    CHECK(restored.known() == restored.count());
    if (rig.decks && delayBeats)
    {
        rig.decks->load(0, 2, rig.lib / "Samples" / "one.wav", {});
        REQUIRE(rig.wait([&] { return rig.status(2).load == Load::Ready; }));
        const auto back = rig.status(2);
        REQUIRE(back.peaks);
        CHECK(back.peaks->known() == back.peaks->count());
        CHECK_FALSE(back.analysed);
        stream.setAudioLoad(0);
        for (int i = 0; i < 512; ++i)
            stream.cycle(i);
        rig.run(1);
        rig.samples.workers().drain();
        REQUIRE(store->read(song));
        CHECK(store->read(song)->analysed);
    }
}

TEST_CASE("DriftMix counts actual deck plays across loads and marks only this session", "[driftmix][browse-index]")
{
    namespace lib = services::library;
    Rig rig("played-songs");
    twoDecks(rig);
    const auto song = rig.lib / "Samples" / "one.wav";
    tagTone(song, 1);
    auto index = rig.samples.songCards().index();
    index->setStore(rig.decks->songStore());
    rig.decks->setSongIndex(index);
    const auto stamp = lib::DriveIndex::key(song);
    const auto disk = index->drive();
    rig.decks->load(0, 2, song, {});
    REQUIRE(rig.ready(2));
    // The browser's key lookup and the deck waveform run on separate workers.
    REQUIRE(rig.wait([&] { return rig.status(2).analysed && disk->find(stamp).tags.key != 0; }));
    rig.samples.workers().drain();
    const auto id = rig.track(0, 2).deck.song;
    const auto before = rig.decks->songs()->read(id);
    REQUIRE(before);
    REQUIRE(before->analysed);
    CHECK(before->music.tempo == 12400);
    CHECK(before->music.key != 0);
    rig.decks->cue(0, 2, true);
    rig.run(10);
    rig.decks->cue(0, 2, false);
    rig.run(10);
    CHECK_FALSE(disk->find(stamp).played);
    CHECK(disk->find(stamp).plays == 0);
    const auto play = [&](int t) {
        rig.decks->setPlaying(0, t, true);
        REQUIRE(rig.wait([&] { return rig.status(t).playing && ! rig.status(t).waiting; }));
        rig.run(8);
        rig.samples.workers().drain();
    };
    play(2);
    CHECK(disk->find(stamp).played);
    CHECK(disk->find(stamp).plays == 1);
    rig.decks->setPlaying(0, 2, false);
    rig.run(8);
    play(2);
    CHECK(disk->find(stamp).plays == 1);
    rig.decks->load(0, 3, song, {});
    REQUIRE(rig.ready(3));
    REQUIRE(rig.status(3).analysed);
    CHECK(rig.status(3).peaks->known() == rig.status(3).peaks->count());
    play(3);
    REQUIRE(disk->find(stamp).plays == 2);
    auto restarted = std::make_shared<services::decks::SongStore>(rig.lib / "Songs");
    restarted->index()->prepare();
    REQUIRE(restarted->read(id));
    CHECK(restarted->read(id)->plays == 2);
    CHECK(restarted->index()->find(stamp).plays == 2);
    CHECK_FALSE(restarted->index()->find(stamp).played);
    app::FileOrderKey low, high;
    high.plays = 2;
    CHECK(low.compare(high, base::FileOrder::PlaysUp) < 0);
    CHECK(low.compare(high, base::FileOrder::PlaysDown) > 0);
    CHECK_FALSE(base::musicOrder(base::FileOrder::PlaysUp));

    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto gui = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = gui->shell();
    REQUIRE(shell.open("track.browse"));
    REQUIRE(shell.command({"browse.resume", 2}));
    rig.samples.workers().drain();
    const auto view = [&] { return shell.viewAs<gui::screens::BrowseView>("browse"); };
    const auto row = [&](std::string_view name) {
        const auto rows = view()->rows;
        const auto hit = std::ranges::find(rows, name, &gui::TreeRowModel::name);
        REQUIRE(hit != rows.end());
        return static_cast<int>(hit - rows.begin());
    };
    REQUIRE(shell.command({"browse.setting", 1, static_cast<int>(base::FileOrder::PlaysDown)}));
    CHECK(row("one.wav") < row("two.wav"));
    const auto selected = row("one.wav");
    CHECK(view()->rows[static_cast<std::size_t>(selected)].played);
    CHECK(view()->rows[static_cast<std::size_t>(selected)].plays == 2);
    REQUIRE(shell.command({"browse.focus", selected}));
    REQUIRE(shell.command({"browse.setting", 1, static_cast<int>(base::FileOrder::PlaysUp)}));
    CHECK(row("one.wav") > row("two.wav"));
    CHECK(view()->focusRow == row("one.wav"));

    const auto moved = rig.lib / "Samples" / "copy.wav";
    {
        std::ifstream source(song, std::ios::binary);
        std::ofstream target(moved, std::ios::binary);
        REQUIRE(source);
        target << source.rdbuf();
        target.close();
        REQUIRE(target);
    }
    lib::SongIndex afterMove;
    afterMove.setStore(restarted);
    const auto copy = lib::DriveIndex::key(moved);
    REQUIRE(afterMove.restoreHistory(moved, copy, {}));
    CHECK(restarted->index()->find(copy).plays == 2);
    CHECK_FALSE(restarted->index()->find(copy).played);
}

TEST_CASE("DriftMix publishes names before headers, retains recent folders and drops stale listings", "[driftmix][browse-index]")
{
    Rig rig("driftmix-index");
    const auto songs = rig.lib / "Samples";
    tagTone(songs / "two.wav", 1);
    for (int i = 0; i < 64; ++i)
        std::ofstream(songs / ("bad" + std::to_string(i) + ".mp3")) << "bad";
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto gui = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = gui->shell();
    auto& workers = rig.samples.workers();
    const auto view = [&] { return shell.viewAs<gui::screens::BrowseView>("browse"); };
    const auto row = [&](std::string_view name) {
        const auto* list = view();
        for (int i = 0; i < static_cast<int>(list->rows.size()); ++i)
            if (list->rows[static_cast<std::size_t>(i)].name == name)
                return i;
        return -1;
    };
    REQUIRE(shell.open("track.browse"));
    REQUIRE(shell.command({"browse.resume", 0}));
    REQUIRE(shell.command({"browse.toggle", row("Library")}));
    workers.drain();
    const int folder = row("Samples");
    REQUIRE(folder >= 0);
    REQUIRE(shell.command({"browse.toggle", folder}));
    CHECK_FALSE(shell.popupOpen());
    CHECK(view()->freeSpace == "READING FOLDER");
    CHECK(row("Library") >= 0);
    REQUIRE(shell.command({"browse.focus", 0}));
    workers.drain();
    const int song = row("one.wav");
    REQUIRE(song > folder);
    REQUIRE(row("bad63.mp3") >= 0);
    CHECK(view()->focusRow == 0);
    // The focused browser row cannot stand in for a deck with no song.
    CHECK_FALSE(shell.command({"browse.matchDeck"}));
    CHECK_FALSE(view()->matchDeck);
    CHECK(view()->harmonicKey == 0);
    CHECK(row("one.wav") == song);
    const int broken = row("broken.wav");
    REQUIRE(broken >= 0);
    REQUIRE(shell.command({"browse.focus", broken}));
    view();
    workers.drain();
    REQUIRE(view()->rows[static_cast<std::size_t>(broken)].disabled);
    CHECK_FALSE(view()->info[static_cast<std::size_t>(broken)].loadable);
    CHECK_FALSE(view()->song(broken, true));
    CHECK_FALSE(shell.command({"browse.transport", broken, 1}));
    CHECK(workers.idle());
    CHECK(view()->rows[static_cast<std::size_t>(song)].seconds == 0);
    REQUIRE(shell.command({"browse.focus", song}));
    view();
    workers.drain();
    const auto seconds = view()->rows[static_cast<std::size_t>(song)].seconds;
    REQUIRE(seconds > 0);
    const auto* tags = view()->rows[static_cast<std::size_t>(song)].music;
    REQUIRE(tags);
    REQUIRE(shell.command({"browse.resume", 0}));
    CHECK(view()->freeSpace != "UPDATING FOLDERS");
    const auto reopen = [&] {
        REQUIRE(shell.command({"browse.toggle", folder}));
        REQUIRE(row("one.wav") < 0);
        REQUIRE(shell.command({"browse.toggle", folder}));
        workers.drain();
    };
    reopen();
    REQUIRE(row("one.wav") == song);
    CHECK(view()->rows[static_cast<std::size_t>(song)].music == tags);
    CHECK(view()->rows[static_cast<std::size_t>(song)].seconds == seconds);
    // An edit to a song need not change the containing folder's timestamp.
    writeTone(songs / "one.wav", 2 * 44100, 220);
    REQUIRE(shell.command({"browse.resume", 0}));
    workers.drain();
    REQUIRE(shell.command({"browse.focus", song}));
    view();
    workers.drain();
    CHECK(view()->rows[static_cast<std::size_t>(song)].seconds == 2);
    std::ofstream(songs / "added.wav") << "unreadable";
    fs::last_write_time(songs, fs::last_write_time(songs) + std::chrono::seconds(4));
    reopen();
    CHECK(row("added.wav") > folder);
    REQUIRE(shell.command({"browse.toggle", folder}));
    REQUIRE(shell.command({"browse.toggle", folder}));
    REQUIRE(shell.command({"browse.toggle", folder})); // cancel before the worker completes
    workers.drain();
    CHECK(row("one.wav") < 0);
    auto& library = rig.samples.library();
    library.removeLocation("$Lib");
    CHECK(row("Library") < 0);
}

TEST_CASE("DriftMix harmonic matching follows the selected deck outside the browser results", "[driftmix][browse-index]")
{
    Rig rig("deck-harmonic");
    const auto songs = rig.lib / "Samples";
    tagTone(songs / "one.wav", 0);  // 8A
    tagTone(songs / "two.wav", 1);  // 9A
    tagTone(songs / "four.wav", 3); // 8B
    rig.project({{0, "one"}, {1, "two"}});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.ready(1));
    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto gui = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas", fs::path {}, context);
    auto& shell = gui->shell();
    shell.selectTrack(1);
    REQUIRE(shell.open("track.browse"));
    const auto view = [&] { return shell.viewAs<gui::screens::BrowseView>("browse"); };
    const auto listed = [&](std::string_view name) {
        return std::ranges::any_of(view()->rows, [&](const auto& row) { return row.name == name; });
    };

    // Neither deck's file is in the search. Request a match before the next
    // deck worker runs and make sure moving the selection cannot reuse it.
    auto index = rig.samples.songCards().index();
    index->setStore(rig.decks->songStore());
    rig.decks->setSongIndex(index);
    REQUIRE(shell.command({"browse.matchDeck"}));
    CHECK(view()->matchDeck);
    CHECK(view()->harmonicKey == 0);
    shell.selectTrack(2);
    REQUIRE(rig.wait([&] { return view()->harmonicKey == 17; }));
    REQUIRE(shell.command({"browse.harmonic", 0}));
    REQUIRE(shell.command({"browse.search.four"}));
    REQUIRE(rig.wait([&] { return listed("four.wav"); }));
    REQUIRE_FALSE(listed("one.wav"));
    REQUIRE_FALSE(listed("two.wav"));
    double now = 1000;
    gui::DrawList dl;
    const auto draw = [&] {
        dl.clear();
        shell.frame(dl, now += 100);
    };
    draw();
    using Kind = hal::TouchEvent::Kind;
    for (const auto event : {Kind::Down, Kind::Up})
        gui->touch({event, 468, 446}, ++now);
    draw();
    REQUIRE(shell.topPopup());
    platform::shared::MemorySurface screen({800, 480});
    for (int i = 0; i < 7; ++i)
        gui->frame(screen, now += 50);
    REQUIRE(gui->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-harmonic-picker.ppm"));
    gui->control({hal::ControlEvent::Kind::Turn, hal::Control::Selector, 1}, ++now);
    gui->control({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush, 1}, ++now);
    gui->control({hal::ControlEvent::Kind::Release, hal::Control::SelectorPush, 0}, ++now);
    draw();
    REQUIRE(view()->matchDeck);
    CHECK(view()->harmonicKey == 17);
    CHECK_FALSE(listed("four.wav")); // The selected deck's 9A excludes the highlighted 8B.
    gui->control({hal::ControlEvent::Kind::Turn, hal::Control::Knob1, -1}, ++now);
    REQUIRE(rig.wait([&] { return view()->harmonicKey == 15 && listed("four.wav"); }));
    CHECK(view()->query == "four");
    CHECK(rig.samples.preview().playing().empty());

    // A replacement follows the deck. Choosing a manual key, even the same
    // one, detaches it. Unloading in deck mode must clear the old filter.
    rig.decks->load(0, 0, songs / "four.wav", {});
    REQUIRE(rig.wait([&] { return view()->harmonicKey == 16; }));
    REQUIRE(shell.command({"browse.harmonic", 16}));
    shell.selectTrack(2);
    CHECK_FALSE(view()->matchDeck);
    CHECK(view()->harmonicKey == 16);
    REQUIRE(shell.command({"browse.matchDeck"}));
    CHECK(view()->harmonicKey == 17);
    REQUIRE(shell.command({"mixer.line", 2, 100}));
    CHECK(view()->harmonicKey == 0);
    CHECK_FALSE(view()->matchDeck);
    CHECK_FALSE(shell.command({"browse.matchDeck"}));
    REQUIRE(shell.command({"mixer.line", 0, 100}));
    REQUIRE(shell.command({"browse.matchDeck"}));
    REQUIRE(rig.decks->unload(0, 1));
    CHECK(view()->harmonicKey == 0);
    CHECK_FALSE(view()->matchDeck);
    CHECK(listed("four.wav"));

    // Finishing analysis without a reliable key must not strand CHECKING.
    writeSignal(songs / "silent.wav", 44100, [](int) { return 0.0; });
    rig.decks->load(0, 1, songs / "silent.wav", {});
    REQUIRE(rig.ready(1));
    REQUIRE(rig.wait([&] {
        const auto tags = rig.decks->songMusic(0, 1);
        return tags && tags->checked && ! tags->key;
    }));
    CHECK_FALSE(shell.command({"browse.matchDeck"}));
    CHECK_FALSE(view()->matchDeck);
    CHECK(view()->harmonicKey == 0);
}

TEST_CASE("DriftMix DJ settings and browser protect the live deck", "[driftmix]")
{
    Rig rig("driftmix-dj");
    int tag = 0;
    for (const auto* name : {"one.wav", "two.wav", "three.wav", "four.wav"})
        tagTone(rig.lib / "Samples" / name, tag++);
    const auto prefs = rig.lib / "settings.conf";
    std::ofstream(prefs) << "browse.preview 0 1\nbrowse.previewMonitor 0 0\nbrowse.previewVolume 0 58\n"
                         << "audio.out.main 27 3\naudio.out.phones 27 5\ndriftnet.master 0 1\n";
    std::ofstream(prefs, std::ios::app) << "pads.trackMode 0 2\n";
    app::SettingsValues settings(prefs);
    CHECK(settings.get("pads.trackMode", 0) == 0);
    CHECK_FALSE(settings.spec("browse.preview"));
    CHECK(settings.get("browse.previewMonitor", 0) == 0);
    CHECK(settings.get("browse.previewVolume", 0) == 58);
    settings.attachProject(&rig.bus);
    const auto map = base::threads::desktopThreadMap();
    platform::shared::LoopbackMidiSystem system(0);
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.midi = &midi;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    // On the heap: with the hosts and the interface all on the stack, the exception of a failing check ended the program
    // instead of the test.
    const auto interface = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas", fs::path {}, context);
    auto& host = *interface;
    auto& shell = host.shell();
    double now = 1000;
    gui::DrawList dl;
    const auto draw = [&] {
        rig.run(2);
        now += 300;
        dl.clear();
        shell.frame(dl, now);
    };
    const auto finger = [&](hal::TouchEvent::Kind kind, float x, float y) {
        host.touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                    static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
    };
    const auto tap = [&](float x, float y) {
        finger(hal::TouchEvent::Kind::Down, x, y);
        finger(hal::TouchEvent::Kind::Up, x, y);
        draw();
    };
    const auto drew = [&](std::string_view text) {
        return std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
            return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == text;
        });
    };
    platform::shared::MemorySurface screen({800, 480});
    const auto capture = [&](std::string_view id, const char* name) {
        REQUIRE(shell.open(id));
        for (int i = 0; i < 7; ++i)
            host.frame(screen, now += 50);
        REQUIRE(host.writeScreenshot(std::string(APP_ARTIFACT_DIR "/driftmix-") + name + ".ppm"));
        draw();
    };
    const auto turn = [&](hal::Control control, int steps) {
        host.control({hal::ControlEvent::Kind::Turn, control, static_cast<std::int16_t>(steps)}, ++now);
        draw();
    };
    capture("home", "empty");
    CHECK(drew("LOAD"));
    tap(1216, 77);
    REQUIRE(shell.current().id == "utility");
    capture("utility", "settings");
    CHECK(drew("HP / LINK CUE"));
    CHECK(drew("CLOCK"));
    CHECK_FALSE(drew("SCENE"));
    const std::string_view shortcuts[] = {"mixer.cue", "xfader", "mixer.line", "mixer.sync"};
    for (int i = 0; i < 4; ++i)
    {
        tap(170.0f + 316 * i, 190);
        REQUIRE(shell.current().id == shortcuts[i]);
        shell.back();
        draw();
        REQUIRE(shell.current().id == "utility");
    }
    const std::string_view pages[] = {"playback", "sync", "audio", "midi", "pads", "display", "system", "info"};
    for (int i = 0; i < 8; ++i)
    {
        tap(170.0f + 316 * (i % 4), 340.0f + 184 * (i / 4));
        const auto id = "utility." + std::string(pages[i]);
        REQUIRE(shell.current().id == id);
        capture(id, ("settings-" + std::string(pages[i])).c_str());
        if (pages[i] == "audio")
        {
            CHECK(drew("MIXER MODE"));
            CHECK(drew("INTERNAL"));
        }
        if (pages[i] == "pads")
        {
            CHECK(drew("SELECT ONLY"));
            CHECK_FALSE(drew("PLAY / TRACK"));
        }
        CHECK(drew("CLOCK"));
        CHECK_FALSE(drew("PATTERN"));
        CHECK(drew("HEADPHONES"));
        CHECK(drew("MASTER"));
        namespace utility = gui::screens::utility;
        const auto* view = shell.viewAs<utility::UtilityView>(utility::kUtilityView);
        auto unseen = utility::rowLabels(id, shell.values(), view);
        const auto visible = [&] {
            std::erase_if(unseen, [&](const auto& label) { return drew(label); });
        };
        visible();
        int steps = 0;
        while (! unseen.empty() && steps < 12)
        {
            tap(1175, 183);
            visible();
            ++steps;
        }
        INFO(id);
        if (! unseen.empty())
            FAIL("Missing setting " << unseen.front());
        for (int n = 0; n < steps; ++n)
            tap(1000, 183);
        shell.back();
        draw();
        REQUIRE(shell.current().id == "utility");
    }
    tap(160, 334);
    REQUIRE(drew("LOCK PLAYING DECKS"));
    CHECK(drew("HEADPHONES ONLY"));
    CHECK(drew("HEADPHONES"));
    CHECK(drew("SONG DATA"));
    REQUIRE(settings.get("deck.loadLock", 0) == 1);
    tap(850, 282);
    tap(666, 282);
    CHECK(settings.get("deck.loadLock", 0) == 1); // pending until commit
    tap(850, 282);
    CHECK(app::SettingsValues(prefs).get("deck.loadLock", 0) == 0);
    tap(850, 282);
    tap(1228, 282);
    tap(850, 282);
    REQUIRE(app::SettingsValues(prefs).get("deck.loadLock", 0) == 1);
    tap(1175, 183);
    CHECK(drew("MIDI SEQUENCER"));
    REQUIRE(drew("SYNC START"));
    CHECK(drew("BAR"));
    REQUIRE(rig.engine.engine().deckBarStart());
    tap(850, 282);
    tap(1228, 282);
    CHECK(settings.get("deck.syncStart", 0) == 0);
    tap(850, 282);
    host.frame(screen, now += 50);
    CHECK(drew("BEAT"));
    CHECK_FALSE(rig.engine.engine().deckBarStart());
    CHECK(app::SettingsValues(prefs).get("deck.syncStart", 0) == 1);
    tap(850, 282);
    tap(666, 282);
    tap(850, 282);
    host.frame(screen, now += 50);
    CHECK(rig.engine.engine().deckBarStart());
    CHECK(app::SettingsValues(prefs).get("deck.syncStart", 0) == 0);
    tap(1000, 183);
    CHECK(drew("LOCK PLAYING DECKS"));
    REQUIRE(shell.open("utility.sync"));
    draw();
    CHECK_FALSE(drew("MASTER PLAYER"));
    tap(860, 252);
    tap(1230, 252);
    CHECK(settings.get("midi.syncSource", 0) == 0); // stepping through sources must not switch the live clock
    shell.back();
    draw();
    CHECK(settings.get("midi.syncSource", 0) == 0);
    tap(860, 252);
    tap(1230, 252);
    tap(860, 252);
    CHECK(settings.get("midi.syncSource", 0) == 2);
    CHECK(drew("MASTER PLAYER"));
    CHECK(drew("PRO DJ LINK MODE"));
    CHECK(drew("LINK CUE / LINK SEND"));
    tap(860, 252);
    tap(660, 252);
    tap(860, 252);
    CHECK(settings.get("midi.syncSource", 0) == 0);
    CHECK_FALSE(drew("MASTER PLAYER"));
    capture("project", "projects");
    CHECK(drew("SAVE AS PACKAGE"));
    CHECK_FALSE(drew("RENDER AUDIO"));
    tap(800, 450);
    CHECK(shell.current().id == "utility.songData");
    REQUIRE(shell.open("home"));
    shell.selectTrack(2);
    draw();
    tap(269, 175); // LOAD on an empty deck
    REQUIRE(shell.current().id == "track.browse");
    CHECK(shell.state().selectedTrack == 1);
    REQUIRE(drew("LOAD DECK"));
    CHECK(drew("PREVIEW SEEK"));
    CHECK(drew("HARMONIC FILTER"));
    CHECK(drew("ANALYZE"));
    CHECK_FALSE(drew("LENGTH"));
    turn(hal::Control::Knob1, 1);
    CHECK(shell.state().selectedTrack == 2);
    turn(hal::Control::Knob1, -1);
    CHECK(shell.state().selectedTrack == 1);

    // A sample or plug-in between two decks must not change the job of LOAD DECK.
    const auto second = shell.state().trackScope(2);
    const auto third = shell.state().trackScope(3);
    shell.values().set("track.type", second, static_cast<float>(model::TrackType::Sample));
    shell.values().set("track.type", third, static_cast<float>(model::TrackType::Plugin));
    draw();
    turn(hal::Control::Knob1, 1);
    CHECK(shell.state().selectedTrack == 4);
    turn(hal::Control::Knob1, -1);
    CHECK(shell.state().selectedTrack == 1);
    shell.selectTrack(2);
    draw();
    CHECK(drew("LOAD SAMPLE 2"));
    CHECK(drew("LOAD TO"));
    shell.selectTrack(3);
    draw();
    CHECK(drew("PREVIEW ONLY"));
    turn(hal::Control::Knob1, 1);
    CHECK(shell.state().selectedTrack == 4);
    shell.values().set("track.type", second, static_cast<float>(model::TrackType::Deck));
    shell.values().set("track.type", third, static_cast<float>(model::TrackType::Deck));
    shell.selectTrack(1);
    draw();
    const auto row = [&](std::string_view name)
    {
        const auto* view = shell.viewAs<gui::screens::BrowseView>("browse");
        for (std::size_t i = 0; i < view->rows.size(); ++i)
            if (view->rows[i].name == name)
                return static_cast<int>(i);
        return -1;
    };
    REQUIRE(shell.command({"browse.toggle", row("Library")}));
    REQUIRE(rig.wait([&] { return row("Samples") >= 0; }));
    REQUIRE(shell.command({"browse.toggle", row("Samples")}));
    REQUIRE(rig.wait([&] { return row("one.wav") >= 0; }));
    turn(hal::Control::Selector, -100);
    // Both SEARCH controls go straight to the keyboard. Cancel leaves the
    // folder open, and turning back from results restores the same tree.
    tap(100, 184);
    REQUIRE(shell.topPopup());
    REQUIRE(drew("Search filenames"));
    shell.back();
    draw();
    CHECK(row("one.wav") >= 0);
    turn(hal::Control::Knob2, 1);
    REQUIRE(shell.topPopup());
    REQUIRE(shell.topPopup()->text("  TwO  "));
    host.control({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush, 1}, ++now);
    host.control({hal::ControlEvent::Kind::Release, hal::Control::SelectorPush, 0}, ++now);
    REQUIRE(rig.wait([&] { return row("two.wav") >= 0 && row("one.wav") < 0; }));
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->query == "TwO");
    turn(hal::Control::Knob2, -1);
    REQUIRE(rig.wait([&] { return row("one.wav") >= 0 && row("Samples") >= 0; }));
    draw();
    turn(hal::Control::Selector, -100);
    // An open FILE ACTIONS popup must survive a background reorder. Record
    // the request without performing a filesystem operation.
    const auto previousTrash = host.context().trashSample;
    fs::path requested;
    host.context().trashSample = [&](const fs::path& file, std::function<void()>) {
        requested = file;
        return true;
    };
    const int initial = row("one.wav");
    turn(hal::Control::Selector, initial);
    tap(108, 560);
    REQUIRE(shell.popupOpen());
    REQUIRE(shell.command({"browse.setting", 1, 1}));
    REQUIRE(row("one.wav") != initial);
    turn(hal::Control::Selector, 20);
    host.control({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush, 1}, ++now);
    host.control({hal::ControlEvent::Kind::Release, hal::Control::SelectorPush, 0}, ++now);
    CHECK(requested.filename() == "one.wav");
    host.context().trashSample = previousTrash;
    REQUIRE(shell.command({"browse.setting", 1, 0}));
    draw();
    turn(hal::Control::Selector, -100);
    turn(hal::Control::Selector, row("two.wav"));
    // A stopped seek stages the start without opening a file. The filter keeps
    // the focus and seek marker on the same song even when its row changes.
    turn(hal::Control::Knob6, 10);
    CHECK(drew("2.50 s"));
    tap(748, 713);
    REQUIRE(drew("SELECTED DECK"));
    CHECK(drew("LOAD SONG"));
    CHECK_FALSE(drew("SELECTED TRACK"));
    CHECK_FALSE(drew("MATCH LOADED DECK"));
    shell.back();
    draw();
    turn(hal::Control::Knob4, 17); // A manual reference also works on an empty deck.
    REQUIRE(shell.viewAs<gui::screens::BrowseView>("browse")->harmonicKey == 17); // 9A
    CHECK(row("Samples") >= 0);
    CHECK(row("one.wav") >= 0); // 8A
    CHECK(row("three.wav") >= 0);
    CHECK(row("four.wav") == -1); // 8B
    CHECK(row("broken.wav") == -1);
    CHECK(drew("2.50 s"));
    CHECK_FALSE(shell.command({"browse.harmonic", 25}));
    turn(hal::Control::Knob4, 1); // 9B hides both 8A files without starting preview
    REQUIRE(shell.viewAs<gui::screens::BrowseView>("browse")->harmonicKey == 18);
    draw();
    CHECK(row("one.wav") == -1);
    CHECK(row("three.wav") == -1);
    CHECK(row("four.wav") >= 0);
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->focusRow == row("two.wav"));
    // Scrolling and settling must remain silent until PREVIEW is pressed.
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    draw();
    rig.samples.workers().drain();
    auto& preview = rig.samples.preview();
    CHECK(preview.focused().empty());
    CHECK(preview.playing().empty());
    tap(100, 280);
    REQUIRE(rig.wait([&] { return preview.playing().filename() == "two.wav"; }));
    for (int i = 0; i < 7; ++i)
        host.frame(screen, now += 50);
    REQUIRE(host.writeScreenshot(APP_ARTIFACT_DIR "/driftmix-harmonic-filter.ppm"));
    CHECK(rig.status(0).load == Load::Empty);
    REQUIRE(shell.command({"browse.harmonic", 0}));
    draw();
    CHECK(preview.playing().filename() == "two.wav");
    CHECK(row("four.wav") >= 0);
    CHECK(drew("2.50 s"));
    turn(hal::Control::Knob3, 5);
    CHECK(row("one.wav") < row("two.wav"));
    CHECK(row("two.wav") < row("three.wav"));
    CHECK(row("three.wav") < row("four.wav"));
    CHECK(row("four.wav") < row("broken.wav"));
    turn(hal::Control::Knob3, 1);
    CHECK(row("four.wav") < row("one.wav"));
    CHECK(row("one.wav") < row("broken.wav"));
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->focusRow == row("two.wav"));
    CHECK(preview.playing().filename() == "two.wav");
    tap(100, 280);
    const auto paused = rig.lib / "Samples" / "two.wav";
    CHECK(preview.paused(paused));
    CHECK_FALSE(preview.previewing(paused));
    CHECK(drew("PAUSED"));
    turn(hal::Control::Knob6, 10);
    CHECK(drew("5.00 s"));
    CHECK(preview.paused(paused));
    turn(hal::Control::Knob5, 1);
    REQUIRE(settings.save());
    const app::SettingsValues savedRouting(prefs);
    CHECK(savedRouting.get("browse.previewVolume", 0) == 59);
    CHECK(savedRouting.get("browse.previewMonitor", 0) == 0);
    CHECK(savedRouting.get("audio.out.main", 27) == 3);
    CHECK(savedRouting.get("audio.out.phones", 27) == 5);
    CHECK(savedRouting.get("driftnet.master", 0) == 1);
    tap(100, 280);
    REQUIRE(rig.wait([&] { return preview.playing() == paused && preview.previewing(paused); }));
    turn(hal::Control::Knob6, 1);
    CHECK(drew("5.25 s"));
    // A manual scan takes the preview reader away and must not auto-resume it.
    rig.samples.scheduler().setAudioLoad(0.9f);
    tap(100, 372);
    CHECK(preview.suspended());
    CHECK(preview.loadingFrom(rig.lib.string()));
    CHECK(preview.playing().empty());
    CHECK_FALSE(preview.playFile(paused));
    CHECK_FALSE(preview.transport(paused, true));
    CHECK_FALSE(preview.section(500));
    CHECK_FALSE(preview.seekPlaying(paused, 420));
    CHECK_FALSE(shell.command({"browse.analyze", row("two.wav")}));
    CHECK_FALSE(shell.popupOpen());
    CHECK(drew("PREVIEW OFF"));
    CHECK(std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
        if (cmd.op != gui::DrawCmd::Op::Text || dl.textOf(cmd) != "PREVIEW")
            return false;
        const auto gray = cmd.argb & 255u;
        return gray > 0 && (cmd.argb & 0xffffffu) == gray * 0x010101u;
    }));
    CHECK(drew("SCAN PAUSED   two"));
    CHECK(drew("SCAN PAUSED"));
    tap(100, 280); // the grayed-out preview button ignores touches during analysis
    CHECK(preview.playing().empty());
    CHECK(preview.suspended());
    turn(hal::Control::Selector, 1);
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->focusRow != row("two.wav"));
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisName == "two");
    CHECK(preview.suspended());
    // Knobs and navigation remain live while analysis yields to playback.
    turn(hal::Control::Knob3, 1);
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisName == "two");
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisAlias == "$Lib/Samples/two.wav");
    turn(hal::Control::Knob3, -1);
    REQUIRE(shell.open("mixer"));
    draw();
    CHECK(shell.current().id == "home");
    CHECK(preview.suspended());
    REQUIRE(shell.open("track.browse"));
    draw();
    CHECK_FALSE(shell.popupOpen());
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisName == "two");
    tap(100, 372); // Cancel targets the original song even from another row.
    rig.samples.scheduler().setAudioLoad(0);
    REQUIRE(rig.wait([&] { return ! preview.suspended(); }));
    draw();
    CHECK_FALSE(preview.loadingFrom(rig.lib.string()));
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisAlias.empty());
    CHECK(preview.playing().empty());
    CHECK(rig.decks->songs()->list().empty());
    turn(hal::Control::Selector, -100);
    turn(hal::Control::Selector, row("two.wav"));
    tap(100, 280);
    REQUIRE(rig.wait([&] { return preview.previewing(paused); }));
    tap(100, 372);
    REQUIRE(rig.wait([&] { return ! preview.suspended(); }));
    draw();
    CHECK(preview.playing().empty());
    CHECK(rig.status(0).load == Load::Empty);
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->analysisAlias.empty());
    const auto offline = rig.decks->songs()->list();
    REQUIRE(offline.size() == 1);
    CHECK(offline.front().data.analysed);
    CHECK(offline.front().data.frames == 441000);
    CHECK(offline.front().data.music.checked);
    CHECK(shell.viewAs<gui::screens::BrowseView>("browse")->focusRow == row("two.wav"));
    tap(100, 280);
    REQUIRE(rig.wait([&] { return preview.previewing(paused); }));
    turn(hal::Control::Selector, 1);
    CHECK(preview.playing().empty());
    turn(hal::Control::Selector, -1);
    CHECK(preview.focused().empty());
    turn(hal::Control::Knob3, 1);
    CHECK(row("one.wav") < row("three.wav"));
    CHECK(row("three.wav") < row("four.wav"));
    CHECK(row("four.wav") < row("two.wav"));
    turn(hal::Control::Knob3, 1);
    CHECK(row("two.wav") < row("four.wav"));
    CHECK(row("four.wav") < row("one.wav"));
    CHECK(row("three.wav") < row("broken.wav"));
    turn(hal::Control::Knob3, -8);
    REQUIRE(shell.command({"browse.load", 0, row("one.wav"), 0}));
    REQUIRE(rig.ready(0));
    const auto before = rig.track(0, 0).deck.song;
    REQUIRE_FALSE(before.empty());
    CHECK_FALSE(shell.command({"browse.load", 4, row("two.wav"), 0}));
    CHECK_FALSE(shell.command({"browse.load", 16, row("two.wav"), 0}));
    CHECK_FALSE(shell.command({"browse.unload", 16}));
    rig.decks->setPlaying(0, 0, true);
    draw();
    REQUIRE(rig.status(0).playing);
    capture("track.browse", "locked");
    // The browser only requests covers for visible rows. The root folders can push one.wav below the first page.
    turn(hal::Control::Selector, -100);
    turn(hal::Control::Selector, row("one.wav"));
    REQUIRE(rig.wait([&] {
        draw();
        return drew("Atlas") && drew("BPM") && drew("122") && drew("KEY") && drew("North Pier");
    }));
    CHECK(drew("PHONES"));
    CHECK(drew("8A"));
    capture("track.browse", "locked");
    CHECK(drew("1  LOCK"));
    CHECK_FALSE(shell.command({"browse.load", 0, row("two.wav"), 0}));
    CHECK_FALSE(shell.command({"browse.unload", 0}));
    REQUIRE(shell.command({"browse.load", 1, row("two.wav"), 0}));
    REQUIRE(rig.ready(1));
    CHECK(rig.status(0).playing);
    CHECK(rig.track(0, 0).deck.song == before);
    rig.decks->setPlaying(0, 0, false);
    draw();
    REQUIRE_FALSE(rig.status(0).playing);
    // A fresh play between the request and the worker's completion also takes priority.
    REQUIRE(shell.command({"browse.load", 0, row("two.wav"), 0}));
    rig.decks->setPlaying(0, 0, true);
    rig.run(3);
    REQUIRE(rig.status(0).playing);
    REQUIRE(shell.command({"browse.load", 2, row("one.wav"), 0}));
    REQUIRE(rig.ready(2));
    CHECK(rig.track(0, 0).deck.song == before);
    settings.set("deck.loadLock", 0, 0);
    REQUIRE(shell.command({"browse.load", 0, row("two.wav"), 0}));
    REQUIRE(rig.wait([&] { return rig.track(0, 0).deck.song != before; }));
    REQUIRE(rig.ready(0));
    REQUIRE(shell.command({"browse.unload", 0}));
    CHECK(rig.track(0, 0).deck.song.empty());
    CHECK_FALSE(rig.track(0, 1).deck.song.empty());
    CHECK_FALSE(rig.track(0, 2).deck.song.empty());
    REQUIRE(shell.command({"browse.load", 2, row("two.wav"), 0}));
    REQUIRE(shell.command({"browse.unload", 2}));
    rig.samples.workers().drain();
    draw();
    CHECK(rig.track(0, 2).deck.song.empty());
}

TEST_CASE("DriftMix starts with four blue bars and remembers an explicit eight-bar choice", "[driftmix][bar-mode]")
{
    const auto file = fs::path(APP_ARTIFACT_DIR) / "app" / "driftmix-bar-mode.settings";
    fs::remove(file);
    CHECK(app::maxPatternSteps(nullptr) == 64);
    {
        app::SettingsValues settings(file);
        REQUIRE(app::maxPatternSteps(&settings) == 64);
        settings.set("seq.barMode", 0, 1);
    }
    app::SettingsValues saved(file);
    REQUIRE(app::maxPatternSteps(&saved) == 128);
    REQUIRE(saved.reset("seq.barMode", 0));
    app::SettingsValues reset(file);
    CHECK(app::maxPatternSteps(&reset) == 64);
}

TEST_CASE("DriftMix console restarts only the selected long title and follows the master bar", "[driftmix]")
{
    Rig rig("driftmix-clock");
    const std::string title = "Night Signal (Extended Instrumental Version)";
    writeTone(rig.lib / "Samples" / (title + ".wav"), 220500, 330);
    rig.project({{0, title}, {1, title}});
    REQUIRE(rig.ready(0));
    REQUIRE(rig.ready(1));
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    REQUIRE(shell.open("home"));
    platform::shared::MemorySurface display({800, 480});
    double now = 0; // use the same origin as the display's first visible frame
    host->frame(display, now);
    gui::DrawList dl;
    const auto draw = [&](double elapsed) {
        dl.clear();
        shell.frame(dl, now += elapsed);
    };
    const auto titles = [&](int selected, bool moving) {
        CAPTURE(now, selected, moving);
        int count = 0;
        for (const auto& c : dl.commands())
            if (c.op == gui::DrawCmd::Op::Text && dl.textOf(c) == title)
            {
                ++count;
                CHECK(gui::baseTextStyle(c.style) == gui::TextStyleId::Title);
                CHECK(c.textClip.active());
                CHECK(c.marquee == (count == selected));
                CHECK((c.scrollPixels > 0) == (moving && count == selected));
            }
        CHECK(count == 2);
    };
    draw(300);
    titles(1, false);
    draw(1600);
    titles(1, true);
    shell.selectTrack(2); // same travel as deck 1, different title lane
    draw(50);
    titles(2, false);
    draw(1600);
    titles(2, true);
    shell.state().reduceMotion = true;
    draw(1600);
    titles(0, false);
    shell.state().reduceMotion = false;

    // A deck runs without the sequencer. Its master must advance even on a one-bar pattern.
    rig.decks->setPlaying(0, 0, true);
    rig.run(350);
    auto feed = rig.engine.feed();
    REQUIRE_FALSE(feed.playing);
    REQUIRE(feed.deckBeats > 4);
    host->surface().frame(now, &feed);
    CHECK(shell.state().clockBar == 1);
    constexpr float px = gui::touch::kToCanvas;
    constexpr gui::RectF performanceLights{88 * px, 31 * px, 119 * px, 50 * px};
    // Exercise the untouched default first, then opt in to the second bank.
    REQUIRE(shell.values().get("seq.barMode", 0) == 0);
    REQUIRE(shell.state().maxBars == 4);
    for (int bars : {4, 8})
    {
        if (bars == 8)
            shell.values().set("seq.barMode", 0, 1);
        for (int bar = 0; bar <= bars; ++bar)
        {
            CAPTURE(bars, bar);
            feed.deckBeats = 4.0 * bar;
            feed.leadFrames = 0;
            host->surface().frame(now += 300, &feed);
            REQUIRE(shell.state().maxBars == bars);
            REQUIRE(shell.state().clockBar == bar % bars);
            draw(30);
            surface::LampFrame lamps;
            surface::deckClockLamps(bars, shell.state().clockBar, surface::LampBrightness::Normal, lamps);
            surface::LampFrame reduced;
            surface::deckClockLamps(bars, shell.state().clockBar, surface::LampBrightness::Dimmed1, reduced);
            int cells = 0;
            for (int i = 0; i < 8; ++i)
            {
                using C = hal::Control;
                using L = surface::LampMode;
                const auto lamp = static_cast<C>(static_cast<int>(i < 4 ? C::BarPosition1 : C::Bar1) + i % 4);
                const auto& state = lamps[lamp];
                if (bars == 4 && i < 4)
                {
                    CHECK(state.mode == L::Off);
                    continue;
                }
                const int index = bars == 4 ? i - 4 : i;
                const bool active = index == bar % bars;
                CHECK(state.mode == (active ? L::On : L::Dim));
                CHECK(reduced[lamp].mode == (active ? L::On : L::Off));
                CHECK(state.rgb == (i < 4 ? surface::lampcolour::green : surface::lampcolour::blue));
                const auto rect = gui::BarCounter::cell(performanceLights, bars, index);
                for (const auto& c : dl.commands())
                {
                    if (c.op != gui::DrawCmd::Op::Fill || c.rect.x != rect.x || c.rect.y != rect.y)
                        continue;
                    ++cells;
                    const auto green = (c.argb >> 8) & 255u, blue = c.argb & 255u;
                    CHECK((green > blue) == (i < 4));
                    CHECK((std::max(green, blue) > 200) == active);
                }
            }
            CHECK(cells == bars);
        }
    }
    feed.deckBeats = 16.01;
    feed.bpm = 120;
    feed.leadFrames = 441;
    host->surface().frame(now += 50, &feed);
    CHECK(shell.state().clockBar == 3); // the next bar is rendered but not audible yet
    feed.playing = true;
    feed.heardPpq = 28.5;
    host->surface().frame(now += 50, &feed);
    CHECK(shell.state().clockBar == 7);
    feed.syncSource = 1;
    feed.syncLost = true;
    host->surface().frame(now += 50, &feed);
    CHECK(shell.state().clockBar == -1);
}

TEST_CASE("DriftMix console combines held deck and routed master XY without latching previews", "[driftmix][xyfx]")
{
    Rig rig("driftmix-xy-lights");
    int art = 0;
    for (const auto* name : {"one.wav", "two.wav", "three.wav", "four.wav"})
        tagTone(rig.lib / "Samples" / name, art++);
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int i = 0; i < base::kDecks; ++i)
        REQUIRE(rig.ready(i));
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    platform::shared::MemorySurface screen({800, 480});
    double now = 1000;
    const auto draw = [&] {
        rig.run(12);
        host->frame(screen, now += 75);
    };
    gui::DrawList dl;
    const auto lights = [&](unsigned deck, unsigned master) {
        draw();
        draw();
        CAPTURE(deck, master);
        CHECK(rig.engine.feed().deckXyHeld == deck);
        CHECK(rig.engine.feed().masterXyHeld == master);
        CHECK(shell.feeds().deckXyHeld() == deck);
        CHECK(shell.feeds().masterXyHeld() == master);
        dl.clear();
        shell.frame(dl, now += 50);
        unsigned shown = 0;
        const auto& palette = gui::tokens::classic;
        for (const auto& c : dl.commands())
        {
            if (c.op != gui::DrawCmd::Op::Text || c.rect.y > 180)
                continue;
            const auto text = dl.textOf(c);
            if (text != "XY" && text != "X" && text != "Y")
                continue;
            const int col = static_cast<int>(c.rect.x / 320);
            REQUIRE(col >= 0);
            REQUIRE(col < base::kDecks);
            const auto bit = 1u << col;
            if (gui::baseTextStyle(c.style) == gui::TextStyleId::Label)
            {
                // Sample both halves, clear of the lettering and rounded corners.
                const int x = static_cast<int>(c.rect.x / gui::touch::kToCanvas);
                CHECK((screen.pixel(x - 5, 97) & 0xffffffu) == ((deck & bit ? palette.play : palette.warn) & 0xffffffu));
                CHECK((screen.pixel(x + 5, 97) & 0xffffffu) == ((master & bit ? palette.warn : palette.play) & 0xffffffu));
            }
            else
            {
                CHECK(c.argb == ((deck & bit) && text != "Y" ? palette.play : palette.warn));
                if (text == "Y")
                    continue;
            }
            CHECK((shown & bit) == 0);
            shown |= bit;
        }
        CHECK(shown == (deck | master));
    };
    REQUIRE(shell.open("home"));
    for (int i = 0; i < 6; ++i)
        draw();
    // Artwork leaves the least room between the transport, XY and the fader side.
    REQUIRE(rig.wait([&] {
        const auto* overview = shell.viewAs<gui::screens::DeckOverview>(gui::screens::kDeckOverview);
        return overview && std::ranges::all_of(*overview, [](const auto& d) {
            return d.song && d.song->cover.pixels;
        });
    }));
    for (int i = 0; i < base::kDecks; ++i)
        rig.decks->setPlaying(0, i, true);
    auto& values = shell.values();
    auto* first = rig.decks->pad(0, 0);
    REQUIRE(first);
    first->set("deck.xy.hold", 0, 1);
    values.set("xy.tracks", 0, 0b0100);
    values.set("xy.hold", 0, 1);
    lights(0, 0); // arming HOLD alone does not turn an effect on
    first->set("deck.xy.x", 0, 0.7f);
    values.set("xy.y", 0, 0.6f);
    lights(0, 0); // momentary encoder previews
    rig.decks->touchPad(0, 0, true);
    lights(1, 0);
    rig.decks->touchPad(0, 0, false);
    shell.selectTrack(2);
    lights(1, 0);
    values.set("xy.touch", 0, 1);
    lights(1, 0b0100);
    values.set("xy.touch", 0, 0);
    lights(1, 0b0100);
    auto* fourth = rig.decks->pad(0, 3);
    REQUIRE(fourth);
    fourth->set("deck.xy.hold", 0, 1);
    rig.decks->touchPad(0, 3, true);
    values.set("xy.tracks", 0, 0b1100);
    lights(0b1001, 0b1100);
    rig.decks->touchPad(0, 3, false);
    lights(0b1001, 0b1100);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-console-xy.ppm"));
    values.set("xf.enabled", 0, 0);
    lights(0b1001, 0b1100);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-console-xy-thru.ppm"));
    fourth->set("deck.xy.hold", 0, 0);
    lights(1, 0b1100);
    values.set("xf.enabled", 0, 1);
    values.set("xy.bypass", 0, 1);
    lights(1, 0);
    values.set("xy.bypass", 0, 0);
    values.set("xy.tracks", 0, 0b1001);
    lights(1, 0b1001);
    first->set("deck.xy.hold", 0, 0);
    lights(0, 0b1001); // channel one is still held by MASTER XY
    values.set("xy.tracks", 0, base::xy::kGroupB);
    lights(0, 0b1100);
    const auto* xf = shell.viewAs<gui::screens::XfaderView>(gui::screens::kXfaderView);
    REQUIRE(xf);
    REQUIRE(xf->toggle);
    xf->toggle(1);
    lights(0, 0b1110);
    values.set("xy.tracks", 0, base::xy::kGroupA);
    lights(0, 1);
    values.set("xy.tracks", 0, base::xy::kOutput);
    lights(0, 0); // full mix is not a channel assignment
    values.set("xy.tracks", 0, 0b1010);
    lights(0, 0b1010);
    values.set("xy.hold", 0, 0);
    lights(0, 0);
}

TEST_CASE("DriftMix console header uses the visible edges for its touch targets", "[driftmix]")
{
    using Bar = gui::ContextBar;
    Bar bar;
    gui::ContextBarModel model;
    model.performance = true;
    bar.set(model);
    const auto at = [&](int x) { return bar.hit(static_cast<float>(x) * gui::touch::kToCanvas, 88); };
    CHECK(at(147) == Bar::Bpm);
    CHECK(at(148) == Bar::SyncSource);
    CHECK(at(206) == Bar::SyncSource);
    CHECK(at(210) == Bar::Headphones);
    CHECK(at(299) == Bar::Headphones);
    for (int gap : {85, 207, 300, 388, 476, 564, 652, 721})
        for (int i = 0; i < 3; ++i)
            CHECK(at(gap + i) == Bar::None);
    int x = 303;
    for (const auto key : {Bar::Menu0, Bar::Menu1, Bar::Menu2, Bar::Menu3, Bar::SyncIo, Bar::Menu4})
    {
        CHECK(at(x - 1) == Bar::None);
        CHECK(at(x) == key);
        const int width = key == Bar::SyncIo || key == Bar::Menu4 ? 66 : 85;
        CHECK(at(x + width - 1) == key);
        CHECK(at(x + width) == Bar::None);
        x += width + 3;
    }
    model.preset = true;
    bar.set(model);
    CHECK(at(303) == Bar::None);
    CHECK(at(655) == Bar::PresetCard);
}

TEST_CASE("DriftMix console controls address the touched deck and the selected bus", "[driftmix]")
{
    Rig rig("driftmix-console");
    app::SettingsValues settings;
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    // On the heap: with the hosts and the interface all on the stack, the exception of a failing check ended the program
    // instead of the test.
    const auto interface = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& host = *interface;
    auto& shell = host.shell();
    double now = 1000;
    gui::DrawList dl;
    const auto draw = [&] {
        rig.run(2);
        now += 300;
        dl.clear();
        shell.frame(dl, now);
    };
    const auto finger = [&](hal::TouchEvent::Kind kind, float x, float y) {
        host.touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                    static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
    };
    const auto tap = [&](float x, float y) {
        finger(hal::TouchEvent::Kind::Down, x, y);
        finger(hal::TouchEvent::Kind::Up, x, y);
        draw();
    };
    const auto drew = [&](std::string_view text) {
        return std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
            return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == text;
        });
    };
    REQUIRE(shell.open("home"));
    draw();
    CHECK_FALSE(drew("DECK 4"));
    CHECK_FALSE(drew("DECK 5"));
    CHECK_FALSE(drew("SCENE"));
    CHECK_FALSE(drew("PATTERN"));
    CHECK_FALSE(drew("BAR:BEAT:STEP"));
    CHECK(drew("CLOCK"));
    CHECK(drew("XFADER"));
    const auto checkSides = [&](std::string_view expected) {
        std::string sides;
        for (const auto& cmd : dl.commands())
        {
            if (cmd.op != gui::DrawCmd::Op::Text || cmd.rect.y < 145 || cmd.rect.y >= 179)
                continue;
            const auto text = dl.textOf(cmd);
            if (text != "A" && text != "B")
                continue;
            CHECK(gui::baseTextStyle(cmd.style) == gui::TextStyleId::Title);
            sides += text;
            CHECK(std::ranges::any_of(dl.commands(), [&](const auto& legend) {
                return legend.op == gui::DrawCmd::Op::Text && legend.rect.y >= 350 * gui::touch::kToCanvas &&
                       legend.rect.y < 410 * gui::touch::kToCanvas && legend.rect.x >= 280 * gui::touch::kToCanvas &&
                       legend.rect.x < 502 * gui::touch::kToCanvas && dl.textOf(legend) == text && legend.argb == cmd.argb;
            }));
        }
        CHECK(sides == expected);
    };
    checkSides("AABB");
    const auto* xf = shell.viewAs<gui::screens::XfaderView>(gui::screens::kXfaderView);
    REQUIRE(xf);
    REQUIRE(xf->toggle);
    xf->toggle(1);
    draw();
    checkSides("ABBB");
    xf->toggle(1);
    draw();
    const auto tapRow = [&](float x, int row) { tap(x, static_cast<float>(row) * gui::touch::kToCanvas); };
    tapRow(100, 410); // the DECK tab remains outside SOURCE
    REQUIRE(shell.current().id == "home");
    tapRow(119 * gui::touch::kToCanvas, 408); // below SEQ
    REQUIRE(shell.current().id == "home");
    for (int gap : {97, 187, 277, 502, 610, 700})
        for (int pixel : {gap, gap + 1, gap + 2})
        {
            CAPTURE(pixel);
            tapRow(static_cast<float>(pixel) * gui::touch::kToCanvas, 374);
            REQUIRE(shell.current().id == "home");
            REQUIRE_FALSE(shell.popupOpen());
        }
    for (int row = 0; row < 8; ++row)
    {
        tapRow(static_cast<float>(100 + row) * gui::touch::kToCanvas, 400 + row);
        REQUIRE(shell.current().id == "home");
    }
    tapRow(108 * gui::touch::kToCanvas, 407); // first live pixel beside the DECK cutout
    REQUIRE(shell.current().id == "track.sequence");
    REQUIRE(shell.open("home"));
    draw();
    CHECK_FALSE(drew("SYNC I/O"));
    tapRow(655 * gui::touch::kToCanvas, 82); // bottom left of the header sync key
    REQUIRE(shell.current().id == "mixer.sync");
    REQUIRE(shell.open("home"));
    draw();
    // The performance keys occupy rows 31 through 82. Both margins are inert.
    tapRow(485, 30);
    REQUIRE(shell.current().id == "home");
    tapRow(485, 83);
    REQUIRE(shell.current().id == "home");
    tapRow(14, 59); // outside the left edge of deck 1
    REQUIRE(shell.current().id == "home");
    tapRow(16, 59); // PROJECT starts flush with deck 1
    REQUIRE(shell.current().id == "project");
    tapRow(24, 31); // BACK uses the same full-width key
    REQUIRE(shell.current().id == "home");
    tapRow(1216, 31);
    REQUIRE(shell.current().id == "utility");
    tapRow(70, 82);
    REQUIRE(shell.current().id == "home");
    tapRow(834, 31); // deck 3
    REQUIRE(shell.current().id == "track.browse");
    CHECK(shell.state().selectedTrack == 3);
    REQUIRE(shell.open("home"));
    draw();
    tap(1260, 148); // top right of deck 4, above the old LOAD edge
    REQUIRE(shell.current().id == "track.browse");
    CHECK(shell.state().selectedTrack == 4);
    REQUIRE(shell.open("home"));
    draw();
    tapRow(344 * gui::touch::kToCanvas, 110); // first column of LOAD on deck 2
    REQUIRE(shell.current().id == "track.browse");
    CHECK(shell.state().selectedTrack == 2);
    REQUIRE(shell.open("home"));
    shell.selectTrack(1);
    draw();
    tapRow(502 * gui::touch::kToCanvas, 350); // gap before MASTER
    REQUIRE(shell.current().id == "home");
    tapRow(501 * gui::touch::kToCanvas, 350); // expanded right edge of XFADER
    REQUIRE(shell.current().id == "xfader");
    CHECK(drew("4 BEATS"));
    tapRow(460, 31);
    REQUIRE(shell.current().id == "mixer.cue");
    tapRow(278, 31);
    REQUIRE(shell.current().id == "mixer.sync");
    REQUIRE(shell.open("home"));
    draw();
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int i = 0; i < base::kDecks; ++i)
        REQUIRE(rig.ready(i));
    draw();
    // All eight meters start two pixels below the waveform peaks and end two above the keys' baseline.
    CHECK(std::ranges::count_if(dl.commands(), [](const auto& c) {
        return c.op == gui::DrawCmd::Op::Fill && c.rect.w == 7 && c.rect.h == Catch::Approx(325.8f) &&
               c.rect.y == Catch::Approx(227.8f) && c.rect.bottom() == Catch::Approx(346 * gui::touch::kToCanvas);
    }) == 2 * base::kDecks);
    // Check the adjacent pixels on both sides of each shared button edge.
    tapRow(165, 221); // EQ is a readout, not part of HP CUE
    CHECK(rig.engine.engine().cueSelection().pads == 0);
    tapRow(165, 222);
    CHECK(rig.engine.engine().cueSelection().pads == 1);
    tapRow(134 * gui::touch::kToCanvas, 284); // bottom right of HP CUE
    CHECK(rig.engine.engine().cueSelection().pads == 0);
    tapRow(134 * gui::touch::kToCanvas, 285); // top right of FX
    REQUIRE(shell.current().id == "mixer.busFx");
    REQUIRE(shell.open("home"));
    draw();
    CHECK_FALSE(rig.status(0).playing);
    tapRow(319, 285); // top right of SYNC
    CHECK(rig.track(0, 0).deck.sync);
    CHECK_FALSE(rig.status(0).playing);
    tapRow(135 * gui::touch::kToCanvas, 347); // bottom left of SYNC
    CHECK_FALSE(rig.track(0, 0).deck.sync);
    tapRow(163, 347); // former PLAY key now belongs to FX
    REQUIRE(shell.current().id == "mixer.busFx");
    CHECK_FALSE(rig.status(0).playing);
    REQUIRE(shell.open("home"));
    draw();
    const auto bars = [&] {
        return std::ranges::count_if(dl.commands(), [](const auto& c) {
            return c.op == gui::DrawCmd::Op::Fill && c.rect.x > 50 && c.rect.x < 90 &&
                   c.rect.y > 151 && c.rect.y < 154 && c.rect.w == 6 && c.rect.h == 22;
        });
    };
    const auto playing = [&] {
        return std::ranges::any_of(dl.commands(), [&](const auto& c) {
            return c.op == gui::DrawCmd::Op::Fills && c.rect.y > 145 && c.rect.y < 179 && c.rect.x < 100 &&
                   c.rect.w == Catch::Approx(12 * gui::touch::kToCanvas) &&
                   std::ceil(c.rect.h / gui::touch::kToCanvas) == 13;
        });
    };
    const auto press = [&](hal::Control key) {
        host.control({hal::ControlEvent::Kind::Press, key, 100}, ++now);
        host.control({hal::ControlEvent::Kind::Release, key, 0}, ++now);
        draw();
    };
    draw(); // HOME has finished fading in, including the pause bars.
    CHECK(bars() == 2);
    CHECK_FALSE(playing());
    press(hal::Control::Play);
    CHECK(rig.status(0).playing);
    CHECK(playing());
    CHECK(bars() == 0);
    press(hal::Control::Stop);
    CHECK_FALSE(rig.status(0).playing);
    CHECK_FALSE(playing());
    CHECK(bars() == 2);
    CHECK_FALSE(drew("MUTE"));
    CHECK(drew("FILTER"));
    CHECK(drew("FX"));
    CHECK_FALSE(drew("MASTER XY"));
    CHECK_FALSE(drew("4 WAVES"));
    CHECK_FALSE(drew("2 WAVES"));
    CHECK_FALSE(drew("INTERNAL"));
    CHECK_FALSE(drew("EXTERNAL"));
    const auto volume = [&](int t) { return shell.values().get("track.volume", shell.state().trackScope(t)); };
    const auto drag = [&](float x, float a, float b) {
        finger(hal::TouchEvent::Kind::Down, x, a);
        finger(hal::TouchEvent::Kind::Move, x, b);
        finger(hal::TouchEvent::Kind::Up, x, b);
        draw();
    };
    tapRow(20, 347); // lower-left corner is part of the fader
    CHECK(volume(1) == 0);
    tap(56, 233);
    CHECK(volume(1) == 127);
    drag(56, 300, 460);
    CHECK(volume(1) == Catch::Approx(32).margin(1));
    tap(375, 382); // select and set the next fader in one press
    CHECK(volume(2) == Catch::Approx(64).margin(1));
    CHECK(shell.state().selectedTrack == 2);
    tap(455, 300);
    REQUIRE(shell.current().id == gui::screens::kDeckScreen);
    CHECK(shell.state().selectedTrack == 2);
    CHECK(drew("+4 BEATS"));
    CHECK(drew("LOOP IN"));
    CHECK(drew("LOOP OUT"));
    CHECK(drew("1 BEAT"));
    CHECK(drew("32 BEATS"));
    CHECK_FALSE(drew("1/2 BEAT"));
    CHECK(drew("HALVE"));
    CHECK(drew("DOUBLE"));
    tap(840, 552);
    CHECK(rig.status(1).loop.slip);
    tap(86, 552);
    CHECK(rig.status(1).loop.pending());
    tap(204, 494);
    rig.run(30);
    tap(237, 552);
    REQUIRE(rig.status(1).loop.active);
    CHECK(drew("EXIT"));
    tap(984, 90); // deck 4
    CHECK_FALSE(rig.status(3).loop.slip);
    CHECK_FALSE(rig.status(3).loop.active);
    CHECK(rig.status(1).loop.active);
    CHECK(shell.state().selectedTrack == 4);
    CHECK(shell.current().id == gui::screens::kDeckScreen);
    tap(560, 90); // deck 1
    CHECK(shell.state().selectedTrack == 1);
    REQUIRE(shell.open("home"));
    draw();
    CHECK_FALSE(drew("MIXER"));
    CHECK_FALSE(drew("DECKS"));
    CHECK_FALSE(drew("SOURCE"));
    CHECK(drew("SEQ"));
    CHECK(drew("EXT"));
    CHECK_FALSE(drew("IN 1-2"));
    const auto scope = shell.state().trackScope(1);
    const auto songId = rig.track(0, 0).deck.song;
    shell.values().set("track.type", scope, 0);
    draw();
    CHECK(rig.track(0, 0).type == model::TrackType::Sample);
    CHECK(drew("SMPL 1"));
    CHECK(drew("EDIT SAMPLE"));
    tap(265, 505); // sample strips retain their own SEQ shortcut
    REQUIRE(shell.current().id == "track.sequence");
    REQUIRE(shell.open("home"));
    draw();
    tap(194, 257);
    REQUIRE(shell.current().id == "track.menu");
    REQUIRE(shell.open("home"));
    draw();
    shell.values().set("track.type", scope, 4);
    draw();
    CHECK(rig.track(0, 0).type == model::TrackType::Plugin);
    CHECK(drew("PLUG 1"));
    CHECK(drew("EDIT PLUGIN"));
    CHECK_FALSE(shell.command({gui::screens::kDeckSyncKey, 1}));
    // The bottom shortcut remains, but the plug-in strip itself has SYNC.
    CHECK(std::ranges::count_if(dl.commands(), [&](const auto& cmd) {
        return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == "SEQ";
    }) == 1);
    CHECK_FALSE(drew("MIDI SEQ"));
    tap(265, 505); // plug-in SYNC beside FX
    REQUIRE(shell.current().id == "home");
    CHECK(rig.engine.engine().pluginSync() == 1);
    CHECK(drew("ARMED"));
    CHECK_FALSE(rig.track(0, 0).deck.sync);
    REQUIRE(shell.open("waves.four"));
    draw();
    tap(1090, 195);
    CHECK(rig.engine.engine().pluginSync() == 0);
    REQUIRE(shell.open("waves.two"));
    draw();
    tap(1090, 195);
    CHECK(rig.engine.engine().pluginSync() == 1);
    REQUIRE(shell.open("home"));
    draw();
    tap(194, 285); // the whole waveform area opens EDIT PLUGIN
    REQUIRE(shell.current().id == "track.menu");
    CHECK(rig.engine.engine().pluginSync() == 1);
    REQUIRE(shell.open("home"));
    draw();
    tapRow(245, 380); // bottom SEQ edits the selected plug-in
    REQUIRE(shell.current().id == "track.sequence");
    CHECK(shell.state().selectedTrack == 1);
    CHECK(rig.engine.engine().pluginSync() == 1);
    REQUIRE(shell.open("home"));
    draw();
    tap(265, 505);
    REQUIRE(shell.current().id == "home");
    CHECK(rig.engine.engine().pluginSync() == 0);
    CHECK_FALSE(drew("ARMED"));
    REQUIRE(shell.open("home"));
    draw();
    shell.values().set("track.type", scope, 5);
    REQUIRE(rig.ready(0));
    CHECK(rig.track(0, 0).deck.song == songId);
    draw();
    tapRow(80, 409);
    CHECK_FALSE(shell.popupOpen());
    tapRow(80, 408);
    CHECK_FALSE(shell.popupOpen());
    tapRow(80, 407); // last pixel of the plug key
    REQUIRE(shell.popupOpen());
    shell.back();
    draw();
    tapRow(80, 349); // last pixel of the gap above SOURCE
    CHECK_FALSE(shell.popupOpen());
    CHECK(volume(1) == Catch::Approx(32).margin(1));
    tapRow(80, 350); // top of SOURCE
    REQUIRE(shell.popupOpen());
    shell.back();
    draw();
    REQUIRE(shell.current().id == "home");
    CHECK(volume(1) == Catch::Approx(32).margin(1));
    tap(375, 300);
    drag(375, 300, 460);
    CHECK(volume(2) == Catch::Approx(32).margin(1));
    drag(375, 461, 169);
    CHECK(volume(2) == 127);
    tap(1106, 356);
    CHECK(shell.state().selectedTrack == 4);
    CHECK(rig.engine.engine().cueSelection().pads == 8);
    CHECK_FALSE(rig.track(0, 3).solo);
    tap(1105, 355);
    CHECK(shell.values().get("track.mute", shell.state().trackScope(4)) == 0);
    CHECK(rig.engine.engine().cueSelection().pads == 0);
    tap(1105, 355);
    const auto& afs = rig.engine.engine().analogFilter();
    CHECK_FALSE(shell.command({"mixer.filter", 16}));
    CHECK(afs.route() == engine::afs::Route::Master);
    tapRow(135 * gui::touch::kToCanvas, 222); // first column of FILTER
    CHECK(rig.engine.engine().cueSelection().pads == 8);
    rig.run(6);
    CHECK(afs.track() == 0);
    CHECK_FALSE(afs.active());
    REQUIRE(shell.command({"afs.toggleActive"}));
    rig.run(8);
    REQUIRE(afs.active());
    tap(893, 356);
    rig.run(8);
    REQUIRE(afs.deckGroup() == 5);
    REQUIRE(rig.bus.undo());
    rig.run(8);
    CHECK(afs.deckGroup() == 0);
    CHECK(afs.track() == 0);
    REQUIRE(rig.bus.redo());
    rig.run(8);
    REQUIRE(afs.deckGroup() == 5);
    REQUIRE(shell.open("utility.audio"));
    draw();
    REQUIRE(drew("MIXER MODE"));
    tap(850, 250); // grouped filter needs the internal mixer
    CHECK(shell.values().get("routing.assign", 0) == 0);
    CHECK(drew("INTERNAL"));
    REQUIRE(shell.open("home"));
    draw();
    tap(265, 356);
    rig.run(8);
    CHECK(afs.track() == 2);
    CHECK(afs.deckGroup() == 0);
    tap(893, 356);
    rig.run(8);
    CHECK_FALSE(afs.active());
    CHECK(afs.route() == engine::afs::Route::Master);
    tapRow(790, 285); // top of FX on deck 3
    REQUIRE(shell.current().id == "mixer.busFx");
    CHECK(base::effectScope(shell.state().rackSlot) == base::FxScope::Track);
    CHECK(shell.state().selectedTrack == 3);
    REQUIRE(shell.open("home"));
    draw();
    CHECK_FALSE(shell.open("arranger"));
    CHECK_FALSE(shell.command({"arranger.insertCurrent", 0}));
    shell.values().set("xy.output", 0, 1);
    shell.values().set("xy.tracks", 0, 3);
    shell.values().set("xy.bypass", 0, 1);
    tapRow(1050, 410); // clear margin above the tab
    REQUIRE(shell.current().id == "home");
    tapRow(1050, 409);
    REQUIRE(shell.current().id == "xyfx");
    CHECK(shell.values().get("xy.output", 0) == 1);
    CHECK(shell.values().get("xy.tracks", 0) == 3);
    CHECK(shell.values().get("xy.bypass", 0) == 1);
    CHECK(drew("HP / LINK CUE"));
    CHECK_FALSE(drew("PATTERN"));
    CHECK_FALSE(drew("SCENE"));
    REQUIRE(shell.open("mixer"));
    draw();
    tapRow(1050, 374);
    REQUIRE(shell.current().id == "xyfx");
    CHECK(shell.values().get("xy.output", 0) == 1);
    CHECK(shell.values().get("xy.tracks", 0) == 3);
    CHECK(shell.values().get("xy.bypass", 0) == 1);
    REQUIRE(shell.open("mixer"));
    draw();
    tap(1216, 85); // gear
    REQUIRE(shell.current().id == "utility");
    tap(802, 340); // AUDIO
    REQUIRE(shell.current().id == "utility.audio");
    REQUIRE(drew("MIXER MODE"));
    tap(850, 250);
    CHECK(drew("EXTERNAL"));
    CHECK(shell.values().get("routing.assign", 0) == 1);
    tap(850, 250);
    CHECK(drew("INTERNAL"));
    CHECK(shell.values().get("routing.assign", 0) == 0);
    tap(850, 250);
    REQUIRE(shell.open("mixer"));
    draw();
    CHECK(drew("OUT 1-2"));
    CHECK(drew("OUT 7-8"));
    CHECK_FALSE(drew("EXTERNAL"));
    tap(265, 356);
    rig.run(6);
    REQUIRE(afs.track() == 0);
    tap(893, 356); // a group would destroy physical pair isolation
    rig.run(6);
    CHECK(afs.track() == 0);
    CHECK(afs.deckGroup() == 0);
    CHECK(drew("HP / LINK CUE"));
    tap(460, 94);
    REQUIRE(shell.current().id == "mixer.cue");
    tap(384, 470);
    CHECK(rig.engine.engine().cueSelection().blend == 50);
    tap(880, 470);
    CHECK(rig.engine.engine().cueSelection().blend == base::CueSelection::kSplit);
    REQUIRE(shell.open("home"));
    draw();
    tap(890, 600);
    REQUIRE(shell.current().id == "mixer.busFx");
    CHECK(base::effectScope(shell.state().rackSlot) == base::FxScope::Master);
    tap(1120, 240);
    REQUIRE(shell.current().id == "mixer.meter");
    CHECK(drew("CLOCK"));
    CHECK_FALSE(drew("SCENE"));
    shell.back();
    draw();
    REQUIRE(shell.current().id == "mixer.busFx");
    CHECK(base::effectScope(shell.state().rackSlot) == base::FxScope::Master);
    tap(255, 175); // SEND A inside the master device chain
    REQUIRE(shell.current().id == "mixer.busFx");
    CHECK(base::effectScope(shell.state().rackSlot) == base::FxScope::Send);
    CHECK(drew("CLOCK"));
    CHECK_FALSE(drew("SCENE"));
    REQUIRE(shell.open("home"));
    draw();
    tap(1098, 90); // circular arrows beside Utility
    REQUIRE(shell.current().id == "mixer.sync");
    tap(640, 250);
    CHECK(settings.get("midi.syncSource", 0) == 2);
    tap(380, 346);
    CHECK(settings.get("pdjl.master", 0) == 1);
    CHECK(settings.get("browse.previewMonitor", 0) == 1);
    CHECK(drew("LINK CUE"));
    tap(1150, 580);
    REQUIRE(shell.current().id == "mixer.cue");
    CHECK(settings.get("midi.syncSource", 0) == 2);
    CHECK(drew("LINK SEND"));
}

TEST_CASE("DriftMix refuses a low-memory replacement before disturbing a live set", "[driftmix][deck]")
{
    Rig rig("driftmix-reserve");
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int i = 0; i < base::kDecks; ++i)
    {
        REQUIRE(rig.ready(i));
        rig.decks->setPlaying(0, i, true);
    }
    rig.run(20);
    std::string why;
    {
        struct Reset
        {
            ~Reset() { base::os::assumeAvailableMemory(0); }
        } reset;
        base::os::assumeAvailableMemory(104ull << 20);
        rig.decks->load(0, 2, rig.lib / "Samples" / "two.wav", [&](const base::Error& e) { why = e.message; });
        rig.samples.workers().drain();
    }
    CHECK(why.find("RAM") != std::string::npos);
    CHECK(rig.track(0, 2).deck.song == "song:three");
    rig.run(20);
    for (int i = 0; i < base::kDecks; ++i)
    {
        CHECK(rig.status(i).playing);
        CHECK(rig.status(i).position >= 10000);
        CHECK_FALSE(rig.status(i).waiting);
    }
    // Queue repeated choices for one deck without pumping completions.
    for (int i = 0; i < 16; ++i)
        rig.decks->load(0, 2, rig.lib / "Samples" / (i == 15 ? "four.wav" : "two.wav"), {});
    rig.samples.workers().drain();
    REQUIRE(rig.ready(2));
    CHECK(rig.status(2).name == "four");
    CHECK(rig.status(0).playing);
    CHECK(rig.status(1).playing);
    CHECK(rig.status(3).playing);
}

TEST_CASE("DriftMix Link Send auditions a browser section without loading or leaking to master", "[driftmix]")
{
    Rig rig("driftmix-link-send");
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    const auto map = base::threads::desktopThreadMap();
    platform::shared::LoopbackMidiSystem system(0);
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus);
    rig.samples.setLinkAudition(midi.proDjLink().auditionTarget());
    app::AppContext context;
    context.samples = &rig.samples;
    context.settings = &settings;
    context.midi = &midi;
    context.decks = rig.decks.get();
    const auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                                     fs::path{}, context);
    auto& shell = host->shell();
    engine::AudioTopology topology;
    topology.outputs = 31;
    rig.engine.engine().outputs().setTopology(topology);
    rig.run(4);
    REQUIRE(shell.open("mixer.cue"));
    gui::DrawList dl;
    double now = 1000;
    const auto draw = [&]
    {
        dl.clear();
        shell.frame(dl, now += 250);
    };
    const auto tap = [&](float x, float y)
    {
        using Kind = hal::TouchEvent::Kind;
        for (auto kind : {Kind::Down, Kind::Up})
            host->touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                         static_cast<int>(std::lround(y / gui::touch::kToCanvas))},
                        ++now);
        draw();
    };
    draw();
    tap(310, 590);
    REQUIRE(midi.wanted().linkSend);
    REQUIRE_FALSE(midi.wanted().pdjl);
    platform::shared::MemorySurface screen({800, 480});
    for (int frame = 0; frame < 7; ++frame)
        host->frame(screen, now += 50);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-send.ppm"));
    tap(840, 522);
    REQUIRE(shell.current().id == "track.browse");
    draw();
    const auto row = [&](std::string_view name)
    {
        const auto* view = shell.viewAs<gui::screens::BrowseView>("browse");
        for (std::size_t i = 0; i < view->rows.size(); ++i)
            if (view->rows[i].name == name)
                return static_cast<int>(i);
        return -1;
    };
    REQUIRE(shell.command({"browse.toggle", row("Library")}));
    REQUIRE(rig.wait([&] { return row("Samples") >= 0; }));
    REQUIRE(shell.command({"browse.toggle", row("Samples")}));
    REQUIRE(rig.wait([&] { return row("one.wav") >= 0; }));
    draw();
    const int song = row("one.wav");
    const auto turn = [&](int n) {
        host->control({hal::ControlEvent::Kind::Turn, hal::Control::Selector, static_cast<std::int16_t>(n)}, ++now);
        draw();
    };
    turn(-20);
    for (int i = 0; i < song; ++i)
        turn(1);
    const auto shows = [&](std::string_view label) {
        return std::ranges::any_of(dl.commands(), [&](const auto& c) {
            return c.op == gui::DrawCmd::Op::Text && dl.textOf(c) == label;
        });
    };
    REQUIRE(shows("LINK SEND"));
    CHECK_FALSE(shows("INPUT"));
    REQUIRE(shows("TAP TO SEEK   0%"));
    auto& source = midi.proDjLink().audition();
    // Scrolling must never transmit preview audio.
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    draw();
    rig.samples.workers().drain();
    CHECK(source.generation() == 0);
    CHECK(rig.samples.preview().focused().empty());
    tap(100, 280);
    REQUIRE(rig.wait([&] { return source.generation() != 0; }));
    CHECK_FALSE(rig.engine.engine().preview().active());
    CHECK(rig.run(8) == 0.0f);
    const auto serial = source.generation();
    tap(100, 280);
    REQUIRE(rig.samples.preview().paused(rig.samples.preview().focused()));
    engine::mix::LinkCue::Packet held {};
    REQUIRE(source.render(serial, held));
    CHECK(std::ranges::all_of(held, [](auto s) { return s.left == 0 && s.right == 0; }));
    tap(100, 280);
    REQUIRE(source.generation() == serial);
    CHECK(rig.samples.preview().previewing(rig.samples.preview().focused()));
    CHECK_FALSE(shell.command({"browse.linkSection", song, 1000}));
    REQUIRE(shell.command({"browse.linkSection", song, 250}));
    tap(768, 176); // Past the divider, in the BPM column.
    CHECK(shows("TAP TO SEEK   0%"));
    tap(709, 176);
    CHECK(shows("TAP TO SEEK   90%"));
    for (int frame = 0; frame < 7; ++frame)
        host->frame(screen, now += 50);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-browse.ppm"));
    REQUIRE(rig.wait([&] { return source.generation() && source.generation() != serial; }));
    int packets = 0;
    bool audible = false;
    while (source.generation() && packets < 120)
    {
        engine::mix::LinkCue::Packet data{};
        source.render(source.generation(), data);
        audible |= std::any_of(data.begin(), data.end(), [](auto s) { return std::abs(s.left) > 0.01f; });
        ++packets;
    }
    CHECK(audible);
    CHECK(packets >= 71);
    CHECK(packets <= 73); // last 10% of five seconds, at 7 ms per packet
    CHECK(rig.run(10) == 0.0f);
    CHECK_FALSE(rig.status(0).playing);
    CHECK(rig.track(0, 0).deck.hotCues.empty());
    host->control({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush, 1}, ++now);
    host->control({hal::ControlEvent::Kind::Release, hal::Control::SelectorPush, 0}, ++now);
    draw();
    REQUIRE(shell.current().id == "track.browse");
    CHECK(shows("TAP TO SEEK   0%"));
    REQUIRE(rig.wait([&] { return source.generation() != 0; }));
    CHECK(rig.status(0).load == Load::Empty);
    REQUIRE(shell.command({"browse.linkSection", song, 450}));
    REQUIRE(shell.command({"mixer.setCue", 0, 0}));
    CHECK_FALSE(midi.wanted().linkSend);
    CHECK_FALSE(source.generation());
    CHECK_FALSE(rig.engine.engine().preview().active());
}

TEST_CASE("DriftMix console stops only the selected plug-in while another pattern plays",
          "[driftmix][sync][plugin-stop]")
{
    struct Instrument final : engine::sources::InstrumentSource
    {
        engine::BlockContext last {};
        void push(const engine::notes::NoteEvent&) noexcept override {}
        void allNotesOff(int) noexcept override {}
        bool sounding() const noexcept override { return false; }
        bool playsSequence(bool) const noexcept override { return true; }
        bool render(const engine::BlockContext& ctx, float*, float*) noexcept override
        {
            last = ctx;
            return false;
        }
    } first, second;
    Rig rig("driftmix-plugin-stop");
    auto project = std::make_unique<model::Project>(rig.bus.project());
    project->scenes[0].tracks[0].type = model::TrackType::Plugin;
    project->scenes[0].tracks[2].type = model::TrackType::Plugin;
    rig.bus.replaceProject(std::move(project));
    app::AppContext context;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& core = rig.engine.engine();
    platform::shared::MemorySurface screen({800, 480});
    double now = 1000;
    const auto run = [&] {
        rig.run(12);
        host->frame(screen, now += 75);
    };
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    const auto press = [&](C control) {
        host->control({K::Press, control, 100}, ++now);
        host->control({K::Release, control, 0}, ++now);
    };
    const auto key = [&](C control) {
        press(control);
        run();
    };
    const auto stopAll = [&] {
        host->control({K::Press, C::Shift, 100}, ++now);
        key(C::Stop);
        host->control({K::Release, C::Shift, 0}, ++now);
    };
    run();
    core.setInstrument(0, 0, &first);
    core.setInstrument(0, 2, &second);
    core.setPluginSync(5);
    host->shell().state().selectedTrack = 1;
    key(C::Play);
    REQUIRE(first.last.playing);
    REQUIRE(second.last.playing);
    const auto before = second.last.ppqEnd;
    CHECK(rig.engine.feed().clockLeader == 0);
    key(C::Stop);
    CHECK_FALSE(first.last.playing);
    REQUIRE(second.last.playing);
    CHECK(rig.engine.feed().clockLeader == 2);
    CHECK(second.last.ppqEnd == Catch::Approx(before + 12 * 256 * second.last.bpm / (60 * 44100)));
    key(C::Play);
    CHECK(first.last.playing);
    CHECK(second.last.playing);
    CHECK(first.last.ppqStart == second.last.ppqStart);
    CHECK(rig.engine.feed().clockLeader == 2);
    const auto* strips = host->shell().viewAs<gui::screens::DeckOverview>(gui::screens::kDeckOverview);
    REQUIRE(strips);
    CHECK((*strips)[0].syncDeck == 3); // SYNC DECK 3 after strip 1 rejoins
    host->shell().state().selectedTrack = 3;
    key(C::Stop);
    REQUIRE(first.last.playing);
    CHECK_FALSE(second.last.playing);
    SECTION("The last active plug-in stops the sequencer")
    {
        host->shell().state().selectedTrack = 1;
        key(C::Stop);
    }
    SECTION("PLAY on the last plug-in pauses and continues the sequencer")
    {
        host->shell().state().selectedTrack = 1;
        const double at = first.last.ppqEnd;
        key(C::Play);
        REQUIRE_FALSE(rig.engine.feed().playing);
        key(C::Play);
        CHECK(rig.engine.feed().playing);
        CHECK(first.last.ppqEnd == Catch::Approx(at + 12 * 256 * first.last.bpm / (60 * 44100)));
        CHECK_FALSE(second.last.playing); // continuing must not start a stopped pattern
        stopAll();
    }
    SECTION("STOP just after rejoining still targets the selected plug-in before the next frame")
    {
        press(C::Play);
        key(C::Stop);
        REQUIRE(first.last.playing);
        CHECK_FALSE(second.last.playing);
        host->shell().state().selectedTrack = 1;
        key(C::Stop);
    }
    SECTION("Two quick PLAY presses on a stopped strip leave it stopped")
    {
        press(C::Play);
        key(C::Play);
        CHECK(first.last.playing);
        CHECK_FALSE(second.last.playing);
        stopAll();
    }
    SECTION("A quick STOP then PLAY restarts the last plug-in before the next frame")
    {
        host->shell().state().selectedTrack = 1;
        press(C::Stop);
        key(C::Play);
        CHECK(first.last.playing);
        CHECK(second.last.playing); // fresh start after a full STOP
        CHECK(first.last.ppqEnd == Catch::Approx(12 * 256 * first.last.bpm / (60 * 44100)));
        CHECK(rig.engine.feed().playing);
        stopAll();
    }
    SECTION("A rejoin after PLAY and STOP before the next feed still targets the selected strip")
    {
        const double at = first.last.ppqEnd;
        press(C::Play);
        press(C::Stop);
        key(C::Play);
        CHECK(first.last.playing);
        CHECK(second.last.playing);
        CHECK(rig.engine.feed().clockLeader == 0);
        CHECK(first.last.ppqEnd == Catch::Approx(at + 12 * 256 * first.last.bpm / (60 * 44100)));
        stopAll();
    }
    SECTION("Two quick PLAY presses on a running strip pause and resume only that strip")
    {
        key(C::Play);
        REQUIRE(second.last.playing);
        host->shell().state().selectedTrack = 1;
        const double at = second.last.ppqEnd;
        press(C::Play);
        key(C::Play);
        CHECK(first.last.playing);
        CHECK(second.last.playing);
        CHECK(rig.engine.feed().clockLeader == 2);
        CHECK(second.last.ppqEnd == Catch::Approx(at + 12 * 256 * second.last.bpm / (60 * 44100)));
        stopAll();
    }
    SECTION("SHIFT and STOP still stop both")
    {
        key(C::Play);
        REQUIRE(second.last.playing);
        stopAll();
    }
    CHECK_FALSE(first.last.playing);
    CHECK_FALSE(second.last.playing);
    CHECK_FALSE(rig.engine.feed().playing);
}

TEST_CASE("DriftMix console starts the sequencer at the first synced song position", "[driftmix][sync]")
{
    Rig rig("driftmix-deck-clock");
    auto store = rig.decks->songs();
    const auto path = rig.lib / "Samples" / "phase.wav";
    constexpr int frames = 44100 * 20;
    writeTone(path, frames, 110);
    auto file = services::library::FileSource::open(path);
    REQUIRE(file);
    auto id = services::decks::songIdOf(*file.value());
    REQUIRE(id);
    services::decks::SongData data;
    data.name = "phase";
    data.frames = frames;
    data.sampleRate = 44100;
    data.framesPerColumn = services::decks::SongScan::framesPerColumn(frames, 44100);
    data.analysed = true;
    data.grid = {21000.0, 1000.0}; // 126 BPM, intro before the downbeat
    dsp::SongPeaks peaks(frames, data.framesPerColumn);
    REQUIRE(store->write(id.value(), data, &peaks, store->turn()));
    for (const int t : {2, 0})
    {
        rig.decks->load(0, t, path, {});
        REQUIRE(rig.ready(t));
        REQUIRE(rig.status(t).grid == data.grid);
    }
    rig.decks->setSync(0, 2, true);
    rig.decks->cue(0, 2, true);
    rig.run(5);
    REQUIRE(rig.status(2).cueing);
    CHECK_FALSE(rig.engine.feed().playing);
    rig.decks->cue(0, 2, false);
    rig.run(4);
    constexpr auto cue = 1000 + 18 * 21000 + 5250; // bar 5, a quarter of the way through beat 3
    rig.decks->seek(0, 2, cue);
    REQUIRE(rig.wait([&] { return ! rig.status(2).waiting && rig.status(2).position == cue; }));
    auto& core = rig.engine.engine();
    SECTION("External clock keeps control")
    {
        core.midi().setSyncSource(engine::midi_rt::SyncSource::DinMidi);
        rig.decks->setPlaying(0, 2, true);
        rig.run(6);
        CHECK(rig.status(2).playing);
        CHECK_FALSE(rig.engine.feed().playing);
    }
    SECTION("Internal clock follows the first start, not later starts or loop wraps")
    {
        rig.decks->setPlaying(0, 2, true);
        rig.run(2);
        auto f = rig.engine.feed();
        REQUIRE(f.playing);
        CHECK(f.bpm == 120);
        CHECK(f.patternStep % 16 == 9);
        CHECK(std::abs(f.runStartPpq - 18.25) < 0.00001);
        CHECK(std::abs(f.ppq - 18.25) < 0.025);
        CHECK(std::abs(f.ppq - data.grid.beatsAt(static_cast<double>(rig.status(2).position))) < 0.001);
        rig.decks->loop(0, 2, base::LoopAction::Auto, 8);
        rig.decks->setSync(0, 0, true);
        rig.decks->setPlaying(0, 0, true);
        rig.run(120);
        REQUIRE(rig.status(2).loop.active);
        REQUIRE(rig.status(0).playing);
        CHECK(std::abs(rig.engine.feed().ppq - f.ppq - 120 * 256.0 / 22050) < 0.001);
        rig.decks->setPlaying(0, 2, false);
        rig.run(4);
        CHECK(rig.engine.feed().playing);
        rig.decks->setPlaying(0, 0, false);
        rig.run(4);
        CHECK_FALSE(rig.engine.feed().playing);
        rig.decks->seek(0, 0, 1000 + 6 * 21000);
        REQUIRE(rig.wait([&] { return ! rig.status(0).waiting && rig.status(0).position == 127000; }));
        rig.decks->setPlaying(0, 0, true);
        rig.run(2);
        REQUIRE(rig.engine.feed().playing);
        CHECK(std::abs(rig.engine.feed().ppq - 6.0) < 0.025);
        core.transport().command({engine::TransportCmd::Stop, 1.0});
        rig.run(4);
        CHECK_FALSE(rig.engine.feed().playing);
    }
    SECTION("An unsynced player neither launches the sequence nor prevents a later synced start")
    {
        rig.decks->setPlaying(0, 0, true);
        rig.run(6);
        CHECK_FALSE(rig.engine.feed().playing);
        rig.decks->setPlaying(0, 2, true);
        rig.run(2);
        REQUIRE(rig.engine.feed().playing);
        CHECK(std::abs(rig.engine.feed().ppq - 18.25) < 0.025);
        rig.decks->transport(0, 2, false);
        rig.run(4);
        CHECK(rig.engine.feed().playing);
        rig.decks->transport(0, 0, false);
        rig.run(4);
        CHECK_FALSE(rig.engine.feed().playing);
    }
    SECTION("An intro counts through to beat one, and the end of a song releases the clock")
    {
        rig.decks->seek(0, 2, 0);
        REQUIRE(rig.wait([&] { return ! rig.status(2).waiting && rig.status(2).position == 0; }));
        rig.decks->setPlaying(0, 2, true);
        rig.run(2);
        REQUIRE(rig.engine.feed().playing);
        CHECK(std::abs(rig.engine.feed().ppq - 32 + 1000.0 / 21000) < 0.025);
        rig.run(5);
        CHECK(rig.engine.feed().ppq > 32);
        rig.decks->seek(0, 2, frames - 1000);
        REQUIRE(rig.wait([&] { return ! rig.status(2).playing && ! rig.engine.feed().playing; }));
    }
    SECTION("A manually started sequencer keeps running")
    {
        core.transport().command({engine::TransportCmd::Play, 0.0});
        rig.run(4);
        rig.decks->setPlaying(0, 2, true);
        rig.run(4);
        CHECK(rig.engine.feed().ppq < 1);
        rig.decks->setPlaying(0, 2, false);
        rig.run(4);
        CHECK(rig.engine.feed().playing);
    }
}

TEST_CASE("DriftMix waves switch layouts and pairs without moving the other players", "[driftmix]")
{
    Rig rig("driftmix-waves");
    auto store = rig.decks->songs();
    // Cached test peaks with accents at four distinct recorded tempos. No timing dependency on analysis.
    constexpr int periods[] = {22050, 21000, 19600, 24000};
    constexpr int frames = 44100 * 20;
    for (int i = 0; i < base::kDecks; ++i)
    {
        const std::string name = std::array {"Atlas", "Cascade", "Northern Lights", "Circuit"}[static_cast<std::size_t>(i)];
        const auto path = rig.lib / "Samples" / (name + ".wav");
        writeTone(path, frames, 110 + i * 90);
        tagTone(path, i);
        auto file = services::library::FileSource::open(path);
        REQUIRE(file);
        auto id = services::decks::songIdOf(*file.value());
        REQUIRE(id);
        services::decks::SongData data;
        data.name = name;
        data.frames = frames;
        data.sampleRate = 44100;
        data.framesPerColumn = services::decks::SongScan::framesPerColumn(frames, 44100);
        data.analysed = true;
        data.grid = {static_cast<double>(periods[i]), 0};
        dsp::SongPeaks peaks(frames, data.framesPerColumn);
        for (std::int64_t c = 0; c < peaks.count(); ++c)
        {
            const double beats = static_cast<double>(c * data.framesPerColumn) / data.grid.beat;
            const double phase = beats - std::floor(beats);
            const auto a = static_cast<std::uint8_t>(30 + 145 * std::exp(-7 * phase) + (c * 13 + i) % 23);
            const auto b = static_cast<std::uint8_t>(40 + 120 * std::exp(-12 * std::abs(phase - 0.5)) + c % 19);
            peaks.set(c, {a, b, static_cast<std::uint8_t>(20 + (c * 7) % 33)});
        }
        REQUIRE(store->write(id.value(), data, &peaks, store->turn()));
        rig.decks->load(0, i, path, {});
        REQUIRE(rig.ready(i));
        REQUIRE(rig.status(i).grid == data.grid);
    }
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    platform::shared::MemorySurface screen({800, 480});
    double now = 1000;
    const auto draw = [&] {
        rig.run(8);
        host->frame(screen, now += 46);
    };
    const auto tap = [&](float x, float y) {
        for (auto kind : {hal::TouchEvent::Kind::Down, hal::TouchEvent::Kind::Up})
            host->touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                         static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
        draw();
    };
    REQUIRE(shell.open("home"));
    draw();
    tap(703 * gui::touch::kToCanvas, 600); // left edge of the wave key
    REQUIRE(shell.current().id == "waves.four");
    for (int i = 0; i < 4; ++i)
        tap(1090, 195 + 102.0f * static_cast<float>(i)); // SYNC
    for (int i = 0; i < 4; ++i)
        rig.decks->setPlaying(0, i, true);
    rig.run(432);
    for (int i = 0; i < 6; ++i)
        draw();
    for (int i = 0; i < 4; ++i)
    {
        CHECK(rig.status(i).playing);
        CHECK(rig.track(0, i).deck.sync);
    }
    tap(1200, 303);
    CHECK(rig.engine.engine().cueSelection().pads == 2);
    REQUIRE(rig.wait([&] {
        draw();
        for (int t = 0; t < 4; ++t)
        {
            const auto deck = rig.status(t);
            if (! deck.file)
                return false;
            const auto card = rig.samples.songCards().find(*deck.file, true, {});
            if (! card || ! card->cover.pixels)
                return false;
        }
        return true;
    }));
    draw();
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-wave4.ppm"));
    REQUIRE(shell.open("home"));
    for (int i = 0; i < 7; ++i)
        draw(); // include the full HOME transition
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-console-playing.ppm"));
    checkConsoleEdges(screen);
    shell.values().set("seq.barMode", 0, 0);
    draw();
    REQUIRE(shell.state().maxBars == 4);
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-console-four.ppm"));
    shell.values().set("seq.barMode", 0, 1);
    REQUIRE(shell.open("waves.four"));
    draw();
    tap(990, 505);
    CHECK_FALSE(rig.status(3).playing);
    const auto held = rig.status(3).position;
    tap(820, 600);
    CHECK(shell.state().waveBeats == 4);
    tap(1190, 600);
    CHECK(shell.state().waveBeats == 16);
    tap(995, 600);
    CHECK(shell.state().waveBeats == 8);
    const auto before = rig.status(2).position;
    tap(460, 411 * gui::touch::kToCanvas);
    REQUIRE(shell.current().id == "waves.two");
    CHECK(shell.state().wavePair == 0);
    CHECK(shell.state().selectedTrack == 1);
    for (int i = 0; i < 6; ++i)
        draw();
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-wave2.ppm"));
    CHECK(rig.status(2).position > before);
    CHECK(rig.status(3).position == held);
    CHECK(rig.engine.engine().cueSelection().pads == 2);
    tap(630, 410 * gui::touch::kToCanvas); // 1 + 3
    CHECK(shell.state().wavePair == 1);
    tap(990, 408);
    CHECK(shell.state().selectedTrack == 3);
    CHECK_FALSE(rig.status(2).playing);
    CHECK(rig.status(1).playing);
    tap(1090, 500);
    CHECK(shell.values().get("track.mute", shell.state().trackScope(3)) == 0);
    CHECK(shell.values().get("track.mute", shell.state().trackScope(1)) == 0);
    tap(1200, 300);
    CHECK(rig.status(0).loop.active);
    tap(1200, 300);
    CHECK_FALSE(rig.status(0).loop.active);
    tap(530, 400);
    REQUIRE(shell.current().id == gui::screens::kDeckScreen);
    CHECK(shell.state().selectedTrack == 3);
    for (int i = 0; i < 6; ++i)
        draw();
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-art-player.ppm"));

    // Playback advances while we wait for artwork. Park the paused deck where all six loops fit.
    constexpr int cue = 4 * periods[2];
    rig.decks->seek(0, 2, cue);
    REQUIRE(rig.wait([&] { return ! rig.status(2).waiting && rig.status(2).position == cue; }));
    for (int i = 0; i < 6; ++i)
    {
        tap(92 + 159.0f * static_cast<float>(i), 606);
        const auto loop = rig.status(2).loop;
        REQUIRE(loop.active);
        CHECK(loop.error == base::LoopError::None);
        CHECK(loop.in == cue);
        CHECK(loop.out - loop.in == (periods[2] << i));
    }
    shell.back();
    draw();
    REQUIRE(shell.current().id == "waves.two");
    CHECK(shell.state().wavePair == 1);
    tap(440, 600);
    REQUIRE(shell.current().id == "waves.four");
    shell.back();
    draw();
    REQUIRE(shell.current().id == "home");
    shell.state().shift = true;
    tap(1195, 600); // SHIFT opens the other layout with the same key
    shell.state().shift = false;
    REQUIRE(shell.current().id == "waves.two");
    tap(90, 600);
    REQUIRE(shell.current().id == "home");
    tap(1195, 409 * gui::touch::kToCanvas); // remember the layout and pair across HOME
    REQUIRE(shell.current().id == "waves.two");
    CHECK(shell.state().wavePair == 1);
    tap(980, 295);
    CHECK(shell.current().id == "track.browse");
    CHECK(shell.state().selectedTrack == 1);
}

TEST_CASE("DriftMix line input replaces one deck or joins four players on a fifth insert strip", "[driftmix]")
{
    Rig rig("driftmix-line", 2);
    std::ranges::fill(rig.inputL, 0.125f);
    std::ranges::fill(rig.inputR, -0.0625f);
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    auto& engine = rig.engine.engine();
    platform::shared::MemorySurface screen({800, 480});
    double now = 1000;
    const auto draw = [&] {
        rig.run(6);
        host->frame(screen, now += 50);
    };
    const auto tap = [&](float x, float y) {
        for (auto kind : {hal::TouchEvent::Kind::Down, hal::TouchEvent::Kind::Up})
            host->touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                         static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
        draw();
    };
    REQUIRE(shell.open("mixer"));
    draw();
    CHECK(engine.lineInput().route == 0);
    host->control({hal::ControlEvent::Kind::Press, hal::Control::Play, 100}, ++now);
    host->control({hal::ControlEvent::Kind::Release, hal::Control::Play, 0}, ++now);
    draw();
    CHECK_FALSE(rig.engine.feed().playing);
    CHECK(rig.left.back() == 0);
    CHECK_FALSE(shell.command({"mixer.line", 6, 100}));
    CHECK_FALSE(shell.command({"mixer.line", 5, 128}));
    tap(330, 409 * gui::touch::kToCanvas); // EXT opens IN 1-2
    REQUIRE(shell.current().id == "mixer.line");
    tap(1150, 295);
    REQUIRE(engine.lineInput().route == 5);
    for (int i = 0; i < 6; ++i)
        draw();
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-line.ppm"));
    REQUIRE(shell.open("utility.audio"));
    draw();
    tap(850, 250); // 5 THRU cannot share the four output pairs
    REQUIRE(shell.current().id == "mixer.line");
    CHECK(engine.lineInput().route == 5);
    CHECK(shell.values().get("routing.assign", 0) == 0);
    const auto l = rig.left.back(), r = rig.right.back();
    REQUIRE(l > 0.001f);
    CHECK(r == Catch::Approx(-l * 0.5f));
    tap(1150, 420);
    CHECK(engine.lineInput().mute);
    CHECK(rig.left.back() == 0);
    tap(1150, 420);
    tap(730, 420);
    CHECK(engine.lineInput().level == 95);
    CHECK(rig.left.back() < l);
    tap(910, 420);
    CHECK(rig.left.back() == Catch::Approx(l));
    tap(780, 580);
    CHECK(engine.cueSelection().input == base::CueInput::Stereo);
    tap(780, 580);
    for (int i = 1; i <= 4; ++i)
    {
        tap(110 + static_cast<float>(i) * 209, 295);
        CHECK(engine.lineInput().route == i);
        CHECK(rig.left.back() == Catch::Approx(l));
        CHECK(rig.right.back() == Catch::Approx(r));
        tap(1150, 420);
        CHECK(rig.left.back() == 0);
        tap(1150, 420);
    }
    tap(115, 295);
    CHECK(rig.left.back() == 0);

    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int i = 0; i < base::kDecks; ++i)
    {
        REQUIRE(rig.ready(i));
        rig.decks->setPlaying(0, i, true);
    }
    REQUIRE(shell.open("mixer.line"));
    draw();
    tap(530, 295); // deck two
    REQUIRE(engine.lineInput().route == 2);
    const auto parked = rig.status(1).position;
    draw();
    CHECK_FALSE(rig.status(1).playing);
    CHECK(rig.status(1).position == parked);
    CHECK(rig.track(0, 1).deck.song == "song:two");
    REQUIRE(shell.open("mixer"));
    draw();
    tap(580, 500); // LIVE on the replaced channel
    REQUIRE(shell.current().id == "mixer.line");
    CHECK(shell.state().selectedTrack == 2);
    CHECK_FALSE(shell.command({gui::screens::kDeckPlay}));
    for (auto key : {hal::Control::Play, hal::Control::Stop})
    {
        host->control({hal::ControlEvent::Kind::Press, key, 100}, ++now);
        host->control({hal::ControlEvent::Kind::Release, key, 0}, ++now);
        draw();
        CHECK_FALSE(rig.status(1).playing);
        CHECK(rig.status(1).position == parked);
        CHECK_FALSE(rig.engine.feed().playing);
    }
    host->control({hal::ControlEvent::Kind::Press, hal::Control::Pad2, 100}, ++now);
    host->control({hal::ControlEvent::Kind::Release, hal::Control::Pad2, 0}, ++now);
    draw();
    CHECK_FALSE(rig.status(1).playing);
    CHECK(rig.status(0).playing);
    CHECK(rig.status(2).playing);
    CHECK(rig.status(3).playing);
    tap(1150, 295);
    REQUIRE(engine.lineInput().route == 5);
    REQUIRE(shell.command({gui::screens::kDeckPlay}));
    draw();
    for (int i = 0; i < base::kDecks; ++i)
        CHECK(rig.status(i).playing);
    const auto select = [&](int unit, model::EffectType type) {
        return domain::selectFxType(rig.bus, static_cast<int>(base::insertFxSlot(unit)), 0, base::kLineTrack, type);
    };
    CHECK(select(0, model::EffectType::Compressor));
    CHECK(select(1, model::EffectType::Chorus));
    CHECK(select(2, model::EffectType::MultiModeFilter));
    CHECK_FALSE(select(3, model::EffectType::Distortion));
    tap(1100, 590);
    REQUIRE(shell.current().id == "line.rack");
    CHECK(shell.state().selectedTrack == 5);
    const auto* slots = shell.viewAs<gui::screens::FxSlotsView>("fx.slots");
    REQUIRE(slots);
    CHECK(slots->trackRoom == 3);
    for (int i = 0; i < 6; ++i)
        draw();
    REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-line-rack.ppm"));
    for (int unit = 0; unit < 3; ++unit)
        CHECK(engine.fx().pendingType(engine::fxbank::insertSlot(base::kLineTrack, unit)) >= 0);
    CHECK(engine.fx().pendingType(engine::fxbank::insertSlot(base::kLineTrack, 3)) < 0);
    shell.back();
    draw();
    CHECK(shell.current().id == "mixer.line");
    CHECK(shell.state().selectedTrack == 2);
    CHECK(engine.lineInput().route == 5);
    tap(115, 295);
    CHECK(engine.lineInput().route == 0);
    tap(150, 580);
    REQUIRE(shell.current().id == "home");
    REQUIRE(shell.open("utility.audio"));
    draw();
    tap(850, 250);
    CHECK(shell.values().get("routing.assign", 0) == 1);
    CHECK_FALSE(shell.command({"mixer.line", 5, 100}));
    CHECK(shell.command({"mixer.line", 3, 100}));
    rig.project({});
    rig.bus.flush(); // deliver the project change to the same observers as the application
    draw();
    CHECK(engine.lineInput().route == 0);
}

TEST_CASE("DriftMix writes a tagged browser row once and drops stale header reads", "[driftmix][browse-index]")
{
    namespace lib = services::library;
    const auto root = folder("browser-header");
    const auto song = root / "Samples" / "tagged.mp3";
    std::ofstream(song, std::ios::binary) << testart::id3(1, true);
    const auto stamp = lib::DriveIndex::key(song);
    REQUIRE(stamp);
    lib::SongIndex index;
    index.setStore(std::make_shared<services::decks::SongStore>(root / "Songs"));
    const auto records = root / "Songs/Index/tracks.idx";
    const auto disk = index.drive();
    REQUIRE_FALSE(index.readHeader(song, stamp, 99, [] { return true; }).complete());
    CHECK(disk->find(stamp).seconds == 0);
    const auto tags = index.readHeader(song, stamp, 120, {});
    REQUIRE(tags.tempo == 12400);
    REQUIRE(tags.keyName() == "9A");
    CHECK(disk->find(stamp).tags == tags);
    CHECK(disk->find(stamp).seconds == 120);
    const auto bytes = fs::file_size(records);
    CHECK(index.readHeader(song, stamp, 120, {}) == tags);
    CHECK(fs::file_size(records) == bytes);
    CHECK(index.readHeader(song, stamp, 121, {}) == tags);
    CHECK(fs::file_size(records) == 2 * bytes); // the first read also wrote just one record
    std::ofstream(song, std::ios::binary | std::ios::app) << "changed";
    CHECK_FALSE(index.readHeader(song, stamp, 122, {}).complete());
    CHECK(disk->find(stamp).seconds == 121);
}

TEST_CASE("DriftMix artwork reads ID3, FLAC, and sidecars and bounds broken images", "[driftmix][artwork]")
{
    const auto dir = folder("driftmix-tags") / "Samples";
    const auto get = [](const fs::path& file) { return services::library::readSongInfo(file); };
    auto path = dir / "test.mp3";
    for (bool modern : {false, true})
    {
        std::ofstream(path, std::ios::binary) << testart::id3(1, modern);
        const auto song = get(path);
        CHECK(song.title == "Cascade");
        CHECK(song.artist == "West End");
        CHECK(song.key == "9A");
        CHECK(song.bpm == "124");
        REQUIRE(song.pixels.size() == base::SongInfo::kSize * base::SongInfo::kSize);
        CHECK(song.pixels.front() == 0xffff7140u);
        CHECK(song.pixels[5] == 0xff17263du);
    }
    const auto image = testart::png(0);
    const auto block = testart::word(3) + testart::word(9) + "image/png" + std::string(20, 0) +
                       testart::word(static_cast<std::uint32_t>(image.size())) + image;
    std::string data("\0\0\0\0\3\0\0\0", 8);
    for (std::string_view comment : {"title=Signal", "BPM=102.75", "initialKey=C# minor"})
    {
        data.push_back(static_cast<char>(comment.size()));
        data.append(3, '\0');
        data.append(comment);
    }
    path = dir / "test.flac";
    std::ofstream(path, std::ios::binary) << "fLaC" << testart::word(0x04000000u + static_cast<unsigned>(data.size()))
        << data << testart::word(0x86000000u + static_cast<unsigned>(block.size())) << block;
    CHECK(get(path).title == "Signal");
    const auto flac = services::library::SongIndex().read(path, false);
    CHECK(flac.tempo == 10275);
    CHECK(flac.keyName() == "12A");
    CHECK(services::library::readSongInfo(path, false).pixels.empty());
    const auto art = get(path);
    REQUIRE(art.pixels.size() == base::SongInfo::kSize * base::SongInfo::kSize);
    // The 64-pixel source's six-pixel vertical stripe covers half the fifth output pixel.
    CHECK(art.pixels[3] == 0xff5fe7ffu);
    CHECK(art.pixels[4] == 0xff3b879eu);
    CHECK(art.pixels[5] == 0xff17263du);
    path = dir / "one.wav";
    CHECK(get(path).pixels.empty());
    std::ofstream(dir / "one.png", std::ios::binary) << image.substr(0, 19);
    CHECK(get(path).pixels.empty());
    std::ofstream(dir / "cover.png", std::ios::binary) << image;
    REQUIRE(get(path).pixels.size() == base::SongInfo::kSize * base::SongInfo::kSize);
    std::ofstream(dir / "one.png", std::ios::binary) << testart::png(1);
    CHECK(get(path).pixels != get(dir / "two.wav").pixels);
    fs::remove(dir / "cover.png");
    auto corrupt = testart::id3(0, true);
    corrupt.replace(6, 4, 4, 127);
    std::ofstream(dir / "bad.mp3", std::ios::binary) << corrupt;
    CHECK(get(dir / "bad.mp3").pixels.empty());
}

TEST_CASE("DriftMix centres a tiny transparent cover without colour fringes", "[driftmix][artwork]")
{
    const auto dir = folder("driftmix-small-art") / "Samples";
    // Crop off two green sides. The centre is opaque red beside transparent blue.
    const auto edge = testart::word(0x00ff00ffu);
    const auto row = std::string(1, '\0') + edge + testart::word(0xff0000ffu) + testart::word(0x0000ff00u) + edge;
    std::ofstream(dir / "cover.png", std::ios::binary) << testart::pngRows(4, 2, row + row, true);
    const auto art = services::library::readSongInfo(dir / "one.wav");
    constexpr int size = base::SongInfo::kSize;
    REQUIRE(art.pixels.size() == size * size);
    CHECK(art.pixels.front() == 0xffff0000u);
    CHECK(art.pixels[size / 2] == 0x80ff0000u);
    CHECK(art.pixels.back() == 0u);
}

TEST_CASE("DriftMix artwork coalesces scroll requests and invalidates on media change", "[driftmix][artwork]")
{
    const auto dir = folder("driftmix-art-cache") / "Samples";
    const auto a = dir / "one.wav", b = dir / "two.wav";
    tagTone(a, 0);
    tagTone(b, 1);
    services::library::Workers workers(1);
    app::SongCards cache;
    int done = 0;
    CHECK_FALSE(cache.find(a, true, [&] { FAIL("stale selection"); }));
    cache.frame(workers, 0);
    CHECK_FALSE(cache.find(b, true, [&] { ++done; }));
    cache.frame(workers, 80);
    cache.frame(workers, 140);
    CHECK_FALSE(cache.loadingFrom(dir.string()));
    cache.frame(workers, 200);
    CHECK(cache.loadingFrom(dir.string()));
    workers.drain();
    REQUIRE(done == 1);
    const auto card = cache.find(b, true, {});
    REQUIRE(card);
    CHECK(card->info.title == "Cascade");
    CHECK(cache.find(b, false, {}) == card);
    CHECK_FALSE(cache.find(a, false, {}));
    cache.frame(workers, 300);
    cache.frame(workers, 440);
    cache.clear();
    workers.drain();
    CHECK_FALSE(cache.loadingFrom(dir.string()));
    CHECK_FALSE(cache.find(b, false, {}));
    CHECK_FALSE(cache.find(a, false, {}));
}

TEST_CASE("DriftMix drops a removed row mid-scan and fills its replacement", "[driftmix][music]")
{
    const auto dir = folder("driftmix-index-reselect") / "Samples";
    const auto file = dir / "two.wav";
    tagTone(file, 1);
    services::library::Workers workers(1);
    app::SongCards cards;
    auto row = std::make_shared<base::SongTags>();
    const std::weak_ptr<base::SongTags> removed = row;
    cards.measure(file, row, app::SongCards::Priority::Focus, [] { FAIL("removed row redrawn"); });
    cards.frame(workers, 0);
    REQUIRE(cards.loadingFrom(dir.string()));
    row.reset(); // The worker and its queued completion must not keep a browser row alive.
    CHECK(removed.expired());
    workers.drain();
    CHECK_FALSE(cards.loadingFrom(dir.string()));

    row = std::make_shared<base::SongTags>();
    int updates = 0;
    cards.measure(file, row, app::SongCards::Priority::Focus, [&] { ++updates; });
    cards.frame(workers, 10);
    workers.drain();
    CHECK(updates == 1);
    CHECK(row->keyName() == "9A");
    CHECK(row->tempo == 12400);
}

TEST_CASE("DriftMix prioritises highlighted music and drops stale scans", "[driftmix][music]")
{
    const auto dir = folder("driftmix-index-queue") / "Samples";
    const auto a = dir / "one.wav", b = dir / "two.wav";
    tagTone(a, 0);
    tagTone(b, 1);
    services::library::Workers workers(1);
    app::SongCards cards;
    using Priority = app::SongCards::Priority;
    auto first = std::make_shared<base::SongTags>();
    auto second = std::make_shared<base::SongTags>();
    int updates = 0;
    cards.measure(a, first, Priority::Sort, [&] { FAIL("offscreen scan won"); });
    cards.measure(b, second, Priority::Focus, [&] { ++updates; });
    cards.measure(a, first, Priority::Visible, [&] { FAIL("highlight lost priority"); });
    cards.frame(workers, 0);
    REQUIRE(cards.loadingFrom(dir.string()));
    workers.drain();
    CHECK(updates == 1);
    CHECK(second->keyName() == "9A");
    CHECK(second->tempo == 12400);
    CHECK_FALSE(first->complete());
    cards.measure(a, first, Priority::Visible, [&] { FAIL("media removed"); });
    cards.frame(workers, 10);
    cards.clear();
    workers.drain();
    CHECK_FALSE(cards.loadingFrom(dir.string()));
    CHECK_FALSE(first->complete());
    cards.measure(a, first, Priority::Sort, [&] { FAIL("row removed"); });
    first.reset();
    cards.frame(workers, 20);
    CHECK_FALSE(cards.loadingFrom(dir.string()));
}

TEST_CASE("DriftMix resumes the same song across repeated refill and preview holds", "[driftmix][music]")
{
    using services::library::AnalysisLoad;
    using services::library::SongIndex;
    const auto file = folder("driftmix-scan-resume") / "Samples" / "pulse.wav";
    writeSignal(file, 44100 * 18, [](int i) {
        const double t = 6.283185307 * i / 44100;
        return (i % 22050 < 16000 ? 7000 : 0) *
               (std::sin(t * 261.63) + std::sin(t * 329.63) + std::sin(t * 392.0));
    });
    int baseline = 0;
    const auto expected = SongIndex().read(file, true, [&] { ++baseline; return false; });
    REQUIRE(expected.estimatedTempo);
    REQUIRE(expected.estimatedKey);

    auto load = std::make_shared<AnalysisLoad>();
    SongIndex index(load);
    int total = 0;
    base::SongTags result;
    for (int attempt = 0; attempt < 10 && ! result.complete(); ++attempt)
    {
        int calls = 0;
        // A different worker can pick up the next job. No old callback or
        // thread-local pacing scope may be retained across the interruption.
        std::thread worker([&] {
            result = index.read(file, true, [&] {
                if (++calls == 70)
                {
                    if (attempt % 2)
                        load->preview = true;
                    else
                        load->stream = AnalysisLoad::Stream::Urgent;
                }
                return false;
            });
        });
        worker.join();
        total += calls;
        if (index.held())
        {
            REQUIRE_FALSE(result.complete());
            load->stream = AnalysisLoad::Stream::Idle;
            load->preview = false;
            CHECK_FALSE(index.read(file, false).complete());
        }
    }
    REQUIRE(result.checked);
    CHECK(total > 140);
    CHECK(total < baseline + 60);
    CHECK(result.tempo == expected.tempo);
    CHECK(result.key == expected.key);
    CHECK(index.read(file, false).checked);
}

TEST_CASE("DriftMix discards interrupted analysis on cancel, media change or file replacement", "[driftmix][music]")
{
    using services::library::AnalysisLoad;
    const auto file = folder("driftmix-scan-reset") / "Samples" / "two.wav";
    auto load = std::make_shared<AnalysisLoad>();
    services::library::SongIndex index(load);
    int calls = 0;
    const auto pause = [&] {
        if (++calls == 60)
            load->audio = 0.9f;
        return false;
    };
    REQUIRE_FALSE(index.read(file, true, pause).complete());
    REQUIRE(index.held());
    load->audio = 0;

    SECTION("new tags supersede the paused decoder")
    {
        tagTone(file, 1);
        const auto result = index.read(file, true);
        CHECK(result.tempo == 12400);
        CHECK(result.keyName() == "9A");
        CHECK_FALSE(result.estimatedTempo);
        CHECK_FALSE(result.estimatedKey);
        return;
    }
    SECTION("cancel during a retry")
    {
        calls = 0;
        CHECK_FALSE(index.read(file, true, [&] { return ++calls == 20; }).complete());
    }
    SECTION("remove the media while paused")
    {
        index.clear();
    }
    SECTION("remove the media during a retry")
    {
        calls = 0;
        CHECK_FALSE(index.read(file, true, [&] {
            if (++calls == 20)
                index.clear();
            return false;
        }).complete());
        CHECK(calls <= 21);
    }
    CHECK_FALSE(index.read(file, false).complete());
    // The next job must read all ten seconds, even after an aborted retry.
    calls = 0;
    CHECK(index.read(file, true, [&] { ++calls; return false; }).checked);
    CHECK(calls >= 441000 / 2048);
}

TEST_CASE("DriftMix browser analysis yields to four playing decks and retries after recovery", "[driftmix][music]")
{
    Rig rig("driftmix-analysis-safety");
    const auto file = rig.lib / "Samples" / "test.wav";
    writeSignal(file, 44100 * 15, [](int i) {
        const double t = 6.283185307 * i / 44100;
        return (i % 22050 < 10000 ? 7000 : 0) *
               (std::sin(t * 261.63) + std::sin(t * 329.63) + std::sin(t * 392.0));
    });
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int t = 0; t < base::kDecks; ++t)
        REQUIRE(rig.ready(t));
    for (int t = 0; t < base::kDecks; ++t)
        rig.decks->setPlaying(0, t, true);
    REQUIRE(rig.run(8) > 0.01f);

    auto& cards = rig.samples.songCards();
    auto& scheduler = rig.samples.scheduler();
    const auto index = cards.index();
    // A stream refill can preempt the read after the initial hold check. Resume an
    // interrupted scan until we actually exercise the audio-load threshold mid-decode.
    int chunks = 0;
    const auto injectPressure = [&] {
        if (index->held())
            return false;
        chunks = 0;
        const auto partial = index->read(file, true, [&] {
            if (++chunks == 15)
                scheduler.observeAudioStats(0.85f, 0);
            return false;
        });
        REQUIRE_FALSE(partial.complete());
        REQUIRE_FALSE(partial.checked);
        return chunks >= 15;
    };
    REQUIRE(rig.wait(injectPressure));
    CHECK(chunks < 20);
    CHECK(index->held());

    auto tags = std::make_shared<base::SongTags>();
    int published = 0;
    cards.measure(file, tags, app::SongCards::Priority::Focus, [&] { ++published; });
    scheduler.observeAudioStats(0.1f, 1);
    for (int i = 0; i < 20; ++i)
    {
        scheduler.observeAudioStats(0.1f, 1);
        CHECK(rig.run(1) > 0.001f);
        CHECK_FALSE(cards.loadingFrom(rig.lib.string()));
    }
    CHECK_FALSE(tags->complete());
    CHECK(published == 0);
    for (int i = 0; i < 120; ++i)
        scheduler.observeAudioStats(0.1f, 1);
    REQUIRE(scheduler.audioLoad() < services::library::AnalysisLoad::kBusy);
    // Audio load has recovered. The stream worker publishes its own pressure
    // independently, and can still be filling one of the four decks.
    using Stream = services::library::AnalysisLoad::Stream;
    for (int i = 0; i < 1000 && scheduler.analysisLoad()->stream.load() == Stream::Urgent; ++i)
        std::this_thread::sleep_for(std::chrono::milliseconds(1));
    REQUIRE_FALSE(index->held());
    CHECK_FALSE(index->read(file, false).complete());
    scheduler.analysisLoad()->preview.store(true);
    cards.frame(rig.samples.workers(), 0);
    CHECK_FALSE(cards.loadingFrom(rig.lib.string()));
    scheduler.analysisLoad()->preview.store(false);
    // Run at playback speed while the background worker finishes the song.
    for (int i = 0; i < 360 && ! published; ++i)
    {
        CHECK(rig.run(1) > 0.001f);
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto status = rig.status(t);
            REQUIRE(status.playing);
            REQUIRE_FALSE(status.waiting);
            REQUIRE(status.error.empty());
        }
        std::this_thread::sleep_for(std::chrono::microseconds(5805));
    }
    CHECK(published == 1);
    CHECK(tags->keyName() == "8B");
    CHECK(std::abs(int(tags->tempo) - 12000) < 50);
    CHECK(index->read(file, false).checked);
}

TEST_CASE("DriftMix FILES auditions only a manual file action", "[driftmix][music][preview]")
{
    Rig rig("driftmix-manual-files");
    const auto file = rig.lib / "z-test.wav";
    writeTone(file, 441000, 330);
    tagTone(file, 1);
    app::Document document({.dataDir = rig.lib, .resume = false, .autosave = false});
    app::AppContext context;
    context.document = &document;
    context.samples = &rig.samples;
    auto host = std::make_unique<app::GuiHost>(document.bus(), &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    shell.state().reduceMotion = true;
    double now = 1000;
    const auto shows = [&](std::string_view text) {
        gui::DrawList draw;
        host->router().frame(++now);
        shell.frame(draw, ++now);
        return std::ranges::any_of(draw.commands(), [&](const auto& cmd) {
            return cmd.op == gui::DrawCmd::Op::Text && draw.textOf(cmd) == text;
        });
    };
    using Key = gui::TextKey;
    REQUIRE(host->router().command({"system.files"}));
    REQUIRE(shows("LIBRARY"));
    REQUIRE(shell.textKey(Key::Return));
    REQUIRE(rig.wait([&] { return shows("NEW FOLDER"); }));
    REQUIRE(shell.textKey(Key::End));
    REQUIRE(shows("z-test.wav"));
    std::this_thread::sleep_for(std::chrono::milliseconds(150));
    rig.run(4);
    rig.samples.workers().drain();
    auto& preview = rig.samples.preview();
    CHECK(preview.focused().empty());
    CHECK(preview.playing().empty());
    REQUIRE(shell.textKey(Key::Return));
    REQUIRE(shows("PREVIEW"));
    CHECK(preview.playing().empty());
    REQUIRE(shell.textKey(Key::Return));
    REQUIRE(rig.wait([&] { return preview.playing() == file; }));
    REQUIRE(shell.textKey(Key::Return));
    CHECK(preview.paused(file));
    CHECK_FALSE(preview.previewing(file));
    REQUIRE(shell.textKey(Key::Return));
    REQUIRE(rig.wait([&] { return preview.previewing(file); }));
    REQUIRE(shell.textKey(Key::Escape));
    CHECK(preview.playing().empty());
    REQUIRE(rig.wait([&] { return shows("NEW FOLDER"); }));
    shell.home();
}

TEST_CASE("DriftMix keeps the browser still during a wandering tap or sideways swipe", "[driftmix][music]")
{
    gui::BrowseScroll motion;
    int first = 8, selected = -1;
    auto touch = [&](std::int16_t kind, std::int16_t x, std::int16_t y, double now) {
        hal::ControlEvent e {hal::ControlEvent::Kind::Touch, hal::Control::Screen, kind, 0, 0, x, y};
        REQUIRE(motion.handle(e, now, false, 40, first, [&](int row, bool) { selected = row; }));
        CHECK_FALSE(motion.moving());
        CHECK(motion.offset() == 0);
        CHECK(first == 8);
    };
    using namespace gui::touch;
    touch(kDown, 330, 250, 0);
    touch(kDrag, 354, 231, 16);
    touch(kDrag, 315, 269, 32);
    CHECK(selected == -1);
    touch(kUp, 315, 269, 48);
    CHECK(selected == 10);

    selected = -1;
    touch(kDown, 330, 250, 100);
    touch(kDrag, 355, 240, 116);
    touch(kUp, 330, 250, 132);
    CHECK(selected == -1);
}

TEST_CASE("DriftMix touch scrolling follows the drag and catches a flick without selecting", "[driftmix][music]")
{
    gui::BrowseScroll motion;
    int first = 0, selected = -1;
    auto touch = [&](std::int16_t kind, std::int16_t y, double now, bool reduced = false) {
        hal::ControlEvent e {hal::ControlEvent::Kind::Touch, hal::Control::Screen, kind};
        e.x = 330;
        e.y = y;
        REQUIRE(motion.handle(e, now, reduced, 40, first, [&](int i, bool) { selected = i; }));
    };
    using namespace gui::touch;
    touch(kDown, 300, 10);
    touch(kDrag, 280, 40);
    CHECK(first == 0);
    CHECK(motion.offset() == 32);
    touch(kDrag, 220, 80);
    CHECK(first == 1);
    CHECK(motion.offset() == 52);
    touch(kUp, 220, 90);
    CHECK(motion.animating());
    motion.frame(165, first);
    CHECK(first >= 2);
    touch(kDown, 300, 170);
    const int caught = first;
    const float offset = motion.offset();
    touch(kDrag, 288, 186); // A tap to stop a flick must not start another one.
    CHECK(first == caught);
    CHECK(motion.offset() == offset);
    touch(kUp, 288, 202);
    CHECK(selected == -1);
    motion.frame(800, first);
    CHECK(first == caught + (offset >= gui::ListTable::kRowH / 2 ? 1 : 0));
    CHECK_FALSE(motion.moving());
    CHECK(motion.offset() == 0);
    touch(kDown, 200, 840);
    touch(kUp, 201, 920);
    CHECK(selected == first + 1);
    selected = -1;
    touch(kDown, 375, 1000);
    touch(kDrag, 240, 1050);
    touch(kUp, 240, 1060, true);
    CHECK_FALSE(motion.moving());
    CHECK(motion.offset() == 0);
    first = 34;
    touch(kDown, 260, 1100);
    touch(kUp, 150, 1150);
    motion.frame(1600, first);
    CHECK(first == 34);
    CHECK(selected == -1);
}

TEST_CASE("DriftMix corrects half tempo and triplet errors on separated pulses", "[driftmix][music]")
{
    const auto dir = folder("music-pulses");
    services::library::SongIndex index;
    constexpr int rate = 22050;
    for (int bpm : {71, 112, 126, 130, 170, 175})
    {
        CAPTURE(bpm);
        const auto path = dir / (std::to_string(bpm) + ".wav");
        const int period = 60 * rate / bpm;
        const int count = 18 * rate / period;
        const int frames = count * period;
        writeTone(path, frames, 0);
        {
            std::ofstream f(path, std::ios::binary | std::ios::in | std::ios::out);
            f.seekp(24);
            put32(f, rate);
            put32(f, rate * 2);
            f.seekp(44);
            const bool minor = bpm != 170;
            const double root = bpm == 112 ? 146.83 : bpm == 170 ? 220.0 : 233.08;
            std::vector<std::int16_t> chord(static_cast<std::size_t>(period));
            for (int i = 0; i < period * 0.56; ++i)
            {
                const double t = 6.283185307 * root * i / rate;
                const int level = bpm == 130 ? 7 : 6000;
                chord[i] = static_cast<std::int16_t>(level * (std::sin(t) + std::sin(t * (minor ? 1.189207 : 1.259921))
                                                               + std::sin(t * 1.498307)));
            }
            const std::vector<std::int16_t> rest(static_cast<std::size_t>(period));
            for (int i = 0; i < count; ++i)
            {
                const auto& hit = bpm == 126 && i % 13 == 4 ? rest : chord;
                f.write(reinterpret_cast<const char*>(hit.data()), period * 2);
            }
        }
        const auto result = index.read(path, true);
        CHECK(std::abs(int(result.tempo) - bpm * 100) <= 50);
        CHECK(result.keyName() == (bpm == 112 ? "7A" : bpm == 170 ? "11B" : "3A"));
    }
}

namespace
{
// Two one-way queues. In particular, outgoing lamps must never simulate button presses.
class TestDdj final : public hal::MidiSystem
{
public:
    hal::MidiPortInfo info {"usb:2", "Pioneer DJ DDJ-1000 MIDI 1", hal::MidiPortKind::UsbHost, true, true, 2};
    struct Display final : hal::DdjDisplay
    {
        std::array<hal::DdjScreen, base::kDecks> screens {};
        std::uint64_t active = 0;
        Probe last = Probe::Unknown;
        Probe probe() const noexcept override { return last; }
        std::uint64_t session() override { return active; }
        void publish(std::uint64_t id, int deck, const hal::DdjScreen& screen) override
        {
            REQUIRE(id == active);
            screens[static_cast<std::size_t>(deck)] = screen;
        }
        void disconnect() override { active = 0; screens = {}; }
    } display;
    hal::DdjDisplay* ddjDisplay() override { return &display; }
    TestDdj* second = nullptr;
    bool busy = false;
    std::atomic<bool> failAfterRead {false};
    std::atomic<bool> failWrites {false};
    std::atomic<int> refused {0};
    std::unique_ptr<platform::shared::LoopbackMidiPort> keys, lamps;
    bool present = true;

    struct Port final : hal::MidiPort
    {
        explicit Port(TestDdj& device) : owner(device) {}
        const hal::MidiPortInfo& info() const noexcept override { return owner.info; }
        int inputHandle() const noexcept override { return owner.keys->inputHandle(); }
        int read(std::span<std::uint8_t> b, std::int64_t& ns) noexcept override
        {
            if (failed)
                return -1; // the device still enumerates and lost() stays false
            const int n = owner.keys->read(b, ns);
            failed = n > 0 && owner.failAfterRead.exchange(false);
            return n;
        }
        int write(std::span<const std::uint8_t> b) noexcept override
        {
            if (! gone.load() && ! owner.failWrites.load())
                return owner.lamps->write(b);
            ++owner.refused;
            gone.store(true);
            return -1;
        }
        bool lost() const noexcept override { return gone.load(); }
        TestDdj& owner;
        bool failed = false;
        std::atomic<bool> gone {false};
    };
    std::vector<hal::MidiPortInfo> list() override
    {
        if (present && second)
            return {info, second->info};
        if (present)
            return {info};
        return {};
    }
    base::Result<std::unique_ptr<hal::MidiPort>> open(const std::string& id) override
    {
        if (second && id == second->info.id)
            return second->open(id);
        if (busy)
            return base::Result<std::unique_ptr<hal::MidiPort>>::failure("MIDI busy");
        keys = std::make_unique<platform::shared::LoopbackMidiPort>(info);
        lamps = std::make_unique<platform::shared::LoopbackMidiPort>(info);
        return std::unique_ptr<hal::MidiPort>(std::make_unique<Port>(*this));
    }
    std::uint64_t changeCount() noexcept override { return second ? 3 : present ? 1 : 2; }
    bool saw(int status, int note, int value)
    {
        std::array<std::uint8_t, 1> b {};
        std::int64_t ns = 0;
        while (lamps->read(b, ns) == 1)
        {
            if (b[0] & 0x80)
                lampBytes = 0;
            lamp[lampBytes++] = b[0];
            if (lampBytes < lamp.size())
                continue;
            lampBytes = 0;
            if (lamp[0] == status && lamp[1] == note && (value < 0 ? lamp[2] > 0 : lamp[2] == value))
                return true;
        }
        return false;
    }
    // The MIDI writer's thread adds a message byte by byte, so saw() can meet half of one. The next call reads on.
    std::array<std::uint8_t, 3> lamp {};
    std::size_t lampBytes = 0;
};
} // namespace

TEST_CASE("DDJ connection orders the screen, panel and direct hits without moving songs", "[driftmix][ddj-layout]")
{
    Rig rig("ddj-layout");
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int t = 0; t < base::kDecks; ++t)
        REQUIRE(rig.ready(t));
    TestDdj system;
    system.present = false;
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    base::threads::ThreadMap map;
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus);
    app::ControllerHost controllers(&midi, settings, rig.decks.get(), &rig.engine);
    app::AppContext context;
    context.settings = &settings;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    context.midi = &midi;
    context.controllers = &controllers;
    auto host = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, APP_SOURCE_DIR "/resources/atlas",
                                               fs::path {}, context);
    auto& shell = host->shell();
    const auto& ui = shell.state();
    platform::shared::MemorySurface screen({800, 480});
    platform::shared::QueuedPanel panel;
    REQUIRE(rig.engine.attachPanel(panel).ok());
    double now = 1000;
    const auto draw = [&] {
        rig.run(4);
        controllers.frame({});
        midi.frame(now);
        host->frame(screen, now += 50);
    };
    const auto connect = [&](bool on) {
        system.present = on;
        midi.rescan();
        for (int n = 0; n < 3; ++n)
            draw();
        REQUIRE(controllers.ddjConnected() == on);
    };
    const auto open = [&](std::string_view id) {
        REQUIRE(shell.open(id));
        for (int n = 0; n < 7; ++n)
            draw();
    };
    using C = hal::Control;
    using K = hal::ControlEvent::Kind;
    using T = hal::TouchEvent::Kind;
    const auto send = [&](hal::ControlEvent e) {
        REQUIRE(panel.inject(e));
        REQUIRE(panel.pop(e));
        host->control(e, ++now);
    };
    const auto tap = [&](C c) {
        send({K::Press, c, 100});
        send({K::Release, c});
        draw();
    };
    const auto finger = [&](T kind, int x, int y) {
        host->touch({kind, static_cast<int>(std::lround(x / gui::touch::kToCanvas)),
                     static_cast<int>(std::lround(y / gui::touch::kToCanvas))}, ++now);
    };
    const auto touch = [&](int x, int y) {
        finger(T::Down, x, y);
        finger(T::Up, x, y);
        draw();
    };
    const auto lamps = [&] {
        surface::LampFrame frame;
        host->surface().router().lamps(frame, {}, now);
        return frame;
    };
    open("home");
    REQUIRE_FALSE(ui.deckOrder.mixer);
    const auto before = lamps();
    connect(true);
    REQUIRE(ui.deckOrder.mixer);
    const auto after = lamps();
    constexpr int layout[] = {3, 1, 2, 4};
    for (int i = 0; i < base::kDecks; ++i)
    {
        CHECK(ui.deckOrder.deckAt(i + 1) == layout[i]);
        CHECK(ui.deckOrder.slotOf(layout[i]) == i + 1);
        CHECK(after[hal::pad(i + 1)] == before[hal::pad(layout[i])]);
    }
    CHECK(ui.deckOrder.deckAt(5) == 5);
    CHECK(ui.deckOrder.slotOf(0) == 0);
    CHECK(after[C::Pad5].mode == surface::LampMode::Off);

    SECTION("fast path, pad select, mute, cues and pitch")
    {
        tap(C::PadModeTrack);
        for (int i = 0; i < base::kDecks; ++i)
        {
            tap(hal::pad(i + 1));
            CHECK(ui.selectedTrack == layout[i]);
            CHECK_FALSE(rig.status(layout[i] - 1).playing);
        }
        tap(C::Pad1);
        tap(C::PadModeTrack);
        tap(C::Pad1);
        REQUIRE(rig.status(2).playing);
        CHECK_FALSE(rig.status(0).playing);
        send({K::Press, C::PadModeMute, 100});
        tap(C::Pad1);
        send({K::Release, C::PadModeMute});
        CHECK(shell.values().get("track.mute", 2) == 1);
        CHECK(shell.values().get("track.mute", 0) == 0);
        tap(C::PadModeSlice);
        tap(C::Pad1);
        REQUIRE(rig.track(0, 2).deck.hotCues.size() == 1);
        CHECK(rig.track(0, 2).deck.hotCues.front().pad == 0);
        tap(C::PadModeScale);
        tap(C::Pad2);
        CHECK(rig.status(2).key == -3);
        tap(C::Pad5);
        CHECK(rig.status(2).key == 0);
        send({K::Press, C::Pad2, 110});
        connect(false);
        CHECK(ui.deckOrder.mixer);
        send({K::Release, C::Pad2});
        draw();
        CHECK_FALSE(ui.deckOrder.mixer);
        CHECK(ui.selectedTrack == 3);
        CHECK(rig.status(2).playing);
        CHECK(shell.values().get("track.mute", 2) == 1);
        connect(true);
        CHECK(ui.deckOrder.mixer);
        CHECK(ui.selectedTrack == 3);
        CHECK(rig.status(2).playing);
        CHECK(shell.values().get("track.mute", 2) == 1);
    }
    SECTION("browse, crossfader, XY sends, line input and insert targets")
    {
        shell.selectTrack(3);
        open("track.browse");
        send({K::Turn, C::Knob1, 1});
        draw();
        CHECK(ui.selectedTrack == 1);
        send({K::Turn, C::Knob1, -1});
        draw();
        CHECK(ui.selectedTrack == 3);
        open("xfader");
        const auto group = [&] {
            const auto* v = shell.viewAs<gui::screens::XfaderView>(gui::screens::kXfaderView);
            REQUIRE(v);
            return v->groupB;
        };
        const auto saved = group();
        touch(100, 260);
        CHECK(group() == (saved ^ 4));
        touch(100, 260);
        CHECK(group() == saved);
        open("xyfx");
        shell.values().set("xy.tracks", 0, 2);
        touch(990, 224);
        touch(350, 310);
        CHECK(shell.values().get("xy.tracks", 0) == 6);
        send({K::Turn, C::Selector, 1});
        tap(C::SelectorPush);
        CHECK(shell.values().get("xy.tracks", 0) == 7);
        touch(760, 580);
        open("mixer.line");
        touch(293, 290);
        CHECK(rig.engine.engine().lineInput().route == 3);
        touch(94, 290);
        CHECK(rig.engine.engine().lineInput().route == 0);
        open("mixer");
        shell.selectTrack(2);
        touch(162, 506); // first column, track FX row below cue
        CHECK(ui.selectedTrack == 3);
        CHECK(shell.current().id == "mixer.busFx");
        CHECK(base::effectScope(ui.rackSlot) == base::FxScope::Track);
    }
    SECTION("touch, selector, mixer cue mask and a layout change during a gesture")
    {
        const auto one = shell.values().get("track.volume", ui.trackScope(1));
        touch(90, 330);
        REQUIRE(ui.selectedTrack == 3);
        CHECK(shell.values().get("track.volume", ui.trackScope(1)) == one);
        send({K::Turn, C::Selector, 1});
        CHECK(ui.selectedTrack == 1);
        send({K::Turn, C::Selector, -2});
        CHECK(ui.selectedTrack == 4);
        open("mixer");
        REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-ddj-mixer.ppm"));
        gui::DrawList dl;
        shell.frame(dl, now += 50);
        for (int i = 0; i < base::kDecks; ++i)
        {
            const auto name = std::to_string(layout[i]);
            CHECK(std::ranges::any_of(dl.commands(), [&](const auto& cmd) {
                return cmd.op == gui::DrawCmd::Op::Text && dl.textOf(cmd) == name &&
                       gui::baseTextStyle(cmd.style) == gui::TextStyleId::Value &&
                       cmd.rect.y >= 145 && cmd.rect.y < 217 &&
                       cmd.rect.x > i * 320 && cmd.rect.x < (i + 1) * 320;
            }));
        }
        touch(160, 406);
        CHECK(ui.selectedTrack == 3);
        CHECK(rig.engine.engine().cueSelection().pads == 4);
        open("mixer.cue");
        touch(100, 264);
        CHECK(rig.engine.engine().cueSelection().pads == 0);
        open("waves.four");
        REQUIRE(host->writeScreenshot(APP_ARTIFACT_DIR "/driftmix-ddj-waves.ppm"));
        touch(1200, 190);
        CHECK(ui.selectedTrack == 3);
        CHECK(rig.engine.engine().cueSelection().pads == 4);
        open("mixer");
        touch(696, 78); // second key is deck 1 with the DDJ connected
        CHECK(ui.selectedTrack == 1);
        open("mixer");
        finger(T::Down, 160, 406);
        connect(false);
        CHECK(ui.deckOrder.mixer);
        finger(T::Up, 160, 406);
        draw();
        CHECK_FALSE(ui.deckOrder.mixer);
        touch(160, 406);
        CHECK(ui.selectedTrack == 1);
        CHECK(rig.engine.engine().cueSelection().pads == 1);
        connect(true);
        REQUIRE(ui.deckOrder.mixer);
        touch(160, 406);
        CHECK(ui.selectedTrack == 3);
        CHECK(rig.engine.engine().cueSelection().pads == 5);
    }
    panel.stop();
}

TEST_CASE("DDJ-1000 through a USB host port drives four players and gets independent feedback", "[driftmix][ddj]")
{
    Rig rig("ddj-four");
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}}, 2);
    for (int t = 0; t < base::kDecks; ++t)
        REQUIRE(rig.ready(t));
    TestDdj system, second;
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    base::threads::ThreadMap map;
    base::os::Event wake;
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus, nullptr, &wake);
    app::ControllerHost host(&midi, settings, rig.decks.get(), &rig.engine);
    double ms = 0;
    const auto frame = [&] {
        host.frame([](const hal::ControlEvent&) { FAIL("DDJ must not drive panel transport"); });
        rig.engine.takeFeed(); // the UI takes its snapshot after controller dispatch
        midi.frame(ms += 16);
    };
    frame();
    REQUIRE(midi.tapped() == 4u);
    REQUIRE(host.connectedCount() == 1);
    CHECK(host.profileOf(host.ports().at(0)).id == "ddj-1000");
    CHECK((midi.wanted().routing.unitOut & 4u) == 0);
    frame();
    REQUIRE(host.ddjConnected());
    const auto send = [&](std::initializer_list<std::uint8_t> bytes) {
        REQUIRE(system.keys->write({bytes.begin(), bytes.size()}) == static_cast<int>(bytes.size()));
    };
    const auto until = [&](auto done) {
        return rig.wait([&] {
            frame();
            return done();
        });
    };
    REQUIRE(until([&] { return system.saw(0x93, 93, 0); })); // LCD show on the last loaded deck
    REQUIRE(until([&] { return system.saw(0xb3, 20, 0); })); // position, MSB
    REQUIRE(until([&] { return system.saw(0xb3, 52, 0); })); // position, LSB
    using Dj = engine::mix::DjEffects;
    const auto& mix = rig.engine.engine().djEffects().settings();
    SECTION("DDJ jog readout, live graphics and per-layer status recover with the mode")
    {
        CHECK(host.ports().front().jogText == "MIDI / READOUTS");
        system.display.last = hal::DdjDisplay::Probe::Unavailable;
        CHECK(host.ports().front().jogText == "MIDI / NO HID");
        system.display.last = hal::DdjDisplay::Probe::Opened;
        CHECK(host.ports().front().jogText == "MIDI / HID IDLE");
        CHECK(host.ddjConnected());
        REQUIRE(until([&] { return system.saw(0xb3, 22, 39); }));
        REQUIRE(until([&] { return system.saw(0xb3, 54, 8); }));
        system.display.active = 1;
        frame();
        CHECK(host.ports().front().jogText == "HID / GRAPHICS");
        for (std::size_t i = 0; i < 4; ++i)
        {
            auto& s = system.display.screens[i];
            REQUIRE(s.live[0] == (i + 1) * 16);
            REQUIRE(s.live[9] == 0xb4);
            REQUIRE(s.wave);
        }
        const auto loaded = system.display.screens[2].wave;
        system.display.active = 2;
        frame();
        CHECK(system.display.screens[2].wave != loaded);
        system.display.active = 0;
        REQUIRE(until([&] { return system.saw(0x92, 91, 1); }));
        system.display.active = 3;
        frame();
        system.present = false;
        midi.rescan();
        frame();
        CHECK(system.display.active == 0);
        CHECK_FALSE(system.display.screens[2].wave);
    }
    SECTION("the jog on-air bit follows the internal mix while the decks keep playing")
    {
        system.display.active = 1;
        send({0x90, 11, 127, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.status(2).playing; }));
        const auto onAir = [&] {
            rig.run(4);
            frame();
            frame();
            unsigned mask = 0;
            for (std::size_t i = 0; i < 4; ++i)
                if (system.display.screens[i].live[3] & 2)
                    mask |= 1u << i;
            return mask;
        };
        REQUIRE(onAir() == 5);
        const auto scope = base::Scope::ofTrack(base::SceneIndex {0}, base::TrackIndex {0});
        for (auto id : {params::ParamId::TrackMute, params::ParamId::TrackSolo, params::ParamId::TrackVolume})
        {
            const bool fader = id == params::ParamId::TrackVolume;
            REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(id, scope, fader ? 0 : 1)));
            CHECK(onAir() == (id == params::ParamId::TrackSolo ? 1 : 4));
            REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(id, scope, fader ? 100 : 0)));
            CHECK(onAir() == 5);
        }
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -1; }));
        CHECK(onAir() == 4);
        send({0xb6, 31, 64, 0xb6, 63, 0, 0xb6, 31, 0, 0xb6, 63, 0});
        REQUIRE(until([&] { return rig.engine.shownFeed().xfadeEngaged; }));
        CHECK(onAir() == 0);
        CHECK(rig.status(0).playing);
        CHECK(rig.status(2).playing);
    }
    SECTION("Shift clear, pad banks, key shift, key reset and jog readback use the addressed deck")
    {
        send({0x9d, 15, 127, 0x9d, 15, 0});
        REQUIRE(until([&] { return ! rig.track(0, 3).deck.hotCues.empty(); }));
        send({0x9e, 15, 127, 0x9e, 15, 0});
        REQUIRE(until([&] { return rig.track(0, 3).deck.hotCues.empty(); }));
        send({0x93, 111, 127, 0x93, 111, 0, 0x93, 51, 127, 0x93, 51, 0});
        REQUIRE(until([&] { return system.saw(0x93, 51, 127); }));
        send({0x9d, 127, 127, 0x9d, 127, 0});
        REQUIRE(until([&] { return rig.status(3).key == 12 && system.saw(0x93, 74, 25); }));
        CHECK(rig.status(1).key == 0);
        send({0x93, 100, 127, 0x93, 100, 0});
        REQUIRE(until([&] { return rig.status(3).key == 0; }));
    }
    SECTION("DDJ recovery: a pad can announce a new bank or page before its mode button")
    {
        send({0x99, 16, 127, 0x9d, 127, 127});
        REQUIRE(until([&] { return rig.status(3).key == 12 && mix.on && mix.target == 1; }));
        send({0x99, 127, 127});
        REQUIRE(until([&] { return rig.status(1).key == 12; }));
        CHECK_FALSE(mix.on);
        // The original pad never sent its release. It must be playable again.
        send({0x99, 16, 127});
        REQUIRE(until([&] { return mix.on && mix.beat == Dj::Beat::Echo; }));
        send({0x99, 24, 127, 0x91, 45, 127, 0x99, 16, 0, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        CHECK(mix.on);
        CHECK(mix.beat == Dj::Beat::Roll);
        send({0x99, 24, 0});
        REQUIRE(until([&] { return ! mix.on; }));
    }
    SECTION("DDJ recovery: losing MIDI output keeps input, temporary FX and the separate display usable")
    {
        system.info.output = false;
        midi.rescan();
        frame();
        REQUIRE(host.ddjConnected());
        send({0x90, 11, 127, 0x99, 16, 127});
        REQUIRE(until([&] { return rig.status(0).playing && mix.on && mix.target == 1; }));
        system.display.active = 1;
        send({0x99, 16, 0});
        REQUIRE(until([&] { return ! mix.on && system.display.screens[0].wave; }));
        CHECK_FALSE(system.saw(0x90, 11, 127));
        system.info.output = true;
        midi.rescan();
        REQUIRE(until([&] { return system.saw(0x90, 11, 127); }));
        CHECK(rig.status(0).playing);
    }
    SECTION("Pad FX borrows an idle processor and releases on layer changes or unplug")
    {
        send({0x99, 16, 127});
        REQUIRE(until([&] { return mix.on && mix.beat == Dj::Beat::Echo && mix.target == 1; }));
        send({0x93, 114, 127});
        REQUIRE(until([&] { return ! mix.on; }));
        send({0x9d, 80, 127});
        REQUIRE(until([&] { return mix.on && mix.beat == Dj::Beat::LowCut && mix.target == 3; }));
        system.present = false;
        midi.rescan();
        frame();
        CHECK_FALSE(mix.on);
        CHECK(mix.target == Dj::kMaster);
    }
    SECTION("Absolute Beat FX state does not retrigger and protects a held effect on reconnect")
    {
        send({0x94, 18, 127, 0x94, 70, 127, 0x94, 70, 127});
        REQUIRE(until([&] { return mix.on && system.saw(0x94, 70, 127); }));
        send({0x97, 16, 127, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        CHECK(mix.target == 2);
        system.present = false;
        midi.rescan();
        frame();
        system.present = true;
        midi.rescan();
        frame();
        send({0x94, 70, 0, 0x94, 70, 0, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing; }));
        CHECK(mix.on);
        send({0x94, 70, 127, 0x94, 70, 0});
        REQUIRE(until([&] { return ! mix.on; }));
    }
    SECTION("DDJ strip follows SOURCE but deck buttons cannot play a recalled song")
    {
        const auto source = [&](model::TrackType type) {
            REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(
                params::ParamId::TrackType, base::Scope::ofTrack(base::SceneIndex(0), base::TrackIndex(0)),
                static_cast<double>(type))));
            rig.run(8);
            frame();
        };
        for (auto type : {model::TrackType::Sample, model::TrackType::Plugin})
        {
            source(type);
            REQUIRE(rig.status(0).load == Load::Empty);
            // Leave all three deck controls held through the switch. The strip stays live.
            send({0x90, 11, 127, 0x90, 12, 127, 0x90, 54, 127, 0xb0, 4, 64, 0xb0, 36, 0,
                  0xb0, 4, 0, 0xb0, 36, 0, 0x90, 84, 127});
            REQUIRE(until([&] { return rig.engine.engine().cueSelection().pads == 1; }));
            CHECK(mix.strip[0].trim == -1);
            source(model::TrackType::Deck);
            REQUIRE(rig.ready(0));
            frame();
            send({0x90, 11, 0, 0x90, 12, 0, 0x90, 54, 0, 0x90, 84, 0, 0x90, 84, 127, 0x90, 84, 0});
            REQUIRE(until([&] { return rig.engine.engine().cueSelection().pads == 0; }));
            rig.run(4);
            CHECK_FALSE(rig.status(0).playing);
            CHECK_FALSE(rig.status(0).cueing);
            CHECK_FALSE(rig.status(0).held);
            CHECK(mix.strip[0].trim == -1);
            send({0x90, 11, 127, 0x90, 11, 0});
            REQUIRE(until([&] { return rig.status(0).playing; }));
            CHECK(rig.run(4) < 0.00001f);
            send({0xb0, 4, 64, 0xb0, 36, 0});
            REQUIRE(until([&] { return mix.strip[0].trim == 0 && rig.run(1) > 0.01f; }));
            send({0x90, 11, 127, 0x90, 11, 0});
            REQUIRE(until([&] { return ! rig.status(0).playing; }));
        }
    }
    SECTION("DDJ unplug holds a muted strip, effects and cue until a moved controller picks up")
    {
        settings.setText("audio.interface", hal::kDdj1000AudioId);
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0,
              0xb0, 11, 64, 0xb0, 43, 0, 0xb0, 11, 40, 0xb0, 43, 0,
              0x96, 3, 127, 0x96, 3, 0, 0xb6, 23, 64, 0xb6, 55, 0, 0xb6, 23, 80, 0xb6, 55, 0,
              0x94, 17, 127, 0x94, 36, 127, 0xb4, 2, 48, 0xb4, 34, 0, 0x94, 71, 127, 0x94, 71, 0,
              0x91, 84, 127, 0x91, 84, 0, 0x90, 11, 127, 0x92, 54, 127, 0xb0, 4, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.status(2).held && mix.on; }));
        const auto saved = mix;
        REQUIRE(saved.strip[0].trim == -1);
        REQUIRE(saved.target == 1);
        REQUIRE(saved.beat == Dj::Beat::Reverb);
        rig.run(8);
        REQUIRE(rig.run(4) < 0.00001f);
        system.present = false;
        midi.rescan();
        settings.setText("audio.interface", ""); // manually cancelling USB return must also preserve the mix
        for (int i = 0; i < 8; ++i)
        {
            frame();
            rig.run(4);
        }
        CHECK_FALSE(rig.status(2).held);
        CHECK(rig.status(0).playing);
        CHECK(host.connectedCount() == 0);
        CHECK_FALSE(host.startLearn(system.info.name));
        const auto offline = host.ports();
        CHECK((offline.size() == 1 && ! offline.front().connected() && offline.front().mixerText == "MIX HELD"));
        CHECK(mix == saved);
        CHECK(rig.run(4) < 0.00001f);
        CHECK(rig.engine.engine().cueSelection().pads == 2);
        // Come back on a new raw MIDI handle and a different host slot. First open is busy.
        system.info.id = "usb:3";
        system.info.fixedSlot = 3;
        system.present = system.busy = true;
        midi.rescan();
        frame();
        CHECK(mix == saved);
        CHECK(host.ports().front().deckInput == "MIDI RETRY");
        system.busy = false;
        midi.rescan();
        frame();
        REQUIRE(host.connectedCount() == 1);
        REQUIRE(midi.tapped() == 8u);
        CHECK(mix == saved);
        REQUIRE(until([&] { return system.saw(0x90, 11, 127); }));
        send({0xb0, 36, 127, 0xb0, 4, 127, 0xb0, 36, 127, 0xb0, 11, 110, 0xb0, 43, 0,
              0xb6, 23, 4, 0xb6, 55, 0, 0xb4, 2, 127, 0xb4, 34, 127,
              0x94, 19, 127, 0x94, 33, 127, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix == saved);
        CHECK(rig.run(4) < 0.00001f);
        CHECK(rig.engine.engine().cueSelection().pads == 2);
        send({0x94, 17, 127, 0x94, 36, 127, 0xb0, 11, 39, 0xb0, 43, 0, 0xb6, 23, 81, 0xb6, 55, 0,
              0xb4, 2, 47, 0xb4, 34, 0, 0x92, 54, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(mix.strip[0].mid == -25.0f / 64);
        CHECK(mix.strip[0].color > saved.strip[0].color);
        CHECK(mix.depth == (47 * 128) / 16383.0f);
        CHECK(mix.strip[0].trim == -1);
        CHECK(mix.on);
        // A second removal while trim is still waiting must keep the original mute target.
        system.present = false;
        midi.rescan();
        frame();
        system.present = true;
        midi.rescan();
        frame();
        send({0xb0, 4, 64, 0xb0, 36, 0, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix.strip[0].trim == -1);
        CHECK(host.ports().front().mixerText == "D1 TRIM TURN LEFT");
        send({0xb0, 4, 0, 0xb0, 36, 0, 0xb0, 4, 32, 0xb0, 36, 0, 0x92, 54, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(mix.strip[0].trim == -0.5f);
        CHECK(rig.run(8) > 0.01f);
    }
    SECTION("DDJ replug waits for MIDI input without losing the held mute")
    {
        const bool disabled = GENERATE(false, true);
        CAPTURE(disabled);
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -1; }));
        system.present = false;
        midi.rescan();
        frame();
        const auto saved = mix;
        REQUIRE(saved.strip[0].trim == -1);
        // The new slot may have IN off, or only the output may have appeared so far.
        system.info.id = "usb:3";
        system.info.fixedSlot = 3;
        if (disabled)
            settings.set("midi.portIn", 3, 0);
        else
            system.info.input = false;
        system.present = true;
        midi.rescan();
        frame();
        frame();
        CHECK(mix == saved);
        const auto pending = host.ports();
        REQUIRE(pending.size() == 1);
        CHECK(pending.front().mixerText == "MIX HELD");
        if (disabled)
        {
            CHECK(pending.front().deckInput == "Check MIDI PORTS / IN");
            settings.set("midi.portIn", 3, 1);
        }
        else
            system.info.input = true;
        midi.rescan();
        frame();
        frame();
        REQUIRE(midi.ports().hasInput(3));
        CHECK(mix == saved);
        send({0xb0, 4, 64, 0xb0, 36, 0, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix == saved);
        send({0xb0, 4, 0, 0xb0, 36, 0, 0xb0, 4, 32, 0xb0, 36, 0, 0x92, 54, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(mix.strip[0].trim == -0.5f);
    }
    SECTION("DDJ reconnect cannot flatten a strip or redirect active FX on mismatched selector reports")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x94, 16, 127, 0x94, 36, 127,
              0xb4, 2, 48, 0xb4, 34, 0, 0x94, 71, 127, 0x94, 71, 0});
        REQUIRE(until([&] { return mix.on && mix.strip[0].trim == -1; }));
        const auto saved = mix;
        // Both rescans run before the next controller frame.
        system.present = false;
        midi.rescan();
        system.present = true;
        midi.rescan();
        frame();
        send({0x90, 86, 127});
        REQUIRE(until([&] { return host.ports().front().mixerText == "D1 SELECT USB A"; }));
        CHECK(mix == saved);
        send({0x94, 19, 127});
        REQUIRE(until([&] { return host.ports().front().mixerText == "SELECT CH 1"; }));
        CHECK(mix == saved);
        send({0x94, 16, 127, 0x94, 33, 127});
        REQUIRE(until([&] { return host.ports().front().mixerText == "SELECT REVERB"; }));
        CHECK(mix == saved);
        send({0x94, 36, 127, 0x90, 85, 127, 0x94, 19, 127, 0x94, 33, 127});
        REQUIRE(until([&] { return mix.target == 3 && mix.beat == Dj::Beat::Echo; }));
        CHECK(mix.on);
        CHECK(mix.strip[0].trim == -1);
        send({0x90, 86, 127, 0x91, 11, 127}); // intentional change after matching USB A
        REQUIRE(until([&] { return rig.status(1).playing; }));
        CHECK(mix.strip[0].trim == -1);
    }
    SECTION("DDJ channel selector holds muted trim, EQ and Color until independent USB A pickup")
    {
        const auto selector = GENERATE(std::uint8_t {86}, std::uint8_t {87});
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0,
              0xb0, 7, 64, 0xb0, 39, 0, 0xb0, 7, 32, 0xb0, 39, 0,
              0xb6, 23, 64, 0xb6, 55, 0, 0xb6, 23, 32, 0xb6, 55, 0, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && mix.strip[0].trim == -1 &&
                                   mix.strip[0].hi == -0.5f && mix.strip[0].color == -0.5f; }));
        const auto saved = mix;
        send({0x90, selector, 127, 0xb0, 4, 99, 0xb0, 36, 0, 0xb0, 7, 99, 0xb0, 39, 0,
              0xb6, 23, 99, 0xb6, 55, 0, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix == saved);
        CHECK(rig.run(6) < 0.00001f);
        send({0x90, 85, 127, 0xb0, 4, 100, 0xb0, 36, 0, 0xb0, 7, 100, 0xb0, 39, 0,
              0xb6, 23, 100, 0xb6, 55, 0, 0x92, 54, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(mix == saved);
        send({0xb0, 7, 24, 0xb0, 39, 0, 0xb6, 23, 80, 0xb6, 55, 0});
        REQUIRE(until([&] { return mix.strip[0].hi == -0.625f; }));
        CHECK(mix.strip[0].color == -0.5f);
        CHECK(mix.strip[0].trim == -1);
        send({0xb6, 23, 16, 0xb6, 55, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0xb0, 4, 32, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -0.5f && mix.strip[0].color == -0.75f; }));
    }
    SECTION("DDJ scene handoff keeps a playing deck trimmed to silence while the panel catches up")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && mix.strip[0].trim == -1; }));
        rig.run(4);
        rig.scene(1);
        REQUIRE(rig.status(0, 1).playing);
        CHECK(rig.run(4) < 0.00001f);
        frame();
        CHECK(mix.scene == 1);
        CHECK(mix.strip[0].trim == -1);
        CHECK(rig.run(4) < 0.00001f);
    }
    SECTION("a panel move in the same audio block takes pickup back from the DDJ")
    {
        const auto move = [&](std::uint8_t high) {
            const auto before = midi.ports().stats(2).messagesIn;
            send({0xb6, 31, high, 0xb6, 63, 0, 0xf8});
            REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn == before + 3; }));
            frame();
        };
        move(64);
        move(32);
        // Both messages reach the engine. No UI snapshot ever shows the intermediate position.
        REQUIRE(rig.engine.bridge().control(engine::bridge::ControlId::Xfade, 0.75f, false,
                                            static_cast<int>(engine::mix::XfField::Pos)));
        for (int i = 0; i < 4; ++i)
        {
            rig.run(4);
            frame();
            REQUIRE(rig.engine.shownFeed().xfadePos == 0.75f);
        }
        move(20);
        rig.run(4);
        CHECK(rig.engine.feed().xfadePos == 0.75f);
        move(110);
        rig.run(4);
        CHECK(std::lround(rig.engine.feed().xfadePos * 16383) == 110 * 128);
    }
    SECTION("DDJ crossfader reaches both stops when the feed is one frame behind")
    {
        const auto move = [&](int position) {
            const auto before = midi.ports().stats(2).messagesIn;
            send({0xb6, 31, static_cast<std::uint8_t>(position >> 7),
                  0xb6, 63, static_cast<std::uint8_t>(position & 127), 0xf8});
            REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn == before + 3; }));
            frame(); // input, enqueue, take the still-old feed, then render
            rig.run(1);
        };
        move(8192);
        for (int position : {9000, 10000, 12500, 15500, 16383, 14000, 10500, 6500, 2000, 0})
        {
            CAPTURE(position);
            move(position);
            CHECK(rig.engine.feed().xfadeEngaged);
            CHECK(std::lround(rig.engine.feed().xfadePos * 16383) == position);
        }
    }
    SECTION("DDJ unplug never carries the held mix into a new project at the same scene number")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -1; }));
        system.present = false;
        midi.rescan();
        frame();
        CHECK(mix.strip[0].trim == -1);
        rig.project({{0, "two"}});
        frame();
        CHECK(mix == Dj::Controls {});
        system.present = true;
        midi.rescan();
        frame();
        CHECK(mix == Dj::Controls {});
    }
    SECTION("DDJ replug uses the current fader, headphone blend, crossfader and tempo as pickup targets")
    {
        rig.engine.engine().setCueSelection({4, base::CueInput::Stereo, 50});
        send({0xb0, 19, 127, 0xb0, 51, 127, 0xb0, 19, 48, 0xb0, 51, 0,
              0xb0, 0, 64, 0xb0, 32, 0, 0xb0, 0, 32, 0xb0, 32, 0,
              0xb6, 12, 64, 0xb6, 44, 0, 0xb6, 12, 32, 0xb6, 44, 0,
              0xb6, 31, 64, 0xb6, 63, 0, 0xb6, 31, 32, 0xb6, 63, 0});
        REQUIRE(until([&] { return rig.engine.feed().xfadeEngaged; }));
        const auto cross = rig.engine.feed().xfadePos;
        REQUIRE(rig.track(0, 0).volume == 48);
        REQUIRE(rig.track(0, 0).deck.tempo == -5);
        REQUIRE(rig.engine.engine().cueSelection().blend == 25);
        system.present = false;
        midi.rescan();
        frame();
        system.present = true;
        midi.rescan();
        frame();
        send({0xb0, 19, 120, 0xb0, 51, 0, 0xb0, 0, 100, 0xb0, 32, 0,
              0xb6, 12, 100, 0xb6, 44, 0, 0xb6, 31, 120, 0xb6, 63, 0, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(rig.track(0, 0).volume == 48);
        CHECK(rig.track(0, 0).deck.tempo == -5);
        CHECK(rig.engine.engine().cueSelection().blend == 25);
        CHECK(rig.engine.feed().xfadePos == cross);
        send({0xb0, 19, 36, 0xb0, 51, 0, 0xb0, 0, 16, 0xb0, 32, 0,
              0xb6, 12, 16, 0xb6, 44, 0, 0xb6, 31, 16, 0xb6, 63, 0, 0x92, 54, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(rig.track(0, 0).volume == 36);
        CHECK(rig.track(0, 0).deck.tempo == -7.5);
        CHECK(rig.engine.engine().cueSelection().blend == 13);
        CHECK(rig.engine.feed().xfadePos < cross);
        CHECK(rig.engine.engine().cueSelection().pads == 4);
    }
    SECTION("DDJ recovery: a lost reader and busy retry preserve the mix and require pickup")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0,
              0xb0, 7, 64, 0xb0, 39, 0, 0xb0, 7, 40, 0xb0, 39, 0,
              0x96, 3, 127, 0x96, 3, 0, 0xb6, 23, 64, 0xb6, 55, 0, 0xb6, 23, 80, 0xb6, 55, 0,
              0x94, 17, 127, 0xb4, 2, 48, 0xb4, 34, 0, 0x94, 71, 127, 0x94, 71, 0,
              0x90, 11, 127, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.status(2).held && mix.on; }));
        REQUIRE(mix.strip[0].trim == -1);
        const auto saved = mix;
        rig.run(8);
        REQUIRE(rig.run(4) < 0.00001f);
        system.failAfterRead.store(true);
        send({0x93, 11, 127});
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).lost; }));
        frame();
        CHECK_FALSE(host.ddjConnected());
        rig.run(4);
        CHECK_FALSE(rig.status(2).held);
        CHECK_FALSE(rig.status(3).playing);
        CHECK(mix == saved);
        CHECK(rig.run(4) < 0.00001f);

        system.busy = true;
        for (int attempt = 0; attempt < 2; ++attempt)
        {
            midi.rescan();
            frame();
            CHECK(host.connectedCount() == 0);
            CHECK_FALSE(host.startLearn(system.info.name));
            const auto ports = host.ports();
            CHECK((ports.size() == 1 && ! ports.front().connected() && ports.front().deckInput == "MIDI RETRY"));
            CHECK(mix == saved);
            CHECK(rig.run(4) < 0.00001f);
        }
        system.busy = false;
        midi.rescan();
        frame();
        REQUIRE(host.connectedCount() == 1);
        CHECK(mix == saved);
        // First complete reports arrive far from every held value.
        send({0xb0, 7, 100, 0xb0, 39, 0, 0xb6, 23, 10, 0xb6, 55, 0,
              0xb4, 2, 120, 0xb4, 34, 0, 0xb0, 4, 127, 0xb0, 36, 127, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix == saved);
        CHECK(host.ports().front().mixerText == "D1 TRIM TURN LEFT");
        CHECK(rig.status(0).playing);
        CHECK(rig.run(4) < 0.00001f);
        send({0x92, 54, 0, 0xb4, 2, 64, 0xb4, 34, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(host.ports().front().mixerText == "DEPTH TURN LEFT");
        CHECK(mix == saved);
        // Crossing each target restores just that control. TRIM must reach mute first.
        send({0xb0, 7, 39, 0xb0, 39, 0, 0xb6, 23, 81, 0xb6, 55, 0,
              0xb4, 2, 48, 0xb4, 34, 0, 0xb4, 2, 45, 0xb4, 34, 0, 0x92, 54, 127});
        REQUIRE(until([&] { return rig.status(2).held; }));
        CHECK(mix.strip[0].hi == -25.0f / 64);
        CHECK(mix.strip[0].color > saved.strip[0].color);
        CHECK(mix.depth == (45 * 128) / 16383.0f);
        CHECK(mix.strip[0].trim == -1);
        send({0x92, 54, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0xb0, 4, 32, 0xb0, 36, 0});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(mix.strip[0].trim == -0.5f);
        CHECK(rig.run(8) > 0.01f);
    }
    SECTION("DDJ recovery: an immediate rescan preserves the strip and releases preview")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x91, 12, 127});
        REQUIRE(until([&] { return rig.status(1).cueing && mix.strip[0].trim == -1; }));
        system.failAfterRead.store(true);
        send({0x93, 11, 127});
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).lost; }));
        midi.rescan(); // no controller frame in between
        frame();
        rig.run(4);
        CHECK_FALSE(rig.status(1).cueing);
        CHECK_FALSE(rig.status(3).playing);
        CHECK(mix.strip[0].trim == -1);
        system.present = false;
        REQUIRE(until([&] { return host.connectedCount() == 0; }));
        frame();
        CHECK(mix.strip[0].trim == -1);
    }
    SECTION("DDJ recovery: a held mix cannot leak into another device or external routing")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -1; }));
        system.busy = true;
        system.failAfterRead.store(true);
        send({0x90, 11, 127});
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).lost; }));
        midi.rescan();
        frame();
        REQUIRE(mix.strip[0].trim == -1);
        SECTION("a different controller takes the same slot")
        {
            system.info.name = "DDJ-1000 MIDI 2";
            system.busy = false;
            midi.rescan();
            frame();
            REQUIRE(host.connectedCount() == 1);
            CHECK(host.ports().front().name == system.info.name);
        }
        SECTION("the user selects EXTERNAL while the port is busy")
        {
            REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(
                params::ParamId::RoutingAssign, base::Scope::ofScene(base::SceneIndex {0}), 1)));
            frame();
        }
        CHECK(mix == Dj::Controls {});
        rig.run(4);
        CHECK_FALSE(rig.status(0).playing);
    }
    SECTION("DDJ recovery: an interrupted message invalidates both sides of a trim pair")
    {
        system.display.active = 1;
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0,
              0x91, 12, 127, 0x92, 54, 127, 0x9d, 16, 127});
        REQUIRE(until([&] { return mix.strip[0].trim == -1 && rig.status(1).cueing &&
                                   rig.status(2).held && mix.on; }));
        // Missing CUE velocity between the two halves. No queue overflow.
        const auto wave = system.display.screens[0].wave;
        REQUIRE(wave);
        const auto received = midi.ports().stats(2).messagesIn;
        send({0xb0, 4, 127, 0x91, 12, 0xb0, 36, 127, 0x93, 11, 127, 0xf8});
        REQUIRE(rig.wait([&] {
            const auto stats = midi.ports().stats(2);
            return stats.parseDropped == 1 && stats.messagesIn == received + 4;
        }));
        CHECK(midi.ports().stats(2).inDropped == 0);
        frame();
        rig.run(4);
        CHECK_FALSE(rig.status(3).playing);
        CHECK_FALSE(rig.status(1).cueing);
        CHECK_FALSE(rig.status(2).held);
        CHECK_FALSE(mix.on);
        CHECK(mix.strip[0].trim == -1);
        CHECK(system.display.screens[0].wave == wave);
        CHECK(host.ports()[0].deckInput == "MIDI DROPS 1");
        send({0xb0, 36, 127, 0xb0, 4, 127, 0xb0, 36, 127, 0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
        CHECK(mix.strip[0].trim == -1);
    }
    SECTION("DDJ pressure: a damaged batch cannot start playback, unmute a deck or strand a hand")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0,
              0x90, 11, 127, 0x91, 12, 127, 0x92, 54, 127, 0xb0, 4, 127});
        REQUIRE(until([&] { return mix.strip[0].trim == -1 && rig.status(0).playing &&
                                   rig.status(1).cueing && rig.status(2).held; }));
        std::vector<std::uint8_t> burst {0x93, 11, 127, 0x93, 84, 127};
        while (burst.size() < 3 * (::midi::PortManager::kTapQueue + 1))
            burst.insert(burst.end(), {0xb0, 1, 0});
        REQUIRE(system.keys->write(burst) == static_cast<int>(burst.size()));
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).inDropped == 1; })); // no controller frames
        frame();
        rig.run(6);
        CHECK_FALSE(rig.status(3).playing);
        CHECK_FALSE(rig.status(1).cueing);
        CHECK_FALSE(rig.status(2).held);
        CHECK(rig.status(0).playing);
        CHECK(rig.engine.engine().cueSelection().pads == 0);
        CHECK(mix.strip[0].trim == -1);
        CHECK(host.ports()[0].deckInput == "MIDI DROPS 1");
        CHECK(rig.run(4) < 0.00001f);
        // A low byte cannot complete the old trim pair. A fresh PLAY must reach the deck.
        send({0xb0, 36, 127, 0xb0, 4, 127, 0xb0, 36, 127, 0x93, 11, 127});
        REQUIRE(until([&] { return host.ports()[0].deckInput == "D4 PLAY / 1"; }));
        rig.run(2);
        CHECK(rig.status(3).playing);
        CHECK(mix.strip[0].trim == -1);
    }
    SECTION("DDJ pressure: a completely full intact queue still dispatches its last message")
    {
        std::vector<std::uint8_t> burst;
        while (burst.size() < 3 * (::midi::PortManager::kTapQueue - 1))
            burst.insert(burst.end(), {0xb0, 1, 0});
        burst.insert(burst.end(), {0x93, 11, 127});
        REQUIRE(system.keys->write(burst) == static_cast<int>(burst.size()));
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn == ::midi::PortManager::kTapQueue; }));
        CHECK(midi.ports().stats(2).inDropped == 0);
        REQUIRE(until([&] { return rig.status(3).playing; }));
    }
    SECTION("DDJ recovery: a failed lamp write retires the writer until rescan")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x90, 11, 127});
        REQUIRE(until([&] { return mix.strip[0].trim == -1 && rig.status(0).playing; }));
        const auto saved = mix;
        REQUIRE(rig.wait([&] { return wake.consume() != 0; })); // drain the button burst's wake
        system.failWrites.store(true);
        // A single submission queues a pair, leaving a second write pending.
        const auto now = base::os::monotonicNs();
        const std::array<::midi::TapMessage, 2> pair {{{now, 3, {0xb0, 20, 1}}, {now, 3, {0xb0, 52, 2}}}};
        REQUIRE(midi.ports().feedback(2, pair));
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).lost; }));
        REQUIRE(rig.wait([&] { return wake.consume() != 0; })); // no more button presses to wake the panel
        frame();
        CHECK_FALSE(host.ddjConnected());
        CHECK(mix == saved);
        CHECK_FALSE(midi.ports().feedback(2, pair));
        system.failWrites.store(false);
        midi.rescan();
        REQUIRE(until([&] { return host.ddjConnected() && system.saw(0x90, 11, 127); }));
        CHECK(system.refused.load() == 1);
        CHECK(mix == saved);
        CHECK(rig.status(0).playing);
    }
    SECTION("DDJ pressure: a dead reader discards queued actions and reopens on rescan")
    {
        const auto attachment = midi.slots()[2]->attachment;
        system.display.active = 1;
        send({0x91, 12, 127});
        REQUIRE(until([&] { return rig.status(1).cueing; }));
        REQUIRE(system.display.screens[1].wave);
        system.failAfterRead.store(true);
        send({0x93, 11, 127});
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).lost; }));
        frame();
        rig.run(2);
        CHECK_FALSE(rig.status(3).playing);
        CHECK_FALSE(rig.status(1).cueing);
        CHECK(host.ports()[0].deckInput == "MIDI INPUT LOST");
        CHECK_FALSE(host.ddjConnected());
        CHECK(system.display.active == 0);
        CHECK_FALSE(system.display.screens[1].wave);
        midi.rescan();
        frame();
        REQUIRE(midi.slots()[2]);
        REQUIRE(midi.slots()[2]->attachment != attachment);
        CHECK_FALSE(midi.ports().stats(2).lost);
        send({0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
    }
    SECTION("DDJ pressure: a burst of deck commands cannot swallow CUE release")
    {
        send({0x90, 12, 127});
        REQUIRE(until([&] { return rig.status(0).cueing; }));
        std::vector<std::uint8_t> burst;
        for (int i = 0; i < 40; ++i)
            burst.insert(burst.end(), {0x90, 64, 127, 0x90, 64, 0});
        burst.insert(burst.end(), {0x90, 12, 0, 0xb0, 1, 0}); // trailing CC proves CUE was queued
        REQUIRE(system.keys->write(burst) == static_cast<int>(burst.size()));
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn == 83; }));
        frame();
        rig.run(3);
        CHECK_FALSE(rig.status(0).cueing);
        CHECK_FALSE(rig.status(0).playing);
        CHECK(midi.ports().stats(2).inDropped == 0);
    }
    SECTION("one controller reaches every EQ, trim and Color knob while all four decks play")
    {
        using MidiByte = std::uint8_t;
        settings.setText("audio.interface", hal::kDdj1000AudioId);
        send({0x90, 11, 127, 0x91, 11, 127, 0x92, 11, 127, 0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.status(1).playing &&
                                   rig.status(2).playing && rig.status(3).playing; }));
        const auto knob = [&](MidiByte status, MidiByte cc, MidiByte position) {
            const auto fine = static_cast<MidiByte>(cc + 32);
            send({status, cc, 64, status, fine, 0, status, cc, position, status, fine, 0});
        };
        send({0x96, 0, 127, 0x96, 0, 0});
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto st = static_cast<MidiByte>(0xb0 + t);
            knob(st, 4, static_cast<MidiByte>(40 + t));
            knob(st, 7, 52);
            knob(st, 11, 55);
            knob(st, 15, 60);
            knob(0xb6, static_cast<MidiByte>(23 + t), static_cast<MidiByte>(25 + t));
        }
        send({0x94, 19, 127, 0x94, 36, 127, 0xb4, 2, 48, 0xb4, 34, 0, 0x94, 71, 127, 0x94, 71, 0});
        REQUIRE(until([&] { return mix.on; }));
        CHECK(mix.target == 3);
        CHECK(mix.color == Dj::Color::Dub);
        CHECK(mix.beat == Dj::Beat::Reverb);
        CHECK(host.ports()[0].deckInput == "D4 PLAY / 4");
        for (int t = 0; t < base::kDecks; ++t)
        {
            CAPTURE(t);
            const auto& strip = mix.strip[static_cast<std::size_t>(t)];
            CHECK(strip.trim == static_cast<float>(t - 24) / 64);
            CHECK(strip.hi == -12.0f / 64);
            CHECK(strip.mid == -9.0f / 64);
            CHECK(strip.low == -4.0f / 64);
            CHECK(strip.color == static_cast<float>(t - 39) / 64);
        }
        REQUIRE(rig.run(8) > 0.01f);
        // Send all twelve high bytes before any low byte. Each band has a distinct
        // value and all twelve must arrive together at the expected settings.
        constexpr std::array fields {&Dj::Strip::hi, &Dj::Strip::mid, &Dj::Strip::low};
        constexpr std::array cc {7, 11, 15};
        system.display.active = 1;
        const auto start = midi.ports().stats(2);
        for (int step = 0; step < 64; ++step)
        {
            CAPTURE(step);
            auto expected = mix;
            std::vector<MidiByte> burst;
            for (bool fine : {false, true})
                for (std::size_t t = 0; t < expected.strip.size(); ++t)
                    for (std::size_t k = 0; k < fields.size(); ++k)
                    {
                        const int raw = 6500 + 47 * std::min(step, 64 - step) + static_cast<int>(t * 3 + k) * 10;
                        expected.strip[t].*fields[k] = static_cast<float>(raw - 8192) / 8192;
                        burst.push_back(static_cast<MidiByte>(0xb0 + t));
                        burst.push_back(static_cast<MidiByte>(cc[k] + (fine ? 32 : 0)));
                        burst.push_back(static_cast<MidiByte>(fine ? raw % 128 : raw / 128));
                    }
            REQUIRE(system.keys->write(burst) == static_cast<int>(burst.size()));
            REQUIRE(until([&] { return mix == expected; }));
            const float peak = rig.run(1);
            CHECK(std::isfinite(peak));
            CHECK(peak > 0.00001f);
        }
        const auto end = midi.ports().stats(2);
        CHECK(end.messagesIn >= start.messagesIn + 64 * 24);
        CHECK(end.inDropped == 0);
        CHECK(end.parseDropped == 0);
        for (int t = 0; t < base::kDecks; ++t)
            CHECK(rig.status(t).playing);
        // Interrupt all twelve pairs together with Beat FX latched. Neither the
        // damaged sweep nor a clean report far from pickup may change the mix.
        const auto held = mix;
        const auto sweep = [&](MidiByte high, bool interrupt) {
            std::vector<MidiByte> burst;
            for (bool fine : {false, true})
            {
                if (fine && interrupt)
                    burst.insert(burst.end(), {0x90, 12}); // interrupted CUE
                for (int t = 0; t < base::kDecks; ++t)
                    for (int band : cc)
                        burst.insert(burst.end(), {static_cast<MidiByte>(0xb0 + t),
                            static_cast<MidiByte>(band + (fine ? 32 : 0)), fine ? MidiByte {0} : high});
            }
            burst.push_back(0xf8); // observe completion before running the controller frame
            const auto received = midi.ports().stats(2).messagesIn;
            REQUIRE(system.keys->write(burst) == static_cast<int>(burst.size()));
            REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn == received + 25; }));
            frame();
            const float peak = rig.run(1);
            CHECK(std::isfinite(peak));
            CHECK(peak > 0.00001f);
        };
        sweep(127, true);
        CHECK(mix == held);
        CHECK(midi.ports().stats(2).parseDropped == 1);
        sweep(127, false);
        CHECK(mix == held);
        sweep(48, false);
        auto picked = held;
        for (auto& strip : picked.strip)
            strip.hi = strip.mid = strip.low = -0.25f;
        CHECK(mix == picked);
        for (int t = 0; t < base::kDecks; ++t)
        {
            CHECK(rig.status(t).playing);
            const auto& screen = system.display.screens[static_cast<std::size_t>(t)];
            CHECK(screen.live[0] == (t + 1) * 16);
            CHECK(screen.wave);
        }
        // Leave the active target. The channel Beat effect stops but all strips stay put.
        send({0x93, 86, 127});
        REQUIRE(until([&] { return ! mix.on; }));
        CHECK(mix.strip == picked.strip);
        CHECK(mix.strip[2].low != 0);
        const auto beforeUnplug = mix;
        system.present = false;
        REQUIRE(until([&] { return host.connectedCount() == 0; }));
        frame();
        rig.run(4);
        CHECK(mix == beforeUnplug);
        for (int t = 0; t < base::kDecks; ++t)
            CHECK(rig.status(t).playing);
    }
    SECTION("trim follows center pickup and mutes audio without changing the fader or stopping playback")
    {
        send({0xb0, 4, 127, 0xb0, 36, 127, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.run(1) > 0.01f; }));
        CHECK(host.ports()[0].mixerText == "D1 TRIM PICK UP CENTER");
        CHECK(mix.strip[0].trim == 0);
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0});
        REQUIRE(until([&] { return mix.strip[0].trim == -1; }));
        CHECK(host.ports()[0].mixerText == "D1 TRIM MUTE");
        rig.run(4);
        CHECK(rig.run(6) < 0.00001f);
        CHECK(rig.status(0).playing);
        CHECK(rig.track(0, 0).volume == 100);
        send({0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing && rig.run(1) > 0.01f; }));
        send({0x90, 86, 127, 0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing; }));
        CHECK(mix.strip[0].trim == -1);
        CHECK(host.ports()[0].deckInput == "D3 PLAY / 3");
    }
    SECTION("interleaved EQ pairs, layer changes, Color selection and per-channel pickup")
    {
        send({0xb1, 7, 64, 0xb2, 11, 64, 0xb3, 15, 64, 0xb1, 39, 0, 0xb3, 47, 0, 0xb2, 43, 0,
              0xb1, 7, 0, 0xb2, 11, 127, 0xb3, 15, 0, 0xb1, 39, 0, 0xb2, 43, 127, 0xb3, 47, 0,
              0x93, 114, 127, 0x96, 3, 127, 0x96, 3, 127, 0xb6, 26, 64, 0xb6, 58, 0,
              0xb6, 26, 127, 0xb6, 58, 127});
        REQUIRE(until([&] { return mix.strip[3].color == 1; }));
        REQUIRE(until([&] { return system.saw(0x96, 3, 127); }));
        CHECK(mix.strip[0] == Dj::Strip {});
        CHECK(mix.strip[1].hi == -1);
        CHECK(mix.strip[2].mid == 1);
        CHECK(mix.strip[3].low == -1);
        CHECK(mix.color == Dj::Color::Filter);
        CHECK(host.ports()[0].mixerText == "D4 COLOR FILTER 100%");
        CHECK(host.ports()[0].deckInput == "Waiting for deck input");
        send({0x86, 3, 64, 0x96, 3, 127});
        REQUIRE(until([&] { return system.saw(0x96, 3, 0); }));
        CHECK(mix.color == Dj::Color::Off);
        const auto beforeUnplug = mix;
        system.present = false;
        REQUIRE(until([&] { return host.connectedCount() == 0; }));
        frame();
        CHECK(mix == beforeUnplug);
        host.setRole(system.info.name, app::ControllerHost::Role::Instrument);
        frame();
        CHECK(mix == Dj::Controls {});
    }
    SECTION("DDJ audio leaves hardware master FX alone and keeps software effects on the deck strips")
    {
        send({0x94, 20, 127, 0xb4, 2, 127, 0xb4, 34, 127, 0x94, 71, 127, 0x94, 71, 0});
        REQUIRE(until([&] { return mix.on; }));
        settings.setText("audio.interface", hal::kDdj1000AudioId);
        frame();
        CHECK_FALSE(mix.on);
        send({0x94, 71, 127, 0x94, 71, 0, 0x94, 36, 127});
        REQUIRE(until([&] { return mix.beat == Dj::Beat::Reverb; }));
        CHECK_FALSE(mix.on);
        CHECK(host.ports()[0].mixerText == "MASTER FX / DDJ");
        send({0x94, 17, 127, 0x94, 71, 127, 0x94, 71, 0});
        REQUIRE(until([&] { return mix.on; }));
        CHECK(mix.target == 1);
        send({0x94, 20, 127});
        REQUIRE(until([&] { return mix.target == Dj::kMaster; }));
        CHECK_FALSE(mix.on);
        settings.setText("audio.interface", {});
        frame();
        CHECK_FALSE(mix.on);
    }
    SECTION("Beat FX controls address one strip or master, ignore duplicate edges and disable unsupported sources")
    {
        send({0x94, 16, 127, 0x94, 36, 127, 0x94, 75, 127, 0x94, 75, 127, 0xb4, 2, 64, 0xb4, 34, 0,
              0x94, 71, 127, 0x94, 71, 127});
        REQUIRE(until([&] { return system.saw(0x94, 71, 127); }));
        CHECK(mix.target == 0);
        CHECK(mix.beat == Dj::Beat::Reverb);
        CHECK(mix.on);
        CHECK(mix.division == 4);
        CHECK(host.ports()[0].mixerText == "D1 REVERB 1 ON 50%");
        send({0x94, 20, 127, 0x94, 16, 0, 0x94, 74, 127, 0x94, 33, 127});
        REQUIRE(until([&] { return mix.beat == Dj::Beat::Echo; }));
        CHECK(mix.target == Dj::kMaster);
        CHECK(mix.division == 3);
        CHECK(mix.on);
        send({0x94, 21, 127, 0x84, 71, 64, 0x94, 71, 127});
        REQUIRE(until([&] { return system.saw(0x94, 71, 0); }));
        CHECK_FALSE(mix.on);
        CHECK(mix.target == -1);
        send({0x94, 19, 127, 0x94, 71, 0, 0x94, 71, 127});
        REQUIRE(until([&] { return mix.on; }));
        send({0x93, 87, 127, 0x94, 71, 0, 0x94, 71, 127, 0x94, 44, 127});
        REQUIRE(until([&] { return mix.beat == Dj::Beat::Saw; }));
        CHECK_FALSE(mix.on);
        REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(
            params::ParamId::RoutingAssign, base::Scope::ofScene(base::SceneIndex {0}), 1)));
        frame();
        send({0x96, 0, 127, 0x94, 20, 127, 0x94, 71, 127, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        CHECK(mix == Dj::Controls {});
        CHECK(host.ports()[0].mixerText == "EXTERNAL");
    }
    SECTION("tempo picks up at the current speed, then tracks and re-arms after sync")
    {
        send({0xb0, 0, 127, 0xb0, 32, 127, 0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
        CHECK(rig.track(0, 0).deck.tempo == 0);
        send({0xb0, 0, 64, 0xb0, 32, 0, 0xb0, 0, 32, 0xb0, 32, 0, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing; }));
        CHECK(rig.track(0, 0).deck.tempo == -5);
        send({0x90, 88, 127, 0x90, 88, 0, 0xb0, 0, 127, 0xb0, 32, 127});
        REQUIRE(until([&] { return rig.track(0, 0).deck.sync; }));
        send({0x90, 88, 127, 0x90, 88, 0});
        REQUIRE(until([&] { return ! rig.track(0, 0).deck.sync; }));
        const auto speed = rig.track(0, 0).deck.tempo;
        send({0xb0, 0, 0, 0xb0, 32, 0, 0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
        CHECK(rig.track(0, 0).deck.tempo == speed);
    }
    SECTION("mixer pickup, headphone blend, crossfader and split cue")
    {
        rig.engine.engine().setCueSelection({4, base::CueInput::Stereo, 50});
        send({0xb6, 12, 0, 0xb6, 44, 0, 0xb6, 31, 127, 0xb6, 63, 127, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        CHECK(rig.engine.engine().cueSelection().blend == 50);
        CHECK_FALSE(rig.engine.feed().xfadeEngaged);
        send({0xb6, 12, 64, 0xb6, 31, 64, 0xb6, 44, 0, 0xb6, 63, 0,
              0xb6, 31, 0, 0xb6, 63, 0, 0xb6, 12, 127, 0xb6, 44, 127, 0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
        const auto cue = rig.engine.engine().cueSelection();
        CHECK(cue.blend == 100);
        CHECK(cue.pads == 4);
        CHECK(cue.input == base::CueInput::Stereo);
        CHECK(rig.engine.feed().xfadeEngaged);
        CHECK(rig.engine.feed().xfadePos == 0.0f);
        rig.engine.engine().setCueSelection({1, base::CueInput::Off, base::CueSelection::kSplit});
        send({0xb6, 12, 0, 0xb6, 44, 0, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing; }));
        CHECK(rig.engine.engine().cueSelection().blend == base::CueSelection::kSplit);
    }
    SECTION("USB B and LINE release gestures and inhibit mixer input")
    {
        for (const auto selector : {std::uint8_t {87}, std::uint8_t {86}})
        {
            send({0x90, 12, 127});
            REQUIRE(until([&] { return rig.status(0).cueing; }));
            send({0x90, selector, 127, 0x90, 84, 127, 0x90, 84, 0,
                  0xb0, 19, 0, 0xb0, 51, 0, 0xb0, 19, 127, 0xb0, 51, 127});
            REQUIRE(until([&] { return ! rig.status(0).cueing; }));
            CHECK(rig.engine.engine().cueSelection().pads == 0);
            CHECK(rig.track(0, 0).volume == 100);
            send({0x90, 85, 127});
        }
        send({0x90, 84, 127, 0x90, 84, 0});
        REQUIRE(until([&] { return rig.engine.engine().cueSelection().pads == 1; }));
    }
    SECTION("a second DDJ port cannot double controls or replay them after removal")
    {
        send({0xb0, 4, 64, 0xb0, 36, 0, 0xb0, 4, 0, 0xb0, 36, 0, 0x91, 12, 127});
        REQUIRE(until([&] { return rig.status(1).cueing && mix.strip[0].trim == -1; }));
        second.info.id = "usb:3";
        second.info.fixedSlot = 3;
        system.second = &second;
        REQUIRE(until([&] { return host.connectedCount() == 2; }));
        frame();
        send({0x90, 11, 127, 0x90, 11, 0});
        REQUIRE(until([&] { return midi.ports().stats(2).messagesIn >= 2; }));
        frame();
        CHECK_FALSE(rig.status(0).playing);
        CHECK_FALSE(host.ddjConnected());
        CHECK(host.ports().front().deckInput == "Use one DDJ USB port");
        CHECK_FALSE(rig.status(1).cueing);
        CHECK(mix.strip[0].trim == -1);
        system.second = nullptr;
        REQUIRE(until([&] { return host.connectedCount() == 1; }));
        frame();
        rig.run(4);
        CHECK_FALSE(rig.status(0).playing);
        CHECK(mix.strip[0].trim == -1);
        send({0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
    }
    SECTION("a duplicate press is one action and a real release re-arms it")
    {
        send({0x97, 1, 127, 0x97, 1, 127, 0x90, 11, 127, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        CHECK(host.ports()[0].deckInput == "D1 PLAY / 2");
        send({0x87, 1, 64, 0x97, 1, 127, 0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
        CHECK(host.ports()[0].deckInput == "D2 PLAY / 4");
    }
    SECTION("a leading platter press, short cut and lift can finish between controller frames")
    {
        const auto before = rig.status(0).position;
        send({0x90, 54, 127, 0xb0, 34, 67, 0xb0, 34, 67, 0x90, 54, 0});
        REQUIRE(host.waitForPlatter(500'000'000));
        REQUIRE(host.takePlatter());
        CHECK_FALSE(host.takePlatter());
        CHECK_FALSE(host.waitForPlatter(0));
        rig.run(12, true);
        CHECK(rig.status(0).position > before + 40);
        rig.run(72);
        CHECK_FALSE(rig.status(0).held);
        const auto parked = rig.status(0).position;
        frame();
        rig.run(72);
        CHECK_FALSE(rig.status(0).held);
        CHECK_FALSE(rig.status(0).playing);
        CHECK(rig.status(0).position == parked);
    }
    SECTION("early platter taps retain the normal attack level and settled position")
    {
        for (const int count : {1, 2, 3, 6, -1, -3})
        {
            CAPTURE(count);
            const auto tap = [&](bool early) {
                rig.decks->seek(0, 0, 44100);
                rig.run(72, true);
                frame();
                send({0x90, 54, 127, 0xb0, 34, static_cast<std::uint8_t>(64 + count), 0x80, 54, 0});
                REQUIRE(host.waitForPlatter(500'000'000));
                if (early)
                    REQUIRE(host.takePlatter());
                else
                    frame();
                const auto peak = rig.run(12, true);
                frame();
                rig.run(72, true);
                REQUIRE_FALSE(rig.status(0).held);
                return std::pair {peak, rig.status(0).position};
            };
            const auto normal = tap(false);
            const auto early = tap(true);
            REQUIRE(normal.first > 0.001f);
            CHECK(std::abs(early.first - normal.first) < 0.00001f);
            CHECK(early.second == normal.second);
        }
    }
    SECTION("a platter wake cannot pass an earlier command or claim a second USB connection")
    {
        const bool ambiguous = GENERATE(false, true);
        if (ambiguous)
        {
            second.info.id = "usb:3";
            second.info.fixedSlot = 3;
            system.second = &second;
            midi.rescan();
            send({0x90, 54, 127});
        }
        else
            send({0x91, 11, 127, 0x90, 54, 127});
        REQUIRE(host.waitForPlatter(500'000'000));
        CHECK_FALSE(host.takePlatter());
        rig.run(4);
        CHECK_FALSE(rig.status(0).held);
        CHECK_FALSE(rig.status(1).playing);
        frame();
        rig.run(4);
        CHECK(rig.status(0).held == ! ambiguous);
        CHECK(rig.status(1).playing == ! ambiguous);
    }
    SECTION("a platter wake rejects a damaged sequence and never wakes for an ordinary turn")
    {
        send({0xb2, 34, 66, 0x82, 54, 0});
        REQUIRE(rig.wait([&] { return wake.consume() > 0; }));
        CHECK_FALSE(host.waitForPlatter(0));
        frame();
        send({0x90, 54, 127});
        REQUIRE(host.waitForPlatter(500'000'000));
        send({0xb0, 34, 0x90, 11, 127});
        REQUIRE(rig.wait([&] { return midi.ports().surfaceStatus(2).dropped != 0; }));
        CHECK_FALSE(host.takePlatter());
        frame();
        rig.run(4);
        CHECK_FALSE(rig.status(0).held);
        CHECK_FALSE(rig.status(0).playing);
    }
    SECTION("a touched platter follows MIDI before the next controller frame")
    {
        send({0x90, 54, 127});
        REQUIRE(until([&] { return rig.status(0).held; }));
        const auto before = rig.status(0).position;
        send({0xb6, 31, 32, 0xb0, 34, 70});
        // Run audio while the UI stays put, then let it confirm the very same count.
        REQUIRE(rig.wait([&] {
            rig.run(1, true);
            return rig.status(0).position > before + 40;
        }));
        frame();
        rig.run(32);
        CHECK(std::abs(rig.status(0).position - before - 238) < 4);
        send({0x80, 54, 0});
        REQUIRE(rig.wait([&] {
            rig.run(1, true);
            return ! rig.status(0).held;
        }));
        frame();
        rig.run(4);
        CHECK_FALSE(rig.status(0).held);
    }
    SECTION("a DDJ vinyl cut delivered with its lift still moves the paused deck")
    {
        const auto before = rig.status(0).position;
        const auto received = midi.ports().stats(2).messagesIn;
        send({0x90, 54, 127, 0xb0, 34, 67, 0xb0, 34, 67, 0x90, 54, 0});
        REQUIRE(rig.wait([&] { return midi.ports().stats(2).messagesIn >= received + 4; }));
        frame();
        rig.run(12);
        CHECK(rig.status(0).position > before + 40);
        rig.run(72);
        CHECK_FALSE(rig.status(0).held);
        CHECK_FALSE(rig.status(0).playing);
    }
    SECTION("panel grab takes ownership from a DDJ touch")
    {
        send({0x90, 54, 127});
        REQUIRE(until([&] { return rig.status(0).held; }));
        rig.decks->grab(0, 0, true);
        rig.run(4);
        send({0x90, 54, 0, 0x92, 114, 127, 0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
        CHECK(rig.status(0).held);
        rig.decks->grab(0, 0, false);
        REQUIRE(until([&] { return ! rig.status(0).held; }));
    }
    SECTION("stale coarse reports cannot complete an unrelated movement")
    {
        send({0xb1, 19, 100, 0xb1, 51, 100, 0xb1, 19, 0, 0x90, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing; }));
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        send({0xb1, 51, 0, 0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing; }));
        CHECK(rig.track(0, 1).volume == 100);
        send({0xb1, 19, 0, 0xb1, 51, 0, 0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
        CHECK(rig.track(0, 1).volume == 0);
    }
    SECTION("channel meter follows the playing strip and goes dark on mute")
    {
        send({0x92, 11, 127});
        REQUIRE(until([&] { return rig.status(2).playing && system.saw(0xb2, 2, -1); }));
        send({0xb2, 19, 100, 0xb2, 51, 100, 0xb2, 19, 0, 0xb2, 51, 0});
        REQUIRE(until([&] { return rig.track(0, 2).volume == 0 && system.saw(0xb2, 2, 0); }));
    }
    SECTION("deck buttons, shifted and mixer messages, pad banks, tempo and beat controls")
    {
        send({0x92, 11, 127, 0x92, 11, 127, 0x82, 11, 64});
        REQUIRE(until([&] { return rig.status(2).playing && system.saw(0x92, 11, 127); }));
        CHECK_FALSE(rig.status(0).playing);
        CHECK_FALSE(rig.status(1).playing);
        CHECK_FALSE(rig.status(3).playing);
        send({0x92, 11, 127, 0x92, 11, 0, 0x90, 11, 127, 0x91, 11, 127, 0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(0).playing && rig.status(1).playing &&
                                   ! rig.status(2).playing && rig.status(3).playing; }));
        send({0x98, 3, 127, 0x96, 31, 127, 0xb1, 19, 0, 0x91, 84, 127, 0x97, 1, 127, 0x99, 2, 127,
              0x9b, 3, 127, 0x9d, 15, 127, 0xb2, 0, 64, 0xb2, 32, 0, 0xb2, 0, 127, 0xb1, 32, 0, 0xb2, 32, 127,
              0x93, 53, 127,
              0x91, 88, 127, 0x90, 64, 127});
        REQUIRE(until([&] { return ! rig.track(0, 3).deck.hotCues.empty() && rig.status(0).loop.slip; }));
        for (int t = 0; t < base::kDecks; ++t)
        {
            const auto& track = rig.track(0, t).deck;
            REQUIRE(track.hotCues.size() == 1);
            CHECK(track.hotCues[0].pad == (t == 3 ? 15 : t + 1));
            CHECK(track.tempo == (t == 2 ? 10.0 : 0.0));
            CHECK(track.sync == (t == 1));
            CHECK(track.quantize == (t != 3));
        }
        REQUIRE(until([&] { return system.saw(0x9d, 15, 1); }));
        send({0x90, 16, 127, 0x90, 16, 0});
        REQUIRE(until([&] { return rig.status(0).loop.pending(); }));
        rig.run(20);
        send({0x90, 17, 127, 0x90, 17, 0});
        REQUIRE(until([&] { return rig.status(0).loop.active; }));
        send({0x90, 20, 127, 0x90, 20, 0});
        REQUIRE(until([&] { return ! rig.status(0).loop.active; }));
    }
    SECTION("changing to LINE releases held CUE and leaves the hardware mix alone")
    {
        send({0x93, 12, 127});
        REQUIRE(until([&] { return rig.status(3).cueing; }));
        send({0x93, 86, 127, 0x93, 84, 127, 0xb3, 19, 127, 0xb3, 51, 127, 0xb3, 19, 0, 0xb3, 51, 0});
        REQUIRE(until([&] { return ! rig.status(3).cueing; }));
        CHECK(rig.track(0, 3).volume == 100);
        CHECK(rig.engine.engine().cueSelection().pads == 0);
    }
    SECTION("internal fader pickup and headphone CUE leave the other decks alone")
    {
        send({0xb1, 19, 0, 0xb1, 51, 0, 0x91, 84, 127, 0x91, 84, 0});
        REQUIRE(until([&] { return rig.engine.engine().cueSelection().pads == 2; }));
        CHECK(rig.track(0, 1).volume == 100);
        send({0xb1, 19, 127, 0xb1, 51, 127, 0xb1, 19, 24, 0xb1, 51, 24});
        REQUIRE(until([&] { return rig.track(0, 1).volume == 24; }));
        CHECK(rig.track(0, 0).volume == 100);
        CHECK_FALSE(rig.status(1).playing);
        REQUIRE(until([&] { return system.saw(0x91, 84, 127); }));
    }
    SECTION("external analog mixing bypasses channel faders and PFL")
    {
        REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(
            params::ParamId::RoutingAssign, base::Scope::ofScene(base::SceneIndex {0}), 1)));
        frame();
        send({0xb1, 19, 127, 0xb1, 51, 127, 0xb1, 19, 0, 0xb1, 51, 0, 0x91, 84, 127, 0x91, 11, 127});
        REQUIRE(until([&] { return rig.status(1).playing; }));
        CHECK(rig.track(0, 1).volume == 100);
        CHECK(rig.engine.engine().cueSelection().pads == 0);
    }
    SECTION("the port diagnostic distinguishes deck input from the analog mixer")
    {
        CHECK(host.ports()[0].deckInput == "Waiting for deck input");
        send({0xb0, 19, 99, 0xb6, 31, 127, 0x93, 11, 127, 0x93, 11, 0, 0x93, 84, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
        CHECK(host.ports()[0].deckInput == "D4 PLAY / 1");
    }
    SECTION("independent cue holds, platter touch, changing layers and unplug")
    {
        send({0x90, 12, 127, 0x91, 12, 127});
        REQUIRE(until([&] { return rig.status(0).cueing && rig.status(1).cueing; }));
        send({0x90, 12, 0, 0x92, 54, 127, 0xb2, 34, 85});
        REQUIRE(until([&] { return ! rig.status(0).playing && rig.status(2).held; }));
        CHECK(rig.status(1).cueing);
        send({0x92, 114, 127});
        REQUIRE(until([&] { return ! rig.status(2).held; }));
        CHECK(rig.status(1).cueing);
        send({0x90, 54, 127});
        REQUIRE(until([&] { return rig.status(0).held; }));
        system.present = false;
        REQUIRE(until([&] { return ! rig.status(0).held && ! rig.status(1).playing; }));
        CHECK(host.connectedCount() == 0);
        system.present = true;
        frame();
        INFO(midi.describe());
        REQUIRE(host.connectedCount() == 1);
        REQUIRE(until([&] { return system.saw(0x90, 11, 0); }));
    }
    SECTION("AUTO does not claim the SRT, manual assignment and instrument roles survive a rescan")
    {
        CHECK(app::controllers::ddjPort("DDJ-1000"));
        CHECK_FALSE(app::controllers::ddjPort("DDJ-1000SRT"));
        CHECK_FALSE(app::controllers::ddjPort("Pioneer DJ DDJ-1000 SRT"));
        CHECK_FALSE(app::controllers::ddjPort("Keyboard"));
        host.setRole(system.info.name, app::ControllerHost::Role::Instrument);
        frame();
        CHECK(midi.tapped() == 0);
        CHECK_FALSE(host.ddjConnected());
        CHECK(host.connectedCount() == 0);
        system.present = false;
        frame();
        system.info.name = "USB MIDI";
        system.present = true;
        frame();
        CHECK(midi.tapped() == 0);
        host.setProfile(system.info.name, "ddj-1000");
        frame();
        INFO(midi.describe());
        REQUIRE(midi.modeFor(system.info.name) == app::MidiHost::Mode::Decks);
        REQUIRE(midi.tapped() == 4u);
        send({0x93, 11, 127});
        REQUIRE(until([&] { return rig.status(3).playing; }));
    }
}

namespace
{
// The device period varies with feedback while the SP-16 codec runs at 64 frames.
struct DdjMonitor final : hal::AudioSystem
{
    struct Device final : hal::AudioDevice
    {
        explicit Device(DdjMonitor& monitor) : owner(monitor) {}
        DdjMonitor& owner;
        hal::AudioFormat actual {44100, 96, 5, 0, 4, hal::SampleFormat::S24_3LE};
        const hal::AudioDeviceInfo& info() const noexcept override { return owner.ddj; }
        const hal::AudioFormat& format() const noexcept override { return actual; }
        std::span<const hal::ChannelInfo> inputs() const noexcept override { return {}; }
        std::span<const hal::ChannelInfo> outputs() const noexcept override { return {}; }
        base::Result<void> start(hal::AudioCallback& callback) override
        {
            callback.prepare(actual);
            owner.sink = &callback;
            return {};
        }
        void stop() override { owner.sink = nullptr; }
        hal::AudioStats stats() const noexcept override { return {}; }
        bool lost() const noexcept override { return false; }
    };
    hal::AudioDeviceInfo ddj {hal::kDdj1000AudioId, "DDJ", hal::AudioDeviceKind::Usb,
                              {{44100, 0, 4, {hal::SampleFormat::S24_3LE}}}, false};
    hal::AudioCallback* sink = nullptr;
    std::vector<hal::AudioDeviceInfo> list() override { return {ddj}; }
    base::Result<std::unique_ptr<hal::AudioDevice>> open(const hal::AudioRequest& req) override
    {
        REQUIRE(req.secondary);
        REQUIRE(req.id == ddj.id);
        return std::unique_ptr<hal::AudioDevice>(std::make_unique<Device>(*this));
    }
};

constexpr double kLongBeat = 20671.3; // 128 BPM

// One song on decks 1 and 2. Only the first one leaves its place, so the other one tells where the beat is.
void loadTwice(Rig& rig)
{
    constexpr int frames = 44100 * 100; // longer than the 48 s that a deck keeps in memory
    const auto path = rig.lib / "Samples" / "long.wav";
    writeSignal(path, frames, [](int i) { return (i % 200) * 80 - 8000; });
    const auto file = services::library::FileSource::open(path);
    REQUIRE(file);
    const auto id = services::decks::songIdOf(*file.value());
    REQUIRE(id);
    services::decks::SongData data;
    data.name = "long";
    data.frames = frames;
    data.sampleRate = 44100;
    data.framesPerColumn = services::decks::SongScan::framesPerColumn(frames, 44100);
    data.analysed = true;
    data.grid = {kLongBeat, 1000.0};
    dsp::SongPeaks peaks(frames, data.framesPerColumn);
    auto store = rig.decks->songs();
    REQUIRE(store->write(id.value(), data, &peaks, store->turn()));
    for (const int t : {0, 1})
    {
        rig.decks->load(0, t, path, {});
        REQUIRE(rig.ready(t));
        REQUIRE(rig.status(t).grid == data.grid);
    }
}
} // namespace

TEST_CASE("DriftMix comes back from a far hot cue in SLIP where the song would be", "[driftmix][slip-return]")
{
    Rig rig("decks-slip-return");
    loadTwice(rig);
    rig.decks->seek(0, 0, 44100 * 80);
    rig.run(4);
    rig.decks->hotCue(0, 0, 2); // an empty one: set here
    REQUIRE(rig.wait([&] { return rig.track(0, 0).deck.hotCues.size() == 1; }));
    rig.decks->seek(0, 0, 0);
    REQUIRE(rig.wait([&] { return ! rig.status(0).waiting && rig.status(0).position == 0; }));
    rig.decks->loop(0, 0, base::LoopAction::Slip, 0);
    rig.decks->setPlaying(0, 0, true);
    rig.decks->setPlaying(0, 1, true);
    rig.play(300);
    const auto apart = [&] { return static_cast<double>(rig.status(0).position - rig.status(1).position); };
    REQUIRE(apart() == 0);
    for (int round = 1; round <= 4; ++round)
    {
        rig.decks->holdHotCue(0, 0, 2, true);
        rig.play(200);
        REQUIRE(apart() > 44100 * 60);
        rig.decks->holdHotCue(0, 0, 2, false);
        rig.play(8);
        REQUIRE(rig.wait([&] { return ! rig.status(0).waiting; }));
        rig.play(8);
        CHECK(rig.status(0).playing);
        CHECK_FALSE(rig.status(1).waiting);
        const double late = -apart();
        CAPTURE(round, late / 44.1); // ms
        CHECK(std::abs(late) <= 1.0);
    }
}

TEST_CASE("DriftMix jumps by beats without moving the beat, from the page and the controller", "[driftmix][ddj][beat-jump]")
{
    Rig rig("decks-beat-jump");
    constexpr double beat = kLongBeat;
    loadTwice(rig);

    app::AppContext context;
    context.samples = &rig.samples;
    context.decks = rig.decks.get();
    const auto interface = std::make_unique<app::GuiHost>(rig.bus, &rig.engine, "", fs::path {}, context);
    auto& shell = interface->shell();
    shell.state().selectedTrack = 1;
    TestDdj system;
    app::SettingsValues settings;
    settings.attachProject(&rig.bus);
    base::threads::ThreadMap map;
    base::os::Event wake;
    app::MidiHost midi(system, rig.engine, map, settings, &rig.bus, nullptr, &wake);
    app::ControllerHost controller(&midi, settings, rig.decks.get(), &rig.engine);
    double ms = 0;
    const auto frame = [&] {
        controller.frame([](const hal::ControlEvent&) {});
        rig.engine.takeFeed();
        midi.frame(ms += 16);
    };
    frame();
    frame();
    REQUIRE(controller.ddjConnected());

    rig.decks->setPlaying(0, 0, true);
    rig.decks->setPlaying(0, 1, true);
    rig.play(300);
    const auto apart = [&] { return static_cast<double>(rig.status(0).position - rig.status(1).position); };
    REQUIRE(apart() == 0);
    int beats = 0;
    const auto landed = [&](int by) {
        beats += by;
        rig.play(8);
        REQUIRE(rig.wait([&] { return ! rig.status(0).waiting; }));
        rig.play(8);
        CHECK(rig.status(0).playing);
        CHECK_FALSE(rig.status(1).waiting);
        const double late = beats * beat - apart();
        CAPTURE(by, late / 44.1); // ms
        CHECK(std::abs(late) <= 1.0);
    };
    SECTION("the page's keys")
    {
        for (const int by : {4, 16, -4, -16})
        {
            REQUIRE(shell.command({gui::screens::kDeckJump, by}));
            landed(by);
        }
    }
    SECTION("the BEAT JUMP pads, near and beyond what is in memory")
    {
        for (const int pad : {5, 7, 6, 15, 14, 1}) // 4 and 8 on, 8 back, 128 on, 128 back, 1 on
        {
            constexpr std::array kBeats {1, 2, 4, 8, 16, 32, 64, 128};
            const int by = kBeats[static_cast<std::size_t>(pad / 2)] * (pad % 2 ? 1 : -1);
            const auto before = apart();
            const auto number = static_cast<std::uint8_t>(32 + pad);
            const std::array<std::uint8_t, 6> tap {0x97, number, 127, 0x97, number, 0};
            REQUIRE(system.keys->write(tap) == static_cast<int>(tap.size()));
            REQUIRE(rig.wait([&] {
                frame();
                return std::abs(apart() - before) > beat / 2;
            }));
            landed(by);
        }
    }
}

TEST_CASE("DDJ audio: four players through the unit mix and clock bridge keep PFL private", "[driftmix][ddj-audio]")
{
    // Dry, mute, serial EQ + FX, all open, UI sweeps, one and two hands, every-block stress.
    const int profile = GENERATE(0, 1, 2, 3, 4, 5, 6, 7);
    const bool live = profile == 1, full = profile >= 2, allOpen = profile >= 3, moving = profile >= 4;
    CAPTURE(profile);
    Rig rig("ddj-audio", 0, true);
    rig.project({{0, "one"}, {1, "two"}, {2, "three"}, {3, "four"}});
    for (int t = 0; t < 4; ++t)
    {
        REQUIRE(rig.ready(t));
        const auto scope = base::Scope::ofTrack(base::SceneIndex {0}, base::TrackIndex {t});
        const int volume = t == 1 && ! allOpen ? 0 : 70;
        REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(params::ParamId::TrackVolume, scope, volume)));
        if (profile == 7)
        {
            // Leave all saved EQs engaged beneath the live 12-knob sweep.
            for (const auto band : {params::ParamId::TrackEqLow, params::ParamId::TrackEqMid, params::ParamId::TrackEqHigh})
                REQUIRE(rig.bus.execute(std::make_unique<edit::SetParam>(band, scope, -1.0 - t)));
        }
    }
    if (live)
    {
        // Silence one cued and one on-air strip. Leave the other two on the master.
        engine::mix::DjEffects::Controls c;
        c.scene = 0;
        c.strip[1].trim = c.strip[2].trim = -1;
        c.strip[3].mid = -0.5f;
        rig.engine.engine().djEffects().publish(c);
    }
    using Dj = engine::mix::DjEffects;
    Dj::Controls mix;
    if (full)
    {
        mix.scene = 0;
        mix.on = true;
        mix.target = 0;
        mix.depth = 0.4f;
        mix.division = 0;
        mix.color = Dj::Color::Filter;
        for (auto& strip : mix.strip)
            strip = {-0.15f, -0.1f, 0.1f, -0.2f, -0.3f};
        rig.engine.engine().djEffects().publish(mix);
    }
    rig.engine.engine().setDspTiming(profile != 0);
    rig.engine.engine().setCueSelection({2}); // channel 2 alone in cue, even when also playing on MAIN
    rig.run(8);
    DdjMonitor monitor;
    app::SettingsValues settings;
    std::int64_t ns = 1'000'000'000;
    app::ExtAudioHost ext(monitor, rig.engine, settings, &rig.bus, {44100, 64}, "default", [&] { return ns; });
    ext.frame(1000);
    REQUIRE(ext.select(1));
    ns += 200'000'000;
    ext.frame(1200);
    REQUIRE(monitor.sink);

    std::array<std::array<float, 64>, 10> main {};
    std::array<float*, 10> out {};
    for (int i = 0; i < 10; ++i)
        out[i] = main[i].data();
    std::array<std::array<float, 96>, 4> usb {};
    std::array<float*, 4> wires {};
    std::array<std::vector<float>, 4> captured;
    for (int i = 0; i < 4; ++i)
        wires[i] = usb[i].data();
    const auto start = ns;
    int rendered = 0;
    // The clock controller measures the device's burst size for its first second.
    // Allow 1.2 s for that and priming. Capture from 200 ms into playback through the end.
    constexpr int warmup = 600;
    const int periods = warmup + (moving ? 1000 : 200);
    engine::parallel::ForkJoin fork;
    std::thread worker;
    if (profile >= 3)
    {
        worker = std::thread([&] { fork.workerLoop(); });
        while (! fork.hasWorker())
            std::this_thread::yield();
        rig.engine.engine().setForkJoin(&fork, engine::mix::TrackSlots::HelperSplit::Adaptive);
    }
    for (int p = 0; p < periods; ++p)
    {
        if (p == warmup)
            for (int t = 0; t < 4; ++t)
                rig.decks->setPlaying(0, t, true);
        if ((profile == 5 || profile == 6) && p >= warmup && p % 8 == 0)
        {
            // Two-second pass with just MID on deck 2, then a separate pass adding LOW on deck 4.
            const float u = static_cast<float>(std::abs(((p - warmup) / 8) % 64 - 32)) / 32;
            mix.strip[1].mid = -0.08f - 0.49f * u;
            if (profile == 6)
                mix.strip[3].low = -0.09f - 0.45f * (1 - u);
            rig.engine.engine().djEffects().publish(mix);
        }
        if (profile == 4 && p >= warmup && p % 8 == 0)
        {
            // A new UI snapshot every 16 ms. Exercise four pitch shifters, four EQs
            // and one reverb before changing the Color processor with audio running.
            const int tick = (p - warmup) / 8;
            mix.beat = Dj::Beat::Reverb;
            mix.target = tick < 42 ? 3 : 1;
            mix.color = tick < 64 ? Dj::Color::Pitch : Dj::Color::Dub;
            for (int t = 0; t < base::kDecks; ++t)
            {
                const float u = 0.1f + 0.01f * static_cast<float>((tick + t) % 12);
                mix.strip[static_cast<std::size_t>(t)] = {-0.4f, -u, 0.5f * u, -0.7f * u, 2 * u};
            }
            rig.engine.engine().djEffects().publish(mix);
        }
        ns = start + (p + 1) * 2'000'000LL;
        while (rendered + 64 <= (p + 1) * 44100 / 500)
        {
            if (profile == 7 && p >= warmup)
            {
                // Publish a different value for every band before every block, with no settling time.
                // More frequent than the controller. Keep four pitch shifters and one reverb active.
                const auto sweep = [rendered](int band) {
                    return static_cast<float>(std::abs((rendered / 64 + band * 9) % 128 - 64)) / 64;
                };
                mix.beat = Dj::Beat::Reverb;
                mix.target = 3;
                mix.color = Dj::Color::Pitch;
                for (int t = 0; t < base::kDecks; ++t)
                    mix.strip[static_cast<std::size_t>(t)] = {-0.4f, 0.06f + 0.4f * sweep(3 * t),
                                                              -0.05f - 0.57f * sweep(3 * t + 1),
                                                              0.37f + 0.37f * sweep(3 * t + 2),
                                                              (t % 2 ? 1 : -1) * (0.28f + 0.48f * sweep(t))};
                mix.depth = 0.2f + 0.5f * sweep(13);
                rig.engine.engine().djEffects().publish(mix);
            }
            rendered += 64;
            rig.engine.process({{}, out, 64, static_cast<std::uint64_t>(rendered / 64),
                                start + rendered * 1'000'000'000LL / 44100});
        }
        const int frames = (p + 1) * 44100 / 500 - p * 44100 / 500;
        monitor.sink->process({{}, wires, frames, static_cast<std::uint64_t>(p), ns});
        if (p >= warmup + 100)
            for (int c = 0; c < 4; ++c)
                captured[c].insert(captured[c].end(), wires[c], wires[c] + frames);
    }
    if (worker.joinable())
    {
        rig.engine.engine().setForkJoin(nullptr);
        fork.stop();
        worker.join();
        CAPTURE(fork.forks(), fork.renderedTracks(), fork.takebacks());
        CHECK(fork.pinnedForks() <= fork.forks());
    }
    const auto& timing = rig.engine.djTiming();
    if (full)
    {
        // Count only the playing interval, allowing for the start event to cross a block boundary.
        const auto expected = static_cast<std::uint64_t>((periods - warmup) * 44100 / (500 * 64));
        CHECK(timing.elapsed.count() >= expected - 5);
        CHECK(timing.elapsed.count() <= expected + 2);
        CHECK(timing.longest <= timing.over);
        CHECK(timing.over <= timing.elapsed.count());
        CHECK(timing.peakNs > 0);
        CHECK(timing.peakPeriod >= 826);
    }
    else
        CHECK(timing.elapsed.count() == 0);
    REQUIRE(ext.status().has_value());
    CHECK(ext.status()->bridge.devicePeriods == static_cast<std::uint64_t>(periods));
    CHECK(ext.status()->bridge.playDrops == 0);
    CHECK(ext.status()->bridge.overflows == 0);
    for (int t = 0; t < 4; ++t)
        REQUIRE(rig.status(t).playing);
    // 200 ms gives an integer number of cycles for each test tone, independent of phase.
    const auto level = [&](int c, int hz) {
        double x = 0, y = 0;
        for (int i = 0; i < 8820; ++i)
        {
            const double a = i * 6.283185307179586 * hz / 44100;
            x += static_cast<double>(captured[c][i]) * std::cos(a);
            y += static_cast<double>(captured[c][i]) * std::sin(a);
        }
        return std::hypot(x, y) / 4410;
    };
    const auto capturedFrames = static_cast<std::size_t>((periods - warmup - 100) * 44100 / 500);
    if (profile == 7)
        for (int t = 0; t < base::kDecks; ++t)
        {
            const float gain = -1.0f - static_cast<float>(t);
            const std::array<float, 3> expected {gain, gain, gain};
            CHECK(rig.engine.engine().mixer().strip(0, t).eq == expected);
            CHECK(rig.track(0, t).eqLow == static_cast<double>(gain));
            CHECK(rig.track(0, t).eqMid == static_cast<double>(gain));
            CHECK(rig.track(0, t).eqHigh == static_cast<double>(gain));
        }
    for (int c = 0; c < 4; ++c)
    {
        REQUIRE(captured[c].size() == capturedFrames);
        if (moving)
        {
            // Pitch changes move the spectral lines. Check every captured sample
            // and each consecutive 10 ms window instead of searching for one bin.
            for (std::size_t startFrame = 0; startFrame < captured[c].size(); startFrame += 441)
            {
                float power = 0;
                for (std::size_t i = 0; i < 441; ++i)
                {
                    const float v = captured[c][startFrame + i];
                    power += v * v;
                }
                CHECK(std::isfinite(power));
                CHECK(power > 0.00001f);
            }
            continue;
        }
        for (const int hz : {220, 330, 440, 550})
        {
            CAPTURE(c, hz, live);
            const bool muted = live && (hz == 330 || hz == 440);
            const bool routed = c < 2 ? allOpen || hz != 330 : hz == 330;
            if (! muted && routed)
                CHECK(level(c, hz) > 0.002);
            else
                CHECK(level(c, hz) < 0.001);
        }
    }
}

TEST_CASE("live DJ strip response and effect isolation at the engine block size", "[driftmix][ddj]")
{
    using Dj = engine::mix::DjEffects;
    constexpr int n = base::kBlockFrames;
    Dj dj;
    Dj::Controls c;
    c.scene = 0;
    const auto block = [&] { return dj.beginBlock(120, 0, true); };
    alignas(16) float l[n] {}, r[n] {};
    dj.publish(c);
    REQUIRE_FALSE(block());
    SECTION("a muted strip cannot leak a sample before or after the new scene arrives")
    {
        const bool audioFirst = GENERATE(false, true);
        c.strip[0].trim = -1;
        c.strip[0].hi = 0.75f;
        dj.publish(c);
        REQUIRE(block());
        dj.process(0, l, r);
        for (int i = 0; i < 8; ++i)
        {
            if (i == (audioFirst ? 5 : 2))
            {
                c.scene = 1;
                dj.publish(c);
            }
            std::fill_n(l, n, 1);
            std::fill_n(r, n, -1);
            REQUIRE(dj.beginBlock(120, i >= (audioFirst ? 2 : 5) ? 1 : 0, true));
            dj.process(0, l, r);
            CHECK(std::ranges::all_of(l, [](float v) { return v == 0; }));
            CHECK(std::ranges::all_of(r, [](float v) { return v == 0; }));
        }
    }
    SECTION("full trim cut silences stored audio and cannot resurrect it on pickup")
    {
        const bool roll = GENERATE(false, true);
        const bool immediate = GENERATE(false, true);
        c.strip[0].color = roll ? 0.0f : -0.75f;
        c.color = Dj::Color::Dub;
        c.beat = Dj::Beat::Roll;
        c.on = roll;
        c.target = 0;
        c.division = 0;
        c.depth = 1;
        dj.publish(c);
        const auto render = [&](float sample) {
            std::fill_n(l, n, sample);
            std::fill_n(r, n, -sample);
            REQUIRE(block());
            dj.process(0, l, r);
            float peak = 0;
            for (int i = 0; i < n; ++i)
                peak = std::max({peak, std::abs(l[i]), std::abs(r[i])});
            return peak;
        };
        for (int i = 0; i < 220; ++i)
            render(0.25f);
        REQUIRE(render(0.25f) > 0.1f);
        c.strip[0].trim = -1;
        dj.publish(c);
        CHECK(render(0.25f) > 0.1f); // fade over one block
        CHECK(l[n - 1] == 0);
        CHECK(r[n - 1] == 0);
        if (! immediate)
        {
            CHECK(render(0.25f) == 0);
            CHECK(dj.liveTracks() == 0);
        }
        c.strip[0].trim = 0;
        dj.publish(c);
        float leaked = 0;
        for (int i = 0; i < 220; ++i)
            leaked = std::max(leaked, render(0));
        CHECK(leaked == 0);
        CHECK(render(0.25f) > 0.1f);
    }
    SECTION("pitch change keeps a playing source audible while the new delay heads fill")
    {
        c.strip[0].color = 0.8f;
        c.color = Dj::Color::Pitch;
        dj.publish(c);
        float floor = 1;
        for (int b = 0; b < 48; ++b)
        {
            std::fill_n(l, n, 0.25f);
            std::fill_n(r, n, -0.25f);
            REQUIRE(block());
            dj.process(0, l, r);
            for (int i = 0; i < n; ++i)
                floor = std::min({floor, l[i], -r[i]});
        }
        CHECK(floor > 0.249f);
    }
    SECTION("static trim has no delay tail and cannot keep empty players rendering")
    {
        for (auto& strip : c.strip)
            strip.trim = -0.25f;
        dj.publish(c);
        REQUIRE(block());
        for (int t = 0; t < base::kDecks; ++t)
            dj.process(t, l, r);
        REQUIRE(block());
        CHECK(dj.liveTracks() == 0);
        std::fill_n(l, n, 0.5f);
        dj.process(0, l, r);
        CHECK(l[0] == 0.375f);
    }
    SECTION("rapid Beat FX changes clear the previous target even while knobs move")
    {
        c.beat = Dj::Beat::Roll;
        c.on = true;
        c.depth = 1;
        c.division = 0;
        c.target = 2;
        dj.publish(c);
        for (int b = 0; b < 70; ++b)
        {
            std::fill_n(l, n, b < 12 ? 0.25f : 0.0f);
            REQUIRE(block());
            dj.process(2, l, r);
        }
        c.target = 3;
        c.strip[2].mid = -0.2f;
        dj.publish(c);
        float leaked = 0;
        for (int b = 0; b < 50; ++b)
        {
            std::fill_n(l, n, 0);
            REQUIRE(block());
            dj.process(3, l, r);
            for (float v : l)
                leaked += std::abs(v);
        }
        CHECK(leaked == 0);
    }
    SECTION("the three EQ bands raise and lower their respective tones and return to flat")
    {
        for (const int hz : {40, 1000, 16000})
        {
            for (const float amount : {-1.0f, 1.0f})
            {
                CAPTURE(hz, amount);
                auto& strip = c.strip[2];
                (hz == 40 ? strip.low : hz == 1000 ? strip.mid : strip.hi) = amount;
                dj.publish(c);
                float in = 0, out = 0;
                for (int b = 0; b < 100; ++b)
                {
                    for (int i = 0; i < n; ++i)
                        l[i] = r[i] = 0.1f * static_cast<float>(std::sin((b * n + i) * 6.283185307 * hz / 44100));
                    if (b >= 40)
                        for (const float x : l)
                            in += x * x;
                    REQUIRE(block());
                    dj.process(2, l, r);
                    if (b >= 40)
                        for (const float x : l)
                            out += x * x;
                }
                if (amount > 0)
                    CHECK(out > 5 * in);
                else
                    CHECK(out < 0.2f * in);
                strip = {};
                dj.publish(c);
                for (int b = 0; b < 20; ++b)
                    if (block())
                        dj.process(2, l, r);
                CHECK_FALSE(block());
            }
        }
    }
    SECTION("all four Color and fourteen Beat positions change audio and leave other strips dry")
    {
        for (int mode = -4; mode < 14; ++mode)
        {
            CAPTURE(mode);
            c.on = mode >= 0;
            c.target = 3;
            c.beat = mode < 0 ? Dj::Beat::Echo : static_cast<Dj::Beat>(mode);
            c.depth = 0.7f;
            c.division = 0;
            c.color = mode < 0 ? static_cast<Dj::Color>(-mode) : Dj::Color::Off;
            c.strip[3].color = -0.55f;
            dj.publish(c);
            float delta = 0, leak = 0;
            bool stable = true;
            for (int b = 0; b < 240; ++b)
            {
                float in[n];
                for (int i = 0; i < n; ++i)
                    in[i] = l[i] = r[i] = 0.1f * std::sin(static_cast<float>(b * n + i) * 0.137f);
                if (! block())
                    FAIL("active processor bypassed");
                dj.process(1, l, r);
                for (int i = 0; i < n; ++i)
                    leak += std::abs(l[i] - in[i]) + std::abs(r[i] - in[i]);
                dj.process(3, l, r);
                for (int i = 0; i < n; ++i)
                {
                    stable &= std::isfinite(l[i]) && std::isfinite(r[i]) && std::abs(l[i]) < 2 && std::abs(r[i]) < 2;
                    delta += std::abs(l[i] - in[i]);
                }
            }
            CHECK(stable);
            CHECK(leak == 0);
            CHECK(delta > 0.1f);
            dj.publish({});
            CHECK_FALSE(block());
        }
    }
    SECTION("hard stop clears a captured Roll without resetting the live trim")
    {
        c.strip[0].trim = -0.5f;
        c.on = true;
        c.depth = 1;
        c.target = 0;
        c.beat = Dj::Beat::Roll;
        c.division = 0;
        dj.publish(c);
        float repeated = 0;
        for (int b = 0; b < 50; ++b)
        {
            REQUIRE(dj.beginBlock(b % 2 ? 120.3 : 120, 0, true));
            std::fill_n(l, n, b == 0 ? 0.5f : 0.0f);
            dj.process(0, l, r);
            if (b > 2)
                for (float x : l)
                    repeated += std::abs(x);
        }
        REQUIRE(repeated > 1);
        dj.clearTails();
        float after = 0;
        for (int b = 0; b < 60; ++b)
        {
            REQUIRE(block());
            std::fill_n(l, n, 0);
            dj.process(0, l, r);
            for (float x : l)
                after += std::abs(x);
        }
        CHECK(after == 0);
        std::fill_n(l, n, 0.5f);
        REQUIRE(block());
        dj.process(0, l, r);
        CHECK(l[n - 1] == 0.25f);
    }
    SECTION("master echo follows BPM and cannot carry audio into a different target or scene")
    {
        c.on = true;
        c.depth = 1;
        c.division = 4;
        dj.publish(c);
        REQUIRE(block());
        l[0] = 1;
        dj.process(Dj::kMaster, l, r);
        float echoes = 0;
        for (int b = 1; b < 700; ++b)
        {
            if (b == 350)
            {
                c.target = 2;
                dj.publish(c);
            }
            std::fill_n(l, n, 0);
            REQUIRE(block());
            dj.process(c.target, l, r);
            for (int i = 0; i < n; ++i)
            {
                if (b * n + i == 22050)
                    CHECK(l[i] > 0.6f);
                else
                    echoes += std::abs(l[i]);
                echoes += std::abs(r[i]);
            }
        }
        CHECK(echoes == 0);
        CHECK_FALSE(dj.beginBlock(120, 1, true));
        CHECK_FALSE(dj.beginBlock(120, 0, false));
        c.on = false;
        dj.publish(c);
        CHECK_FALSE(block());
    }
}

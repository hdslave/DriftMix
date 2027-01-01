// The pictures of the README and the manual: DriftMix's own pages, drawn with four songs loaded (hidden: run it by its
// tag, `tests_snapshot '[driftmix-pictures]'`). HOME is written in every theme as <artifacts>/driftmix-home-<theme>.ppm
// for the README's opening image. Capture the other pages in SP-16 CLASSIC for the manual and CLOUD POP for
// comparison. The songs are made up. tools/driftmix-pictures.py turns the frames into the tracked files.
#include "snapshot/Fixture.h"

#include "gui/screens/browse/BrowseView.h"
#include "gui/screens/effects/FxView.h"
#include "gui/screens/mixer/MixerView.h"
#include "gui/screens/trackmenu/DeckView.h"
#include "gui/screens/xfader/XfaderView.h"
#include "gui/screens/xyfx/XyFxView.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using gui::screens::DeckView;

namespace
{
// Original covers for the four fictional songs. Keep each silhouette readable in a HOME strip.
static_assert(base::SongInfo::kSize == 48);

std::uint32_t harbour(int x, int y)
{
    const int d = std::abs(x - 15);
    if (y >= 38)
        return (y % 3 == 0 && d < 9 - y % 5) ? 0xffffad47 : 0xff102354;
    if (y >= 33 + d / 5)
        return 0xff090f2e;
    if (y >= 16 && d <= 4 + (y - 16) / 6)
        return y >= 22 && y < 27 ? 0xffff4837 : 0xffffeed4;
    if ((y >= 14 && y < 17 && d <= 7) || (y >= 5 + d / 2 && y < 10 && d <= 6))
        return 0xfffc503b;
    if (y >= 10 && y < 14 && d <= 4)
        return 0xfffffaac;
    if (x > 19 && 3 * std::abs(y - 12) <= x - 14)
        return 0xffffbb46;
    if ((x == 5 && y == 16) || (x == 27 && y == 5) || (x == 34 && y == 23))
        return 0xffffffff;
    return y < 28 ? 0xff132053 : 0xff514484;
}

std::uint32_t plane(int x, int y)
{
    // Four paper folds meet at the nose (43, 6).
    const int dx = 43 - x, dy = y - 6;
    if (dx >= 0 && dy >= 0)
    {
        if (dy * 40 >= dx * 15 && dy * 27 < dx * 20 && dy * 13 + 5 * dx <= 395)
            return 0xfffff9dc;
        if (dy * 27 >= dx * 20 && dy * 11 < dx * 12 && dx <= 27)
            return 0xff893155;
        if (dy * 11 >= dx * 12 && dy * 12 <= dx * 33 && 10 * dy + 9 * dx <= 438)
            return 0xffffffff;
    }
    return y < 40 - x / 2 ? 0xffed295c : 0xffff7748;
}

std::uint32_t tide(int x, int y)
{
    const auto square = [](int v) { return v * v; };
    const int outside = square(x - 25) + square(y - 31);
    const int curl = square(x - 33) + square(y - 25);
    if (y >= 39 - x / 7 || (outside <= 23 * 23 && x + y < 65 && curl > 12 * 12))
    {
        if ((outside > 19 * 19 && y < 26) || curl < 15 * 15 || (y + x / 7) % 8 == 0)
            return 0xfff3ffe9;
        return x + y < 37 ? 0xff29ded1 : 0xff0059a1;
    }
    if (square(x - 34) + square(y - 16) <= 14)
        return 0xfff3ffe9;
    if (square(x - 40) + square(y - 13) <= 6 || square(x - 33) + square(y - 5) <= 3)
        return 0xffffffff;
    return 0xff10b9d1;
}

std::uint32_t arcade(int x, int y)
{
    // A pixel robot wearing headphones.
    const int d = std::abs(2 * x - 47) / 6;
    const int row = y / 3;
    if ((row == 3 && d < 4) || (row == 4 && d == 4) || (row >= 5 && row <= 9 && d == 5))
        return 0xfff4e5ff;
    if (row >= 7 && row <= 10 && d >= 5 && d <= 6)
        return 0xffff3189;
    if (row >= 6 && row <= 12 && d <= 4)
    {
        if ((row == 8 || row == 9) && d == 2)
            return 0xff191435;
        if (row == 11 && d <= 1)
            return 0xff191435;
        return 0xffcaff34;
    }
    return (x / 6 + y / 6) % 2 ? 0xff401475 : 0xff681ead;
}

struct Song
{
    std::string_view title, artist;
    double bpm = 0, seconds = 0, drop = 0; // drop: the share of the song where the full beat comes in
    int key = 0;                           // base::SongTags
    std::uint32_t (*cover)(int, int);
};
constexpr std::array<Song, base::kDecks> kSongs {{
    {"Harbour Lights", "Nine Lanterns", 124.0, 372.4, 0.16, 15, harbour},
    {"Paper Planes at Dusk", "Marlo Finch", 124.0, 341.0, 0.12, 17, plane},
    {"Low Tide", "Sable & Co", 126.0, 402.6, 0.22, 13, tide},
    {"Glass Arcade", "Ada Wren", 122.0, 318.2, 0.10, 16, arcade},
}};
constexpr double kPerSecond = 120;

gui::SongCardPtr card(const Song& song)
{
    base::SongInfo info;
    info.title = song.title;
    info.artist = song.artist;
    constexpr int n = base::SongInfo::kSize;
    info.pixels.reserve(n * n);
    for (int y = 0; y < n; ++y)
        for (int x = 0; x < n; ++x)
            info.pixels.push_back(song.cover(x, y));
    return std::make_shared<const gui::SongCard>(std::move(info));
}

struct Picture // what the analysis keeps of a song: the peaks of its lows, mids and highs
{
    explicit Picture(const Song& song)
        : count(static_cast<std::int64_t>(song.seconds * kPerSecond)),
          words(std::make_unique<DeckView::Wave::Word[]>(static_cast<std::size_t>(count)))
    {
        const auto word = [](double low, double mid, double high) {
            const auto byte = [](double v) { return static_cast<std::uint32_t>(std::clamp(v, 0.0, 1.0) * 255.0); };
            return 0x01000000u | byte(high) << 16 | byte(mid) << 8 | byte(low);
        };
        const auto level = [&song](double share) {
            const bool rest = share < song.drop || share > 0.93 || (share > 0.47 && share < 0.56);
            return rest ? 0.34 : 0.78 + 0.12 * std::sin(share * 60);
        };
        const double beatsPerSecond = song.bpm / 60;
        for (std::int64_t i = 0; i < count; ++i)
        {
            const double t = static_cast<double>(i) / kPerSecond, loud = level(t / song.seconds);
            const double beat = std::fmod(t * beatsPerSecond, 1.0), eighth = std::fmod(t * beatsPerSecond * 2 + 0.5, 1.0);
            const double kick = std::exp(-beat * 5), bass = beat > 0.3 ? 0.45 : 0.1;
            words[static_cast<std::size_t>(i)] =
                word(loud * std::max(kick, bass), loud * (0.35 * std::exp(-beat * 9) + 0.25 + 0.1 * std::sin(t * 9)),
                     loud * 0.4 * std::exp(-eighth * 7));
        }
        for (int i = 0; i < DeckView::Wave::kWhole; ++i)
        {
            const double loud = level(static_cast<double>(i) / DeckView::Wave::kWhole) * (0.92 + 0.08 * std::sin(i * 1.7));
            whole[i] = word(loud * 0.8, loud * 0.45, loud * 0.25);
        }
    }
    std::int64_t count;
    std::unique_ptr<DeckView::Wave::Word[]> words;
    DeckView::Wave::Word whole[DeckView::Wave::kWhole] {};
};

struct Set : snapshot::ShellFixture // decks 1 and 2 in the mix, 3 cued in the headphones, 4 loaded
{
    explicit Set(gui::theme::Skin skin) : ShellFixture(false)
    {
        static const std::array<Picture, base::kDecks> pictures {Picture(kSongs[0]), Picture(kSongs[1]),
                                                                 Picture(kSongs[2]), Picture(kSongs[3])};
        values.set("ui.theme", 0, static_cast<float>(skin));
        auto& state = shell->state();
        state.skin = skin;
        for (auto& track : state.tracks)
            track = {};
        state.bpm.set("124.0");
        state.playing = true;
        constexpr std::array<double, base::kDecks> at {186.6, 61.95, 88.1, 0};
        constexpr std::array<float, base::kDecks> volume {112, 100, 0, 64};
        gui::MeterSnapshot meters;
        for (std::size_t i = 0; i < kSongs.size(); ++i)
        {
            const auto& song = kSongs[i];
            const int track = static_cast<int>(i) + 1;
            auto& deck = decks[i];
            const double beat = 60 / song.bpm;
            deck = {.state = DeckView::State::Ready, .song = card(song), .name = song.title, .playing = i < 3,
                    .sync = i < 3, .quantize = true, .seconds = std::round(at[i] / beat) * beat + 0.12,
                    .length = song.seconds, .tempo = (124.0 / song.bpm - 1) * 100, .speed = 124.0 / song.bpm,
                    .beat = beat, .downbeat = 0.12, .cue = 0.12,
                    .wave = {pictures[i].words.get(), pictures[i].whole, pictures[i].count, pictures[i].count, kPerSecond},
                    .track = track};
            if (i == 3)
                deck.tempo = 0, deck.speed = 1;
            deck.hotCues[0] = 0.12;
            deck.hotCues[1] = 32 * beat + 0.12;
            deck.hotCues[2] = 128 * beat + 0.12;
            deck.hotCues[3] = 288 * beat + 0.12;
            auto& tile = state.tracks[i];
            tile.hasContent = true;
            tile.typeBadge = "DECK";
            tile.name = song.title;
            const auto scope = state.trackScope(track);
            values.set("track.type", scope, 5);
            values.set("track.volume", scope, volume[i]);
            values.set("deck.tempo", scope, static_cast<float>(deck.tempo));
        }
        values.set("track.eqLow", state.trackScope(2), -6);
        values.set("track.eqHigh", state.trackScope(1), 1.5f);
        meters.trackPeak[0] = {0.52f, 0.47f};
        meters.trackPeak[1] = {0.36f, 0.4f};
        meters.masterPeak = {0.6f, 0.57f};
        meters.phonesPeak = {0.3f, 0.3f};
        meters.phones = meters.playing = true;
        shell->feeds().supply(meters, {});
        mixer.cue = {.pads = 0x4, .blend = 35};
        mixer.sendFx = "PLATE REVERB", mixer.sendDevices = 2;
        mixer.masterFx = "COMPRESSOR", mixer.masterDevices = 1;
        fader.pos = 0.5f;
        fader.gain.fill(1.0f);
        views[std::string(gui::screens::kDeckOverview)] = &decks;
        views[std::string(gui::screens::kDeckView)] = &decks[0];
        views["mixer"] = &mixer;
        views[std::string(gui::screens::kXfaderView)] = &fader;
        slots.trackRoom = gui::screens::kDeckDevices;
        views["fx.slots"] = &slots;
        static const std::array<gui::screens::XyFxEffectInfo, 1> effects {
            {{"FILTER LP", "FILTER", 0, 1, {"FREQUENCY", "RESONANCE"}}}};
        pad.effects = effects;
        views[std::string(gui::screens::kDeckXyView)] = &pad;
        crossfader();
        library();
        shell->selectTrack(1);
        settle();
    }
    void crossfader() // its values are the app's (app/views/frame/XfaderViews.cpp): both filters off, AUTO over 4 beats
    {
        using K = gui::ColumnSpec::Kind;
        constexpr auto off = [](const void*, float, char* b, int n) noexcept { return std::snprintf(b, static_cast<std::size_t>(n), "OFF"); };
        constexpr auto beats = [](const void*, float, char* b, int n) noexcept { return std::snprintf(b, static_cast<std::size_t>(n), "4 BEATS"); };
        constexpr auto percent = [](const void*, float v, char* b, int n) noexcept {
            return std::snprintf(b, static_cast<std::size_t>(n), "%d %%", static_cast<int>(v));
        };
        values.own["xf.pos"] = {{.label = "XFADE", .kind = K::Integer, .maxValue = 100}, 50};
        values.own["xf.hpA"] = {{.label = "HPF A", .kind = K::Integer, .maxValue = 100, .format = off}, 0};
        values.own["xf.hpB"] = {{.label = "HPF B", .kind = K::Integer, .maxValue = 100, .format = off}, 0};
        values.own["xf.autoLen"] = {{.label = "AUTO LENGTH", .kind = K::Enum, .maxValue = 3, .format = beats}, 0};
        values.own["xf.resA"] = {{.label = "RES A", .kind = K::Integer, .maxValue = 100, .format = percent}, 0};
        values.own["xf.resB"] = {{.label = "RES B", .kind = K::Integer, .maxValue = 100, .format = percent}, 0};
        values.own["xf.enabled"] = {{.label = "XFADER", .kind = K::Bool}, 1};
        values.own["xf.curve"] = {{.label = "CURVE", .kind = K::Enum, .maxValue = 2}, 0};
        values.set("project.tempo", 0, 124);
    }
    void library()
    {
        using Row = gui::TreeRowModel;
        struct File
        {
            std::string_view name;
            double bpm;
            int key;
            float seconds;
        };
        static constexpr std::array<File, 6> files {{{"Ada Wren - Glass Arcade.mp3", 122, 16, 318},
                                                     {"Marlo Finch - Paper Planes at Dusk.mp3", 124, 17, 341},
                                                     {"Nine Lanterns - Harbour Lights.wav", 124, 15, 372},
                                                     {"Nine Lanterns - Second Ferry.wav", 125, 15, 355},
                                                     {"Sable & Co - Low Tide.mp3", 126, 13, 402},
                                                     {"Sable & Co - Tin Roof.mp3", 123, 18, 290}}};
        rows.push_back({.kind = Row::Kind::OpenFolder, .name = "TRACKS", .usb = true});
        rows.push_back({.level = 1, .kind = Row::Kind::OpenFolder, .name = "Friday set", .usb = true});
        info.resize(2);
        music.reserve(files.size());
        for (const auto& f : files)
        {
            base::SongTags tags;
            tags.tempo = base::SongTags::bpm(f.bpm);
            tags.key = static_cast<std::uint8_t>(f.key);
            music.push_back(tags);
            rows.push_back({.level = 2, .name = f.name, .usb = true, .assigned = f.name.find("Harbour") != f.name.npos,
                            .seconds = f.seconds, .music = &music.back(),
                            .plays = static_cast<std::uint32_t>(music.size() * 3 % 9), .played = music.size() == 2,
                            .alias = f.name});
            info.push_back({.loadable = true, .seconds = f.seconds});
        }
        browse.rows = rows;
        browse.info = info;
        browse.freeSpace = "21.4 GB FREE";
        browse.deckTargets = 0xf;
        browse.deck = true;
        browse.assignedEmpty = false;
        browse.focusRow = 4;
        browse.focusSerial = 1;
        views["browse"] = &browse;
    }
    void picture(const std::string& name)
    {
        const auto file = std::string(APP_ARTIFACT_DIR) + "/driftmix-" + name + ".ppm";
        const auto& frame = settle();
        if (name == "browse" || name == "cloud-browse")
        {
            // The transport above the panel has its own BPM label.
            const auto inTable = [&](const gui::DrawCmd& cmd, std::string_view label) {
                return cmd.op == gui::DrawCmd::Op::Text && cmd.rect.y >= gui::ListTable::kPanel.y &&
                       cmd.rect.y < gui::ListTable::kPanel.bottom() && frame.textOf(cmd) == label;
            };
            const auto column = [&](std::string_view label) {
                for (const auto& cmd : frame.commands())
                    if (inTable(cmd, label))
                        return cmd.rect.x;
                return -1.0f;
            };
            for (const auto label : {"BPM", "KEY", "PLAYS"})
            {
                int count = 0;
                for (const auto& cmd : frame.commands())
                    if (inTable(cmd, label))
                    {
                        CHECK(cmd.rect.y < gui::ListTable::kRowY0);
                        ++count;
                    }
                CHECK(count == 1);
            }
            REQUIRE(column("BPM") > 0);
            CHECK(column("122") == column("BPM"));
            CHECK(column("8B") == column("KEY"));
            CHECK(column("BPM") < column("KEY"));
            CHECK(column("KEY") < column("PLAYS"));
            CHECK(column("KEY") - column("BPM") == column("PLAYS") - column("KEY"));
            CHECK(column("PLAYS") == column("PLAYED"));
            CHECK(column("PLAYED") < column("5:41"));
        }
        snapshot::writePpm(snapshot::render(frame, 800, 480), file);
    }
    gui::screens::DeckOverview decks;
    gui::screens::MixerView mixer;
    gui::screens::XfaderView fader;
    gui::screens::FxSlotsView slots;
    gui::screens::XyFxView pad;
    gui::screens::BrowseView browse;
    std::vector<gui::TreeRowModel> rows;
    std::vector<gui::screens::BrowseRowInfo> info;
    std::vector<base::SongTags> music;
};
} // namespace

TEST_CASE("snapshot.driftmix: selected filename from the first letter to the extension", "[.][driftmix-scroll-pictures]")
{
    Set set(gui::theme::Skin::Classic);
    auto& selected = set.rows.at(static_cast<std::size_t>(set.browse.focusRow));
    selected.alias = selected.name = "Nine Lanterns - Harbour Lights (Club Mix).wav";
    REQUIRE(set.shell->open("track.browse"));
    set.settle();
    const auto names = snapshot::namesOnTop(set.dl);
    REQUIRE(names.names == 1);
    const int travel = set.dl.maxTextScrollTravel();
    REQUIRE(travel > 0);
    set.dl.clear();
    set.shell->frame(set.dl, set.now, 0.625f, gui::TextScrollTick{0, 36});
    set.now += 1200;
    // Capture one frame per changed pixel, omitting the holds at either end.
    for (int offset = 0; offset <= travel; ++offset)
    {
        set.dl.clear();
        set.shell->frame(set.dl, set.now += 1000.0 / 30, 0.625f,
                         gui::TextScrollTick{static_cast<std::uint64_t>(36 + offset), 36});
        const auto cmds = set.dl.commands();
        const auto name = std::ranges::find(cmds, true, &gui::DrawCmd::marquee);
        REQUIRE(name != cmds.end());
        CHECK(name->scrollPixels == offset);
        snapshot::writePpm(snapshot::render(set.dl, 800, 480),
                           std::string(APP_ARTIFACT_DIR) + "/driftmix-scroll-" + std::to_string(offset) + ".ppm");
    }
}

TEST_CASE("snapshot.driftmix: the pictures of the README and the manual", "[.][driftmix-pictures]")
{
    using gui::theme::Skin;
    const std::pair<Skin, const char*> skins[] = {{Skin::DriftOS, "driftos"}, {Skin::Classic, "classic"},
                                                  {Skin::Dark, "dark"}, {Skin::Light, "light"}, {Skin::Noir, "noir"},
                                                  {Skin::CloudPop, "cloudpop"}};
    for (const auto& [skin, name] : skins)
    {
        Set set(skin);
        REQUIRE(set.shell->current().id == "home");
        set.picture(std::string("home-") + name);
    }
    const std::pair<std::string_view, const char*> pages[] = {
        {gui::screens::kDeckScreen, "player"}, {"waves.four", "waves-four"}, {"waves.two", "waves-two"},
        {"track.browse", "browse"}, {"xfader", "xfader"}, {"mixer.cue", "cue"}, {"mixer.line", "line"},
        {"mixer.sync", "sync"}, {"utility", "settings"}, {"track.menu", "deck-menu"}};
    for (const auto& [id, name] : pages)
    {
        CAPTURE(id);
        Set set(Skin::Classic);
        REQUIRE(set.shell->open(id));
        set.picture(name);
        if (id == "track.browse")
        {
            REQUIRE(set.shell->open("browse.filterType"));
            set.picture("search");
        }
        Set cloud(Skin::CloudPop);
        REQUIRE(cloud.shell->open(id));
        cloud.picture(std::string("cloud-") + name);
    }
    for (const auto& [id, name] : {std::pair{"utility.display", "display"}, std::pair{"track.sequence", "sequence"}})
    {
        Set cloud(Skin::CloudPop);
        REQUIRE(cloud.shell->open(id));
        cloud.picture(std::string("cloud-") + name);
    }
    Set looped(Skin::Classic);
    auto& deck = looped.decks[0];
    deck.loop = {.in = deck.seconds - deck.beat, .out = deck.seconds + 3 * deck.beat, .active = true};
    REQUIRE(looped.shell->open(gui::screens::kDeckScreen));
    looped.picture("loop");
}

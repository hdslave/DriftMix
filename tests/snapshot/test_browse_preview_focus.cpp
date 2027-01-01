// Browsing is silent. Only a transport press may audition the highlighted file, including
// after a search or a sort replaces the file at the same row index.
#include "base/FileOrder.h"
#include "gui/screens/browse/BrowseView.h"
#include "gui/core/Layout.h"
#include "gui/core/Touch.h"
#include "snapshot/Fixture.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
struct BrowseRig
{
    gui::ScreenRegistry screens;
    gui::BodyRegistry bodies;
    gui::PopupRegistry popups;
    snapshot::TableSource values;
    std::unique_ptr<gui::Shell> shell;
    gui::DrawList dl;
    double now = 10000;
    gui::screens::BrowseView view;
    std::vector<gui::TreeRowModel> rows;
    std::vector<gui::screens::BrowseRowInfo> info;
    int loads = 0, order = -1, loadedRow = -1;
    int browseReads = 0;
    std::function<void(const gui::UiCommand&)> onCommand;
    std::vector<int> previews; // explicit starts only
    int pauses = 0;
    std::vector<int> toggles;  // the rows of every "browse.toggle" sent

    void touch(std::int16_t phase, std::int16_t x, std::int16_t y)
    {
        now += 16;
        shell->dispatch({hal::ControlEvent::Kind::Touch, hal::Control::Screen, phase, 0, 0, x, y}, now);
    }

    void tapBackButton()
    {
        const auto slotA = gui::layout::slotA;
        const auto x = static_cast<std::int16_t>((slotA.x + slotA.w / 2) / gui::touch::kToCanvas);
        const auto y = static_cast<std::int16_t>((slotA.y + slotA.h / 2) / gui::touch::kToCanvas);
        for (const std::int16_t phase : {gui::touch::kDown, gui::touch::kUp})
            shell->dispatch({hal::ControlEvent::Kind::Touch, hal::Control::Screen, phase, 0, 0, x, y}, ++now);
        settle();
    }
    BrowseRig()
    {
        gui::screens::registerAll(screens, bodies);
        gui::screens::registerPopups(popups);
        gui::ShellConfig cfg;
        cfg.screens = &screens;
        cfg.bodies = &bodies;
        cfg.popups = &popups;
        cfg.values = &values;
        cfg.measure = &snapshot::measure;
        cfg.commands = [this](const gui::UiCommand& c) {
            if (onCommand)
                onCommand(c);
            if (c.id == "browse.load")
            {
                ++loads;
                loadedRow = c.b;
            }
            if (c.id == "browse.setting")
                order = c.b;
            if ((c.id == "browse.preview" && c.a >= 0) || (c.id == "browse.transport" && c.b))
                previews.push_back(c.a);
            if (c.id == "browse.transport" && ! c.b)
                ++pauses;
            if (c.id == "browse.toggle")
                toggles.push_back(c.a);
            return true;
        };
        cfg.views = [this](std::string_view n) -> const void* {
            if (n != "browse")
                return nullptr;
            ++browseReads;
            return &view;
        };
        shell = std::make_unique<gui::Shell>(std::move(cfg));
        snapshot::homeTracks(shell->state());
    }
    ~BrowseRig() { shell.reset(); }
    BrowseRig(const BrowseRig&) = delete;
    BrowseRig& operator= (const BrowseRig&) = delete;

    // One folder row, then the files (names must outlive the view: string literals).
    void list(std::vector<const char*> files, int focusRow)
    {
        rows.clear();
        info.clear();
        rows.push_back({0, gui::TreeRowModel::Kind::OpenFolder, "Drums"});
        info.push_back({});
        for (const char* f : files)
        {
            rows.push_back({1, gui::TreeRowModel::Kind::File, f});
            info.push_back({true, 0.1f});
        }
        view.rows = rows;
        view.info = info;
        view.focusRow = focusRow;
        ++view.focusSerial;
    }
    void settle()
    {
        for (int i = 0; i < 2; ++i)
        {
            now += 1000;
            dl.clear();
            shell->frame(dl, now);
        }
    }
    void turn(int by) { shell->dispatch({hal::ControlEvent::Kind::Turn, hal::Control::Selector, static_cast<std::int16_t>(by)}, now); }
};
} // namespace

TEST_CASE("browse: only an overflowing selected title or filename scrolls", "[browse][scroll]")
{
    BrowseRig rig;
    static constexpr auto first = "Nightfall - Across the water and back again (long club mix) 01.wav";
    static constexpr auto second = "Nightfall - Across the water and back again (long club mix) 02.wav";
    rig.list({first, second, "Short.wav"}, 1);
    base::SongTags tags;
    for (auto& row : rig.rows)
    {
        row.music = &tags;
        row.alias = row.name;
    }
    const bool tagged = GENERATE(false, true);
    if (tagged)
    {
        auto card = std::make_shared<gui::SongCard>(base::SongInfo{});
        card->info.title = "A very long track title that needs more room than the selected row has";
        card->info.artist = "An artist who also has a very long name but should stay still";
        rig.view.song = [card](int i, bool) { return i == 1 ? card : nullptr; };
    }
    REQUIRE(rig.shell->open("track.browse"));
    const auto draw = [&](int ms) {
        rig.now += ms;
        rig.dl.clear();
        rig.shell->frame(rig.dl, rig.now);
    };
    const auto moving = [&]() -> const gui::DrawCmd* {
        const auto cmds = rig.dl.commands();
        const auto firstMoving = std::ranges::find(cmds, true, &gui::DrawCmd::marquee);
        return firstMoving == cmds.end() ? nullptr : &*firstMoving;
    };
    rig.settle();
    REQUIRE(moving());
    CHECK(snapshot::namesOnTop(rig.dl).names == 1);
    CHECK(rig.dl.textOf(*moving()) == (tagged ? rig.view.song(1, true)->info.title : first));
    CHECK(moving()->textClip.active());
    CHECK(moving()->scrollPixels == 0);
    draw(1600);
    REQUIRE(moving());
    CHECK(moving()->scrollPixels > 0);
    rig.turn(1);
    draw(16);
    REQUIRE(moving());
    CHECK(rig.dl.textOf(*moving()) == second);
    CHECK(moving()->scrollPixels == 0);
    draw(1600);
    REQUIRE(moving());
    CHECK(moving()->scrollPixels > 0);
    // A search can put an identically named song from another folder in this slot.
    rig.rows[2].alias = "$Lib/Other/mix.wav";
    rig.view.focusRow = 2;
    ++rig.view.focusSerial;
    draw(16);
    REQUIRE(moving());
    CHECK(moving()->scrollPixels == 0);
    rig.shell->state().reduceMotion = true;
    draw(16);
    CHECK_FALSE(moving());
    rig.shell->state().reduceMotion = false;
    rig.values.set("ui.scrollNames", 0, 0);
    draw(16);
    CHECK_FALSE(moving());
    rig.values.set("ui.scrollNames", 0, 1);
    rig.turn(1);
    draw(1600);
    CHECK_FALSE(moving());
    CHECK(rig.previews.empty());
    CHECK(rig.loads == 0);
}

TEST_CASE("browse: replacing the focused file stays silent until preview is pressed", "[browse][preview]")
{
    BrowseRig rig;
    rig.list({"kick.wav", "snare.wav", "hat.wav"}, 1);
    REQUIRE(rig.shell->open("track.browse"));
    rig.settle();
    rig.turn(1);
    rig.settle();
    rig.list({"clap.wav", "rim.wav"}, 2);
    rig.settle();
    REQUIRE(rig.previews.empty());

    const auto tap = [&] {
        for (const auto phase : {gui::touch::kDown, gui::touch::kUp})
            rig.shell->dispatch({hal::ControlEvent::Kind::Touch, hal::Control::Screen, phase, 0, 0, 70, 179}, ++rig.now);
        rig.settle();
    };
    tap();
    REQUIRE(rig.previews.size() == 1);
    CHECK(rig.previews.back() == 2);
    rig.view.previewing = true;
    rig.settle();
    tap();
    CHECK(rig.pauses == 1);
    CHECK(rig.previews.size() == 1);
    CHECK(rig.loads == 0);
}

TEST_CASE("browse: SHIFT + turn goes from folder to folder past the files between them",
          "[browse][preview][fast-scroll]")
{
    BrowseRig rig;
    using RowKind = gui::TreeRowModel::Kind;
    const auto add = [&](RowKind kind, int count = 1)
    {
        for (int i = 0; i < count; ++i)
        {
            const bool file = kind == RowKind::File;
            rig.rows.push_back({kind == RowKind::ClosedFolder || kind == RowKind::OpenFolder ? 0 : 1, kind,
                                file ? "kick.wav" : "Folder"});
            rig.info.push_back(file ? gui::screens::BrowseRowInfo {true, 0.1f} : gui::screens::BrowseRowInfo {});
        }
    };
    const auto open = [&]
    {
        rig.view.sample = true;
        rig.view.rows = rig.rows;
        rig.view.info = rig.info;
        rig.view.focusRow = 0;
        ++rig.view.focusSerial;
        REQUIRE(rig.shell->open("track.browse"));
        rig.settle();
    };
    // The selector push identifies the focused row without starting a preview.
    const auto row = [&]
    {
        rig.settle();
        const bool shift = std::exchange(rig.shell->state().shift, false); // SHIFT + push is the metronome
        const auto toggled = rig.toggles.size();
        const int loads = rig.loads;
        rig.shell->dispatch({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush}, ++rig.now);
        rig.settle();
        rig.shell->state().shift = shift;
        if (rig.loads != loads)
            return rig.loadedRow;
        return rig.toggles.size() > toggled ? rig.toggles.back() : -1;
    };
    const auto fast = [&](int by)
    {
        rig.shell->state().shift = true;
        rig.turn(by);
        rig.shell->state().shift = false;
        return row();
    };

    SECTION("a folder of 1000 files takes one detent, a run of folders one for each screenful")
    {
        add(RowKind::ClosedFolder, 3); // 0-2
        add(RowKind::OpenFolder);      // 3
        add(RowKind::File, 1000);      // 4-1003
        add(RowKind::ClosedFolder, 3); // 1004-1006
        add(RowKind::OpenFolder);      // 1007, empty
        add(RowKind::Message);         // 1008, "Empty"
        add(RowKind::ClosedFolder, 8); // 1009-1016
        open();
        REQUIRE(row() == 0);
        CHECK(fast(1) == 3); // the folder right above the files
        CHECK(fast(1) == 1004);
        CHECK(fast(1) == 1011); // six folders on, skipping the "Empty" row
        CHECK(fast(3) == 1016); // the end, no wrap
        CHECK(fast(-1) == 1010);
        CHECK(fast(-1) == 1004);
        CHECK(fast(-1) == 3);
        CHECK(fast(-9) == 0);
        rig.turn(500); // into the files: back to their folder, on to the next one
        REQUIRE(row() == 500);
        CHECK(fast(-1) == 3);
        rig.turn(500);
        CHECK(fast(1) == 1004);
    }
    SECTION("the last folder stays selected when its only child is the Empty message")
    {
        add(RowKind::ClosedFolder);
        add(RowKind::OpenFolder);
        add(RowKind::Message);
        open();
        REQUIRE(fast(1) == 1);
        CHECK(fast(1) == 1); // a push still toggles the folder
        CHECK(fast(-1) == 0);
        CHECK(fast(3) == 1);
    }
    SECTION("the last folder's files go by the screenful")
    {
        add(RowKind::ClosedFolder); // 0
        add(RowKind::OpenFolder);   // 1
        add(RowKind::File, 30);     // 2-31
        open();
        CHECK(fast(1) == 1);
        CHECK(fast(1) == 7);
        CHECK(fast(1) == 13);
        CHECK(fast(9) == 31);
        CHECK(fast(-1) == 1);
        CHECK(fast(-1) == 0);
    }
    SECTION("so do the results of a search, both ways")
    {
        add(RowKind::File, 30);
        open();
        CHECK(fast(1) == 6);
        CHECK(fast(9) == 29);
        CHECK(fast(-1) == 23);
        CHECK(fast(-9) == 0);
    }
}

TEST_CASE("browse: opened for a plug-in it hands the file over, says what it cannot take and has no LOAD TO",
          "[browse][sample-menu]")
{
    BrowseRig r;
    std::vector<std::string> sent;
    r.onCommand = [&](const gui::UiCommand& c) { sent.emplace_back(c.id); };
    r.list({"kick.wav", "loop.mp3", "torn.wav"}, 3);
    r.info[2] = {false, 0.1f, true};
    r.info[3].loadable = false; // a WAV that cannot be read
    r.rows[2].disabled = r.rows[3].disabled = true;
    r.view.onlyTypes = "Only WAV files load here";
    REQUIRE(r.shell->open("plugin.browse"));
    r.settle();
    REQUIRE(sent.size() >= 2);
    CHECK(sent[0] == "browse.pick"); // before the tree opens: it opens at the plug-in's file
    CHECK(sent[1] == "browse.resume");
    const auto count = [&](std::string_view id) { return std::count(sent.begin(), sent.end(), id); };
    const auto push = [&] {
        r.shell->dispatch({hal::ControlEvent::Kind::Press, hal::Control::SelectorPush}, ++r.now);
        r.settle();
    };
    const auto drawn = [&](std::string_view text) {
        for (const auto& c : r.dl.commands())
            if (c.op == gui::DrawCmd::Op::Text && r.dl.textOf(c) == text)
                return true;
        return false;
    };
    push();
    CHECK(count("browse.loadPick") == 0);
    CHECK_FALSE(drawn("Only WAV files load here")); // it is one
    r.turn(-2);
    push();
    CHECK(count("browse.loadPick") == 1);
    r.turn(1);
    push();
    CHECK(count("browse.loadPick") == 1);
    CHECK(count("browse.load") == 0);
    CHECK(drawn("Only WAV files load here"));
    CHECK_FALSE(drawn("LOAD TO"));
    r.view.sample = true;
    REQUIRE(r.shell->open("track.browse"));
    r.settle();
    CHECK(count("browse.pick") == 2); // the choice ended
    CHECK(drawn("LOAD TO"));
}

TEST_CASE("browse: a take opened from a plug-in's file choice, BACK returns to the plug-in on its own track",
          "[browse][sample-menu]")
{
    BrowseRig r;
    r.list({"kick.wav"}, 1);
    r.shell->selectTrack(2);
    REQUIRE(r.shell->open("track.plugin"));
    REQUIRE(r.shell->open("plugin.browse"));
    r.settle();
    r.shell->state().take = {r.shell->state().scene, 4, true};
    r.settle();
    const gui::DrawCmd* chip = nullptr;
    for (const auto& c : r.dl.commands())
        if (c.op == gui::DrawCmd::Op::Text && r.dl.textOf(c) == "REC T04")
            chip = &c;
    REQUIRE(chip != nullptr);
    const auto x = static_cast<std::int16_t>(chip->rect.x / gui::touch::kToCanvas);
    const auto y = static_cast<std::int16_t>(20 / gui::touch::kToCanvas);
    for (const std::int16_t phase : {gui::touch::kDown, gui::touch::kUp})
        r.shell->dispatch({hal::ControlEvent::Kind::Touch, hal::Control::Screen, phase, 0, 0, x, y}, ++r.now);
    r.settle();
    REQUIRE(r.shell->current().id == "sampling.edit");
    CHECK(r.shell->state().selectedTrack == 4);
    r.shell->back();
    r.settle();
    CHECK(r.shell->current().id == "track.plugin");
    CHECK(r.shell->state().selectedTrack == 2);
}

TEST_CASE("browse: a short tap keeps the song under the finger for a second tap", "[browse][file-workflows]")
{
    int focus = -1;
    BrowseRig r;
    r.view.deck = true;
    r.list({"1", "2", "3", "4", "5", "6", "7", "8"}, 1);
    REQUIRE(r.shell->open("track.browse"));
    r.settle();
    r.onCommand = [&](const gui::UiCommand& c) {
        if (c.id == "browse.focus")
            focus = c.a;
    };
    using namespace gui::touch;
    SECTION("diagonal movement and a lift just across a divider still select the pressed song")
    {
        r.touch(kDown, 330, 240);
        r.touch(kDrag, 350, 225);
        CHECK(focus == -1);
        r.touch(kUp, 350, 225);
        CHECK(focus == 2);
        CHECK(r.loads == 0);
        r.settle();
        r.touch(kDown, 330, 232);
        r.touch(kUp, 330, 226); // A lift over the divider cannot load either song.
        CHECK(focus == 2);
        CHECK(r.loads == 0);
        r.touch(kDown, 330, 250);
        r.touch(kUp, 344, 262);
        CHECK(r.loadedRow == 2);
    }
    SECTION("tapping the bottom song twice does not scroll the next song into its place")
    {
        r.touch(kDown, 330, 395);
        r.touch(kUp, 330, 395);
        CHECK(focus == 5);
        CHECK(r.loads == 0);
        r.settle();
        r.touch(kDown, 330, 395);
        r.touch(kUp, 330, 395);
        CHECK(r.loadedRow == 5);
    }
    CHECK(r.loads == 1);
    CHECK(r.previews.empty());
    CHECK(r.toggles.empty());
}

TEST_CASE("browse: stopping a flick before its last frame never picks a song", "[browse][file-workflows]")
{
    int stops = 0, selections = 0;
    BrowseRig r;
    r.view.deck = true;
    r.view.previewing = true;
    r.list({"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}, 1);
    REQUIRE(r.shell->open("track.browse"));
    r.settle();
    r.onCommand = [&](const gui::UiCommand& c) {
        if (c.id == "browse.preview" && c.a < 0)
            ++stops;
        if (c.id == "browse.focus")
            ++selections;
    };
    using namespace gui::touch;
    r.touch(kDown, 330, 300);
    r.browseReads = 0;
    r.touch(kDrag, 330, 289);
    CHECK(stops == 0);
    r.touch(kDrag, 330, 280);
    r.touch(kDrag, 330, 260);
    CHECK(stops == 1);
    CHECK(r.browseReads == 3);
    r.touch(kUp, 330, 260);

    // Input can win the race with the next draw even after the animation's clock runs out.
    r.now += 400;
    r.touch(kDown, 330, 250);
    r.touch(kUp, 330, 250);
    CHECK(selections == 0);
    CHECK(r.loads == 0);
    r.settle();
    r.touch(kDown, 330, 250);
    r.touch(kUp, 330, 250);
    CHECK(selections == 1);
}

TEST_CASE("Browse touch scrolling stays silent and SORT includes plays", "[file-workflows]")
{
    BrowseRig r;
    r.list({"1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12"}, 4);
    REQUIRE(r.shell->open("track.browse"));
    r.settle();
    const auto touch = [&](std::int16_t value, std::int16_t x, std::int16_t y) {
        r.shell->dispatch({hal::ControlEvent::Kind::Touch, hal::Control::Screen, value, 0, 0, x, y}, ++r.now);
        r.settle();
    };
    touch(gui::touch::kDown, 330, 249);
    touch(gui::touch::kDrag, 330, 141);
    touch(gui::touch::kUp, 330, 141);
    CHECK(r.loads == 0);
    CHECK(r.previews.empty());
    // The PLAYS heading occupies part of the old SORT touch target.
    touch(gui::touch::kDown, 667, 115);
    touch(gui::touch::kUp, 667, 115);
    CHECK_FALSE(r.shell->topPopup());
    CHECK(r.loads == 0);
    CHECK(r.previews.empty());
    touch(gui::touch::kDown, 730, 110);
    touch(gui::touch::kUp, 730, 110);
    REQUIRE(r.shell->topPopup());
    REQUIRE(r.shell->textKey(gui::TextKey::End));
    REQUIRE(r.shell->textKey(gui::TextKey::Return));
    CHECK(r.order == static_cast<int>(base::FileOrder::PlaysDown));
}

TEST_CASE("browse: the context bar's BACK leaves to the TRACK MENU while the BACK key goes up a folder", "[browse][nav]")
{
    BrowseRig r;
    r.list({"kick.wav", "snare.wav"}, 1);
    REQUIRE(r.shell->open("track.menu"));
    REQUIRE(r.shell->open("track.browse"));
    r.settle();

    // The BACK key closes the open folder under the focus and stays on BROWSE.
    r.shell->dispatch({hal::ControlEvent::Kind::Press, hal::Control::Back}, ++r.now);
    r.settle();
    CHECK(r.shell->current().id == "track.browse");
    REQUIRE(r.toggles.size() == 1);
    CHECK(r.toggles.back() == 0); // the Drums folder row

    // The context bar's BACK button (slot A, top left) leaves for the TRACK MENU without closing the folder.
    r.tapBackButton();
    CHECK(r.shell->current().id == "track.menu");
    CHECK(r.toggles.size() == 1);

    // At the roots the BACK key leaves as well (no folder left to close).
    r.rows = {{0, gui::TreeRowModel::Kind::ClosedFolder, "Drums"}};
    r.info.assign(1, gui::screens::BrowseRowInfo {});
    r.view.rows = r.rows;
    r.view.info = r.info;
    REQUIRE(r.shell->open("track.browse"));
    r.settle();
    r.shell->dispatch({hal::ControlEvent::Kind::Press, hal::Control::Back}, ++r.now);
    r.settle();
    CHECK(r.shell->current().id == "track.menu");
    CHECK(r.toggles.size() == 1);
}

TEST_CASE("browse: the BACK button opens the TRACK MENU however BROWSE was reached", "[browse][nav]")
{
    BrowseRig r;
    r.list({"kick.wav", "snare.wav"}, 1);
    const auto back = [&] {
        r.shell->dispatch({hal::ControlEvent::Kind::Press, hal::Control::Back}, ++r.now);
        r.settle();
    };
    SECTION("from HOME: the TRACK MENU's own BACK is then HOME")
    {
        r.shell->home();
        REQUIRE(r.shell->open("track.browse"));
        r.settle();
        r.tapBackButton();
        CHECK(r.shell->current().id == "track.menu");
        CHECK(r.toggles.empty());
        back();
        CHECK(r.shell->current().id == "home");
    }
    SECTION("from a screen past the TRACK MENU: back to that visit, not a second one")
    {
        r.shell->home();
        REQUIRE(r.shell->open("track.menu"));
        REQUIRE(r.shell->open("track.sequence"));
        REQUIRE(r.shell->open("track.browse"));
        r.settle();
        r.tapBackButton();
        CHECK(r.shell->current().id == "track.menu");
        back();
        CHECK(r.shell->current().id == "home");
    }
}

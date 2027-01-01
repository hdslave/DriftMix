// The song running through the playhead (gui/screens/trackmenu/DeckPicture): a picture that was moved, jumped and
// filled in on the way is the same as one painted at once, only what changed is uploaded, and it moves evenly although
// the place is told in blocks.
#include "gui/screens/trackmenu/DeckPicture.h"

#include "gui/render/GlesRenderer.h"
#include "gui/theme/Theme.h"
#include "gui/widgets/ListTable.h"
#include "unit/gui/FakeGles.h"
#include "unit/gui/RenderFixtures.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <random>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

using gui::screens::DeckPicture;
using gui::screens::DeckView;

namespace
{
constexpr DeckPicture::Inks kInks {0xFF000000u, 0xFF0000FFu, 0xFF00FF00u, 0xFFFFFFFFu};
constexpr int kNear = 96, kWidth = 756, kPlayhead = kWidth / 2;

struct Song
{
    explicit Song(std::int64_t n) : words(std::make_unique<DeckView::Wave::Word[]>(static_cast<std::size_t>(n))), count(n)
    {
        view.state = DeckView::State::Ready;
        view.wave = {words.get(), whole, n, 0, 120.0};
        view.length = static_cast<double>(n) / 120.0;
    }
    void know(std::int64_t i)
    {
        words[static_cast<std::size_t>(i)] = 0x01000000u | static_cast<std::uint32_t>(i * 7919) % 0xFFFFFFu;
        ++view.wave.known;
    }
    std::unique_ptr<DeckView::Wave::Word[]> words;
    DeckView::Wave::Word whole[DeckView::Wave::kWhole] {};
    std::int64_t count;
    DeckView view;
};

struct Frame
{
    gui::TextMeasure measure = [](gui::TextStyleId, std::string_view) { return 0.0f; };
    gui::FocusState focus;
    gui::UiContext ctx {gui::theme::palette(), measure, 0, focus};
};

// As it is shown: the part around the playhead is a ring.
std::uint32_t at(const DeckPicture& p, int x, int y)
{
    const auto& image = p.near();
    return image.pixels[y * image.stride + (x + image.turn) % image.width];
}
bool same(const DeckPicture& a, const DeckPicture& b)
{
    for (int y = 0; y < kNear; ++y)
        for (int x = 0; x < kWidth; ++x)
            if (at(a, x, y) != at(b, x, y))
                return false;
    return std::equal(a.whole().pixels, a.whole().pixels + static_cast<std::ptrdiff_t>(kWidth) * DeckPicture::kWhole,
                      b.whole().pixels);
}
// What a renderer has that follows the serials and uploads only what is said to have changed.
struct Kept
{
    std::vector<std::uint32_t> pixels;
    std::uint64_t serial = 0;
    std::size_t uploaded = 0; // pixels, the last time
    void follow(const gui::Image& image)
    {
        uploaded = 0;
        if (serial == image.serial)
            return;
        const gui::ImageRect all {0, 0, image.width, image.height};
        const bool parts = serial + 1 == image.serial && ! image.dirty.empty();
        pixels.resize(static_cast<std::size_t>(image.stride) * image.height);
        for (const auto& r : parts ? image.dirty : std::span(&all, 1))
        {
            REQUIRE(r.x + r.w <= image.width);
            for (int y = r.y; y < r.y + r.h; ++y)
                std::copy_n(image.pixels + y * image.stride + r.x, r.w, pixels.data() + y * image.stride + r.x);
            uploaded += static_cast<std::size_t>(r.w) * r.h;
        }
        serial = image.serial;
    }
    bool holds(const gui::Image& image) const { return std::equal(pixels.begin(), pixels.end(), image.pixels); }
};
} // namespace

TEST_CASE("deck picture: moved, jumped and filled in on the way it is the picture painted at once", "[gui][deck]")
{
    std::mt19937 random(4);
    Song song(6000);
    Frame f;
    DeckPicture picture(kWidth, kNear);
    Kept near, whole;
    std::int64_t learned = 0;
    double seconds = 0;
    for (int i = 0; i < 400; ++i)
    {
        const auto kind = random() % 8;
        seconds = kind == 0   ? static_cast<double>(random() % 5200) / 100.0
                  : kind == 1 ? std::max(0.0, seconds - static_cast<double>(random() % 300) / 100.0)
                              : seconds + static_cast<double>(random() % 12) / 100.0;
        song.view.seconds = std::min(seconds, song.view.length);
        for (int k = 0; k < 20 && learned < song.count; ++k)
            song.know(learned++ * 4001 % song.count); // here and there
        for (auto& word : song.whole) // it changes with the columns, never without them
            if (learned < song.count && random() % 16 == 0)
                word = 0x01000000u | static_cast<std::uint32_t>(random()) >> 8;
        f.ctx.nowMs += 300;
        picture.update(song.view, f.ctx, kInks);
        DeckPicture fresh(kWidth, kNear);
        fresh.update(song.view, f.ctx, kInks);
        CAPTURE(i, song.view.seconds);
        REQUIRE(same(picture, fresh));
        near.follow(picture.near());
        whole.follow(picture.whole());
        REQUIRE(near.holds(picture.near()));
        REQUIRE(whole.holds(picture.whole()));
    }
    CHECK(learned == song.count);
}

TEST_CASE("deck picture: another song in the same place is drawn whole", "[gui][deck]")
{
    // Both known to the end and as long: only the song itself is another one, as from one track to the next.
    Song one(3000), two(3000);
    for (std::int64_t i = 0; i < one.count; ++i)
    {
        one.know(i);
        two.words[static_cast<std::size_t>(i)] = 0x01000040u;
        ++two.view.wave.known;
    }
    for (auto& word : two.whole)
        word = 0x01000080u;
    Frame f;
    DeckPicture picture(kWidth, kNear), fresh(kWidth, kNear);
    one.view.seconds = two.view.seconds = 7;
    picture.update(one.view, f.ctx, kInks);
    CHECK_FALSE(picture.dirty(one.view, f.ctx.nowMs));
    CHECK(picture.dirty(two.view, f.ctx.nowMs));
    f.ctx.nowMs += 16;
    picture.update(two.view, f.ctx, kInks);
    fresh.update(two.view, f.ctx, kInks);
    CHECK(same(picture, fresh));
}

TEST_CASE("deck picture: before the song and after it there is only the ground", "[gui][deck]")
{
    Song song(3000);
    for (std::int64_t i = 0; i < song.count; ++i)
        song.words[static_cast<std::size_t>(i)] = 0x01000040u;
    Frame f;
    DeckPicture picture(kWidth, kNear);
    picture.update(song.view, f.ctx, kInks);
    const int middle = kNear / 2;
    CHECK(at(picture, kPlayhead - 1, middle) == kInks.ground);
    CHECK(at(picture, kPlayhead, middle) == kInks.low);
    song.view.seconds = song.view.length;
    picture.update(song.view, f.ctx, kInks);
    CHECK(at(picture, kPlayhead - 1, middle) == kInks.low);
    CHECK(at(picture, kPlayhead, middle) == kInks.ground);
}

TEST_CASE("deck picture: the highs lie in front of the mids, and those in front of the lows", "[gui][deck]")
{
    Song song(3000);
    Frame f;
    song.words[0] = 0x012060FFu;  // high under mid under low
    song.words[1] = 0x0120FF60u;  // the mids are the tallest and hide the lows
    song.words[2] = 0x01000000u;  // silence
    DeckPicture picture(kWidth, kNear);
    picture.update(song.view, f.ctx, kInks);
    const int x = kPlayhead, middle = kNear / 2;
    CHECK(at(picture, x, middle) == kInks.high);
    CHECK(at(picture, x, 0) == kInks.low);
    CHECK(at(picture, x, kNear - 1) == kInks.low);
    CHECK(at(picture, x + 1, middle) == kInks.high);
    CHECK(at(picture, x + 1, 10) == kInks.mid); // the lows' own height
    CHECK(at(picture, x + 1, 0) == kInks.ground);
    CHECK(at(picture, x + 2, middle) == kInks.low); // a thin line
    CHECK(at(picture, x + 2, middle + 1) == kInks.ground);
}

TEST_CASE("deck picture: a frame uploads the columns that came in, or nothing", "[gui][deck]")
{
    Song song(3000);
    Frame f;
    DeckPicture picture(kWidth, kNear);
    Kept near, whole;
    const auto update = [&](double ms) {
        f.ctx.nowMs += ms;
        picture.update(song.view, f.ctx, kInks);
        near.follow(picture.near());
        whole.follow(picture.whole());
    };
    for (std::int64_t i = 0; i < song.count; ++i)
        song.know(i);
    update(16);
    CHECK(near.uploaded == static_cast<std::size_t>(kWidth) * kNear);
    CHECK(whole.uploaded == static_cast<std::size_t>(kWidth) * DeckPicture::kWhole);
    update(16);
    CHECK(near.uploaded == 0);
    CHECK(whole.uploaded == 0);
    CHECK_FALSE(picture.dirty(song.view, f.ctx.nowMs));

    song.view.seconds = 4; // 480 columns on: every one after it is new
    update(16);
    for (int i = 1; i <= 100; ++i) // on by two and three, over the ring's end too, with a jump of 12 between
    {
        song.view.seconds += (i == 50 ? 12 : 2 + i % 2) / 120.0;
        update(16);
        CAPTURE(i);
        CHECK(near.uploaded > 0);
        CHECK(near.uploaded <= static_cast<std::size_t>(i == 50 ? 13 : 4) * kNear);
        CHECK(whole.uploaded == 0);
    }

    ++song.view.wave.known; // (the last look at that was long ago)
    CHECK(picture.dirty(song.view, f.ctx.nowMs));
    update(16);
    const auto column = static_cast<std::int64_t>(std::floor(song.view.seconds * 120.0));
    song.words[static_cast<std::size_t>(column)] = 0x017F7F7Fu; // the one under the playhead becomes known
    ++song.view.wave.known;
    CHECK_FALSE(picture.dirty(song.view, f.ctx.nowMs)); // four times a second are enough
    song.whole[3] = 0x01404040u;
    CHECK(picture.dirty(song.view, f.ctx.nowMs + 260));
    update(260);
    CHECK(near.uploaded == static_cast<std::size_t>(kNear));
    CHECK(at(picture, kPlayhead, kNear / 2) == kInks.high);
    CHECK(whole.uploaded == static_cast<std::size_t>(kWidth) * DeckPicture::kWhole);
    CHECK_FALSE(picture.dirty(song.view, f.ctx.nowMs));
    CHECK(near.holds(picture.near()));

    DeckPicture other(kWidth, kNear); // two pictures never have the same serial
    other.update(song.view, f.ctx, kInks);
    CHECK(other.near().serial >> 32 != picture.near().serial >> 32);
    CHECK(other.near().serial >> 32 != other.whole().serial >> 32);
}

TEST_CASE("deck picture: it moves evenly although the place is told in blocks of sound", "[gui][deck]")
{
    // Every 64th column is tall: where the next one is from the left edge tells how far the picture went.
    const double perSecond = 44100.0 / 368.0, refresh = 1000.0 / 60.0;
    const auto [tempo, block] = GENERATE(std::pair {0.0, 256}, std::pair {0.0, 1024}, std::pair {3.0, 256}, std::pair {-8.0, 1024});
    CAPTURE(tempo, block);
    Song song(20000);
    song.view.wave.perSecond = perSecond;
    song.view.speed = 1 + tempo / 100;
    for (std::int64_t i = 0; i < song.count; ++i)
        song.words[static_cast<std::size_t>(i)] = i % 64 == 0 ? 0x010000FFu : 0x01000000u;
    Frame f;
    DeckPicture picture(kWidth, kNear);
    song.view.playing = true;
    const auto mark = [&] { // how far the next tall column is from the left edge
        for (int x = 0; x < 64; ++x)
            if (at(picture, x, 0) == kInks.low)
                return x;
        return -1;
    };
    int last = -1, uneven = 0, frames = 0;
    double worst = 0;
    const double speed = perSecond * (1 + tempo / 100) * refresh / 1000;
    for (int i = 0; i < 1500; ++i)
    {
        const double ms = 5000 + i * refresh, played = (ms - 4000) * 0.001 * 44100 * (1 + tempo / 100);
        song.view.seconds = std::floor(played / block) * block / 44100;
        f.ctx.nowMs = ms + (i % 3) * 1.7; // when the frame began: never quite evenly
        f.ctx.refreshMs = ms;
        picture.update(song.view, f.ctx, kInks);
        const int now = mark();
        if (i > 120)
        {
            REQUIRE(now >= 0);
            const int step = ((last - now) % 64 + 64) % 64;
            ++frames;
            uneven += std::abs(step - speed) >= 1.0 ? 1 : 0;
            const auto told = static_cast<std::int64_t>(std::floor(song.view.seconds * perSecond)) - kPlayhead;
            const int should = static_cast<int>(((-told) % 64 + 64) % 64);
            const int off = ((now - should) % 64 + 96) % 64 - 32;
            worst = std::max(worst, std::abs(static_cast<double>(off)));
        }
        last = now;
    }
    CHECK(frames > 1000);
    CHECK(uneven == 0);
    CHECK(worst <= 4); // and it stays with the song
}

TEST_CASE("deck picture: under a hand it is where the hand is, also while the song runs", "[gui][deck]")
{
    Song song(3000);
    for (std::int64_t i = 0; i < song.count; ++i)
        song.words[static_cast<std::size_t>(i)] = i == 600 ? 0x010000FFu : 0x01000000u;
    Frame f;
    DeckPicture picture(kWidth, kNear);
    song.view.playing = true;
    song.view.seconds = 5.0;
    for (int i = 0; i < 30; ++i)
    {
        f.ctx.nowMs += 16;
        picture.update(song.view, f.ctx, kInks);
    }
    song.view.held = true;
    for (const double at_ : {5.0, 4.9, 5.2, 5.1})
    {
        song.view.seconds = at_;
        CHECK((at_ == 5.0 || picture.dirty(song.view, f.ctx.nowMs)));
        f.ctx.nowMs += 16;
        picture.update(song.view, f.ctx, kInks);
        const auto x = picture.pixelOf(5.0 + 1e-6);
        CHECK(x == kPlayhead + 600 - static_cast<int>(std::floor(at_ * 120.0)));
        CHECK(at(picture, static_cast<int>(x), 0) == kInks.low);
        CHECK_FALSE(picture.dirty(song.view, f.ctx.nowMs)); // a hand that rests
    }
}

TEST_CASE("deck picture: a narrower one shows the whole song too", "[gui][deck]")
{
    Song song(3000);
    song.whole[700] = 0x010000FFu; // one tall column
    Frame f;
    DeckPicture picture(536, 60);
    CHECK(picture.near().width == 536);
    CHECK(picture.near().height == 60);
    picture.update(song.view, f.ctx, kInks);
    const auto* row = picture.whole().pixels;
    int tall = 0, where = -1;
    for (int x = 0; x < 536; ++x)
        if (row[x] == kInks.low)
            ++tall, where = x;
    CHECK(tall >= 1);
    CHECK(tall <= 2);
    CHECK(std::abs(where - 700 * 536 / 756) <= 1);
}

TEST_CASE("DriftMix wave grid preserves transients and phase across tempos, jumps and zoom", "[driftmix]")
{
    Frame f;
    Song slow(1800), fast(1800);
    DeckPicture a(400, 50, false), b(400, 50, false);
    slow.view.beat = 0.625;
    fast.view.beat = 0.4;
    for (const int span : {4, 8, 16})
    {
        for (const double phase : {5.25, 6.5, 12.75, 0.0})
        {
            slow.view.seconds = phase * slow.view.beat;
            fast.view.seconds = phase * fast.view.beat;
            a.update(slow.view, f.ctx, kInks, span);
            b.update(fast.view, f.ctx, kInks, span);
            const auto next = std::ceil(phase);
            const auto x = a.pixelOf(next * slow.view.beat);
            CHECK(std::abs(x - b.pixelOf(next * fast.view.beat)) <= 1);
            CHECK(std::abs(x - 200 - (next - phase) * 400 / span) <= 1);
            CHECK(a.pixelOf((next + 1) * slow.view.beat) == x + 400 / span);
        }
    }
    slow.words[2] = 0x010000FFu;
    a.update(slow.view, f.ctx, kInks, 16);
    CHECK(at(a, 200, 0) == kInks.low); // the third column in the pixel, first two still unknown
    CHECK(at(a, 199, 25) == kInks.ground);
    slow.view.beat = 0;
    a.update(slow.view, f.ctx, kInks, 8);
    CHECK(a.pixelsPerSecond() == slow.view.wave.perSecond);
    CHECK(at(a, 202, 0) == kInks.low);
}

TEST_CASE("DriftMix browser covers fill their rows and reuse textures during a drag", "[driftmix][artwork]")
{
    using Table = gui::ListTable;
    constexpr int count = Table::kVisible + 1;
    constexpr int size = base::SongInfo::kSize;
    std::array<gui::TreeRowModel, count> rows {};
    std::array<gui::SongCardPtr, count> cards;
    for (int i = 0; i < count; ++i)
    {
        rows[i].level = i + 1;
        rows[i].name = "Song";
        base::SongInfo info;
        info.pixels.assign(size * size, 0xff001100u + static_cast<unsigned>(i));
        cards[i] = std::make_shared<gui::SongCard>(std::move(info));
    }
    gui::ListTableModel model;
    model.rows = rows;
    model.song = [&](int i, bool) { return cards[i]; };
    Frame f;
    fakegles::Surface surface({800, 480}, true);
    std::string error;
    auto renderer = gui::makeGlesRenderer(surface, rendertest::atlas(0.625f), error);
    INFO(error);
    REQUIRE(renderer);
    const auto render = [&](float offset, int visible, std::size_t newCovers) {
        model.rowOffset = offset;
        gui::DrawList dl;
        Table::draw(dl, f.ctx, model);
        int images = 0;
        for (const auto& cmd : dl.commands())
        {
            // The scrollbar has the same colour as the old tree lines, on the far right.
            if (cmd.op == gui::DrawCmd::Op::Fill && cmd.rect.x < Table::kPanel.x + 220)
                CHECK(cmd.argb != f.ctx.palette.borderStrong);
            if (cmd.op != gui::DrawCmd::Op::Image)
                continue;
            REQUIRE(images < visible);
            CHECK(cmd.image == &cards[images]->cover);
            CHECK(cmd.rect.y == Table::kRowY0 + images * Table::kRowH - offset);
            CHECK(cmd.rect.w == Table::kRowH);
            CHECK(cmd.rect.h == Table::kRowH);
            ++images;
        }
        CHECK(images == visible);
        renderer->invalidate();
        fakegles::record().reset();
        gui::FrameTiming timing;
        REQUIRE(renderer->render(dl, timing));
        CHECK(fakegles::record().texSubImageBytes == newCovers * size * size * 4);
    };
    render(0, count - 1, count - 1);
    render(12.5f, count, 1);
    render(40, count, 0);
    render(0, count - 1, 0);
    // A replacement may get the old cover's address when the cache evicts an entry.
    const auto oldSerial = cards[0]->cover.serial;
    cards[0].reset();
    base::SongInfo info;
    info.pixels.assign(size * size, 0xffddee00u);
    cards[0] = std::make_shared<gui::SongCard>(std::move(info));
    CHECK(cards[0]->cover.serial != oldSerial);
    render(0, count - 1, 1);
}

TEST_CASE("DriftMix browser marks the scan by file through scrolling and sorting", "[driftmix][music]")
{
    Frame f;
    f.measure = [](gui::TextStyleId, std::string_view s) { return static_cast<float>(s.size()) * 10; };
    const base::SongTags tags {.tempo = 12345, .key = 20};
    std::array<gui::TreeRowModel, 2> rows {};
    for (auto& row : rows)
    {
        row.name = "Same title.mp3";
        row.music = &tags;
        row.seconds = 245;
        row.usb = true;
    }
    rows[0].alias = "$USB/A/Same title.mp3";
    rows[1].alias = "$USB/B/Same title.mp3";
    gui::ListTableModel model;
    model.rows = rows;
    model.focused = 0;
    model.scan.alias = rows[1].alias;
    const auto check = [&](int index, std::string_view status) {
        gui::DrawList dl;
        gui::ListTable::draw(dl, f.ctx, model);
        int badges = 0, usb = 0;
        for (const auto& c : dl.commands())
        {
            if (c.op != gui::DrawCmd::Op::Text)
                continue;
            const auto text = dl.textOf(c);
            if (text == "USB")
                ++usb;
            if (text != "ANALYZING" && text != "SCAN PAUSED")
                continue;
            ++badges;
            CHECK(text == status);
            const auto top = gui::ListTable::kRowY0 + index * gui::ListTable::kRowH - model.rowOffset;
            CHECK(c.rect.y > top);
            CHECK(c.rect.y < top + gui::ListTable::kRowH);
        }
        CHECK(badges == (index < 0 ? 0 : 1));
        CHECK(usb == static_cast<int>(model.rows.size()));
    };
    check(1, "ANALYZING");
    model.rowOffset = 12.5f;
    std::swap(rows[0], rows[1]);
    model.focused = 1;
    model.scan.held = true;
    check(0, "SCAN PAUSED");
    model.rows = model.rows.last(1); // the active song was filtered out
    check(-1, {});
    model.rows = rows;
    model.scan = {};
    check(-1, {});
}

TEST_CASE("DriftMix browser keeps titles, tempo, key, plays and time in distinct columns", "[driftmix][music]")
{
    Frame f;
    f.measure = [](gui::TextStyleId, std::string_view s) { return static_cast<float>(s.size()) * 12; };
    const base::SongTags tags {.tempo = 12345, .key = 20, .estimatedTempo = true, .estimatedKey = true};
    gui::TreeRowModel row;
    row.name = "A very long title and an even longer artist name to fit next to the BPM field.wav";
    row.seconds = 245;
    row.assigned = true;
    row.music = &tags;
    row.plays = 42;
    gui::ListTableModel model;
    model.rows = {&row, 1};
    model.focused = 0;
    model.sortable = model.musicColumns = true;
    gui::DrawList draw;
    gui::ListTable::draw(draw, f.ctx, model);
    const auto textX = [&](std::string_view text) {
        for (const auto& c : draw.commands())
            if (c.op == gui::DrawCmd::Op::Text && draw.textOf(c) == text)
                return c.rect.x;
        return -1.0f;
    };
    float divider = 0, titleEnd = 0;
    for (const auto& c : draw.commands())
    {
        if (c.op == gui::DrawCmd::Op::Fill && c.rect.h == gui::ListTable::kRowH && c.rect.w <= 2)
            divider = c.rect.x;
        if (c.op == gui::DrawCmd::Op::Text && c.textClip.active() && c.rect.y >= gui::ListTable::kRowY0)
            titleEnd = c.textClip.right;
    }
    CHECK(titleEnd > 0);
    CHECK(titleEnd < divider);
    CHECK(divider < textX("BPM"));
    CHECK(textX("BPM") == textX("~123.45"));
    CHECK(textX("KEY") == textX("~10B"));
    CHECK(textX("KEY") > textX("BPM"));
    CHECK(textX("PLAYS") == textX("42"));
    CHECK(textX("PLAYS") > textX("KEY"));
    CHECK(textX("4:05") > textX("PLAYS"));
}

// The selected DECK track's song (view "deck.view", commands "deck.*"), provided by the app over its deck host.
#pragma once

#include "gui/widgets/SongCard.h"

#include "base/DeckLoop.h"
#include "base/Limits.h"

#include <array>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <string_view>

namespace gui::screens
{
inline constexpr std::string_view kDeckView = "deck.view";
inline constexpr std::string_view kDeckPlay = "deck.play";       // PLAY / PAUSE
inline constexpr std::string_view kDeckTransport = "deck.transport"; // panel PLAY (1) or STOP to cue (0)
inline constexpr std::string_view kDeckRestart = "deck.restart"; // to the start, playing on or paused as it is
inline constexpr std::string_view kDeckCue = "deck.cue";         // a = 1 CUE pressed, 0 let go
inline constexpr std::string_view kDeckBeatOne = "deck.beatOne"; // a = 1 to restore the analysed bar
inline constexpr std::string_view kDeckLoop = "deck.loop"; // base::LoopAction, eighths of a beat
inline constexpr std::string_view kDeckHotHold = "deck.hotHold"; // down, pad
inline constexpr std::string_view kDeckHotCue = "deck.hotCue";   // a = 0 … 15; b = 1: takes it off
inline constexpr std::string_view kDeckKey = "deck.key";         // a = semitones, 0 = as recorded
inline constexpr std::string_view kDeckGrab = "deck.grab";       // a finger on the song: a = 1 down, 0 let go
inline constexpr std::string_view kDeckDrag = "deck.drag"; // … moved it by a / kDeckDragSpan seconds since it came down
inline constexpr int kDeckDragSpan = 10'000;
inline constexpr std::string_view kPluginSyncKey = "plugin.songSync"; // follow a playing song at its own speed
inline constexpr std::string_view kDeckSyncKey = "deck.sync", kDeckQuantizeKey = "deck.quantize"; // values, on or off
inline constexpr std::string_view kDeckNudgeKey = "deck.nudge"; // JOG: 0 = a finger on the song scratches, 1 = nudges
// The value of the deck's STRIP button: 0 = the touch strip is the ribbon, 1 = SEARCH, 2 = as a finger on the song.
inline constexpr std::string_view kDeckStripKey = "deck.strip";
inline constexpr std::string_view kDeckScreen = "track.deck", kDeckXyScreen = "track.deckXy"; // the deck's pages
inline constexpr std::string_view kDeckXyView = "deck.xy"; // the deck's own pad (xyfx/XyFxView.h), values "deck.xy.*"
inline constexpr std::string_view kDeckSeek = "deck.seek";   // a = the place, 0 … kDeckSeekSpan (the song's end)
inline constexpr std::string_view kDeckJump = "deck.jump"; // a = signed beats on the analysed song grid
inline constexpr std::string_view kDeckSeekBy = "deck.seekBy"; // a = detents of SEEK, b = 1 with SHIFT (fine)
inline constexpr int kDeckSeekSpan = 1'000'000;
inline constexpr int kDeckDevices = 3; // of a deck's device chain

struct DeckView
{
    enum class State : std::uint8_t
    {
        Empty, // no song
        Loading,
        Ready,
        Failed // error says why
    };
    State state = State::Empty;
    SongCardPtr song {};
    std::string_view name {}, error {}; // `error` also on a Ready song whose file cannot be read on
    bool sample = false, plugin = false;
    bool line = false; // the song stays loaded but stereo IN 1–2 occupies this strip
    bool playing = false, waiting = false; // waiting: PLAY is on, the song is not decoded there yet
    bool cueing = false;                   // it plays only as long as CUE is held
    bool held = false;                     // a hand is on it
    bool padActive = false;                // its XY pad's effect plays
    bool sync = false, quantize = false;
    int syncDeck = 0; // plug-in SYNC source, 1–4 or 0 while armed
    bool nudge = false; // kDeckNudgeKey's
    int strip = 0; // kDeckStripKey's
    int key = 0;   // semitones
    base::DeckLoop<double> loop {}; // in seconds
    double seconds = 0, length = 0; // of the song at its recorded speed
    double tempo = 0;               // percent
    double speed = 1;               // of the song as it plays, SYNC and TEMPO included
    double bend = 0;                // … and what a nudge adds to it
    // Its beats, in seconds of the song: how far apart and where a bar's first one is; beat 0 = not known, `searching`:
    // not yet.
    double beat = 0, downbeat = 0;
    bool searching = false, markedBar = false;
    static constexpr double kNoCue = -1;
    double cue = 0;
    std::array<double, base::kPads> hotCues = noCues(); // kNoCue: none
    // The song's picture. It grows while the song plays: a column that is not known yet is 0, any other
    // 0x01HHMMLL, the peaks of its highs, mids and lows.
    struct Wave
    {
        static constexpr int kWhole = 756; // columns of the whole song
        using Word = std::atomic<std::uint32_t>;
        const Word *columns = nullptr, *whole = nullptr;
        std::int64_t count = 0, known = 0; // of `columns`
        double perSecond = 0;
    } wave {};

    int track = 0; // 1–4, 0 when no deck is selected

    static constexpr std::array<double, base::kPads> noCues() noexcept
    {
        std::array<double, base::kPads> none {};
        none.fill(kNoCue);
        return none;
    }
    // The PAD COLOR of a hot cue, 1 … 16, on the screen and on its pad. Pads 1–4 are RED, GOLD, SKY BLUE and ORCHID,
    // which stay apart on dim pads at every brightness and PAD PALETTE but AMBER. The other rows of four on the
    // screen are spread the same way, and all sixteen differ.
    static constexpr int colourOf(int hotCue) noexcept
    {
        constexpr std::array<int, base::kPads> kColours {1, 5, 11, 14, 2, 6, 9, 12, 3, 7, 10, 15, 4, 8, 13, 16};
        return kColours[static_cast<std::size_t>(hotCue)];
    }
    bool ready() const noexcept { return state == State::Ready; }
    int beatOfBar(double at) const noexcept
    {
        if (! ready() || beat <= 0)
            return -1;
        const auto n = static_cast<std::int64_t>(std::floor((at - downbeat) / beat + 1e-6));
        return static_cast<int>((n % 4 + 4) % 4);
    }
    double bpm() const noexcept { return beat > 0 ? 60.0 / beat * speed : 0.0; } // as it plays
    // −1 a nudge holds it back, 1 it pushes, 0 none that is worth telling.
    int nudging() const noexcept { return bend > 0.002 ? 1 : bend < -0.002 ? -1 : 0; }
    float fraction() const noexcept
    {
        return length > 0 ? static_cast<float>(seconds < length ? seconds / length : 1.0) : 0.0f;
    }
};
using DeckOverview = std::array<DeckView, base::kDecks>;
inline constexpr std::string_view kDeckOverview = "deck.overview";
} // namespace gui::screens

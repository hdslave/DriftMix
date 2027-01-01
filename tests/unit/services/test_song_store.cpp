// What is kept of a DECK track's song (services/decks/SongStore.h): its picture, beats and cues, by its content.
#include "services/decks/SongStore.h"

#include <catch_amalgamated.hpp>

#include <filesystem>
#include <fstream>
#include <string>

namespace fs = std::filesystem;
using services::decks::SongData;
using services::decks::SongStore;

namespace
{
constexpr const char* kSong = "song:00ab34";

fs::path folder(const char* name)
{
    const auto path = fs::path(APP_ARTIFACT_DIR) / "songs" / name;
    fs::remove_all(path);
    return path;
}
SongData made()
{
    SongData d;
    d.name = "Night\nDrive"; // (one line in the file)
    d.path = "$Lib/Samples/Night Drive.mp3";
    d.frames = 441000;
    d.sampleRate = 44100;
    d.analysed = true;
    d.grid = {21000.0 / 3.0, 123.4567890123};
    d.framesPerColumn = 367;
    d.cue = 4000;
    d.hotCues[0] = 0;
    d.hotCues[15] = 441000;
    return d;
}
void paint(dsp::SongPeaks& peaks)
{
    for (std::int64_t c = 0; c < peaks.count(); ++c)
        peaks.set(c, {static_cast<std::uint8_t>(c), static_cast<std::uint8_t>(c / 3), 9});
}
} // namespace

TEST_CASE("song store: a song's data comes back", "[services][deck][store]")
{
    SongStore store(folder("round-trip"));
    CHECK_FALSE(store.read(kSong));
    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    auto data = made();
    REQUIRE(store.write(kSong, data, &peaks, store.turn()));
    data.name = "Night Drive";
    const auto back = store.read(kSong);
    REQUIRE(back);
    CHECK(*back == data);
    CHECK(back->hasCues());
    dsp::SongPeaks picture(441000, 367);
    REQUIRE(store.readWave(kSong, picture));
    CHECK(picture.known() == picture.count());
    bool same = true;
    for (std::int64_t c = 0; c < peaks.count(); ++c)
        same = same && picture.columns()[c].load() == peaks.columns()[c].load();
    CHECK(same);
    dsp::SongPeaks other(441000, 500);
    CHECK_FALSE(store.readWave(kSong, other)); // made with other columns
    CHECK(other.known() == 0);
}

TEST_CASE("song store: only a song's id names a file, and a damaged one reads as nothing", "[services][deck][store]")
{
    const auto path = folder("damage");
    SongStore store(path);
    for (const auto* id : {"", "song:", "song:../x", "song:AB", "sha256:00ab34", "song:#2"})
    {
        CHECK(store.write(id, made(), nullptr, store.turn()));
        CHECK_FALSE(store.read(id));
    }
    CHECK_FALSE(fs::exists(path));

    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    REQUIRE(store.write(kSong, made(), &peaks, store.turn()));
    fs::resize_file(path / "00ab34.wave", 100);
    dsp::SongPeaks picture(441000, 367);
    CHECK_FALSE(store.readWave(kSong, picture));
    REQUIRE(store.write(kSong, made(), &peaks, store.turn())); // … and is written again
    CHECK(store.readWave(kSong, picture));

    // An intact file length does not prove all the peak data survived.
    {
        std::fstream wave(path / "00ab34.wave", std::ios::binary | std::ios::in | std::ios::out);
        wave.seekp(6);
        wave.put('x');
    }
    dsp::SongPeaks repaired(441000, 367);
    CHECK_FALSE(store.readWave(kSong, repaired));
    CHECK(repaired.known() == 0);
    REQUIRE(store.write(kSong, made(), &peaks, store.turn()));
    REQUIRE(store.readWave(kSong, repaired));
    CHECK(repaired.columns()[0].load() == peaks.columns()[0].load());

    const auto put = [&](const std::string& text) { std::ofstream(path / "00ab34.song", std::ios::binary) << text; };
    put("something else\nframes 100\nrate 44100\n");
    CHECK_FALSE(store.read(kSong));
    put("driftos-song 2\nframes 100\nrate nan\n");
    CHECK_FALSE(store.read(kSong));
    // Another version of the analysis: that is done again, the cues stay. A place outside the song is none.
    put("driftos-song 1\nframes 100\nrate 44100\nanalysed 1\nbeats 20000 3\ncolumn 367\ncue 50\nhotcue 2 60\n"
        "hotcue 3 101\nhotcue 99 1\nnew 1 2 3\n");
    const auto old = store.read(kSong);
    REQUIRE(old);
    CHECK_FALSE(old->analysed);
    CHECK_FALSE(old->grid.known());
    CHECK(old->cue == 50);
    CHECK(old->hotCues[2] == 60);
    CHECK(old->hotCues[3] == SongData::kNoCue);
}

TEST_CASE("song store: the latest data stays, and the list names and removes songs", "[services][deck][store]")
{
    SongStore store(folder("list"));
    CHECK(store.list().empty());
    const auto first = store.turn(), second = store.turn();
    auto data = made();
    data.cue = 2;
    REQUIRE(store.write(kSong, data, nullptr, second));
    data.cue = 1;
    REQUIRE(store.write(kSong, data, nullptr, first)); // a worker that was slower
    CHECK(store.read(kSong)->cue == 2);

    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    data.name = "Aurora";
    REQUIRE(store.write("song:ff", data, &peaks, store.turn()));
    auto list = store.list();
    REQUIRE(list.size() == 2);
    CHECK(list[0].song == "song:ff");
    CHECK(list[0].data.name == "Aurora");
    CHECK(list[0].bytes > static_cast<std::uint64_t>(3 * peaks.count()));
    CHECK(list[1].data.path == "$Lib/Samples/Night Drive.mp3");
    store.remove("song:ff");
    list = store.list();
    REQUIRE(list.size() == 1);
    CHECK(list[0].song == kSong);
}

TEST_CASE("song store: what is known of a song's beats stays when a deck that has not listened to it writes",
          "[services][deck][store]")
{
    SongStore store(folder("two-decks"));
    dsp::SongPeaks peaks(441000, 367), blank(441000, 367);
    paint(peaks);
    const auto whole = made();
    REQUIRE(store.write(kSong, whole, &peaks, store.turn()));
    auto other = made(); // the same song on a second deck, opened before the first had heard it all
    other.analysed = false;
    other.grid = {};
    other.hotCues[4] = 777;
    REQUIRE(store.write(kSong, other, &blank, store.turn()));
    const auto back = store.read(kSong);
    REQUIRE(back);
    CHECK(back->analysed);
    CHECK(back->grid == whole.grid);
    CHECK(back->hotCues[4] == 777);
    dsp::SongPeaks picture(441000, 367);
    REQUIRE(store.readWave(kSong, picture));
    CHECK(picture.columns()[100].load() == peaks.columns()[100].load());

    other.frames = 440000; // another length: what was known is of no use
    REQUIRE(store.write(kSong, other, &blank, store.turn()));
    CHECK_FALSE(store.read(kSong)->analysed);
}

TEST_CASE("song store: files that a power cut left half written go with the first write", "[services][deck][store]")
{
    const auto path = folder("leftovers");
    fs::create_directories(path);
    const auto half = path / "00ab34.wave.tmp-812-0123abcd", mine = path / "notes.txt";
    std::ofstream(half) << "DWV1";
    std::ofstream(mine) << "not DriftOS's";
    SongStore store(path);
    REQUIRE(store.write(kSong, made(), nullptr, store.turn()));
    CHECK_FALSE(fs::exists(half));
    CHECK(fs::exists(mine));
    CHECK(store.read(kSong));
}

TEST_CASE("song store: old grids refresh without losing manual or cleared cues", "[services][deck][store]")
{
    const auto dir = folder("intro");
    fs::create_directories(dir);
    std::ofstream(dir / "00ab34.song") << "driftos-song 2\nframes 441000\nrate 44100\nanalysed 1\nbeats 22050 123\n"
                                          "column 367\nbeat-one 29200\ncue 456\nhotcue 0 999\nhotcue 7 12345\n";
    SongStore store(dir);
    const auto old = store.read(kSong);
    REQUIRE(old);
    CHECK_FALSE(old->analysed);
    CHECK(old->beatOne == 29200);
    auto scan = made();
    scan.markers = {5000, 201000};
    scan.hotCues.fill(SongData::kNoCue);
    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    const auto analyze = [&] { return store.write(kSong, scan, &peaks, store.turn(), SongStore::Save::Analysis); };
    REQUIRE(analyze());
    auto saved = store.read(kSong);
    REQUIRE(saved);
    CHECK(saved->markers == scan.markers);
    CHECK(saved->cue == 456);
    CHECK(saved->beatOne == 29200);
    CHECK(saved->hotCues[0] == 999);
    CHECK(saved->hotCues[1] == scan.markers.full);
    CHECK(saved->hotCues[7] == 12345);
    saved->setHotCue(1, SongData::kNoCue);
    REQUIRE(store.write(kSong, *saved, nullptr, store.turn()));
    REQUIRE(analyze());
    const auto back = store.read(kSong);
    REQUIRE(back);
    CHECK(back->hotCues == saved->hotCues);
    CHECK(back->markers == scan.markers);
}

TEST_CASE("song store: a pending deck edit keeps its slot when analysis arrives", "[services][deck][store]")
{
    SongStore store(folder("pending-cue"));
    auto scan = made();
    scan.markers = {100, 123000};
    scan.hotCues.fill(SongData::kNoCue);
    auto deck = scan;
    deck.analysed = false;
    deck.markers = {};
    deck.setHotCue(0, 555);
    const auto turn = store.turn();
    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    REQUIRE(store.write(kSong, scan, &peaks, store.turn(), SongStore::Save::Analysis));
    REQUIRE(store.write(kSong, deck, nullptr, turn));
    const auto saved = store.read(kSong);
    REQUIRE(saved);
    CHECK(saved->markers == scan.markers);
    CHECK(saved->hotCues[0] == 555);
    CHECK(saved->hotCues[1] == scan.markers.full);
}

TEST_CASE("song store: a write that was on its way does not bring back a removed song", "[services][deck][store]")
{
    SongStore store(folder("removed"));
    REQUIRE(store.write(kSong, made(), nullptr, store.turn()));
    const auto late = store.turn();
    store.remove(kSong);
    REQUIRE(store.write(kSong, made(), nullptr, late));
    CHECK_FALSE(store.read(kSong));
    REQUIRE(store.write(kSong, made(), nullptr, store.turn())); // loaded once more, it is kept again
    CHECK(store.read(kSong));
}

TEST_CASE("song store: a late waveform preserves newer cues, analysis and play counts", "[services][deck][store]")
{
    SongStore store(folder("wave-after-edit"));
    dsp::SongPeaks peaks(441000, 367);
    paint(peaks);
    const auto first = store.turn();
    auto edited = made();
    edited.analysed = false;
    edited.cue = 6042;
    edited.plays = 7;
    edited.music = {12500, 14, true, true, true};
    REQUIRE(store.write(kSong, edited, nullptr, store.turn()));
    REQUIRE(store.write(kSong, made(), &peaks, first, SongStore::Save::Playback));
    const auto saved = store.read(kSong);
    REQUIRE(saved);
    CHECK(saved->cue == 6042);
    CHECK(saved->plays == 7);
    CHECK(saved->music == edited.music);
    CHECK(saved->analysed);
    dsp::SongPeaks picture(441000, 367);
    CHECK(store.readWave(kSong, picture));
    store.remove(kSong);
    REQUIRE(store.write(kSong, made(), &peaks, first, SongStore::Save::Playback));
    CHECK_FALSE(store.read(kSong));
}

TEST_CASE("song store: forgetting a selection invalidates copies in a single index revision", "[services][deck][store]")
{
    using services::library::DriveIndex;
    const auto path = folder("forget-selection");
    SongStore store(path);
    const auto disk = store.index();
    auto data = made();
    data.plays = 4;
    data.music = {12700, 8, true, true, true};
    const auto save = [&](const char* song, DriveIndex::Key stamp) {
        REQUIRE(store.write(song, data, nullptr, store.turn(), SongStore::Save::Playback, stamp));
    };
    save(kSong, 10);
    save(kSong, 11);
    save("song:aa", 12);
    save("song:bb", 13);
    REQUIRE(disk->played(10, DriveIndex::content(kSong), data.plays) == 5);
    REQUIRE(disk->find(11).played);
    const auto before = disk->revision();
    store.removeMany({kSong, "song:aa", "song:../invalid"});
    CHECK(disk->revision() == before + 1);
    CHECK_FALSE(store.read(kSong));
    CHECK_FALSE(store.read("song:aa"));
    REQUIRE(store.read("song:bb"));
    SongStore restarted(path);
    restarted.index()->prepare();
    for (const auto stamp : {10u, 11u, 12u})
    {
        CHECK(disk->find(stamp) == DriveIndex::Track {});
        CHECK(restarted.index()->find(stamp) == DriveIndex::Track {});
    }
    CHECK(restarted.index()->find(13).plays == 4);
    save(kSong, 10);
    CHECK_FALSE(disk->find(10).played);
}

TEST_CASE("song store: a folder cache releases its budget when media changes", "[services][deck][store]")
{
    using services::library::DriveIndex;
    DriveIndex disk(folder("remount"));
    auto list = std::make_shared<DriveIndex::Items>();
    list->push_back({"one.wav", false});
    disk.remember(1, list);
    const auto held = disk.names(1);
    REQUIRE(held);
    disk.resetFolders();
    CHECK_FALSE(disk.names(1));
    CHECK(held->front().name == "one.wav");
    disk.remember(2, list);
    REQUIRE(disk.names(2));
}

// Preview feed (LIB-011, UID-677; ported from v1 tests/unit/library/test_preview.cpp): the focus settles 120 ms
// before a decode starts, a new focus cancels the old one, PREVIEW off is silent and switching it on plays the focused
// file once, preview buffers are freed once the engine lets go, a resident file previews from the pool.
#include "LibraryTestAudio.h"
#include "CompressedFixtures.h"
#include "base/os/Memory.h"
#include "services/library/AudioFile.h"
#include "services/library/BrowserRead.h"

#include "services/library/PreviewService.h"

#include <catch_amalgamated.hpp>

#include <algorithm>
#include <string_view>

using namespace services::library;
namespace fs = std::filesystem;

namespace
{
fs::path writeSample(const fs::path& file, std::int64_t frames, double hz)
{
    libtest::Spec s;
    REQUIRE(libtest::writeFile(file, libtest::encode(s, {libtest::sine(frames, hz, 44100)})));
    return file;
}

// The engine's preview slot: one reference while installed.
struct PreviewSlot
{
    ~PreviewSlot() { dsp::release(installed); }
    bool play(const dsp::SampleBuffer* b)
    {
        if (! accept && b != nullptr)
            return false;
        dsp::retain(b);
        dsp::release(std::exchange(installed, b));
        ++plays;
        return true;
    }
    const dsp::SampleBuffer* installed = nullptr;
    int plays = 0;
    bool accept = true;
};

struct Fixture
{
    libtest::TempDir tmp {"preview"};
    Workers workers {2};
    SamplePool pool {workers};
    PreviewSlot engine;
    double now = 0;
    PreviewService preview {pool, workers, 44100, [this] { return now; }};
    Fixture()
    {
        preview.onPlay = [this](const dsp::SampleBuffer* b) { return engine.play(b); };
    }
    ~Fixture()
    {
        workers.drain();
        preview.stop();
    }
};
} // namespace

TEST_CASE("DriftMix refuses incomplete previews and can play the next file", "[driftmix][library][preview]")
{
    Fixture f;
    int errors = 0;
    f.preview.onError = [&](const base::Error&) { ++errors; };
    const auto partial = writeSample(f.tmp / "partial.wav", 44100, 100);
    fs::resize_file(partial, 512);
    const auto empty = f.tmp / "empty.mp3";
    REQUIRE(libtest::writeFile(empty, {'I', 'D', '3', 4, 0, 0, 0, 0, 0, 0, 0, 0, 0}));
    const auto shortMp3 = f.tmp / "short.mp3";
    std::vector<unsigned char> bytes(std::begin(compressed_test::mp3), std::end(compressed_test::mp3));
    const auto at = std::ranges::search(bytes, std::string_view("Info")).begin();
    REQUIRE(bytes.end() - at >= 12);
    at[11] = 60; // A readable first frame, but the rest of the tagged duration is missing.
    bytes.resize(4096);
    REQUIRE(libtest::writeFile(shortMp3, bytes));
    for (const auto& file : {partial, empty, shortMp3})
    {
        REQUIRE(f.preview.playFile(file));
        f.workers.drain();
        CHECK_FALSE(f.engine.installed);
        CHECK_FALSE(f.preview.loadingFrom(f.tmp.dir().string()));
    }
    CHECK(errors == 3);
    const auto good = writeSample(f.tmp / "good.wav", 44100, 100);
    REQUIRE(f.preview.playFile(good));
    f.workers.drain();
    CHECK(f.preview.previewing(good));
    CHECK(f.engine.installed);
}

TEST_CASE("DriftMix preview seek coalesces turns and cancels on exit", "[driftmix][library][preview]")
{
    Fixture f;
    const auto song = writeSample(f.tmp / "test.wav", 88200, 220);
    CHECK_FALSE(f.preview.seekPlaying(song, 200));
    REQUIRE(f.preview.playFile(song));
    f.workers.drain();
    REQUIRE(f.preview.previewing(song));
    CHECK_FALSE(f.preview.seekPlaying(song, 1000));
    CHECK_FALSE(f.preview.seekPlaying(f.tmp / "other.wav", 200));
    REQUIRE(f.preview.seekPlaying(song, 250));
    f.now += 100;
    REQUIRE(f.preview.seekPlaying(song, 750));
    f.now += 100;
    f.preview.tick();
    f.workers.drain();
    CHECK_FALSE(f.engine.installed);
    CHECK(f.preview.previewing(song));
    f.now += 30;
    f.preview.tick();
    f.workers.drain();
    REQUIRE(f.engine.installed);
    CHECK(f.engine.installed->frames == 22050);
    REQUIRE(f.preview.seekPlaying(song, 0));
    f.preview.stop();
    f.now += 200;
    f.preview.tick();
    f.workers.drain();
    CHECK_FALSE(f.engine.installed);
    CHECK_FALSE(f.preview.previewing(song));
}

TEST_CASE("lib.preview: USB reads stay busy through cancellation until worker completion", "[library][preview]")
{
    Fixture f;
    const auto a = writeSample(f.tmp / "usb1/a.wav", 1000, 100);
    const auto b = writeSample(f.tmp / "usb10/b.wav", 2000, 200);
    f.preview.focus(a);
    CHECK_FALSE(f.preview.loadingFrom(a.parent_path().string())); // debounce
    f.now += PreviewService::kDebounceMs;
    f.preview.tick();
    CHECK(f.preview.loadingFrom(a.parent_path().string()));
    CHECK_FALSE(f.preview.loadingFrom(b.parent_path().string()));
    f.preview.focus(b);
    f.now += PreviewService::kDebounceMs;
    f.preview.tick();
    CHECK(f.preview.loadingFrom(a.parent_path().string()));
    CHECK(f.preview.loadingFrom(b.parent_path().string()));
    f.preview.stop();
    CHECK(f.preview.loadingFrom(b.parent_path().string()));
    f.workers.drain();
    CHECK_FALSE(f.preview.loadingFrom(f.tmp.dir().string()));
    CHECK(f.engine.installed == nullptr);
}

TEST_CASE("lib.preview: debounced focus, cancel on refocus, stop", "[library][preview]")
{
    Fixture f;
    const auto a = writeSample(f.tmp / "a.wav", 44100 * 40, 100); // 40 s: 30 s decoded
    const auto b = writeSample(f.tmp / "b.wav", 2000, 200);
    f.preview.focus(a);
    f.now = 100;
    f.preview.tick();
    f.workers.drain();
    CHECK(f.engine.plays == 0); // still settling

    f.preview.focus(b); // fast scrolling: a never plays
    f.now = 150;
    f.preview.tick();
    f.now = 210;
    f.preview.tick();
    f.workers.drain();
    CHECK(f.engine.plays == 0);
    f.now = 221;
    f.preview.tick();
    f.workers.drain();
    REQUIRE(f.engine.plays == 1);
    REQUIRE(f.engine.installed != nullptr);
    CHECK(f.engine.installed->frames == 2000);
    CHECK(f.preview.playing() == b);

    f.preview.focus(a);
    CHECK(f.engine.installed == nullptr);
    f.now = 500;
    f.preview.tick();
    f.workers.drain();
    REQUIRE(f.engine.installed != nullptr);
    CHECK(f.engine.installed->frames == 44100 * 30); // the first 30 s only
    f.preview.tick();
    CHECK(f.preview.ownedBuffers() == 1); // b's buffer was released by the engine and freed

    f.preview.stop();
    CHECK(f.engine.installed == nullptr);
    CHECK(f.preview.playing().empty());
    f.preview.tick();
    CHECK(f.preview.ownedBuffers() == 0);
}

TEST_CASE("lib.preview: PREVIEW off is silent, switching it on plays at once; pooled, folders, damaged files",
          "[library][preview]")
{
    Fixture f;
    const auto a = writeSample(f.tmp / "a.wav", 1000, 100);
    f.preview.setEnabled(false);
    f.preview.focus(a);
    f.now = 1000;
    f.preview.tick();
    f.workers.drain();
    CHECK(f.engine.installed == nullptr);
    f.preview.setEnabled(true); // no debounce
    f.workers.drain();
    CHECK(f.engine.installed != nullptr);

    // A resident file previews from the pool (no decode, no own buffer).
    const auto c = writeSample(f.tmp / "c.wav", 3000, 100);
    SampleHandle pooled;
    f.pool.request({c, 44100}, [&](base::Result<SampleHandle> r, const LoadInfo&) {
        if (r)
            pooled = std::move(r.value());
    });
    f.workers.drain();
    f.now = 2000;
    f.preview.focus(c);
    f.now = 2200;
    f.preview.tick();
    CHECK(f.engine.installed == pooled.get());
    CHECK_FALSE(f.preview.loadingFrom(f.tmp.dir().string()));
    f.preview.tick();
    CHECK(f.preview.ownedBuffers() == 0);

    // Focus on a folder stops; an undecodable file reports and stays silent.
    f.preview.focus(f.tmp.dir());
    CHECK(f.engine.installed == nullptr);
    std::string error;
    f.preview.onError = [&](const base::Error& e) { error = e.message; };
    const auto bad = f.tmp / "bad.wav";
    REQUIRE(libtest::writeFile(bad, {'n', 'o', 'p', 'e', ' ', 'n', 'o', 'p', 'e', ' ', 'n', 'o', 'p', 'e'}));
    f.now = 3000;
    f.preview.focus(bad);
    f.now = 3200;
    f.preview.tick();
    f.workers.drain();
    CHECK_FALSE(error.empty());
    CHECK(f.engine.installed == nullptr);

    // A refused hand-over (the engine's queue full) leaves nothing playing; the buffer is freed on the next tick.
    f.engine.accept = false;
    f.preview.focus(a);
    f.now = 4000;
    f.preview.tick();
    f.workers.drain();
    CHECK(f.preview.playing().empty());
    f.preview.tick();
    CHECK(f.preview.ownedBuffers() == 0);
}

TEST_CASE("DriftMix previews MP3 without needing a frame-count tag", "[preview][driftmix]")
{
    Fixture f;
    const auto song = f.tmp / "song.MP3";
    std::vector<unsigned char> bytes(std::begin(compressed_test::mp3), std::end(compressed_test::mp3));
    for (const std::string_view magic : {"Xing", "Info"})
    {
        const auto it = std::search(bytes.begin(), bytes.end(), magic.begin(), magic.end());
        if (it != bytes.end())
            *it = 0;
    }
    REQUIRE(libtest::writeFile(song, bytes));
    const auto info = probeAudioFile(song);
    REQUIRE(info);
    f.preview.focus(song);
    f.now = 200;
    f.preview.tick();
    f.workers.drain();
    REQUIRE(f.engine.installed);
    CHECK(f.engine.installed->format == dsp::SampleFormat::Int16);
    CHECK(f.engine.installed->frames == info.value().frames);
    CHECK(f.engine.installed->sampleRate == info.value().sampleRate);
}

TEST_CASE("DriftMix preview transport cancels a late read and resumes without a second install", "[driftmix][preview]")
{
    Fixture f;
    const auto a = writeSample(f.tmp / "a.wav", 44100, 220);
    const auto b = writeSample(f.tmp / "b.wav", 44100, 330);
    bool held = false;
    f.preview.onPause = [&](bool pause) { held = pause; return true; };

    REQUIRE(f.preview.transport(a, true));
    REQUIRE(f.preview.previewing(a));
    REQUIRE(f.preview.transport(a, false));
    f.workers.drain();
    CHECK_FALSE(f.preview.previewing(a));
    CHECK(f.engine.installed == nullptr);
    REQUIRE(f.preview.transport(a, true));
    f.workers.drain();
    REQUIRE(f.engine.installed);
    const auto requests = f.engine.plays;
    f.now = 250;
    REQUIRE(f.preview.transport(a, false));
    CHECK(held);
    f.now = 4000;
    CHECK(f.preview.paused(a));
    CHECK_FALSE(f.preview.previewing(a));
    REQUIRE(f.preview.transport(a, true));
    CHECK_FALSE(held);
    CHECK(f.engine.plays == requests);
    f.now = 4749;
    CHECK(f.preview.previewing(a));
    f.now = 4751;
    CHECK_FALSE(f.preview.previewing(a));

    REQUIRE(f.preview.transport(a, true));
    f.workers.drain();
    REQUIRE(f.preview.transport(a, false));
    REQUIRE(f.preview.transport(b, true));
    f.workers.drain();
    CHECK_FALSE(f.preview.paused(a));
    CHECK(f.preview.previewing(b));
    f.preview.stop();
    f.preview.tick();
    CHECK(f.preview.ownedBuffers() == 0);
}

TEST_CASE("DriftMix caps browser reads and checks cancellation between requests", "[driftmix][preview][music]")
{
    struct Input final : ByteSource
    {
        std::size_t largest = 0;
        int reads = 0;
        std::int64_t size() const noexcept override { return 100000; }
        std::size_t read(std::int64_t at, void* dst, std::size_t n) noexcept override
        {
            largest = std::max(largest, n);
            ++reads;
            n = std::min(n, static_cast<std::size_t>(size() - at));
            std::fill_n(static_cast<unsigned char*>(dst), n, static_cast<unsigned char>(at % 251));
            return n;
        }
    } source;
    std::vector<unsigned char> dst(105000);
    CHECK(browserRead(source, 21, dst.data(), dst.size(), [&] { return source.reads < 1; }) == 32768);
    CHECK(source.reads == 1);
    CHECK(dst[32768] == 0);
    CHECK(browserRead(source, 21, dst.data(), dst.size(), [] { return true; }) == 99979);
    CHECK(source.largest == 32768);
    CHECK(dst[32768] == (32768 + 21) % 251);
    CHECK(dst[99979] == 0);
}

TEST_CASE("DriftMix preview yields to deck pressure and cannot leak across a manual scan", "[driftmix][preview]")
{
    Fixture f;
    auto load = std::make_shared<AnalysisLoad>();
    f.preview.setPlaybackLoad(load);
    const auto song = writeSample(f.tmp / "preview.wav", 88200, 220);
    const auto stamp = fs::last_write_time(song);
    std::string error;
    f.preview.onError = [&](const base::Error& e) { error = e.message; };
    load->stream = AnalysisLoad::Stream::Urgent;
    REQUIRE(f.preview.playFile(song, false, 500));
    auto file = std::make_shared<const fs::path>(song);
    REQUIRE(f.preview.suspendForAnalysis(file));
    f.workers.drain();
    CHECK_FALSE(f.engine.installed);
    CHECK(error.empty());
    CHECK(f.preview.loadingFrom(f.tmp.dir().string()));
    f.preview.focus(song);
    f.preview.setEnabled(false);
    f.preview.setEnabled(true);
    f.now += 1000;
    f.preview.tick();
    CHECK_FALSE(f.preview.loading());
    CHECK_FALSE(f.preview.playFile(song));
    file.reset();
    CHECK_FALSE(f.preview.loadingFrom(f.tmp.dir().string()));
    load->stream = AnalysisLoad::Stream::Active;
    load->audio = 0.95f;
    REQUIRE(f.preview.playFile(song));
    f.workers.drain();
    CHECK_FALSE(f.engine.installed);
    CHECK(error.find("Playback busy") != std::string::npos);
    load->audio = 0;
    load->preview = true; // the preview must never wait on its own pending read
    error.clear();
    base::os::assumeAvailableMemory(SamplePool::kUnitReserve);
    const bool started = f.preview.playFile(song);
    f.workers.drain();
    base::os::assumeAvailableMemory(0);
    CHECK(started);
    CHECK_FALSE(f.engine.installed);
    CHECK(error.find("memory") != std::string::npos);
    REQUIRE(f.preview.playFile(song, false, 500));
    f.workers.drain();
    REQUIRE(f.engine.installed);
    CHECK(f.engine.installed->frames == 44100);
    CHECK((fs::last_write_time(song) == stamp));
    const auto play = std::exchange(f.preview.onPlay, [](const dsp::SampleBuffer*) { return false; });
    CHECK_FALSE(f.preview.suspendForAnalysis(std::make_shared<const fs::path>(song)));
    CHECK_FALSE(f.preview.suspended());
    CHECK(f.preview.playing() == song);
    f.preview.onPlay = play; // or the fixture's stop() is refused too and the installed song is never freed
}

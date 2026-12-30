// Library file operations (LIB-015; ported from v1 tests/unit/library/test_fileops.cpp): copy / move / rename /
// trash / new folder, unique names on collision, the durable step order (the source is deleted only after the copy
// is synced and renamed into place), folders recursively, refusals.
#include "LibraryTestAudio.h"

#include "services/library/FileOps.h"

#include <catch_amalgamated.hpp>

#include <chrono>
#include <fstream>
#include <sstream>
#include <iterator>
#include <string>
#include <vector>

using namespace services::library;
namespace fs = std::filesystem;

namespace
{
void put(const fs::path& f, const std::string& text)
{
    REQUIRE(libtest::writeFile(f, std::vector<unsigned char>(text.begin(), text.end())));
}
std::string get(const fs::path& f)
{
    std::ifstream in(f, std::ios::binary);
    std::ostringstream text; // (not istreambuf_iterator: GCC 13 -O3 sees a null streambuf in its inlined sbumpc)
    text << in.rdbuf();
    return text.str();
}
bool noTempFiles(const fs::path& folder)
{
    for (const auto& e : fs::recursive_directory_iterator(folder))
        if (e.path().filename().string().find(".tmp-") != std::string::npos)
            return false;
    return true;
}

struct Fixture
{
    Fixture()
    {
        fs::create_directories(a);
        fs::create_directories(b);
    }
    libtest::TempDir tmp {"fileops"};
    fs::path a = tmp.dir() / "a", b = tmp.dir() / "b";
    FileOps ops {tmp.dir() / "Lib" / "System" / "trash"};
};
} // namespace

TEST_CASE("lib.fileops: copy writes a temp file, syncs, renames, syncs the folder; collisions get a number",
          "[library][fileops]")
{
    Fixture f;
    put(f.a / "kick.wav", "RIFF kick");
    std::vector<std::string> steps;
    f.ops.setObserver([&](std::string_view s, const fs::path&) { steps.emplace_back(s); });

    auto first = f.ops.copy(f.a / "kick.wav", f.b);
    REQUIRE(first);
    CHECK(first.value() == f.b / "kick.wav");
    CHECK(get(first.value()) == "RIFF kick");
    CHECK(fs::exists(f.a / "kick.wav"));
    CHECK(steps == std::vector<std::string> {"write", "fsync", "rename", "fsync-dir"});

    auto second = f.ops.copy(f.a / "kick.wav", f.b);
    REQUIRE(second);
    CHECK(second.value() == f.b / "kick 2.wav");
    auto third = f.ops.copy(f.a / "kick.wav", f.b);
    REQUIRE(third);
    CHECK(third.value() == f.b / "kick 3.wav");
    CHECK(noTempFiles(f.b));

    CHECK_FALSE(f.ops.copy(f.a / "missing.wav", f.b));
    CHECK_FALSE(f.ops.copy(f.a / "kick.wav", f.tmp.dir() / "nowhere"));
}

TEST_CASE("lib.fileops: a copy to an exact name is written once and never replaces a file, with links and without (FAT)",
          "[library][fileops]")
{
    Fixture f;
    const bool noLinks = GENERATE(false, true);
    CAPTURE(noLinks);
    f.ops.setForceNoLinks(noLinks);
    const std::string song = "RIFF" + std::string(3'000'000, 's');
    put(f.a / "song.wav", song);
    std::vector<std::string> steps;
    // The date of the finished copy tells that very file from a second one.
    fs::file_time_type stamp;
    f.ops.setObserver([&](std::string_view s, const fs::path& file) {
        steps.emplace_back(s);
        if (s != "fsync")
            return;
        CHECK_FALSE(fs::exists(f.b / "set.wav")); // nothing has the name before the copy is whole and synced
        fs::last_write_time(file, fs::last_write_time(file) - std::chrono::hours(48));
        stamp = fs::last_write_time(file);
    });
    const auto done = f.ops.copyAs(f.a / "song.wav", f.b / "set.wav");
    REQUIRE(done);
    CHECK(done.value() == f.b / "set.wav");
    CHECK(get(f.b / "set.wav") == song);
    CHECK((fs::last_write_time(f.b / "set.wav") == stamp));
    CHECK(steps == std::vector<std::string> {"write", "fsync", "rename", "fsync-dir"});
    CHECK(noTempFiles(f.b));

    f.ops.setObserver({});
    put(f.b / "mine.wav", "mine");
    CHECK_FALSE(f.ops.copyAs(f.a / "song.wav", f.b / "mine.wav"));
    // Another program takes the name while the song is copied.
    f.ops.setObserver([&](std::string_view s, const fs::path&) {
        if (s == "fsync")
            put(f.b / "late.wav", "theirs");
    });
    CHECK_FALSE(f.ops.copyAs(f.a / "song.wav", f.b / "late.wav"));
    CHECK(get(f.b / "mine.wav") == "mine");
    CHECK(get(f.b / "late.wav") == "theirs");
    CHECK(noTempFiles(f.b));

    // The finished copy is lost before it gets its name: no empty file stays behind under it.
    f.ops.setObserver([&](std::string_view s, const fs::path& file) {
        if (s == "fsync")
            fs::remove(file);
    });
    CHECK_FALSE(f.ops.copyAs(f.a / "song.wav", f.b / "gone.wav"));
    CHECK_FALSE(fs::exists(f.b / "gone.wav"));
}

TEST_CASE("lib.fileops: move renames on one volume; across volumes the source goes only after a durable copy",
          "[library][fileops]")
{
    Fixture f;
    put(f.a / "loop.wav", "RIFF loop");
    auto moved = f.ops.move(f.a / "loop.wav", f.b);
    REQUIRE(moved);
    CHECK(moved.value() == f.b / "loop.wav");
    CHECK_FALSE(fs::exists(f.a / "loop.wav"));
    CHECK(get(moved.value()) == "RIFF loop");

    auto same = f.ops.move(f.b / "loop.wav", f.b); // already there
    REQUIRE(same);
    CHECK(same.value() == f.b / "loop.wav");

    put(f.a / "x.wav", "RIFF x");
    std::vector<std::string> steps;
    f.ops.setObserver([&](std::string_view s, const fs::path&) { steps.emplace_back(s); });
    f.ops.setForceCrossVolume(true);
    auto across = f.ops.move(f.a / "x.wav", f.b);
    REQUIRE(across);
    CHECK(get(across.value()) == "RIFF x");
    CHECK_FALSE(fs::exists(f.a / "x.wav"));
    CHECK(steps == std::vector<std::string> {"write", "fsync", "rename", "fsync-dir", "delete-source"});
    CHECK(noTempFiles(f.b));
}

TEST_CASE("lib.fileops: folders copy and move recursively, never into themselves", "[library][fileops]")
{
    Fixture f;
    put(f.a / "Kit" / "kick.wav", "k");
    put(f.a / "Kit" / "Sub" / "hat.wav", "h");
    auto copied = f.ops.copy(f.a / "Kit", f.b);
    REQUIRE(copied);
    CHECK(get(f.b / "Kit" / "Sub" / "hat.wav") == "h");
    CHECK(fs::exists(f.a / "Kit" / "kick.wav"));

    CHECK_FALSE(f.ops.copy(f.a / "Kit", f.a / "Kit" / "Sub"));
    CHECK_FALSE(f.ops.move(f.a / "Kit", f.a / "Kit" / "Sub"));

    f.ops.setForceCrossVolume(true);
    auto moved = f.ops.move(f.a / "Kit", f.b);
    REQUIRE(moved);
    CHECK(moved.value() == f.b / "Kit 2");
    CHECK(get(f.b / "Kit 2" / "kick.wav") == "k");
    CHECK_FALSE(fs::exists(f.a / "Kit"));
}

TEST_CASE("lib.fileops: rename keeps names FAT-safe and refuses a clash; trash and new folder", "[library][fileops]")
{
    Fixture f;
    put(f.a / "one.wav", "1");
    put(f.a / "two.wav", "2");
    auto renamed = f.ops.rename(f.a / "one.wav", "un:o?.wav");
    REQUIRE(renamed);
    CHECK(renamed->parent_path() == f.a);
    CHECK(renamed->filename().string().find_first_of(":?") == std::string::npos);
    CHECK(get(renamed.value()) == "1");
    CHECK_FALSE(f.ops.rename(f.a / "two.wav", renamed->filename().string()));
    CHECK(f.ops.rename(f.a / "two.wav", "two.wav").value() == f.a / "two.wav");

    auto trashed = f.ops.trash(f.a / "two.wav");
    REQUIRE(trashed);
    CHECK(trashed->parent_path() == f.tmp.dir() / "Lib" / "System" / "trash");
    CHECK_FALSE(fs::exists(f.a / "two.wav"));
    put(f.a / "two.wav", "again");
    auto again = f.ops.trash(f.a / "two.wav");
    REQUIRE(again);
    CHECK(again->filename() == "two 2.wav");

    auto folder = f.ops.newFolder(f.a, "New Folder");
    REQUIRE(folder);
    CHECK(fs::is_directory(folder.value()));
    auto folder2 = f.ops.newFolder(f.a, "New Folder");
    REQUIRE(folder2);
    CHECK(folder2->filename() == "New Folder 2");
    CHECK_FALSE(f.ops.newFolder(f.tmp.dir() / "nowhere", "x"));
}

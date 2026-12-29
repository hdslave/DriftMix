// The tables that come with DriftMix: the user's own copy, the one in its own folder, and copies from earlier ZIPs.
#include "app/PackagedFile.h"
#include "unit/services/LibraryTestAudio.h"

#include <catch_amalgamated.hpp>

#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

TEST_CASE("a table in the library wins only when the user made or edited it", "[app][package]")
{
    libtest::TempDir temp("packaged-file");
    const fs::path stick = temp / "stick";
    const auto library = stick / "data" / "driftmix";
    const auto older = stick / "hdslaveos-sp16-data" / "hdslaveos-sp16";
    const auto put = [](const fs::path& path, const fs::path& source, const char* extra = "")
    {
        fs::create_directories(path.parent_path());
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        if (! source.empty())
            out << std::ifstream(source, std::ios::binary).rdbuf();
        out << extra;
    };
    const fs::path resources = APP_SOURCE_DIR "/resources";
    // Both files are the ones that ZIPs up to 0.0.7 put in the library.
    for (const auto& [name, source] : {std::pair{"MIDI/presets.tsv", resources / "midi-guide/presets.tsv"},
                                       std::pair{"Chords/MIDI.tsv", resources / "chords/Reverie.tsv"}})
    {
        CAPTURE(name);
        fs::remove_all(stick);
        const auto packaged = stick / "apps/driftmix" / name;
        CHECK(app::packagedFile(library, stick, name).empty());
        CHECK(app::packagedFile({}, {}, name).empty());

        // A stick of 0.0.7: its copy is read until there is an apps/driftmix, also beside an older app's library.
        put(library / name, source);
        CHECK(app::packagedFile(library, stick, name) == library / name);
        CHECK(app::packagedFile(older, stick, name) == library / name);
        put(packaged, {}, "newer table");
        CHECK(app::packagedFile(library, stick, name) == library / name); // a folder without its list is not DriftMix's
        // DriftMix's own launcher puts the list there. A folder copied by hand has the other launchers' app.ini.
        for (const auto* marker : {"apps/driftmix/app.ini", "apps/driftmix/package.txt"})
        {
            CAPTURE(marker);
            put(stick / marker, {}, "end\n");
            CHECK(app::packagedFile(library, stick, name) == packaged);
            fs::remove(stick / marker);
            CHECK(app::packagedFile(library, stick, name) == library / name);
        }
        put(stick / "apps/driftmix/package.txt", {}, "end\n");
        CHECK(app::packagedFile(older, stick, name) == packaged);

        // An older launcher's data folder is read too, after the new one.
        const auto before = stick / "driftos-data" / "driftmix";
        put(before / name, source, "older line\n");
        CHECK(app::packagedFile(before, stick, name) == before / name);
        CHECK(app::packagedFile(older, stick, name) == before / name);
        fs::remove_all(before);

        // Edited by the user: it stays in use, wherever it is.
        put(library / name, source, "own line\n");
        CHECK(app::packagedFile(library, stick, name) == library / name);
        CHECK(app::packagedFile(older, stick, name) == library / name);
        put(older / name, {}, "own table");
        CHECK(app::packagedFile(older, stick, name) == older / name);

        // Off the SP-16 there is only the library.
        CHECK(app::packagedFile(library, {}, name) == library / name);
        fs::remove_all(library);
        CHECK(app::packagedFile(library, {}, name).empty());
        CHECK(app::packagedFile(library, stick, name) == packaged);

        // The launcher says where it started the program, also when that is a folder of another name.
        ::setenv("BOOTMENU_APP_DIR", (stick / "apps/driftmix-test").c_str(), 1);
        CHECK(app::packagedFile(library, stick, name).empty());
        put(stick / "apps/driftmix-test/package.txt", {}, "end\n");
        put(stick / "apps/driftmix-test" / name, {}, "newest table");
        CHECK(app::packagedFile(library, stick, name) == stick / "apps/driftmix-test" / name);
        CHECK(app::packagedFile(library, {}, name).empty());
        ::unsetenv("BOOTMENU_APP_DIR");
    }
}

TEST_CASE("the boot film is the one of the program's own folder, on the stick or in the unit", "[app][package][boot-film]")
{
    libtest::TempDir temp("packaged-resource");
    const fs::path name = "film/driftmix-boot.film", stick = temp / "stick", unit = temp / "unit/sp16boot",
                   resources = temp / "resources";
    const auto put = [](const fs::path& path)
    {
        fs::create_directories(path.parent_path());
        std::ofstream(path, std::ios::binary) << "x";
    };
    CHECK(app::packagedResource(stick, resources, name).empty());
    CHECK(app::packagedResource({}, {}, name).empty());
    put(resources / name);
    CHECK(app::packagedResource(stick, resources, name) == resources / name);
    put(stick / "apps/driftmix" / name);
    CHECK(app::packagedResource(stick, resources, name) == resources / name); // no folder that a start menu made
    put(stick / "apps/driftmix/app.ini");
    CHECK(app::packagedResource(stick, resources, name) == stick / "apps/driftmix" / name);
    CHECK(app::packagedResource({}, resources, name) == resources / name); // on a computer
    // Installed in the unit: the start menu gives the program both.
    put(unit / "apps/driftmix/package.txt");
    ::setenv("BOOTMENU_APP_DIR", (unit / "apps/driftmix").c_str(), 1);
    CHECK(app::packagedResource(unit, {}, name).empty()); // a ZIP from before the film
    put(unit / "apps/driftmix" / name);
    CHECK(app::packagedResource(unit, resources, name) == unit / "apps/driftmix" / name);
    ::unsetenv("BOOTMENU_APP_DIR");
}

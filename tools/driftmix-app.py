#!/usr/bin/env python3
"""Make DriftMix's release files from a unit build.

  tools/driftmix-app.py                 after scripts/unit-build.sh; writes deliverables/package/
  tools/driftmix-app.py --check ZIP     check a finished program ZIP

driftmix-<version>-with-bootloader.zip     package.txt, app/, plugins/ and autoexec.bin, the bootloader. For an empty stick, and for
                                           one whose bootloader does not know the folder updates
driftmix-<version>-without-bootloader.zip  the same without autoexec.bin, for the folder updates
driftmix-<version>-docs.zip                the manuals, PLUGINS.txt, INSTALL.txt and the licenses, for reading on a computer
driftmix-<version>.sha256                  the checksums of the three
docs/release-zip.md has the format. PACKAGE_DIR overrides deliverables/package/.
"""
import argparse
import hashlib
import os
from pathlib import Path
import runpy
import sys
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
FOLDER = "app/"  # becomes apps/driftmix
LIST = "package.txt"
BOOTLOADER = "autoexec.bin"
EDITIONS = {True: "with-bootloader", False: "without-bootloader"}
MANUAL = "docs/manual/DriftMix User Manual.pdf"
APP_FILES = ("driftmix", "app.ini", "MIDI/presets.tsv", "Chords/MIDI.tsv", "LICENSES.txt", "THIRD_PARTY.md")
package = runpy.run_path(str(ROOT / "tools/stick-package.py"))
package["NOTICES"]["FFmpeg (LGPL-2.1-or-later)"] = "third_party/ffmpeg/COPYING.LGPLv2.1"
Refused = package["Refused"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def header(ident, bootloader):
    """The lines of package.txt before its files: what the bootloader shows and goes by."""
    lines = ["type=app", f"id={ident['NAME']}", f"name={ident['DISPLAY_NAME']}", f"version={ident['VERSION']}"]
    return lines + [f"launcher={package['LAUNCHER_NAME']} {package['launcher_version']()}"] * bootloader


def file_lines(files, earlier):
    for path, body in sorted(files.items()):
        if path == LIST:
            continue
        yield f"file {digest(body)} {len(body)} {path}"
        for sha, old in earlier.get(path, []):
            yield f"old {sha} {old}"


def package_list(ident, files, earlier):
    """package.txt: what the bootloader shows and checks (docs/release-zip.md)."""
    bootloader = BOOTLOADER in files
    use = ["# Empty FAT32 stick: unpack everything at the top. On a used stick copy only autoexec.bin",
           "# to the top and put the unopened ZIP in updates. Never replace your Plugins folder."] if bootloader else \
        ["# Put the ZIP in the folder updates on a stick with the new bootloader, as it is. Do not unpack it."]
    return "\n".join([
        f"# {ident['DISPLAY_NAME']} {ident['VERSION']} for the Pioneer DJ TORAIZ SP-16, {EDITIONS[bootloader].replace('-', ' ')}",
        *use, f"# Every step, with pictures: {package['REPOSITORY']}#run-on-the-sp-16",
        *header(ident, bootloader),
        *file_lines({path: body for path, (body, _) in files.items()}, earlier),
        "end", ""])


def check(files, ident):
    """Check the three pinned instruments and the updater's replacement list offline."""
    bootloader = BOOTLOADER in files
    wanted = {LIST, *(FOLDER + name for name in APP_FILES)} | ({BOOTLOADER} if bootloader else set())
    pins = package["plugin_pins"]()
    expected = {f"plugins/{pin['plugin']}.clap": pin["clap_sha256"] for pin in pins}
    wanted.update(expected)
    if set(files) != wanted:
        raise Refused("program ZIP: " + ", ".join(sorted(set(files) ^ wanted)) + " missing or not allowed")
    lines = [line for line in files[LIST].decode("utf-8").splitlines() if not line.startswith("#")]
    for path, sha in expected.items():
        if digest(files[path]) != sha:
            raise Refused(f"program ZIP: {path} differs from the pinned release")
    tools = package["ROOT"] / "tools"
    retired = package["read_table"](tools / "retired-plugins.tsv", package["RETIRED_COLUMNS"])
    earlier = package["plugin_history"](pins, {p: (files[p], 0o755) for p in expected}, retired)
    listed = file_lines(files, earlier)
    if lines != [*header(ident, bootloader), *listed, "end"]:
        raise Refused(f"program ZIP: {LIST} does not fit {ident['DISPLAY_NAME']} {ident['VERSION']} and its files")
    if bootloader and files[BOOTLOADER] != package["launcher_image"]():
        raise Refused(f"program ZIP: {BOOTLOADER} is not the one of boot/")


def install_text(ident):
    name, version = ident["DISPLAY_NAME"], ident["VERSION"]
    zips = {bootloader: f"{ident['NAME']}-{version}-{edition}.zip" for bootloader, edition in EDITIONS.items()}
    return f"""{name} {version} for the Pioneer DJ TORAIZ SP-16

The same steps with pictures are in the manual beside this file and at
{package['REPOSITORY']}#run-on-the-sp-16


WHICH DOWNLOAD?

Both ZIPs include the same {name} program and the Foundry, Anvil and Slink instruments.
The bootloader is the file autoexec.bin. It shows the menu where you choose a program.

{zips[True]}
    For a new or empty stick, and for a stick with DriftOS 0.0.7 or earlier, EMBER16 or another start menu.
{zips[False]}
    For a stick that already has the new bootloader. Its menu says "Choose a program" and has a row "Settings".
    With the bootloader of DriftMix 0.1.0-alpha, put the ZIP with bootloader in updates instead. That updates both.

Not sure? Choose the version with bootloader.


A NEW STICK

It has to be FAT32, with one partition. Formatting erases everything on the drive, so check that you chose the right one. Do
not format a stick that is in use.
Windows: right-click the stick in This PC, choose Format, File system FAT32, Quick Format.
Mac:     Disk Utility, View > Show All Devices, the stick's top line, Erase. Scheme Master Boot Record (not GUID),
         Format MS-DOS (FAT).
Linux:   Disks, Format Partition, For use with Windows (FAT).


INSTALL WITH BOOTLOADER

1. Is the stick in use? Copy all of it to your computer first. Keep the old autoexec.bin: with it you can go back.
2. Unpack {zips[True]} on the computer.
3. Empty stick: drag autoexec.bin, package.txt, app and plugins to the top of the stick.
   Stick in use: copy only autoexec.bin to the top, then put the unopened ZIP in the folder updates.
   Make that folder if needed. Never replace the Plugins folder. This can erase your own plug-ins.
4. Eject the stick.


INSTALL WITHOUT BOOTLOADER, AND EVERY UPDATE

1. Copy the whole stick to your computer as a backup.
2. Put {zips[False]} in the folder updates on the stick, as it is. Do not unpack it. If Safari
   unpacked it, use the folder it made.
3. Eject the stick.


START

1. Turn your speakers down. Switch the SP-16 on without the stick, wait for the usual home screen and insert it.
2. The bootloader checks and installs {name}. Leave the stick in.
3. Turn SELECT to {name} and press it. Alone on the stick, it starts by itself after 8 seconds.

Keep the stick in while {name} runs. Next time you can leave it in when you switch the SP-16 on.
If the usual home screen comes up with the stick in, pull the stick, wait three seconds and put it back in.
Back to the menu: hold SHIFT + BACK for 2 seconds. BACK twice then starts the SP-16's own software.
Switch off: save your set, use the rear POWER switch, wait until the unit is off, and only then remove the stick.
Nothing is installed on the SP-16. Without the stick it starts as it always did.


PLUG-INS

Both versions include Anvil, Foundry and Slink. The bootloader installs them in Plugins, shared with DriftOS.
It updates known older copies and keeps your own builds. See PLUGINS.txt and the guides in plug-ins.


SONGS

Make a folder named Tracks at the top of the stick and copy your songs into it. DriftMix plays WAV, AIFF, FLAC and MP3.
It also reads unprotected mono and stereo M4A (AAC or ALAC), AAC (ADTS), WMA and Ogg (Vorbis or Opus).
BROWSE shows them under TRACKS.


WHAT CHANGED WITH THE NEW BOOTLOADER

DriftOS and EMBER16 used to come with a start menu each. The new bootloader is built on EMBER16's, with DriftOS's additions,
and starts {name}, DriftOS and EMBER16 from one stick. Programs are in apps, their settings in data, and an update is a ZIP
that you put in updates. DriftOS 0.0.7 and EMBER16 stay on your stick, keep their settings and appear in the new menu.
To return to your earlier menu, copy your old autoexec.bin back.


IF IT DOES NOT START

The SP-16's own software stays: autoexec.bin has to be at the top of the stick with exactly that name, and the stick FAT32.
The menu comes up only at some starts: the stick may have a second, hidden partition, as a Mac makes it with GUID Partition Map.
{package['REPOSITORY']}#check-that-the-stick-has-one-partition says how to look and what to do.
Your old menu comes up, or a ZIP stays in updates without a message: use the version with bootloader.
A ZIP stays in updates with a message: the menu says why.
Still stuck? Report it at {package['REPOSITORY']}/issues with the file data/bootmenu/log.txt from your stick.
"""


def build(directory, ident):
    unit = ROOT / "deliverables/unit-armel"
    app = unit / "driftmix"
    binary = app.read_bytes()
    package["check_arm"](binary, app.name, (2, 3))
    package["check_app_info"](app, ident)
    ini = (unit / "app.ini").read_bytes()
    if ini != (ROOT / "packaging/driftmix/app.ini").read_bytes():
        raise Refused("rebuild the unit target to update app.ini")
    plugins, guides, table, earlier = package["plugin_bundle"]()
    licenses = package["licenses_text"](ident, guides).encode()
    bodies = {"driftmix": binary, "app.ini": ini,
              "MIDI/presets.tsv": (ROOT / "resources/midi-guide/presets.tsv").read_bytes(),
              "Chords/MIDI.tsv": package["chord_bank"](), "LICENSES.txt": licenses,
              "THIRD_PARTY.md": (ROOT / "THIRD_PARTY.md").read_bytes()}
    files = {FOLDER + name: (body, 0o755 if name == "driftmix" else 0o644) for name, body in bodies.items()}
    files.update(plugins)
    docs = {**guides, "PLUGINS.txt": (table.encode(), 0o644),
            "INSTALL.txt": (install_text(ident).encode(), 0o644), "LICENSES.txt": (licenses, 0o644),
            Path(MANUAL).name: ((ROOT / MANUAL).read_bytes(), 0o644)}
    stem = f"{ident['NAME']}-{ident['VERSION']}"
    outputs = {}
    for bootloader, edition in EDITIONS.items():
        contents = files | ({BOOTLOADER: (package["launcher_image"](), 0o644)} if bootloader else {})
        outputs[f"{stem}-{edition}.zip"] = contents | {LIST: (package_list(ident, contents, earlier).encode(), 0o644)}
    directory.mkdir(parents=True, exist_ok=True)
    for name, contents in outputs.items():
        package["write_zip"](directory / name, contents)
        check_zip(directory / name, ident)
    outputs[f"{stem}-docs.zip"] = docs
    package["write_zip"](directory / f"{stem}-docs.zip", docs)
    sums = "".join(f"{digest((directory / name).read_bytes())}  {name}\n" for name in outputs)
    (directory / f"{stem}.sha256").write_text(sums, encoding="utf-8")
    print(sums, end="")


def check_zip(path, ident):
    with ZipFile(path) as archive:
        names = [info.orig_filename for info in archive.infolist()]
        if len({name.casefold() for name in names}) != len(names):
            raise Refused("program ZIP: a file appears twice")
        check({name: archive.read(name) for name in names}, ident)
    if path.name != f"{ident['NAME']}-{ident['VERSION']}-{EDITIONS[BOOTLOADER in names]}.zip":
        raise Refused(f"program ZIP: {path.name} is not the name of what is in it")


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--check", type=Path, metavar="ZIP", help="check a finished program ZIP")
    args = parser.parse_args()
    try:
        ident = package["identity"]()
        if ident["NAME"] != "driftmix":
            raise Refused("expected the DriftMix source tree")
        if args.check:
            check_zip(args.check, ident)
            print(f"{args.check}: complete")
        else:
            build(Path(os.environ.get("PACKAGE_DIR") or ROOT / "deliverables/package"), ident)
    except (Refused, OSError, BadZipFile) as error:
        print(f"driftmix-app: {error}", file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())

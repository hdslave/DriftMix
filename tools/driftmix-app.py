#!/usr/bin/env python3
"""Make DriftMix's release files from a unit build.

  tools/driftmix-app.py                 after scripts/unit-build.sh; writes deliverables/package/
  tools/driftmix-app.py --check ZIP     check a finished program ZIP

driftmix-<version>.zip       package.txt and apps/driftmix/. It adds or updates DriftMix on a stick that has a start menu
                             (docs/release-zip.md) and brings no start menu, firmware or plug-in of its own
driftmix-<version>-docs.zip  the manual, INSTALL.txt and the licenses, for reading on a computer
driftmix-<version>.sha256    the checksums of both
PACKAGE_DIR overrides deliverables/package/.
"""
import argparse
import hashlib
import os
from pathlib import Path
import re
import runpy
import sys
from zipfile import BadZipFile, ZipFile

ROOT = Path(__file__).resolve().parents[1]
FOLDER = "apps/driftmix/"
LIST = "package.txt"
MANUAL = "docs/manual/DriftMix User Manual.pdf"
APP_FILES = ("driftmix", "app.ini", "MIDI/presets.tsv", "Chords/MIDI.tsv", "LICENSES.txt", "THIRD_PARTY.md")
package = runpy.run_path(str(ROOT / "tools/stick-package.py"))
Refused = package["Refused"]


def digest(data):
    return hashlib.sha256(data).hexdigest()


def package_list(ident, files):
    """package.txt: what the start menu shows and checks (docs/release-zip.md)."""
    name, version = ident["DISPLAY_NAME"], ident["VERSION"]
    return "\n".join([
        f"# {name} {version} for the Pioneer DJ TORAIZ SP-16",
        "# Put the ZIP in the folder updates on a stick with a start menu, as it is. Do not unpack it.",
        f"# Every step and help: {package['REPOSITORY']}#run-on-the-sp-16",
        "type=app", f"name={name}", f"version={version}",
        *(f"file {digest(body)} {len(body)} {path}" for path, (body, _) in sorted(files.items())),
        "end", ""])


def check(files, ident):
    """The ZIP has DriftMix's own folder and its list, nothing else, and the list is right."""
    wanted = {LIST, *(FOLDER + name for name in APP_FILES)}
    if set(files) != wanted:
        raise Refused("program ZIP: " + ", ".join(sorted(set(files) ^ wanted)) + " missing or not allowed")
    lines = files[LIST].decode("utf-8").splitlines()
    listed = [line for line in lines if line.startswith("file ")]
    expected = [f"file {digest(body)} {len(body)} {path}" for path, body in sorted(files.items()) if path != LIST]
    if lines[-1:] != ["end"] or listed != expected:
        raise Refused(f"program ZIP: {LIST} does not list its files")
    for line in ("type=app", f"name={ident['DISPLAY_NAME']}", f"version={ident['VERSION']}"):
        if line not in lines:
            raise Refused(f"program ZIP: {LIST} has no {line}")
    if any(re.match("(launcher|id)=", line) for line in lines):
        raise Refused(f"program ZIP: {LIST} names a start menu or a second folder")


def install_text(ident):
    name, version = ident["DISPLAY_NAME"], ident["VERSION"]
    return f"""{name} {version} for the Pioneer DJ TORAIZ SP-16


ADD OR UPDATE {name.upper()}

You need a USB stick that already starts the SP-16's start menu: the one of DriftOS 0.0.8 or later, or another that
installs from a folder named updates. This ZIP has no start menu of its own and cannot set up an empty stick.

1. Do not format the stick. Copy all of it to your computer as a backup.
2. Put driftmix-{version}.zip in the folder updates on the stick, as it is. Do not unpack it. If Safari unpacked it, use
   the folder it made.
3. Eject the stick. Switch the SP-16 on without it, wait for the usual home screen and insert it.
4. Turn SELECT to {name} and press it.

The start menu checks the ZIP, installs it in apps/driftmix and deletes it from updates. Your songs, sets, samples,
settings and other programs stay as they are.


START AND STOP

Turn your speakers down before the first start, and keep the stick in while {name} runs.
To go back to the menu, hold SHIFT + BACK for 2 seconds. BACK twice then starts the SP-16's own software.
To switch off, save your set, use the rear POWER switch, wait until the unit is off, and only then remove the stick.
Nothing is installed on the SP-16. Without the stick it starts as it always did.


SONGS

Make a folder named Tracks at the top of the stick, next to Plugins, and copy your WAV, AIFF, FLAC or MP3 files into it.
BROWSE shows them under TRACKS.


IF IT DOES NOT START

The ZIP is still in updates: the menu says why. Without any message, the stick has an older start menu.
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
    licenses = package["licenses_text"](ident, {}).encode()
    bodies = {"driftmix": binary, "app.ini": ini,
              "MIDI/presets.tsv": (ROOT / "resources/midi-guide/presets.tsv").read_bytes(),
              "Chords/MIDI.tsv": package["chord_bank"](), "LICENSES.txt": licenses,
              "THIRD_PARTY.md": (ROOT / "THIRD_PARTY.md").read_bytes()}
    files = {FOLDER + name: (body, 0o755 if name == "driftmix" else 0o644) for name, body in bodies.items()}
    files[LIST] = (package_list(ident, files).encode(), 0o644)
    docs = {"INSTALL.txt": (install_text(ident).encode(), 0o644), "LICENSES.txt": (licenses, 0o644),
            Path(MANUAL).name: ((ROOT / MANUAL).read_bytes(), 0o644)}

    stem = f"{ident['NAME']}-{ident['VERSION']}"
    directory.mkdir(parents=True, exist_ok=True)
    outputs = [directory / f"{stem}.zip", directory / f"{stem}-docs.zip"]
    for path, contents in zip(outputs, (files, docs)):
        package["write_zip"](path, contents)
    check_zip(outputs[0], ident)
    sums = "".join(f"{digest(path.read_bytes())}  {path.name}\n" for path in outputs)
    (directory / f"{stem}.sha256").write_text(sums, encoding="utf-8")
    print(sums, end="")


def check_zip(path, ident):
    with ZipFile(path) as archive:
        names = [info.orig_filename for info in archive.infolist()]
        if len({name.casefold() for name in names}) != len(names):
            raise Refused("program ZIP: a file appears twice")
        check({name: archive.read(name) for name in names}, ident)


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

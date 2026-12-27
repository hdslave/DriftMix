#!/usr/bin/env python3
"""Package the local DriftMix application for an existing launcher, without a launcher or firmware."""
import hashlib
from pathlib import Path
import runpy
from zipfile import ZipFile, ZipInfo, ZIP_DEFLATED

ROOT = Path(__file__).resolve().parents[1]


def main():
    package = runpy.run_path(str(ROOT / "tools/stick-package.py"))
    ident = package["identity"]()
    if ident["NAME"] != "driftmix":
        raise SystemExit("Expected the DriftMix source tree")
    folder = ROOT / "deliverables/unit-armel"
    app = folder / "driftmix"
    binary = app.read_bytes()
    package["check_arm"](binary, app.name, (2, 3))
    package["check_app_info"](app, ident)
    ini = (folder / "app.ini").read_bytes()
    if ini != (ROOT / "packaging/driftmix/app.ini").read_bytes():
        raise SystemExit("Rebuild the unit target to update app.ini")
    files = {"app.ini": ini, "driftmix": binary,
             "MIDI/presets.tsv": (ROOT / "resources/midi-guide/presets.tsv").read_bytes(),
             "Chords/MIDI.tsv": package["chord_bank"](),
             "LICENSES.txt": package["licenses_text"](ident, {}).encode("utf-8"),
             "THIRD_PARTY.md": (ROOT / "THIRD_PARTY.md").read_bytes()}
    archive = folder / "DriftMix-app.zip"
    with ZipFile(archive, "w") as writer:
        for name, data in files.items():
            entry = ZipInfo("apps/driftmix/" + name)
            entry.external_attr = (0o100755 if name == "driftmix" else 0o100644) << 16
            writer.writestr(entry, data, compress_type=ZIP_DEFLATED)
    with ZipFile(archive) as reader:
        if reader.testzip() or any(reader.read("apps/driftmix/" + k) != v for k, v in files.items()):
            raise SystemExit("Package verification failed")
    for path in (app, archive):
        print(hashlib.sha256(path.read_bytes()).hexdigest(), path.name)


if __name__ == "__main__":
    main()

#!/usr/bin/env python3
"""Draw the pictures of the setup guide (README.md and the manual).

  tools/setup-pictures.py                  the four drawings, docs/manual/images/setup-*.png
  tools/setup-pictures.py <menu> <setup>   also two screens of the bootloader, from the .ppm files that its build for a PC
                                           writes to BOOTMENU_FRAMES (boot/README.md, "Test it on a PC")

Both also write docs/manual/images.sha256 again. Needs Pillow.
"""
import hashlib
import pathlib
import runpy
import sys

from PIL import Image, ImageDraw, ImageFont

ROOT = pathlib.Path(__file__).resolve().parents[1]
VERSION = runpy.run_path(str(ROOT / "tools/stick-package.py"))["identity"]()["VERSION"]
IMAGES = ROOT / "docs/manual/images"
W, H = 1600, 760
INK, TEXT, MUTED, LINE, WASH, WHITE = "#101E32", "#1B2C40", "#486075", "#CCD6DF", "#F2F6F8", "#FFFFFF"
NEW, NEW_WASH, OLD, OLD_WASH = "#006E73", "#DDF1F0", "#AF4516", "#FBEADF"


def font(size, weight="Regular"):
    return ImageFont.truetype(ROOT / f"resources/fonts/Inter-{weight}.subset.ttf", size)


class Sheet:
    def __init__(self, height=H):
        self.image = Image.new("RGB", (W, height), WHITE)
        self.draw = ImageDraw.Draw(self.image)

    def text(self, x, y, value, size=30, weight="Regular", color=TEXT, anchor="ls"):
        self.draw.text((x, y), value, font=font(size, weight), fill=color, anchor=anchor)

    def box(self, x, y, w, h, fill=WASH, outline=LINE, radius=18, width=3):
        self.draw.rounded_rectangle((x, y, x + w, y + h), radius, fill, outline, width)

    def arrow(self, x, y, end, color=NEW):
        self.draw.line((x, y, end - 22, y), color, 10)
        self.draw.polygon([(end, y), (end - 34, y - 24), (end - 34, y + 24)], color)

    def file(self, x, y, color):
        self.draw.polygon([(x, y), (x + 24, y), (x + 36, y + 12), (x + 36, y + 44), (x, y + 44)], WHITE, color)
        self.draw.line([(x, y), (x + 24, y), (x + 36, y + 12), (x + 36, y + 44), (x, y + 44), (x, y)], color, 4)

    def folder(self, x, y, color):
        self.draw.rounded_rectangle((x - 2, y + 2, x + 20, y + 20), 4, color)
        self.draw.rounded_rectangle((x - 2, y + 10, x + 42, y + 42), 5, color)

    def zip(self, x, y, color):
        self.file(x, y, color)
        for step in range(3):
            self.draw.rectangle((x + 14, y + 6 + step * 12, x + 21, y + 12 + step * 12), color)

    def entry(self, x, y, kind, name, note="", new=False, width=600):
        """One line of a list of files. y is its top; it is 64 high."""
        color = NEW if new else MUTED
        if new:
            self.draw.rounded_rectangle((x - 16, y - 4, x + width, y + 56), 10, NEW_WASH)
        getattr(self, kind)(x, y + 4, color)
        self.text(x + 62, y + 38, name, 29, "SemiBold" if new else "Regular", INK if new else TEXT)
        if note:
            self.text(x + width - 18, y + 37, note, 23, color=MUTED, anchor="rs")

    def stick(self, x, y, w, h, title):
        """A USB stick, plug on top, as a frame for a list."""
        self.draw.rectangle((x + w / 2 - 74, y, x + w / 2 + 74, y + 54), WHITE, MUTED, 4)
        for hole in (-40, 16):
            self.draw.rectangle((x + w / 2 + hole, y + 18, x + w / 2 + hole + 24, y + 36), LINE)
        self.box(x, y + 52, w, h - 52, WASH, MUTED, 26, 4)
        self.text(x + w / 2, y + 104, title, 29, "SemiBold", INK, "ms")

    def save(self, name):
        self.image.quantize(128, dither=Image.Dither.NONE).convert("RGB").save(IMAGES / f"setup-{name}.png", optimize=True)


def choose():
    s = Sheet(700)
    s.text(60, 70, "What is on your stick?", 38, "SemiBold", INK)
    s.text(1000, 70, "Get this download", 38, "SemiBold", INK)
    rows = [("Nothing yet", "A new or empty stick, FAT32"),
            ("DriftOS 0.0.7 or earlier", "Its start menu does not know the folder updates"),
            ("EMBER16, or another start menu", "The new bootloader starts these programs too"),
            ("DriftMix 0.1.0-alpha", "Its bootloader is older. The ZIP in the folder updates works too"),
            ("DriftMix 0.1.1 or DriftOS 0.0.8, or later", "They brought the new bootloader")]
    for i, (name, note) in enumerate(rows):
        y = 100 + i * 116
        s.box(60, y, 800, 100)
        s.text(96, y + 45, name, 31, "SemiBold", INK)
        s.text(96, y + 80, note, 23, color=MUTED)
        s.arrow(880, y + 50, 980, NEW if i < 4 else OLD)
    s.box(1000, 100, 540, 448, NEW_WASH, NEW)
    s.text(1270, 304, "with bootloader", 44, "SemiBold", NEW, "ms")
    s.text(1270, 356, "Unpack it, then drag", 28, anchor="ms")
    s.text(1270, 394, "its three items onto the stick", 28, anchor="ms")
    s.box(1000, 564, 540, 100, OLD_WASH, OLD)
    s.text(1270, 608, "without bootloader", 36, "SemiBold", OLD, "ms")
    s.text(1270, 644, "Put the ZIP in the folder updates", 26, anchor="ms")
    s.save("choose")


def with_bootloader():
    s = Sheet(780)
    s.box(60, 128, 600, 400, WHITE, MUTED)
    s.text(60, 62, "On the computer: the unpacked ZIP", 34, "SemiBold", INK)
    s.text(60, 102, f"driftmix-{VERSION}-with-bootloader", 25, color=MUTED)
    for i, (kind, name, note) in enumerate([("file", "autoexec.bin", "the bootloader"), ("file", "package.txt", "a list for it"),
                                            ("folder", "app", "DriftMix")]):
        s.entry(100, 176 + i * 104, kind, name, note, True, 536)
    s.text(60, 584, "Select all three and drag them over.", 27)
    s.text(60, 622, "Not the folder around them.", 27)
    s.text(60, 690, "Windows can show “autoexec”.", 25, color=MUTED)
    s.text(60, 726, "Do not rename anything.", 25, color=MUTED)
    s.arrow(690, 328, 830)
    s.stick(860, 20, 680, 740, "The top of the stick")
    for i, row in enumerate([("file", "autoexec.bin", "", True), ("file", "package.txt", "", True), ("folder", "app", "", True),
                             ("folder", "Tracks", "you make it: your songs"), ("folder", "Plugins", "stays, if it is there"),
                             ("folder", "PIONEER DJ SAMPLER", "stays, if it is there")]):
        s.entry(906, 158 + i * 78, row[0], row[1], row[2], len(row) > 3, 606)
    s.text(1200, 692, "The first start puts app into apps/driftmix", 24, color=MUTED, anchor="ms")
    s.text(1200, 726, "and takes package.txt away.", 24, color=MUTED, anchor="ms")
    s.save("with")


def without_bootloader():
    s = Sheet(620)
    s.text(60, 62, "On the computer", 34, "SemiBold", INK)
    s.box(60, 208, 600, 150, NEW_WASH, NEW)
    s.zip(96, 256, NEW)
    s.text(158, 272, f"driftmix-{VERSION}-", 29, "SemiBold", INK)
    s.text(158, 312, "without-bootloader.zip", 29, "SemiBold", INK)
    s.text(60, 412, "As it is. Do not unpack it.", 27)
    s.text(60, 450, "Did Safari unpack it? Use the folder it made.", 27)
    s.arrow(690, 283, 830)
    s.stick(860, 20, 680, 580, "The top of the stick")
    s.entry(906, 158, "folder", "updates", "put the ZIP in here", True, 606)
    for i, (kind, name, note) in enumerate([("folder", "apps", "your programs"), ("folder", "data", "their settings"),
                                            ("folder", "Tracks", "your songs"), ("file", "autoexec.bin", "the new bootloader")]):
        s.entry(906, 246 + i * 74, kind, name, note, False, 606)
    s.text(1200, 572, "The next start installs it and empties updates.", 24, color=MUTED, anchor="ms")
    s.save("without")


def changes():
    s = Sheet(860)
    before = [("file", "autoexec.bin", "the old start menu"), ("file", "driftos", "the program itself"),
              ("folder", "driftos-data", "settings and manuals"), ("folder", "PluginDocs", "more manuals"),
              ("folder", "Plugins", "plug-ins"), ("folder", "Projects", "your work")]
    now = [("file", "autoexec.bin", "the new bootloader", True), ("folder", "apps", "one folder for each program", True),
           ("folder", "data", "their settings", True), ("folder", "updates", "new ZIPs go here", True),
           ("folder", "Tracks", "songs for DriftMix", True), ("folder", "Plugins", "plug-ins"),
           ("folder", "PIONEER DJ SAMPLER", "projects, samples")]
    s.stick(40, 20, 700, 820, "Before: DriftOS 0.0.7")
    s.stick(860, 20, 700, 820, "Now: the new bootloader")
    for i, row in enumerate(before):
        s.entry(86, 160 + i * 88, *row, False, 626)
    for i, row in enumerate(now):
        s.entry(906, 160 + i * 88, *row[:3], len(row) > 3, 626)
    s.arrow(764, 430, 836)
    s.text(390, 800, "Updates went over the old files by hand", 25, color=MUTED, anchor="ms")
    s.text(1210, 800, "Updates never replace your own files", 25, color=MUTED, anchor="ms")
    s.save("changes")


def main():
    if len(sys.argv) not in (1, 3):
        raise SystemExit(__doc__)
    for draw in (choose, with_bootloader, without_bootloader, changes):
        draw()
    for path, source in zip((IMAGES / "setup-menu.png", ROOT / ".github/screenshots/launcher/driftmix-setup.png"), sys.argv[1:]):
        Image.open(source).convert("RGB").save(path, optimize=True)
    (ROOT / "docs/manual/images.sha256").write_text("".join(
        f"{hashlib.sha256(path.read_bytes()).hexdigest()}  images/{path.name}\n" for path in sorted(IMAGES.glob("*.png"))),
        encoding="utf-8")


if __name__ == "__main__":
    main()

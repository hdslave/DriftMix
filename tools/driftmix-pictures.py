#!/usr/bin/env python3
"""Turn the frames of `tests_snapshot '[driftmix-pictures]'` into the README's slideshow and the manual's pictures.

  tools/driftmix-pictures.py <folder with driftmix-*.ppm>

Writes .github/screenshots/home-themes.gif (one HOME frame for each theme, in the order of kTheme) and
docs/manual/images/*.png with docs/manual/images.sha256. Needs Pillow. The setup guide's are tools/setup-pictures.py's.
"""
import hashlib
import pathlib
import sys

from PIL import Image

ROOT = pathlib.Path(__file__).resolve().parents[1]
THEMES = ("driftos", "classic", "dark", "light", "noir")
PAGES = {"home-classic": "home", "player": "player", "loop": "loop", "waves-four": "waves-four",
         "browse": "browse", "xfader": "xfader", "cue": "cue", "line": "line", "sync": "sync", "settings": "settings",
         "deck-menu": "deck-menu"}
HOLD_MS = 1750


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    frames = pathlib.Path(sys.argv[1])

    def frame(name: str) -> Image.Image:
        return Image.open(frames / f"driftmix-{name}.ppm").convert("RGB")

    slides = [frame(f"home-{theme}").quantize(256, dither=Image.Dither.NONE) for theme in THEMES]
    slides[0].save(ROOT / ".github/screenshots/home-themes.gif", save_all=True, append_images=slides[1:],
                   duration=HOLD_MS, loop=0, disposal=1, optimize=False)
    images = ROOT / "docs/manual/images"
    images.mkdir(exist_ok=True)
    for source, name in sorted(PAGES.items(), key=lambda item: item[1]):
        path = images / f"{name}.png"
        frame(source).save(path, optimize=True)
    (ROOT / "docs/manual/images.sha256").write_text("".join(
        f"{hashlib.sha256(path.read_bytes()).hexdigest()}  images/{path.name}\n" for path in sorted(images.glob("*.png"))),
        encoding="utf-8")
    print(f"{len(slides)} themes, {len(PAGES)} pictures")


if __name__ == "__main__":
    main()

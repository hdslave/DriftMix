# DriftMix User Manual

[Manual.md](Manual.md) is the text. **DriftMix User Manual.pdf** is made from it and goes into the release's `-docs.zip`.

## Edit the book

Each level-one heading starts a chapter, each level-two heading a page and each level-three heading a section of that page.
Leave a blank line between blocks.

- Keep the ID in braces after each page title. `[[id]]` anywhere in the text becomes a link with the page number.
- Tables have two or three columns. A first cell that is listed in `HEADINGS` in `layout.py` makes a heading row.
- Use bold for the names of controls, numbered lists for steps and a Markdown quote for a tip.
- Add new pages to the two index tables at the end. They stay in alphabetical order.
- `cover.py` puts the words on the cover, with the version from `CMakeLists.txt` and the end that
  `SP16_RELEASE_SUFFIX` gives it (`-alpha`). `cover.jpg` is the page behind them: the
  turntable of the app icon, from the same render.

## Draw the pictures

The pictures are DriftMix's own screens in the SP-16 CLASSIC theme, with invented songs. A hidden test draws them and the
README's slideshow, and `tools/driftmix-pictures.py` puts them in place with their checksums:

```sh
build/driftmix-check/tests/tests_snapshot '[driftmix-pictures]'
python3 tools/driftmix-pictures.py build/driftmix-check/artifacts
```

The drawings of the setup pages, `images/setup-*.png`, come from `tools/setup-pictures.py`. Their menu is a screen of the
bootloader's build for a PC ([boot/README.md](https://github.com/PimpMySP16/sp16-bootloader#test-it-on-a-pc)).

## Build and check the PDF

```sh
python3 -m pip install reportlab Pillow pypdf
python3 docs/manual/layout.py
python3 docs/manual/verify.py
```

For an alpha, put `SP16_RELEASE_SUFFIX=-alpha` in front of both commands and `tools/setup-pictures.py`. Write that version in [Manual.md](Manual.md) too.

`layout.py` stops when a page is too full: shorten it or split it. `verify.py` checks the titles, version, links, index and
pictures of the finished PDF. Look at the pages too. This edition was built with ReportLab 4.4.10, Pillow 13.0.0 and
pypdf 6.21.4.

The book uses the project licence in [LICENSE](../../LICENSE). See `resources/fonts/INTER-LICENSE.txt` and
`resources/fonts/JETBRAINSMONO-LICENSE.txt` for the fonts.

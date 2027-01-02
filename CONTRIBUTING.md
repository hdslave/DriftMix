# Contributing

Bug reports, ideas and pull requests for DriftMix are welcome. Open an issue in this repository to discuss larger changes.

- **Bugs:** open an issue here with the app version, the platform (SP-16 or Linux), and steps to reproduce it.
  For an SP-16 report, attach `data/bootmenu/log.txt` from the stick. It includes the app's output.
- **Pull requests:** small, focused changes with tests are easiest to review. `main` takes changes only through pull
  requests. Each one runs lint, the release packager's tests and the focused player, mixer, MIDI and screen tests in
  [the DriftMix workflow](.github/workflows/ci.yml). Version tags and manual runs add every host test, the SP-16 build and
  a smoke test of it under QEMU with a Cortex-A9 CPU. For local unit checks, run `scripts/unit-build.sh` followed by
  `scripts/armel-check.sh sp16-toolchain:v2-gcc13 --smoke`.
- **Audio thread:** new audio-path code adds a benchmark under `tests/bench/` and stays within its time budget. No
  allocation, locks or I/O on the audio thread: the tests and `tools/lint/rt-lint.py` check this.
- **Modules:** a module only depends on the modules below it (`tools/lint/check-deps.py`). New screens, effects and
  controllers register themselves instead of editing shared files.
- **README:** the opening image stays `.github/screenshots/home-themes.gif`, one HOME frame for every theme in
  `kTheme`. `tools/lint/check-readme-themes.py` checks this. After a change to a screen that the README or the
  [manual](docs/manual/README.md) shows, draw the pictures again with `tools/driftmix-pictures.py`.
- **Names:** the program calls itself DriftMix everywhere a user can read it. `DriftOS` stays where it names the other
  program, and in stored names that older files and settings depend on, such as `$Ext:DriftOSSamples`.
- **Commit messages:** an imperative subject of at most 72 characters; the body says why.
- **No firmware:** never commit firmware, keys, update files, disk images, recordings of the instrument, or
  code recovered through disassembly. MIDI chord banks may contain note numbers, chord labels, and pad
  assignments. The [license of contributions](#license-of-contributions) also applies to these banks.
  Test data is generated. One exception, the owner's: 2000 MODE's amp envelope
  (`src/model/Mode2000Envelope.*`, `src/engine/mod/Mode2000AmpEnvelope.*` and
  `tests/unit/engine/test_mode2000_envelope.cpp`) is ported from VMPC2000XL, which models
  the MPC2000XL firmware's envelope timing ([docs/2000-mode.md](docs/2000-mode.md), [THIRD_PARTY.md](THIRD_PARTY.md)).
  It covers that envelope only.

## Keeping DriftOS and DriftMix audio in sync

Use the **same branch name in both repositories** for shared changes. Both apps build offline from their
own source trees. [Shared audio sync](.github/workflows/slot-sync.yml) checks the proposed merge against
the matching companion revision. Without a matching branch, and for forks, the peer is the other app's
`main`. Push both branches before opening paired PRs, rerun after either side changes and merge the pair
together. The scheduled comparison catches a missing second merge. The required check keeps its original
name, **Compare DriftOS and DriftMix effect slots**.

Run from either checkout with both paths in this order. Local edits count.

```sh
python3 -B tools/lint/check_audio_sync.py /path/to/DriftOS /path/to/DriftMix
```

An offline build can also print its own ID with `python3 -B tools/lint/check_audio_sync.py --id DriftMix .`.
The SP-16 build script writes `driftmix.audio` next to the executable in `deliverables/unit-armel`.
Run `sha256sum -c driftmix.audio` in that directory before comparing the first line of the two files.
An unverified build can still run during development. Only compare verified IDs.
Record the printed audio pair ID and both Git revisions with listening tests. The ID covers the actual
sources and tests, including the reviewed differences. A matching version number on the two apps alone
does not establish audio parity.

### Carry a change across

For a change made in DriftMix, first preview the transfer. Choose a base from the **source** repository
where the two copies still agreed, usually the branch point. Use `--from DriftOS` for the other direction.

```sh
python3 -B tools/lint/check_audio_sync.py /path/to/DriftOS /path/to/DriftMix --from DriftMix --base origin/main
```

Repeat with `--write` to copy the changed shared files, then inspect both diffs and run the focused tests
in both apps. The transfer checks all candidates before copying. It refuses deletions and conflicting
edits, including uncommitted work. Resolve those by hand. The command never commits, pushes or merges.

### Shared code and app differences

- Keep the deck player, window, cue cache, interpolation, stretching, beat analysis, streaming, XY DSP,
  effect processors, mod matrix, pressure and LFO code identical. New files under the managed trees
  enter the comparison automatically. The slot check also follows DSP and SIMD dependencies.
- Keep the live controls, track counts, project formats, clock ownership and physical outputs of each app.
  DriftOS hosts sampler tracks and sequenced cues. DriftMix hosts four player strips, line input and two
  sends. Ducker exposes 16 track sources or four deck sources through the same processing.
- Existing differences are pinned in [audio_adapters.json](tools/lint/audio_adapters.json), one pair of
  content hashes per path in DriftOS / DriftMix order. A dash means the file exists on only one side.
  Review the complete diff before renewing an entry. Move common fixes to both sides first. For a deliberate
  host change, append `--review-adapter src/engine/Engine.cpp` to the local comparison, substituting the
  affected path and repeating the option for each reviewed file. Commit both lock updates. Identical files
  leave the list. A new difference needs an explicit policy review. The shared modulation stage and LFO
  and aftertouch setup still have to match inside their host files.
- Run `python3 -B tools/lint/test_audio_sync.py` and `python3 -B tools/lint/test_slot_sync.py` when
  changing the checker. Exercise the deck, XY, mixer, routing and DSP cases on both hosts before publishing.

## Releasing

DriftMix ships on its own, in two ZIPs with the same program. One brings the bootloader, for a new stick and for one with an
older start menu. The other does not, for the `updates` folder of a stick that has it. Both ship the instruments in
[`tools/driftmix-plugins.tsv`](tools/driftmix-plugins.tsv). Verify the published tag, ZIP and ARM CLAP digests when
changing a pin. Append the new hash to `tools/shipped-plugins.tsv` and keep every older one for updates. Run
`python3 tests/unit/app/test_stick_package.py` and check both ZIPs with `tools/driftmix-app.py --check`.

The bootloader is a project of its own, [sp16-bootloader](https://github.com/PimpMySP16/sp16-bootloader), and `boot/` is a submodule with it, as in DriftOS. Get it with
`git submodule update --init`. Change it there, never here, and pin one of its releases, for example with
`git -C boot fetch --tags && git -C boot checkout v4`. `tools/stick-package.py --check-launcher` checks that its `autoexec.bin`
belongs to its source.

1. Set the version in `CMakeLists.txt`. Build the [manual](docs/manual/README.md) again, because its cover and its first
   steps show the version, with `-alpha` or `-experimental` if the release has it. Compare the README's
   [steps](README.md#run-on-the-sp-16), the manual and `install_text` in `tools/driftmix-app.py` with each other. Write
   `docs/release-notes.md` for this version. The release shows it.
2. Run the **DriftMix** workflow by hand on the branch. It runs every host test and makes the release files. For an
   alpha, choose the suffix `-alpha` there, so that the files you test have the release's name. Check that
   `gh run view RUN_ID --json headSha,event,conclusion` shows the commit you want and a success.
3. Take **release-files** from that run and check it against its `.sha256`. On a real SP-16, use disposable sticks: an empty
   one and one with the last DriftOS release for the ZIP with bootloader, and one with the new bootloader for the other. Check
   that each stick reaches the menu at power-on, that **POWER** switches the unit off, that the other programs on it still
   start, and that songs play on all four decks.
4. Tag that commit with `v<version>`. The tag can end in `-alpha` or `-experimental`, and the version on the screen then
   does too. If anything changes, start again at step 2.
5. The tag's run repeats the checks and creates a **draft** release. Publish it by hand after comparing its five files.

A release has exactly these files:

- `driftmix-<version>-with-bootloader.zip`: `package.txt`, `app/`, `plugins/` and `autoexec.bin`.
- `driftmix-<version>-without-bootloader.zip`: `package.txt`, `app/` and `plugins/`. [The release ZIP](docs/release-zip.md#driftmixs-two-zips)
  has the format. `tools/driftmix-app.py --check <zip>` checks a finished one of either.
- `driftmix-<version>-docs.zip`: the manual, plug-in guides, `PLUGINS.txt`, `INSTALL.txt` and the licenses. For the computer, not for the stick.
- `driftmix-<version>-source.tar.gz`: the matching source. The program's Web Display page and `LICENSES.txt` link to it.
- `driftmix-<version>.sha256`: the checksums of the other four.

**The source has to reach everyone who gets the program** (AGPL-3.0). The links point to this repository's release, so they
work only while the repository is public. From a private one, pass on the source archive with every copy.

DriftMix never writes to its own folder in `apps`, because an update replaces all of it.

The sampler's stick packager, plug-in list, [Quest](docs/quest/README.md) and desktop installer are inherited from DriftOS.
Their tests still run, and [DriftOS](https://github.com/hdslave/DriftOS) is the place to change them.

## License of contributions

By submitting a contribution, you license it under AGPL-3.0-only. Contributions under `sdk/sp16-clap`
are under [MIT](sdk/sp16-clap/LICENSE). You retain copyright in your work. Include the source and license
notices for any third-party material you are allowed to contribute.

# 0111: oxipng, a headless browser and an in-tree GIF writer for the README screenshots

- Status: auto-accepted (decided by Claude under the owner's directions of 2026-12-14 and
  2026-12-15; the number may change when the branch merges)
- Date: 2026-12-15
- Phase: 12g
- Governs: `tools/screenshots/`, `examples/hello-web/docs/`

## Context
Phase 12g's item (g) puts screenshots of hello-web in the root README and the example's
README: the event log on the QEMU display, and the error page for `/fail` and
`/fail/plain` as a browser shows it. The owner asked (2026-12-14) that every image go
through the best PNG optimizer available before it is committed, lossless, in the order
oxipng, zopflipng, optipng, and that the run refuse with none; and that oxipng be
installed with `cargo install` (Ubuntu 24.04's apt has none). CLAUDE.md ("From scratch")
asks for a decision record for a third-party dev tool. The error page needs a real
browser engine to render it as a reader sees it.

## Alternatives
- **Commit what Python's zlib writes**: about a third larger for the console (9,457 bytes
  against oxipng's 6,127 on an 800x480 probe), a tenth for the browser's pages.
- **zopflipng or optipng alone**: both in apt for other releases, neither installed here;
  oxipng tries more filter and reduction strategies and runs Zopfli itself, so it is first.
- **Render the page with our own HTML layout**: not what a reader's browser shows.
- **Playwright's Python package driving Chromium**: not installed; its downloaded
  `chrome-headless-shell` takes `--screenshot` on its command line, so the binary alone
  is enough. `firefox --headless --screenshot` is the fallback.

## Decision
- **1. oxipng first**: `tools/screenshots/png.py` runs the first of oxipng (`-o max
  --zopfli --strip all`), zopflipng (`-y -m`) and optipng (`-o7 -strip all`) found on
  PATH, in `~/.local/bin` or in `~/.cargo/bin`, and refuses to run with none. It checks
  the optimized file's pixels equal the written ones.
- **2. Installed by the user, pinned by Cargo**: `cargo install --locked oxipng`
  (crates.io; `--locked` takes the release's own lock file, whose checksums Cargo
  verifies). Version 10.2.1 on the development machine (2026-12-15). Licence: MIT.
- **3. A headless browser renders the error page**: Playwright's
  `chrome-headless-shell` (in `~/.cache/ms-playwright`), else `firefox --headless`.
  `tools/screenshots/error_pages.py`, which retakes that page's pictures alone, takes the
  browser that `tools/browser/` finds: Edge under WSL, or Playwright's.
- **4. Dev tools only**: none of them is run by a ctest test or linked into anything;
  `tools/tests/test_screenshots*.py` run on fixtures and skip the one case that needs an
  optimizer when none is installed.
- **5. The animated console is written in-tree**: the owner asked (2026-12-15) for the
  event log as an animated GIF. No GIF tool is installed (gifsicle, ffmpeg, ImageMagick)
  and the screen's fixed palette needs no color reduction, so `tools/screenshots/gif.py`
  writes it (global color table, each frame's changed rectangle, LZW), tested against a
  decoder of its own and Pillow's when Pillow is present. No GIF optimizer runs on it.

## Consequences
Retaking the screenshots needs oxipng (or one of the others) and a browser on the
machine; reading them needs nothing. A PNG optimizer's output differs between versions,
so a retake changes the files' bytes even when the pixels are the same.

## Evidence
- 2026-12-15: an 800x480 screendump of the event log, 9 colors: indexed by `png.py`
  9,457 bytes, after oxipng 6,127 bytes (8 s); a 374x387 browser render of `/fail`, RGB,
  15,935 then 14,389 bytes. The animation: 87 screendumps at 0.25 s as 37 frames,
  11 colors, 100,894 bytes.

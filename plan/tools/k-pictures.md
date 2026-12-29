# Tools: K. README image and screenshots

## K. README image and screenshots

*2 done: [in full](../done/tools.md).*

- [ ] **K20.** `tools/readme_image.py measure` without `--build` read a stale kvm-x86_64
  tree and rewrote the showcase with an older image's sizes (function names 80 KB, not 62):
  build first by default, or refuse when the image is older than its sources. (The lead,
  2026-12-27.) And `readme_image.py resolve`: each merge of two branches that change the
  image conflicts in the showcase's numbers. (Phase 16, one socket, 2026-12-29.)
- [ ] **K19.** `tools/display_layout.py WxH --lanes N [--code]`: the zones' rows, the
  waterfall's height and the code's corner from `detail::place_zones`'s numbers, so a brief
  that moves something on the display is checked against each screen size in seconds. The
  QR code's fit on 800x600 was found by hand. And `run_page.py`'s diff prints a changed
  line whole: its 200-character cut hid the expected text. (12g j8, 2026-12-26.) Also
  `display_layout.py widths`: each preset's screen width and every row width band
  (narrow, short start, full) it falls in, so a layout change sees its side effects
  (1024-wide hosts' stacked rows changed unseen); and `screen_text`'s `zones_text`
  printing each row's start, which took a boot to see. (12g hosts, 2026-12-27.)

- [ ] **K14.** `tools/screenshots/frames.py GIF [--max live|bars]`: each frame's live
  lines, each lane's bars per sub-row and its "+N", or the best frame, through
  `screen_text`; a flat trial retake was committed before anyone counted its bars. (12g
  display, 2026-12-24.)
- [ ] **K15.** `screenshots.py` checks the GIF's size cap against the trial's bytes per
  frame before the committed capture, or lengthens `--interval` to fit, instead of
  refusing after it: a capture at 0.33 s was lost at 1,011,442 bytes. (alog4, 2026-12-25.)
- [ ] **K16.** `screen_text.py --gif FILE --frames LIST` reads frames of a committed GIF,
  and `--expect FILE --diff` compares a frame with expected text. (alog4, 2026-12-25.)
- [ ] **K17.** `readme_image.py sources --write` rewrites the showcase's source blocks;
  `measure` without `--build` read a stale build in the main tree at a merge and gave a
  109 KB drift (see K61). (alog4, 2026-12-25.)
- [ ] **K18.** `screenshots.py --resample FRAMESDIR` rebuilds the GIF from kept frames at
  new intervals without a boot, printing bytes and frames; the tool removes its
  `/tmp/vtr-shots-*` directory unless `--keep-frames` (one was 908 MB, 31 were left);
  `screen_text.py --redact-lan` with `live_net.py`'s ranges; a recorder that keeps the GIF
  under its cap whatever the run's length. (12g live-net, 2026-12-25.)

- [ ] **K61.** `readme_image.py measure --check` without `--build` refuses an image older
  than HEAD, or says its age: one six hours old gave a drift that no commit had. (From the
  usage-cpus self-review, 2026-12-24.)
- [ ] **K60.** `readme_image.py measure --check` says which part of a drift the merge base
  has already: of 4,560 bytes, 48 were the branch's. (From the protocol-list self-review,
  2026-12-24.)
- [ ] **K13.** `screenshots.py --audit DIR`: list a capture's warning and error lines (by
  the event log's colours or prefixes) before it is committed; and refuse for a missing
  aioquic only when the run's traffic has HTTP/3 steps. (From the 12g dashboard
  self-review, 2026-12-24.)
  - [x] The aioquic refusal: `screenshots.py`'s `http3_interpreter` looks for aioquic's
    Python only when the traffic has an HTTP/3 step and refuses then without one
    (`test_screenshots.py`'s `AioquicTest`, 3 mutations killed).
  - [ ] `--audit DIR` is not written. It reads the GIF's frames too, not only the console:
    W or E rows, and a frame off the text grid's palette (a firmware picture). (From the
    12g close-(i) self-review, 2026-12-24.)

- [ ] **K1.** `readme_image.py resolve`: settle a merge conflict in its generated blocks
  only (take either side, then `measure --build`, and stage), as `plan.py resolve` does
  for `PLAN.md`. (From the frame-classes self-review, 2026-12-16; also tools batch 5,
  2026-12-15: a whole-file `--theirs` on the showcase dropped a hand-written line; 12g
  (i4) and 0114 step 2, 2026-12-17.)
- [ ] **K2.** `readme_image.py measure --diff` and `--check` tell the branch's own drift
  (to rewrite with `measure`) from drift already on main. (From the 12g (e) TCP leases
  self-review, 2026-12-17; also 11b unfinished-status, 2026-12-21.)
- [ ] **K3.** `readme_image.py measure --build --write` rewrites the numbers and checks
  them in one command. (From the 12g https shared-pool and NTP loose-ends self-reviews,
  2026-12-16.)
- [ ] **K4.** `readme_image.py measure` warns when the "other" row grows. (From the
  web::h3 batch self-review, 2026-12-22.)
- [ ] **K5.** Code instantiated in the application's own object (about 9 KB of templates
  in `hello.cpp`'s object: std:: algorithms, formatting; 1.6 KB from web-host's
  `host.cpp`) placed by the symbol's namespace rather than left in Other; an object with
  no library to name needs a rule by symbol. (From tools batch 4, 2026-12-15; also the
  hello-web README item, 2026-12-15.)
- [ ] **K6.** A read-only `readme_image.py embedded-file` comparison taking an EFI path,
  an expected source file and optional payload delimiters: the source's bytes and digest,
  an exact embedded match, an identified older payload's bytes and first difference; it
  fails without an exact match. (From the error-page keepalive self-review, 2026-12-19:
  it would have found the stale ARM dashboard before its failed boot.)
- [ ] **K7.** `readme_image.py sources` names both differing lines. (From the live log
  self-review, 2026-12-18.)
- [ ] **K8.** A check that hello-web's README line count matches `hello.cpp`. (From the
  12g dashboard self-review, 2026-12-17.)
- [ ] **K9.** Rename `tools/readme_image.py` to a name for what it now checks (the
  showcase), in an upkeep pass. (From the showcase self-review,
  2026-12-16.)
- [ ] **K10.** `tools/screenshots/screenshots.py --keep DIR`: keep a run's logs and
  screendumps. (From the 12g screenshots self-review, 2026-12-15.)
- [ ] **K11.** A stand-in test of `screenshots.py`'s whole run, so a route change that
  breaks its traffic fails a test. (From the dashboard screenshot self-review,
  2026-12-18.)
- [ ] **K12.** `screenshots.py --dashboard-only --hold S` boots the image and keeps it up
  for probing. (From the dashboard screenshot self-review, 2026-12-18.)
- [ ] **K13.** A per-frame report of a GIF trial (bytes a frame, what changed in it) with
  the budget projected, so a held page's cost is known before a second trial; and
  `make_site_test --docs DIR` over a trial's frames, with `make_site.py` reading the lane
  count and the QR corner from the console's `display:` line instead of copies. (12g j
  extras, 2026-12-26: five GIF trials, a reader fixed after the locked retake.)
- [ ] **K14.** A theme-recipe trial script: each recipe's least differences under the
  four visions and its contrasts, without a probe per guess. (12g j extras, 2026-12-26.)

Done:

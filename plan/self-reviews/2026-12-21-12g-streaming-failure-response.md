# Self-review: 12g (b) streaming kind's failure_response

- Date 2026-12-21; plan item 12g (b) "the streaming kind keeps the bare 500"; branch
  `worktree-agent-a182acfb7fd8ba8ff`; merged as 624766fd (deps clean, pushed).

## Lessons that change a rule, brief or tool

1. **Pay-for-use: write the `if constexpr` split first, at the call site.** My first shape
   routed every handler through a new `stream_failed` wrapper; footprint showed +66/+90
   bytes in a program without the page, and I redesigned (one extra build, one extra
   mutation rerun). Rule candidate (`code.md`): a hook that only some handlers have is
   chosen with `if constexpr` in the caller, so a handler without it compiles the old
   statements unchanged; a wrapper "that inlines to the old code" does not on GCC -Og.
2. **Footprint diff before mutation entries.** I ran mutations, then footprint, then
   rewrote 10 entries for the moved lines and ran them again (~20 min wasted). The worker
   file already orders it ("footprint at its first build, before tests or mutation
   entries"); I skipped it. No change needed, only compliance.
3. **asan has no `http_frames*` tests:** a `check.py test` list taken from
   `check.py list --exact` fails at once on linux-asan. Tool idea: `check.py test
   --component http,http2,web -p PRESET` that drops tests the preset does not register
   (and the footprint ones), instead of a hand-built list per preset.
4. **The brief named `http2_awaited_test`** for the HTTP/2 case; the streaming kind lives
   in `http2_streaming_test`. A brief that names a test file should say "or the file
   for that kind".

## Checks: enough once per batch vs. redundant here

Needed once per change set (a batch of several such items would share each run):
- `check.py gate http,http2` (lint, tidy, deps, 3-preset tests, release, freestanding).
  It already runs the components' full lists on gcc/clang/asan, so my separate
  three-preset full-list runs of http/http2 were **redundant**; only web's list (test-only
  change, no web gate) added anything, and one preset would have done.
- Footprint: the two `footprint.py diff` targets (one program with the feature, one
  without) are the evidence; the 29+26 footprint gate tests were **redundant** for this
  change once the without-feature diff read +0 — once per batch is enough.
- `readme_image.py measure`: once per batch, at the end (any http change moves it).
- QEMU (`hello_web_qemu`, `m1_uefi` on 1core): no image-specific code changed; the twin
  and Linux runs covered the path. Once per batch, not per item.
- Mutations: per item (they prove each new test); but run them once, after the code
  shape is final (lesson 2), not twice.
- `hello_web_twin`/`_linux`/`events_twin` on two compilers: one compiler per item, both
  once per batch.

Estimate: of ~75 min of checks here, ~45 min (second mutation pass, http/http2 full
lists, 55 footprint tests, QEMU) would be shared or dropped in a batch.

## Recommendations
- rule (`code.md`): lesson 1.
- script (`check.py`): lesson 3's `--component` selection per preset.
- prompt/brief: name the kind's test file, not one file (lesson 4).
- agent file: say gate already covers the components' full lists on its presets; don't
  rerun them by hand.

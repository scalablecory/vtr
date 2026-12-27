# Self-review: 12g T3 and T9, the full exception experience on VM images

- **Date:** 2026-12-27. **Task:** the ten-item batch "the full exception experience on VM
  images" (`VTR_ASYNC_FRAMES`, names in every VM image, `/fail` with the whole chain).
  **Plan item:** phase 12g T3 and T9 (`plan/phase-12g-showcase.md`); T9 ticked, T3's
  parts ticked with five open sub-items (standing byte-identity gate, the M6 regression,
  the microcontrollers measured with the option on, the boundary's attach redundant with
  the option on, four entries that need windows-clang).
- **Branch:** `worktree-agent-aeb662937c2ea8f30`, aacce9850, merged as beba29e41.
- **The lead's notes:** the intent review said "serves" after one change, made before the
  merge: the CMake default had turned the option on for every hosted Linux configure, and
  is now off there and on through the Linux presets (aacce9850). The third merge of main
  was aborted on the lead's word: main's `test_words.py` failed here and the lead merges
  main itself.

## Process

- **The cost per await came last; it should have come first.** The plan's own estimate
  (decision 0107's Consequences: 5 to 8 instructions per leaf await, 18 to 20 per task
  await, about 8 more with the site) was a probe's, at -O2, of the bookkeeping alone. I
  built the enter and leave, the site and the walks, and only at the lead's quiet window
  measured `create+await+destroy` at 81.1 instructions against 48.1 off: 33 more. The
  breakdown (the parent's re-enter in `await_resume` about 9, the init of `outer` and
  `site` about 2, the noinline `vtr_async_await` call 5, the leaf's compare and store 6)
  then showed where the cut could be, and `async_enter_left` took it to 77.1. Measured
  on a first build of items 1 and 2 alone, before the site, the number would have shown
  that the site's out-of-line call costs as much as the whole of the plan's leaf budget.
  Would it have changed the design? The site's call, probably not: the cheap forms were
  refused for good reasons (a label as value stops inlining; a return address there is
  the resume's caller; no inline assembly in portable code). The hand-over at the await
  (the fold, 82.1) would not have been tried. And the default would have been argued
  from the number: a 1.9x await on a library's hot path is exactly what pay-for-use
  forbids in a build nobody opted into, which is item (b) below.
- **The hosted default.** The plan said "on in the Linux development presets"; I wrote
  `elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux") ON` in `cmake/vtr.cmake`, which is every
  Linux configure, a library shipped alone included. I read "development presets" as
  "Linux" because the presets were the only Linux builds I ran. The intent review found
  it; no check here would have, since every test configures through a preset. What
  would have: reading the plan's sentence against the option's line, as `plan/rules.md`
  asks of a tick, before ticking; and the first `cmake -S . -B x` without a preset, which
  is what a user of one library does. The fix also showed that `tools/cmake_tests.py`
  followed only the first preset of an `inherits` list, so a preset-set option was
  invisible to check-spec.
- **The components' cost outputs** (the lead counted twelve; my commits are eleven).
  executor, dhcp, dhcp6, dns, mdns, sdio, spi-nor, partition, fat, exfat and drive print
  frame bytes or sizes in `*_runs` examples, `.out` files and size tables; the header grew
  16 bytes and every coroutine's frame with it, so each one's expected output moved.
  Neither the brief nor the plan foresaw it, and I found them only in the closing gate's
  sizes step, after the 31-minute gate. What would have shown them at the first build of
  item 1: the agent file's rule that "a public class that gets a data member runs the
  component's `*_runs` examples in the same commit" applied tree-wide, since `async_frame`
  is in every coroutine: `grep -l "frame" $(git ls-files '*.out')` or
  `check.py test --like _runs` on linux-gcc and linux-clang right after the header
  changed. That is a few minutes against eleven commits made at the close.
- **Main's failures.** guides_virtio_qemu failed on kvm-x86_64; I took it for flakiness,
  then ran it at main, and only then read the cause (`virtio::pci_transport::find` reads
  the upper half of a 64-bit BAR as a BAR of its own). website_curves_test failed at
  main too. test_words (main's, a font-dependent line) failed the merge's commit checks.
  Each took 10 to 30 minutes, most of it in deciding whether it was mine. A run of the
  kvm-x86_64 test list and the website tests at main before the first item, which the
  agent file asks for ("a failure there is main's"), would have settled the first two
  before my code existed; I ran it for hello-web and web-app only.
- **Testing order otherwise.** The QEMU chain test (`coro_exceptions_qemu`) failed on
  kvm-x86_64 at the closing mutation pass's baseline, though the option had been on
  there for hours: it was not in any list I ran per item, because it lives in the root
  `CMakeLists.txt`, not in coro's or throw-trace's. `check.py list --users coro` would
  have named it.

## Inefficiency

- The closing gate took about 31 minutes and failed in two steps (throw-trace's asan
  example, the sizes step); the rerun of those steps was cheap, but the eleven commits
  between them were not.
- Waiting on main's failures (above), and on the lead's answers about them.
- The commit checks of a merge run every tool test (2 to 4 minutes) and stop at the first
  failure; with `tail -n 3` on its output I saw only "failed: tool-tests" and ran it a
  second time to read the failure. The rule against filtering a check's output was right.

## Rework

- The fold cut, built and measured worse (82.1 against 81.1), reverted.
- `throw_trace_awaited.clang.out` on linux-asan: one line elided with `...` after the
  gate failed there.
- The cost outputs of eleven components, one commit each, at the close.
- `coro_exceptions.cpp`'s chain check and `symbolize.py`'s naming of an awaited site,
  found by the closing mutation pass's baseline.
- Four throw-trace mutation entries moved to option-off presets after they survived with
  the option on: they test the boundary's attach, which the option makes redundant. That
  redundancy is a design gap I should have seen when the walk from the current frame
  landed.
- The hosted default and `preset_of`, after the intent review.

## The work product

- With the option on, the coroutine boundary's attach (`src/awaited.cpp`,
  `vtr_coro_keep_exception`) repeats what the throw's walk recorded. It is cheap but dead
  in those builds; the open sub-item asks to drop it under the option or name its use.
  Worth doing with the M6 work, not alone.
- The cost: 77.1 instructions per create+await+destroy against 48.1, and 11 to 17% on
  the HTTP benchmarks' wall time. The remaining cost is the site's out-of-line call and
  the parent's re-enter; both need either a compiler feature (out of scope) or a
  different record (the site written only when a throw or a panic asks, by walking the
  machine stack). That is M6's question.
- The `async-frames` preset is the right shape: a hidden preset that each Linux preset
  inherits, so a new preset opts in by one word.

## Scripts and tools

- **A "who prints this type's size" finder.** Input: a header or type; output: the `.out`
  files, `USAGE.md` blocks, size tables and `counts.json` rows whose tests link it.
  It would have listed the eleven components at the first build.
- **`check.py list --users`** names a library's users' tests; I did not run it for coro,
  and missed `coro_exceptions_qemu`. A gate of coro could print the users' image tests
  it does not run, as it prints the standalone step's reason.
- `tools/cmake_tests.py` misread multi-parent presets (fixed, aacce9850). Other readers of
  `CMakePresets.json` (`tools/ci/run.py`, `check.py`) should be checked for the same
  first-parent shortcut.
- **A "does this fail at main" runner.** Input: a ctest name and preset; output: pass or
  fail at origin/main from a warm worktree. I did it by hand three times.

## Instructions

- The brief said "on for Linux, the twins, kvm-x86_64, ..." in item 7, while the plan said
  "the Linux development presets". I followed the brief's shorter word. A brief that
  restates a plan line should quote it.
- The brief named the cost tests of coro, executor and http but not the eleven
  components that print frame sizes; neither did the plan. "Library obligations" could
  say that a change to a type every coroutine holds is a tree-wide output change.
- "Run it once before the first item too: a failure there is main's" (the kvm-x86_64 test
  list): I ran it for the images I changed, not for the root `CMakeLists.txt`'s image
  tests. The rule could say "of each image the item links", which includes them.

## Recommendations

- **rule** (`.claude/rules/code.md` or `plan/rules.md`, "Library obligations"): a
  change to a type in every coroutine frame (`async_frame`, a promise base) runs every
  `*_runs` example and size table on linux-gcc and linux-clang at its first build.
- **rule** (agent file, "Designing the change"): an option a CMake default turns on is
  configured once without a preset, and the plan's sentence on where it is on is quoted
  beside the line that sets it.
- **rule** (agent file): measure a hot-path cost after the first item that adds to it,
  before the next item adds more.
- **script**: the size-output finder and the "at main" runner above.
- **prompt** (lead's briefs): quote the plan's line for each default, do not restate it.
- **code**: check the other readers of `CMakePresets.json` for the first-parent shortcut
  that `cmake_tests.py` had.

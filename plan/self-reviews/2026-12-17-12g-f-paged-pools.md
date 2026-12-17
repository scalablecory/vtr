# Self-review: 12g (f), the hosts' and examples' pools paged; TLS slots from the heap

- Date: 2026-12-17
- Task: plan/phase-12g-showcase.md, "Pools draw pages on demand", item (f) and the open
  sub-items of (d) and (e); decision 0113 items 7, 13 and 14; mid-task: the shared TCP
  pool helper, the single record form, the TLS slots from the heap
- Branch: worktree-agent-a606cff5c0a0430ef, final commit af03f55d; merged on main as
  150e71d9
- Lead's merge notes: merged clean, pushing after the checks; asked which named test
  pulled in the whole linux-clang tree (answer under Inefficiency).

## Process

- I converted every pool, then built. The Pi twins share the image's pools
  (`rpi_app.hpp`), so converting that one file broke all 49 `m1_sim_rpi*` tests through
  the harness's `starve()` (a paged pool grows instead of emptying). A grep of the twins
  for `available()` and `starve` before converting a composition the twin shares would
  have found it at design time, before a 175 s build and a 15-minute twin run.
- The footprint diffs ran twice (4 images each, about 10 minutes a run): once before
  merging main and once after, because main had moved and the first diff mixed the other
  worker's arena changes into the symbols. Merging main before the first footprint run
  would have saved one run.
- The TLS-slot change came mid-task, after the pool conversion was uncommitted and
  unbuilt. Committing the conversion first (after its tests) would have kept the two
  units separable; they ended in one commit (9b490c74).
- Testing order was right where it was cheap: the new twin case and the netstack case each
  ran alone before their mutation entries, and the mutants ran right after.

## Inefficiency

- **The whole linux-clang tree from a named list.** The hosted batch built 1,662 steps in
  719 s; linux-gcc's built 1,653 in 412 s. `check.py test X --plan` shows the cause:
  `m1_linux_sockets`, `m1_linux_tap`, `m1_linux_sockets_https` and `m1_linux_tap_https`
  each plan "624 steps (the whole tree)". They are plain `add_test` calls in
  `examples/web-app/cmake/linux.cmake` with no `build-target:` label (the
  `_vtr_build_target` helper in `cmake/vtr.cmake`); `interop_linux_*` there have the same
  gap. Every other test in the batch named its target (2 to 33 steps).
- **`m1_sim_https` read as "1 test(s)".** `check.py test m1_sim_https` runs the ctest
  entry of that exact name, one of ten the twin registers; I took it for the whole suite,
  ran the binary directly to check (80 s), and got a failure from a Pi-only case that the
  virtio twin's ctest list leaves out. `check.py test --like m1_sim_https` was the
  command.
- **`insn.py --by-function --base`** prints the current binary's top functions, not the
  change per function; I ran each binary alone and diffed the two lists with an inline
  Python script to attribute the SYN's +208.5 instructions.
- **The hook blocked two commands** that redirected into `$D/...` (a variable naming the
  scratchpad); rewritten with literal paths.
- I started a wait loop on `pgrep -f`, which this agent's rules forbid, and stopped it.
- One `hello_web_qemu` timeout on qemu-aarch64 (120 s, no output in the log) cost a rerun
  (passed in 21.6 s at a load of 7.5).

## Rework

- **Pi twins** (above): cause, a composition shared by an image and its twin was converted
  without reading what the twin's harness does with its pools. Fix: a page-source
  parameter on `rpi::composition`, a refusing `twin_pages`, a snapshot of buffers leased,
  `/stats`' exact gauges only for fixed pools.
- **`hello_web_linux`**: the Linux host's exit line printed the pool's `count()` as a
  total; a paged pool of 16 KiB buffers has 1 at exit. Cause: I grepped for users of
  `count()` in C++ but not for output lines that a Python test parses.
- **The bound in `hello_linux_test.py`**: I first wrote `peak + H2_BUFFERS_PER_CONNECTION`
  with no basis, then ran the test, read N = 4 and bounded it by
  `H2_BUFFERS_PER_CONNECTION` from the curl load's shape. The first version should not
  have been written before the run.
- **A `requires` expression in non-template code** (twin.hpp's `starve`, scenarios.cpp)
  would not compile for boards without the member; moved into a variable template and a
  template helper before the build.
- **`m1_sim_https` direct run** (above): a false alarm from a case its ctest list
  excludes.

## The work product

- **TLS slots on the arena memory's heap** couple `https_server` to `serve()`'s
  `arena_memory`: the slot uses `memory_->take`, so `memory_` must be set before the
  first admission, which `serve()` guarantees but nothing else checks. A slot is about
  30 KiB, so it is a run from the page source on every admission and goes back when the
  connection closes; a spare slot (as the arenas keep a page) would save a page-heap round
  trip per TLS connection. Worth measuring with a handshake benchmark before changing.
- **Small pools.** A used pool of 128-byte buffers keeps a 64 KiB slab and a 4 KiB record
  page where it had 1 KiB: four services in hello_web pay 68 KiB each once used. A slab
  sized to the stride (a page for small strides) is the fix; it is an open sub-item and
  worth doing with (g), which revisits slabs for object pools.
- **The twin's snapshot** now counts buffers leased for every board, which is the right
  quantity for "nothing leaked" and also what a fixed pool's `available()` was standing
  in for; no board lost a check.
- **`rpi::composition<Host, Extra, Pages>`**: a third parameter only the twin sets. Item
  (h)'s `sim::faulty_allocator` should replace `twin_pages` and reach the other boards'
  twins, which still keep fixed pools of their own.
- **The paged pool's members** are still 2,152 bytes in hello_web on kvm-x86_64, against
  0113's 600. `take_record` (524) and `take_slab` (583) are the candidates; not worth
  more time before (g) settles the slab shape.

## Scripts and tools

- **`insn.py --by-function K --base OTHER` with a per-function delta**: print, for each
  function in either binary's top K, base, now and the change, sorted by the change. It
  would have replaced two runs and an inline script.
- **`check.py test --plan` warning**: when a named test plans the whole tree, say so
  before building ("m1_linux_sockets: no build-target label, the whole tree"), or refuse
  without `--whole-tree`. Saved 12 minutes on clang and 7 on gcc here.
- **`ci.sh deps` check**: a script test (`add_test` whose command is Python) with neither
  a `build-target:` nor a `build-nothing` label fails. The rule in
  `.claude/rules/cmake.md` ("Test labels") is advice for such tests today; only
  `build-nothing` is checked.
- **`check.py test NAME`** where NAME is also the prefix of other registered tests: print
  "also registered: NAME_loss, NAME_budget, ... (--like NAME runs them)".
- **A page-heap gauge in the images** (chunks and pages in use), printed in `/stats`:
  committed memory before and after was computed from strides here because the image
  reports none.

## Instructions

- The brief said "Run `hello_web_twin`, `hello_web_memory`, `m1_sim*`": `m1_sim*` reads as
  a glob, which `check.py test` does not take; `--like m1_sim` is the form. A brief could
  name it.
- `.claude/rules/cmake.md`, "Test labels": "A script test with known build prerequisites
  ... declares `build-target:<target>` labels" is not true of `linux.cmake`'s M1 and
  interop tests, and nothing checks it.
- The agent file's "Before changing what a library outputs ... grep the compositions'
  tests for the old output" covers libraries; the host's exit line is a host's output
  read by a Python test in another directory. The line could say "a library's or a
  host's output".

## Recommendations

- code: give `m1_linux_*` and `interop_linux_*` in `examples/web-app/cmake/linux.cmake`
  their `build-target:` labels (`web_app_linux`, `web_app_tap_test`, `web_app_tap`).
- script: `ci.sh deps` fails a Python `add_test` with no `build-target:` or
  `build-nothing` label.
- script: `insn.py --by-function --base` prints per-function deltas.
- script: `check.py test` warns when a named test plans the whole tree, and when the name
  is a prefix of other registered tests.
- code: a page-heap gauge (chunks, pages in use) in the images' `/stats`, so committed
  memory is measured, not computed.
- code: size a paged pool's slab to its stride for small strides (the open sub-item).
- agent: "before changing what a library or host prints, grep the Python tests for the
  line's text".
- prompt: write `--like m1_sim` rather than `m1_sim*` in briefs.

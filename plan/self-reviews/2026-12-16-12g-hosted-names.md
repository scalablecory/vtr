# Self-review: 12g, the Linux process and the twin name a coroutine's frames (route C)

## 1. Header

- Date: 2026-12-16.
- Task: phase 12g, "The Linux process and the twin name a coroutine's frames". The brief
  offered two routes, (A) a `.symtab` reader and (C) the image's name table appended
  after the link. I compared them and sent a plan; the lead accepted (C).
- Branch: `worktree-agent-ae5c570e1593898f9`, final commit 2d7b4d8f; merge a72ce8cd.
- The lead's notes before the merge:
  - Say in the header comment and the README that strip/objcopy drop the table, and
    test the fallback.
  - Keep -rdynamic.
  - Record the route in decision 0107.
  - After my report: run `hello_web_qemu` on both architectures, because
    `trace_names.py` builds every image's table. My first report left that run out.
  - The merge needed no fixes.

## 2. Process

- **The comparison came first, and it was cheap.** I ran `trace_names.py` through a
  monkeypatched scratch script on main's existing Linux binaries. That gave real
  numbers for the plan (table sizes and 0.5 to 2.5 s per link) before I wrote any code.
- **Probing the live page found the GCC gap early.** I ran `hello_web` and curled
  `/fail` right after the first build. GCC starred only `take`, while Clang starred
  `take` and `ship`. The cause was in `trace_names.py`, not in the reader:
  - GCC names a coroutine's clones by the frame type.
  - llvm-symbolizer shows GCC's ramp's declaring file as `<invalid>`.

  Finding this before writing the twin's checks saved a rewrite of them.
- **Done differently:**
  - Run `hello_web_qemu` on both architectures as soon as `trace_names.py` changed.
    That file feeds every image's table, not only the hosted one. I checked the
    kvm-x86_64 table byte for byte against main's build, and treated that as enough.
    The lead had to ask for the QEMU runs, and they took about 2.5 min.
  - Run the standalone build myself before the gate. Both gates failed only at
    "standalone build", because a standalone configure has no build type, so no `-g`,
    so the append step could not class anything (Unclassable). That cost one gate
    cycle and one `--only standalone` rerun.

## 3. Inefficiency

- **Ending a turn to wait for a background job.** Each time, the harness demanded a
  hand-back. The first time, I handed back the plan as my "report", which ended the run
  and needed a resume. Later waits worked, but I spent turns finding work that would not
  touch a running mutate's oracle sources.
- **The page probe.** Starting `hello_web` failed twice: once on the default HTTPS port
  443, once on a port that was in use. Then the shell-edit hook refused a redirect into
  a `$D` variable. That was about 4 minutes of retries before `curl -o` with literal
  scratchpad paths worked.
- **A grep that flooded my context.** `nm | grep` over the GCC binary matched a symbol
  of over 1 KB and printed 1 MB of output (persisted, but wasted).
- **The first footprint diff ran while the hello-web mutate was idle.** That was fine,
  but by luck: I had not checked which sources the diff's builds share with the
  mutation oracles.

## 4. Rework

- **Three stale `trace_names` mutation entries** (`#21`, `#22`, `#29`): rewriting
  `declaring_files` and `coroutine_base` changed lines that existing entries quote.
  `--only new` reported them as STALE. Cause: I edited quoted code without running
  `--check-spec` straight after.
- **Two INVALID mutants:**
  - A `&& false` inside an `||` chain hit `-Wparentheses`.
  - Removing `page`'s only use hit `-Wunused-variable`.

  Both rules are already in tests.md; I applied them by hand and missed these two.
- **A removed matcher's entry.** The hello-web spec still had an entry for the twin's
  `names_raise` matcher, which my change deleted. Cause: I did not grep the specs for the
  helper I removed.
- **`vtr_trace_names` moved** from `vtr-app.cmake` to `vtr.cmake`. The hal component's
  own test needed it, and a hal CMakeLists including `vtr-app.cmake` looked wrong. I
  should have decided where the helper lives before writing it.
- **The decision Governs line.** It needed `cmake/` rather than file entries, because
  `cmake/README.md` now cites 0107. `ci.sh deps` caught it.
- **The README Verification line I inserted** split another bullet's continuation line.
  I fixed it on a re-read.

## 5. The work product

- **The reader's home.** `appended_names` lives in throw-trace-linux as a header. That
  makes every `vtr_app` Linux and sim build depend on throw-trace-linux, for the include
  path alone. The cleaner shape: `app.hpp` stops including `hosted_symbols.hpp`
  unconditionally, so only TRACES builds need the dependency. Not worth doing now; it
  costs nothing at link (+0 measured).
- **`hosted_symbols` maps once, as a function-local static.** That adds a guard variable
  and an atexit destructor to programs that opt in. That is fine hosted.
- **The offset check.** The twin checks only `take`'s `+0x` against dladdr. An awaited
  frame's address is not checked against its function. `image_symbols` has the same gap.
- **The 4 GiB reach check** in `in_program` is an expected survivor. Its only purpose is
  that a library frame never produces a wrong name. A test would need a table that
  covers a truncated offset, which is artificial.
- **`trace_names.py`'s `<invalid>` fallback** uses the first line's file. It is correct
  for the GCC ramps seen here. I did not find why llvm-symbolizer reports `<invalid>`
  while llvm-dwarfdump reads the file.
- **The GCC short name of `vtr::web::run<...>`** is still wrong. It is filed in the
  plan, not fixed.

## 6. Scripts and tools

- **`tools/probe_page.py BINARY [--path /fail] [--accept text/plain]`**: start a hosted
  web binary on free ports, wait for its serving line, GET the path, stop it, and print
  the page's trace lines. I did this three times by hand.
- **`trace_names.py --dump PROGRAM|TABLE`**: decode an appended or embedded table into
  rows (offset, size, class, name). It would have shown at once which GCC functions were
  unclassed, without llvm-symbolizer one address at a time.
- **`check.py gate` could run the standalone build first,** or have a `--standalone-only`
  preflight. Its failure here came after 60 s of deps and three presets of tests.
- **`check.py list --exact hello-web` printed nothing.** The example is not a component,
  so I fell back to `check.py list hello_web`. A mode that lists an example's or
  directory's tests would help.

## 7. Instructions

- **"When a turn ends while a job runs, say which job..."** This is in the agent file,
  but in this harness ending a turn triggers the hand-back enforcement. The waiting
  guidance does not say how a worker waits without handing back.
- **The rules on tests do not say when an image test must run for a Python tool change.**
  `trace_names.py` is a tool, but it feeds every image. The tools rule could say: "a
  change to an image-builder tool runs the image tests that read its output."
- **The brief's "run the gates of each component you change"** did not say that the
  standalone step needs debug-information-dependent steps to work in an unconfigured
  build type.

## 8. Recommendations

- [rule] tools.md: a change to `tools/image-builder/` runs `hello_web_qemu` (kvm-x86_64
  and qemu-aarch64) before reporting.
- [rule] cmake.md: a post-link step that needs debug information adds `-g` itself; the
  standalone build has no build type.
- [script] `tools/probe_page.py`, as in section 6.
- [script] `trace_names.py --dump`.
- [agent] Say how to wait on a background job without ending the turn (the hand-back
  enforcement).
- [code] `app.hpp` includes `hosted_symbols.hpp` only in TRACES builds, so non-trace
  apps do not depend on throw-trace-linux.
- [rule] tests.md: after removing a test helper, grep the component's `mutations.json`
  for its name.

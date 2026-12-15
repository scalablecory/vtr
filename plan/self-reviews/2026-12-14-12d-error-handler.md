# Self-review: the error handler and the stack trace of a raise (12d, part a)

- Date: 2026-12-14
- Task: hello-web's failing route answered by a standard 500 page with the exception and
  a real stack trace; split by the lead into (a) the handler concept and a Linux machine
  trace, (b) async frames, (c) image symbolization. This review covers (a).
- Plan item: phase 12d, "hello-web gains a route whose handler throws, answered with a
  standard 500 Internal Server Error page ...".
- Branch: `worktree-agent-a4d8f5b5518737296`. Merge: fast-forward to `f0efe8d4`; the
  pay-for-use follow-up is `84b52691` on the same branch.
- Lead's merge notes: merged without conflicts; decisions, docs_check, source_lint, deps
  and compliance passed. The lead then asked me to measure the `raise` hook's cost and to
  confine ENABLE_EXPORTS to apps that opt in. The second had to be fixed; the first is
  recorded as an open sub-item.

## Process

What I would change, knowing the result:

- **Measure the pay-for-use cost while choosing the design, not after the merge.** The
  weak hook in `raise` was picked because "a null test is nearly free". The invariant
  says an unselected feature adds *no* code. Ten minutes with a probe TU, as I finally did
  (`probe.py`: 86 to 120 bytes per instantiation on GCC), would have put the
  `__cxa_throw` alternative in front of the lead before the API set.
- **The same applies to ENABLE_EXPORTS.** I set it on every Linux app in `vtr_app` as a
  convenience. It made hello_web_https's text 1.44 MB instead of 502 KB. I didn't look,
  because the footprint gates only check for symbols, not size. The lead's question found
  it.
- **The order was right**, and I would keep it:
  - first the throw-trace library and its unit test;
  - then http's hook with a unit test;
  - then web's page with `web_error_test`;
  - then the hosts and hello-web;
  - then QEMU.

  Each layer was tested before the next was written.
- **Run `check.py gate` before writing docs, not after.** The first gate run found two
  things a sooner gate would have found. throw-trace had no benchmark (`check_release`
  requires one). Clang turned the deep-route recursion in `web_error_test` into a tail
  call. Both cost a second gate round of about 8 minutes.

## Inefficiency

- **The gate rounds.**
  - Three gates run in sequence took about 12 minutes.
  - The second round, throw-trace and web, took about 8 more.
  - The failures were in steps I could have run alone first: `check_release.py` for
    throw-trace, and `web_error_test -p linux-clang`.
- **Mutation reruns.** The first `--spec` run of throw-trace had five problems:
  - two survivors, whose test had no case where the newest record is another code;
  - one INVALID, a `to` that left `ring_size` unused under -Werror;
  - in web, one INVALID (`return true;` left `as_text` unused) and one survivor;
  - in http, one INVALID (`out` unused).

  All three INVALIDs follow from `.claude/rules/tests.md`'s rule about deleting a
  variable's only use. I knew the rule and still wrote them; `--check --compile` first
  would have caught them in one cheap pass.
- **The pay-for-use measurement** rebuilt hello_web_https twice per preset: header edit,
  build, restore, build. That was about 100 s, cheap. It was confounded, though: the first
  run also picked up the ENABLE_EXPORTS change, so the linux-gcc "base" number mixed two
  effects. I had to rebuild with the hook restored to separate them.
- **Context.** I read the QEMU and gate logs whole only on failure, which was fine.
  `grep "^\["` on `check.py` output was enough on success.

## Rework

- **Stale http mutation entries** (5): my `handler_failed` signature change rewrote lines
  they quote. `--check-spec` caught them, but only after I ran it late, before the
  commit. Cause: I didn't run `--check-spec` right after the rewrite, as the agent file
  says.
- **The twin's trace check.**
  - I expected `vtr::raise<vtr::state_conflict>` in the HTML, but the page escapes `<`. The
    check had to look for `&lt;`.
  - Cause: I forgot my own escaping when writing the check.
- **The hello_web_https and _mdns footprint gates.**
  - I first forbade the page's symbols in them. But they `#include` hello.cpp, whose
    `app_main` passes `error_page`, so they link the page.
  - The gate became a `--require` on hello_web only.
  - Cause: I didn't reread how the variants reuse hello.cpp.
- **web_error_test's shallow-trace check.**
  - I asserted that `/raise` gives no "deeper frames" line. But the server's coroutine and
    executor frames make every trace through http longer than 16 frames.
  - Removed the check. Cause: a wrong assumption about stack depth.
- **The Clang tail call** in `raise_deep` (above). throw_trace_test already had the
  `asm volatile("")` guard; I didn't copy it into the second test.
- **ENABLE_EXPORTS on every Linux app** became an opt-in `TRACE_NAMES` (the lead's
  question). Cause: no size check, and not thinking about what -rdynamic does to a big
  binary.

## The work product

- **The hook's place.**
  - The hook in `raise` is the weak point: 1 to 1.6 KB of code in programs that never
    trace, and no trace for a `throw` that bypasses `raise`.
  - Capturing in `__cxa_throw` would fix both: `--wrap` only in opting-in Linux programs,
    one weak test per image in cxxabi, and `find` matching by the thrown object's address,
    which is simpler and exact.
  - It costs a change to cxxabi, with the no-OS presets' gates.
  - Worth doing if the owner holds to strict pay-for-use; it is recorded as an open
    sub-item with the numbers.
- **`find` matching by kind, code, domain and detail** is a heuristic. Address matching
  (above) would remove the "same raise twice" hazard in the README.
- **The opt-in as a state object** fits the router's existing state search, the way
  `wall_clock` is found, and needed no host changes beyond the `error_page` alias. I would
  keep it.
- **`error_page.cpp`** is about 200 lines and fine.
  - `page::text`'s escaping is a hand switch.
  - web has no other HTML escaper today. If one appears, extract it then.
- **`hosted_symbols` is inline in a header.**
  - It works because only programs that name `error_page` instantiate it.
  - A `.cpp` in web-host common would keep `<dlfcn.h>` and `<cxxabi.h>` out of every
    Linux host TU that includes `app.hpp`. Small; worth doing with part (c).
- **Tests.** `web_error_test` mirrors `web_serve_test`'s run loop, the fourth copy of that
  fixture in web's tests. An extraction into `vtr/web/testing/` is due.

## Scripts and tools

- **`probe.py`** (scratch). It compiles a probe TU with a preset's exact flags, taken
  from `compile_commands.json`. It builds once with the current headers and once with a
  merge-base header first on the include path, then prints `nm -S` sizes of matching
  symbols.
  - Proposed tool: `tools/size/symbol_delta.py --preset P --base REV --header PATH --tu
    probe.cpp --match REGEX`, printing one line per symbol: base, now, delta.
  - It would have answered the pay-for-use question in a minute, at design time.
- **Image size before and after a header change.** I did this by editing, building,
  measuring, restoring and building again by hand.
  - `tools/footprint/footprint.py diff` compares two binaries, but nothing builds the
    base. `measure` covers performance, not size.
  - Proposed: `footprint.py delta TARGET --preset P --base REV`, which builds TARGET at
    REV in a scratch build dir (not the tree) and prints the `llvm-size` and top-symbol
    deltas.
- **Footprint gates check names, not size.** A gate with `--max-text` per binary would
  have caught the -rdynamic growth of 940 KB.
- **`check.py build -p P a,b`** fails in 0.1 s ("FAIL") when given comma-separated
  targets, unlike `check.py test a,b`. The two commands should accept the same syntax.

## Instructions

- **CLAUDE.md's "Strict pay-for-use"** says "an unselected feature adds no code". The
  new-library skill and the brief asked for a footprint gate, which checks symbol names,
  not bytes. A hook that adds bytes but no new symbol passes every gate. The rule needs a
  size check where a shared header changes ("a change to a header every component
  includes records the text delta of one image").
- **The agent file says** "run `mutate.py --check-spec` right after the rewrite". I
  didn't, and paid for it. Nothing reminds you at the moment of the rewrite. A hook or a
  `check.py build` warning, when an edited line is quoted by a spec, would.
- **The lead's brief** described the opt-in as "a host option in 0104's shape" or a state
  type. That was useful. It didn't ask for the cost in programs that don't opt in, which
  is what the invariant requires.

## Recommendations

- [rule] `code.md`, or the pay-for-use invariant: a change to `vtr/core/failure.hpp` or
  another header every library includes records one image's text delta in its commit or
  decision record.
- [script] `tools/size/symbol_delta.py` (a probe TU against a base header) and
  `footprint.py delta TARGET --base REV`, both with one-line-per-symbol output.
- [script] Footprint gates gain `--max-text BYTES`, so -rdynamic-style growth fails a
  gate.
- [script] `check.py build` accepts comma-separated targets as `check.py test` does.
- [skill] `new-library`: run `check_release.py COMPONENT` alone before writing the
  README, since it lists the missing benchmark or other fields in seconds.
- [code] Move throw-trace's capture to `__cxa_throw` (open 12d sub-item), if the owner
  wants zero cost when tracing is unselected and traces of every throw.
- [code] Extract the web tests' run-loop fixture (`web_serve_test`, `web_error_test` and
  two more copies) into `vtr/web/testing/`.
- [prompt] A brief for a feature behind an opt-in asks for the measured cost with the
  option off, not only a footprint gate.

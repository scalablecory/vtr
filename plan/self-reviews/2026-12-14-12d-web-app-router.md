# Self-review: 12d, the web app on the router and the UEFI web host (first sub-item)

- Date: 2026-12-14.
- Task: phase 12d, `web` item, "The web app rewritten on the router and on the UEFI host",
  first sub-item. It covers:
  - the routes on `web::routes`;
  - `platforms/web-host/uefi` as the UEFI entry, with a hook for extra services;
  - web-app's duplicate virtio setup deleted;
  - `examples/web-app/CMakeLists.txt` split per service.
- Branch: `worktree-agent-ae8421473264d32c1`, final commit b3f2505a. The lead merged it
  into main and followed it with 263cb965.
- Lead's merge notes: the merge exposed two things, and the lead fixed both.
  - `compliance.py` did not read ctest names from `.cmake` files, so it lost `m1_uefi`
    once the test moved to `examples/web-app/cmake/uefi.cmake`.
  - Decision 0101's Governs line did not cover `examples/web-app`, which now uses the
    router.

## Process

The order was: read the code, record a baseline, then write in this order:
1. `app.hpp`'s routes;
2. the CMake split;
3. the host's hook;
4. `uefi.cpp` and `uefi_intel.cpp`;
5. the routes twin test;
6. the QEMU tests;
7. the mutation spec;
8. the preset-wide build-test.

Most of it was right the first time: every UEFI image compiled and passed `m1_uefi` on
its first build. What I would change, knowing the result:

1. **Take the footprint baseline before the first edit.** My first baseline build
   (`check.py build -p kvm-x86_64`, about 160 s) ran while I was already editing
   `app.hpp`. It compiled half-edited code and failed on the TLS images. I then had to:
   - put the edit aside in the scratchpad and restore the file from git;
   - rebuild (another 160 s);
   - write the edit back with a full-file Write.
   A baseline taken at the very start, or one read from main's own `build/kvm-x86_64`,
   would have cost nothing.
2. **Run `ci.sh compliance` after a CMake split that moves test definitions.** The brief
   said to run compliance only when a matrix, or a file a matrix cites, changed. A matrix
   cites `m1_uefi` by test name, and I moved that name's definition into a `.cmake` file.
   I did not think of a test name as a "file a matrix cites". The lead found the break at
   merge.
3. **Decide the test for each hook before writing the hook.** The address hook's mutant
   survived the first `m1_uefi` run, which cost a second spec run (about 3 minutes).
   - Why it survived: the responder wakes on any mDNS packet, and the test's own query
     was such a packet. So the hook changed only latency, which nothing measured.
   - Asking "what fails without this hook" while writing it would have led straight to the
     check I added afterwards: the ready line must appear before any query.

## Inefficiency

| Time | What | Bought |
|---|---|---|
| about 160 s | the contaminated baseline build, plus the restore and rewrite | nothing (rework) |
| about 3 min | the second spec run, for the three host-hook entries, after the address-hook mutant survived | needed, but avoidable (see Process 3) |
| about 15 min | `ci.sh build-test --keep-going` on seven presets (318 + 131 + 142 + 214 + 118 + 4 + 6 s) | required by "Done means"; ran once, all green |

`m1_uefi_idle` took 67 s inside that build-test (see "m1_uefi_idle" below). Nothing was
filtered or lost from output: `check.py` and `mutate.py --quiet` kept it short.

## Rework

| What | Cause |
|---|---|
| `app.hpp` set aside and restored around the baseline build | The baseline started after editing began (a missed ordering). |
| Short names (`m`, `e`, `a`, `l`) in `uefi.cpp`, `uefi_intel.cpp` and `peers.cpp`, renamed | `source_lint.py` ran after the first QEMU run, not at the first build, as the agent file says. It cost one rename pass, before the specs, so no entry went stale. |
| `m1_sim_https` moved from `tls.cmake` to `twins.cmake` | `foreign-includes.json` is a ratchet. Two files including `hal/virtio/tests` would have added an entry. I found this when updating the json, not when planning the split. |
| `m1_test.py`'s ready-line check moved before `netns.resolve` | The address-hook mutant survived (Process 3). |
| The lead's `compliance.py` fix (`.cmake` test names) and the 0101 Governs line | Compliance was not run after the split (Process 2). For the Governs line I did not check which decision records govern `examples/web-app` once it named `web`. |

## The work product

### The service-set hook (`<vtr/web_host/uefi.hpp>`)
- `run_services<S>`, with optional `stack_limits`, `address_changed`, `link_changed` and
  `reports_ready`, is small and type-erased. `src/host.cpp` stays non-template: only
  `start<Limits>`'s stack and TCP memory are instantiated per image.
- `web::run<Api>` becoming one service set (`route_services`) made the two paths one.
- What I would change:
  - `machine` exposes the host's pools as `const buffer_pool&` members, only so that
    web-app can report them. A `machine::report(emit)` would keep the pool names in one
    place, but it needs the report helpers, which are web-app's (`report.hpp`). That
    belongs with the mDNS and test-services item, which will want host-side counters
    anyway.
  - `listen_or_panic` turns a bind failure into a panic. That is right for a fresh stack,
    but it changes the old "return 1" path. I documented it in the README; no test
    reaches it.

### The CMake split
- One file per service or board, and `common.cmake` with `web_app_deps`: the three
  parallel items each touch one file.
- The cost is that `twins.cmake` holds both the virtio twin and the TLS twin, a seam set
  by the foreign-include ratchet rather than by service.

### `uefi_intel.cpp`
A temporary copy of the bring-up, 306 lines, of which the host already has about 150. The
Intel item deletes it, so it is not worth sharing now.

### `OPTIONS *` now answers 400
- The router routes a target not starting with '/' through `split_other`.
  `uri::parse_target("*", "OPTIONS")` returns `target_form::asterisk`, `split_other`
  accepts only absolute-form, and the router answers 400.
- RFC 9110 9.3.7 makes `OPTIONS *` a valid request about the server itself. RFC 9112
  3.2.4 restricts asterisk-form to OPTIONS, which `uri::parse_target` already enforces.
- So 400 is a deviation on input, and it is the router's, not `http`'s. The hand-written
  handler's 405 was wrong too.
- Proposed fix in `web` (S):
  - in `router::dispatch`, before `split_other`: a target equal to "*" whose method is
    OPTIONS gets 200 with an `Allow` field listing the table's methods (the
    `write_allow` path, every method bit set), Content-Length 0, and a router_stats
    counter;
  - any other method with "*" stays 400;
  - a `web_test` case each, a fuzz seed (`fuzz/corpus/options_asterisk`), and a mutation
    entry.
- `http` needs nothing: its parser already hands "*" to the handler.

### The router's two gaps, as a `web` item
1. **501 for an unrecognized method** (RFC 9110 15.6.2). In `dispatch`, when
   `matcher::method_id` gives 0xff and the method is not one of RFC 9110 9.3's eight or
   PATCH, answer 501 and count it in a new `router_stats::not_implemented`.
   - Code: about 15 lines, and a static table of nine `string_view`s (well under 200
     bytes).
   - A table that routes a custom method (`route<"BREW", ...>`) keeps it, because
     `method_id` finds it first.
   - Tests: a `web_test` case each for 501, 405 and a custom method's route.
2. **The wall-clock hook.**
   - API: an optional clock state. When the router's `State...` includes a type with
     `std::int64_t unix_time() const`, the router gets a `unix_time()` member
     (`requires`), so `http`'s `Date` detection finds it.
   - The hosts bind it like the fetcher: the Linux host's realtime clock, none on UEFI.
   - Size: about 20 lines in `router.hpp`, nothing for a table without one (pay-for-use:
     a `requires`-gated member).
   - This also closes 12d's open "the Linux host sends no Date field".
3. With both in `web`, `front` shrinks to the request count, which belongs to the
   greeting anyway. `front` then disappears if the count moves into the router's stats:
   `router_stats` could count requests handed in.

Both fit one item (S to M) under the `web` item, with web's README "Not supported" and
the compliance rows for RFC 9110 15.6.2.

### The 10 KB the router costs per image
Measured on `web_app_uefi_e1000e` (`nm -S`), where nothing else changed (+9.7 KB of
text):

| Bytes | What |
|---|---|
| about 5.9 KB | `uri`'s absolute-form parse, which the router reaches only through `split_other` for a target not starting with '/': `parse_authority` (1.6 KB), `parse` (1.3 KB), `parse_target` (1.0 KB), `ipv6_groups` (1.0 KB), `is_ipv6` (0.7 KB), the character table (256 B) |
| about 1.3 KB | the router itself: `dispatch` for a one-route table, `write_allow`, `reason_of`, `write_status` |
| the rest (about 2.5 KB) | inlined into the `http::connection` instantiation over `front` |

- `web_app_uefi` grew 14.1 KB. The 4.4 KB beyond the router is the host's service-set
  code: `listen_or_panic`, `bind_or_panic`, the hooks, the panic strings, `route_services`
  code that was not dropped.
- A cheaper router is worth a small plan item, aimed at the URI parse rather than at the
  router:
  - An origin server must accept absolute-form (RFC 9112 3.2.2) but needs only its path
    and query.
  - A `uri::split_absolute_target` that checks the scheme, skips "//authority" up to the
    next '/', '?' or end, and validates the authority only as far as RFC 9112 asks (no
    IPv6 group parse) would take most of the 5.9 KB away.
  - The full `uri::parse` would remain for the fetcher and a proxy.
  - Gate: a footprint `--forbid "uri::parse_authority"` on `web_app_uefi`.
  - Size of the item: S. Its value: about 6 KB per image, roughly 1.5% of `web_app_uefi`.
    That matters for the GEM, the Pi and constrained boards more than for UEFI.

### `m1_uefi_idle`: why 67 s, and how to get under a minute
- Why:
  - `check_idle` (`m1_test.py`) needs two counter dumps and compares the timers fired
    between them.
  - The image dumps every 30 s from the start of `services::run` (`dump_counters` with
    `report::every`), so the second dump comes 60 s after the app starts.
  - Firmware and boot add about 5 s.
  - The test waits on the dumps by polling the output every 0.5 s.
  - Result: 65 to 67 s. It was the same before this change (the period is unchanged).
- Proposal (S):
  - Make the dump period a constant `dump_period` in one place, 20 s, and have
    `check_idle` read the period from the dumps: each already prints `vtr.uptime_ms`,
    and the difference between two dumps is the window.
  - The window is then 20 s, and the test takes about 45 s, with the claim unchanged:
    one timer wakeup, the dump's, between two dumps.
  - The soak test compares gauges between quiet points and does not depend on 30 s.
  - The GEM kernel image's check expects 30 PHY polls per window. It would derive 20 from
    the same period: `28 <= n <= 31` becomes `period - 2 <= n <= period + 1`.
- Alternative, not recommended: a 10 s period only in the test images. It would change
  what is measured (the shipped image's idleness) and add a variant macro.

## Scripts and tools

- **Baseline footprint from main's build.** I built kvm-x86_64 images twice to get
  "before" sizes. A `tools/footprint/sizes.py --preset P TARGET...` printing text, data,
  bss and `.efi` size per image (one line each) would have replaced an ad hoc
  `find | llvm-size` loop that I ran three times. With `--against main`, built in a
  scratch tree, it would give the before and after in one table.
- **`tools/footprint/attribute.py IMAGE --namespaces uri,web,...`**, bytes per namespace
  from `nm -S`. I wrote a Python one-liner for the router's 10 KB question; the gate tool
  already knows namespaces from the registry.
- **`compliance.py check` reading `.cmake` files** (the lead fixed it).
  `tools/cmake_tests.py` already followed `include()`, which is why `ci.sh deps` passed
  while compliance would not have. A test in `tools/tests/` that both tools resolve the
  same ctest names would keep them in step.
- **`mutate.py`**: the spec's QEMU entries rebuilt the kvm image for each mutant (about
  60 s each). Nothing to fix; it was what the rule asks.

## Instructions

- The vtr-worker file: "`tools/ci.sh compliance` only when your branch or the merge
  changed a matrix (`research/protocols/compliance/`), a file one cites (grep the
  matrices for its path), or text that cites a decision record". A matrix also cites
  ctest names, and a CMake split moves their definitions. The line should add: "or moved
  the definition of a test a matrix names (grep the matrices for the test names your
  CMake change moves)".
- The brief said "Done means ... `ci.sh deps` passes". It did, but deps does not run
  `compliance.py`, so "done" was met with a broken compliance stage. A split of a CMake
  file that defines tests is the case to name in the merge-worker skill's brief template.
- `.claude/rules/compositions.md` says "A new build is a row there in the same commit".
  It had no line on where a moved build's tests are cited from. That is the same gap as
  above, from the composition side.
- Decision records: nothing told me to check which records' Governs lines cover a
  directory that newly uses a library. `decisions.py check` passed because nothing cited
  0101 from `examples/web-app`'s files. The lead added the line by judgement.

## Recommendations

- [rule] vtr-worker agent file: run `ci.sh compliance` when a change moves the CMake
  definition of a test that a matrix names, not only when a cited file changes.
- [script] `tools/footprint/sizes.py --preset P [--against REF] TARGET...`: before and
  after sizes in one table.
- [script] `tools/footprint/attribute.py IMAGE`: text bytes per registry namespace.
- [script] a test that `compliance.py` and `cmake_tests.py` resolve the same set of ctest
  names.
- [code] `web`: 200 for `OPTIONS *`, with `Allow` (RFC 9110 9.3.7); now 400.
- [code] `web`: 501 for an unrecognized method, and an optional clock state for `Date`;
  then remove web-app's `front`.
- [code] `uri`: a light absolute-form splitter for the router (about 6 KB per image),
  with a footprint gate forbidding `uri::parse_authority` in `web_app_uefi`.
- [code] web-app: a 20 s `dump_period`, with `check_idle` deriving its window from the
  dumps' uptime, so `m1_uefi_idle` runs in about 45 s.
- [prompt] For a worker that edits a file while a baseline build of the same tree runs:
  take the baseline first, or read it from main's build directory.

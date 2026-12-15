# Upkeep

Standing work on the repository itself: file sizes, README structure, search and tool
speed. It belongs to no phase and gates no milestone (the owner, 2026-12-13; these items
were a section of phase 12 before). An item is done in a commit of its own, beside
whatever phase is open, when the files it touches are quiet. Ticked items stay as the
record.

## Navigability (review 2026-12-11)

From `plan/reviews/2026-12-11-navigability.md` (ad-hoc branch `nav-review`, merged
7b194d2b). These are the eight recommendations, in the review's order of value for effort.
Placed by Claude under the delegation, 2026-12-11.

- [x] A `.ignore` that excludes `**/fuzz/*corpus*/` and `build/`, so that corpus entries
      (9,590 of about 11,100 tracked files) leave searches and globs (finding 2). Done
      2026-12-11: `rg -l Content-Length` finds 44 files instead of 97, and `rg --files`
      lists 1,496. Git and the fuzz tools don't read `.ignore`.
- [x] `tools/check.py list` without a configure. Print components, headers and test
      cases from the source tree at once, and take test names from the `CMakeLists.txt`
      files or a cached list. Configure only to build or run. In a fresh worktree, `list
      tcp` took 180.6 s, all of it configure (finding 3). Also measure `git cow add`'s two
      minutes and shorten them if the cause is ours. Done 2026-12-11: `list` never
      configures; without a tree configured here it reads the names from the CMake files
      (`tools/cmake_tests.py`, which runs `cmake/vtr.cmake`'s own functions with the
      preset's variables). The names and their order equal ctest's in all nine presets
      configured (`--self-test`, in `ci.sh deps`), and `list` printed the same lines as
      before for tcp, "zero window", http, uring, retransmit, sack and everything. In a
      fresh worktree `list tcp` took 7.3 s at load 65, against 109.8 s (107.5 s of
      configure) at load 50. `git cow add` (the external `~/.cargo/bin/git-cow`, not in
      this repository) took 45 to 90 s here: its time goes to reflink-copying files one
      by one, the 9,589 fuzz corpus files (9 to 22 s) and the extra checkout's `build/`
      (90,000 files, 11 GB apparent: 39 s, of which `build/standalone` 12 s and
      `build/fuzz-campaigns` 9 s), and to `git update-index --refresh` re-hashing every
      copied file (5 to 15 s; 0.2 s with `core.checkStat=minimal`). Nothing tracked
      causes it, so nothing was changed; pruning stale build output in the main checkout
      and `git config core.checkStat minimal` are the owner's to choose.
- [ ] Split the outliers along the seams they already mark (finding 1). Each split is a
      pure move: no behaviour change, the same tests passing, in a commit of its own.
  - [x] `tcp_test.cpp` (5,101 lines), by its section comments, as one target built from
        several sources: eight section files (ff0a9963).
  - [x] `ipv6_test.cpp` (4,985) and `ipv4_test.cpp` (3,571): section files (d55c0deb).
  - [x] `tcp.cpp` into input, output, timers and recovery, with `next_output` and
        `process_ack` cut into named steps (d5375ee6).
  - [x] `stack_ipv6.cpp` by protocol (1eeacada) and `http2/src/connection.cpp` into
        receive, headers and send (187fc336).
  - [x] `examples/web-app/sim.cpp` into `examples/web-app/sim/` (14a90d6b).
  - [ ] `class stack` in `net/stack.hpp`, and `mdns/responder.hpp`, `http/pipeline.hpp`
        and `virtio/net.hpp`: carried by phase 13h (D7).
  - [ ] `exfat.hpp` and `fat.hpp`: carried by phase 13h (D3).
- [ ] A `## Files` section in the README template, one line per file saying what lives
      there. It is required by the release check (`check_release.py`) for components with
      more than three source files (about 30 today), and added to each of them (finding
      4). Partial, 2026-12-11: the template (`new-library` skill) and the check are in
      (headers plus `src/` files over three; each file named by its path); the section is
      written for allocators, color, core, coro, cortex_m, executor, ip, random, riscv,
      robust, simulation, timebase, uefi and x86_64. Open: the components other branches
      were editing, on the check's `FILES_PENDING` list: aarch64, aarch64-kernel,
      aarch64-uefi, arm, async-io, bcm2835, block, cadence, crypto, devicetree, e1000,
      exfat, fat, gpsdo, http, http2, mdns, mps2-an505, netstack, ntp, nvme, oscillator,
      partition, quic, riscv32-virt, stability, tcp, tls, uefi-common, uring, virtio, x509
      and x86_64-uefi (those at or under the threshold today are listed so that files
      added on those branches do not fail CI). Write each one's section and take it off
      the list. 2026-12-13 (phase 13h, D17): written for all but `aarch64-kernel`,
      `async-io` and `bcm2835`, which are what the list still holds; the rest is
      carried by D17.
- [x] A size rule in `plan/rules.md`: lint warns on a source file over 1,000 lines, a test
      file over 1,500, and a function over 150. Exceptions are recorded in a list, so the
      outliers stop growing (finding 1). Done 2026-12-11: `tools/size/size_check.py`
      (a brace-matching scan, no compile database, about 2 s of CPU for the tree), run by
      `lint` on the files it lints as `[warn]` lines, never a failure;
      `tools/size/exceptions.json` holds 29 outliers (18 files, 11 functions), so lint is
      quiet today.
- [ ] Each component README opens with a short summary and a feature list instead of one
      long sentence (`tcp/README.md`'s is about 130 words). Update the `new-library`
      template to match (finding 5). Partial, 2026-12-11: the template, and the fourteen
      READMEs that got a `## Files` section (above). Open: the rest, the pending list's
      components first (`tcp` among them).
- [x] Shorter always-loaded documents (finding 7):
  - move per-target toolchain detail (Cortex-M, RV32, the arm64 kernel boards, the
    namespace lab) out of `CLAUDE.md` into a `toolchains` skill or
    `design/toolchains.md`, leaving a pointer;
  - cut `PLAN.md` status rows back to one short sentence, with the detail in
    `plan/history.md`;
  - add an index to `plan/reviews/` with each report's open-finding count.

  Done 2026-12-11: `design/toolchains.md` holds AArch64 UEFI, the kernel boards and
  QEMU 11, Cortex-M, RV32 and the namespace lab by hand; `CLAUDE.md` keeps the host
  compilers, the x86-64 UEFI build and a pointer per block (22,633 bytes to 20,142).
  The status rows are one sentence, their detail in `plan/history.md` ("Status-row
  details"). `plan/reviews/README.md` indexes the reports with open counts and how they
  were counted.
- [x] The four directories whose include path differs (`async-io` to `vtr/io/`,
      `executor` to `vtr/exec/`, `simulation` to `vtr/sim/`, `netstack` to `vtr/net/`),
      and the namespaces that differ (finding 6). Write a decision record: rename, or keep
      the names and list the mapping in `libraries/README.md`. Renaming touches published
      target names and every include, so keeping them is the likely outcome. Done
      2026-12-11: decision 0062 (proposed, decided by Claude under the delegation) keeps
      them; `libraries/README.md`'s "Names that differ" maps directory, target, include
      path and namespace for the sixteen components that differ.

## Upkeep passes

One row per pass (the `upkeep` skill, step 4): the tree scanned and each scan's count.
The trend says whether the tree drifts. Size: failures / files and functions excepted.
Lint: failures / ratchet items (`history`, `type-comment`, `short-name`, the rest).
Coverage: the `all` row (types, functions, one-line). Release: ratchet entries
(`names-line`, `headings`, `test-files`, `config-valid`, `known`). Compliance: problems;
met / partial / unmet / untested / deviation rows. Gaps: `partial:` or `untested` lines
under a ticked item. Worktrees: listed / branches merged into main of all branches.

| Date | Tree | Size | Lint | Coverage | deps | Decisions | Compliance | Release | Gaps | Ad-hoc | Worktrees |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 2026-12-14 | 08e09f0f | 0 / 16+16 | 0 / 298, 292, 693, 81 | 53%, 51%, 26% | 0 | 0 failures, 53 of 93 proposed | 0; 1322 / 28 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 1 (phase 12's P12S-36, an accepted untestable defence) | 10 listed, 3 with worktrees | 26 / 83 of 100 |

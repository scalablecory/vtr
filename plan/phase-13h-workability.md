# Phase 13h: agent workability

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

The findings of the agent-workability review
([plan/reviews/2026-12-13-agent-workability/](reviews/2026-12-13-agent-workability/README.md),
AW-1 to AW-44), as work items. The item ids are those of the review's backlog
([chapter 12](reviews/2026-12-13-agent-workability/12-recommendations.md)). Each item
there names its findings and its size; the details are there, not repeated here.

Added on 2026-12-13 at the owner's request ("update the plan to address all of its
findings as the next items"). It is part of M18, the rest of the libraries
(`plan/milestones.md`, "The milestones after M4"; until 2026-12-17 it shared M5's second
lane with 13f). Item A5's open correctness questions on driver barriers and the ECM
deadline moved to 13f (M8) on 2026-12-17, because they touch its drivers and come before
the boards work; the `fat_test` finding stays here. Item E5's "at M5" meant the M5 of
2026-12-13, everything but hardware and clouds, which is now M18's close.

## Approvals

The owner's request schedules every item, including the instruction restructure
(C1, C2) and the header changes to preview libraries (D3 to D9), which the review left
for the owner to approve. Three things stay the owner's own (A4, settling the proposed
decision records; E4, deleting merged branches and stale worktrees; C10's part on the
owner's machine). They moved to phase 15's "The owner's items" (the old M6) at the owner's
direction, 2026-12-13, and came back here on 2026-12-17, when each item that needs the
owner went to its milestone's phase (`plan/rules.md`, "Phases follow the milestones").

- From phase 15, The owner's items:
  - [ ] Approvals (from 13h's "Approvals"):
        - [ ] A4: settle the `proposed` decision records: accept them in bulk, or name the
              ones in doubt.
        - [ ] E4: delete the merged branches and stale worktrees (deletion needs the
              owner's go-ahead).
        - [ ] C10's part on the owner's machine: memory files outside the repository.

## How it fans out

The machine allows two build-heavy agents at once (CLAUDE.md). Most of this phase builds
nothing: documents, comments, rule files, and Python checks over text. Those agents are
not build-heavy, so they run wide; each line below is one `vtr-worker`, and workers in
the same wave own disjoint files. Agents that change code (group D) take the two build
slots in turn. Every worker writes its self-review after merge
(`plan/self-reviews/`).

Each wave's workers branch from main after the previous wave's merges.

### Wave 1: make what is written true (no build, wide)

- [x] A1, A3, A6, A8: the verified... (done: plan/done/phase-13h-workability.md)
- [x] A2: the 81 wrong comments and README... (done: plan/done/phase-13h-workability.md)
- [x] A7: plan items ticked over... (done: plan/done/phase-13h-workability.md)
- [x] D17: the 19 missing `## Files`... (done: plan/done/phase-13h-workability.md)
- [x] D21: re-point the sixteen `rfc9293.md` rows that cite `next_output`. (done: plan/done/phase-13h-workability.md)
      - [ ] The 22 rows of six other TCP matrices that still cite `next_output`
            (rfc3168 8, rfc5681 4, rfc7323 4, rfc2018 3, rfc8985 2, rfc6298 1).
- [x] C14: the decision template's "Governs:" line, backfilled by script; numbered... (done: plan/done/phase-13h-workability.md)
      - [ ] 0048 and 0063 decide "A in each group": their sub-decisions are the `###`
            groups under Alternatives, not numbered.
      - [ ] 111 numbered lines run past 90 columns (not reflowed).
      - [ ] Dead paths inside record bodies (AW-41 counted 14) are not checked, only
            the Governs paths.

### Wave 2: the instructions (no build; C1 and C2 first, then wide)

- [x] C1 and C2: sort every rule into enforced, ratcheted or advice; cut `CLAUDE.md` to a... (done: plan/done/phase-13h-workability.md)
      - [ ] `CLAUDE.md` is 164 lines, not about 120: the owner's directions kept whole
            (floating point, the tiers, the quality bar's pointer, the merge order) and a
            "Checked:" note on each invariant take the difference. B11 sets the budget.
      - [x] Two rules the review drafted... (done: plan/done/phase-13h-workability.md)
      - [ ] Path-scoped loading is untested here: no session has yet run on the new
            layout (E2's "after" numbers will show whether the files load).
- [ ] Then, in parallel, each into the files C2 created:
      - [x] C3: `.claude/rules/code.md`... (done: plan/done/phase-13h-workability.md)
      - [x] C4: the `new-library` skill (exemplars, reference files, README template). (done: plan/done/phase-13h-workability.md)
            - [x] The exemplars pass every release... (done: plan/done/phase-13h-workability.md)
            - [x] `SKILL.md` is 114 lines (from 177)... (done: plan/done/phase-13h-workability.md)
            - [x] `platforms/rp2350-gpsdo-hat/tests/twin.hpp` includes `hal/ti`'s `tests/`
                  models, which `rules/tests.md` forbids ("a test never includes another
                  component's `tests/`"): the models belong in `include/vtr/ti/testing/`
                  (held in `tools/check-deps/foreign-includes.json`). Done with phase
                  12m's shared item: `hal/ti`'s and `hal/sciosense`'s models are in
                  `testing/`, and both entries are gone from the list.
            - [ ] Found here, not caused here: linux-clang `http_test` "a connection's
                  coroutine frames come from the allocator it is given" fails on main's
                  `server.hpp` too (largest frame 16552 B, over the 16384 B class; it
                  passed in main's linux-clang run of 2026-12-12; 16328 B on 2026-12-10).
                  The owner (2026-12-13): a frame should not carry byte buffers or large
                  tables; they come from the buffer pool, and large frames are not
                  encouraged. The work:
                  - [x] Measure each http coroutine's... (done: plan/done/phase-13h-workability.md)
                  - [x] The header collection comes from an arena (the owner... (done: plan/done/phase-13h-workability.md)
                        - [ ] The adapter's trailer path (`head.trailer_fields`) has no
                              test: `http2::client` sends no trailers. Its mutation is
                              kept in http2's `tests/mutations.json` and survives.
                        - [ ] `research/cxx-exceptions-hot-paths/` builds the parser
                              against the live tree and no longer compiles (its copies
                              use `max_fields` and the old `feed`); left as the record of
                              its measurement.
                        - [x] Caller-specified arenas, the owner's direction... (done: plan/done/phase-13h-workability.md)
                              - [ ] A streaming handler cannot take the request's arena
                                    (its trailers arrive after the handler started);
                                    `body.arena()` allocates from it.
                              - [ ] A pipelined drain of an abandoned response parses its
                                    head into a scratch pool buffer: with none free, the
                                    connection is retired.
                  - [ ] Other buffers in frames move to the connection's pool lease or
                        to a plain (non-coroutine) callee. Done for the response and the
                        error reply (`respond`, `error_response`, the chunk decode step:
                        plain functions) and the field table (the arena). Left:
                        - [ ] `stream_request` holds a `response_stream` (544 B: the
                              `extra_[8]` field table, 256 B, and `trailers_[4]`, 128 B)
                              and a `body_reader` (312 B) in its frame (gcc 1088 B,
                              clang 4816 B of which 2984 B is the test handler's own
                              `stream()` frame placed inline). Moving the two tables into
                              the response lease changes `response_fields`.
                  - [x] Replace the test's "fits the 16 KiB class" with a per-coroutine... (done: plan/done/phase-13h-workability.md)
                        - [ ] Budgets cover the server's coroutines only: `client`,
                              `pipelined_client` and http2's are measured below but not
                              held to a budget.
                  - [x] The same scan over the other protocol servers (http2, tls... (done: plan/done/phase-13h-workability.md)
                        - [ ] http2 `server_connection::run` is the largest frame there:
                              gcc 1184 B, clang 1808 B; 864 B of it is the sans-I/O
                              `http2::connection` held as a local (its stream table), the
                              rest the receive result and, on clang, an inline `flush`.
                              No byte buffer; the connection object could live beside the
                              stream instead of in the frame.
                        - [ ] netstack: `io::write_all_gather` keeps an `io::gather::table`
                              (272 B) in its frame (gcc 912 B, clang 1072 B with
                              `write_all` placed inline); `net::receive_loop` 520 B
                              (gcc) / 352 B (clang), awaiters only. The table is in
                              `io/stream_util.hpp`.
      - [x] C5: `vtr-worker.md`. Keep the self-review step added on 2026-12-13. (done: plan/done/phase-13h-workability.md)
            - [ ] Bounded reading says "the public header's comments"; point it at `check.py
                  outline` when C13 lands.
      - [x] C6: the `adversarial-review`... (done: plan/done/phase-13h-workability.md)
      - [x] C7: the skills `upkeep`, `merge-worker`, `add-board`, `session-review`... (done: plan/done/phase-13h-workability.md)
            - [ ] None of the five has run yet: the first `upkeep` pass (E3) creates the
                  "Upkeep passes" table in `plan/upkeep.md`, and the first board item
                  after this tests `add-board`.
            - [ ] `merge-worker` reconfigures linux-gcc before `ci.sh deps`; drop that
                  when wave 3's stale-manifest check lands. `upkeep` grep-scans for
                  `partial:` until B7 lands.
            - [ ] Finding: `tools/check.py gate` picks a platform's preset from its
                  directory name, so `platforms/rpi-3b` and `rpi-zero-2w` gate on
                  `kvm-x86_64`, where they do not build (`check.py`, `cmd_gate`).
                  `add-board` passes `--presets` until it reads the registry.
      - [x] C8: `plan/rules.md`'s additions. (done: plan/done/phase-13h-workability.md)
            - [ ] Stale "deadline cannot be armed" text outside `plan/rules.md`:
                  decision 0070 line 95, `usb/README.md` line 234, `rfc1035.md` row 23.
            - [ ] READMEs and plan files are not checked against the status
                  vocabulary; only matrices are (`compliance.py check`).
      - [x] C9: `tools/wait.py` caps its wait below the Bash limit. (done: plan/done/phase-13h-workability.md)
            - [ ] No CI stage runs `test_wait.py`: `ci.sh` runs `test_check_release.py`
                  (deps) and `test_decisions.py` (compliance) by name, not the directory.
      - [x] C10: memory and `plan/rules.md`... (done: plan/done/phase-13h-workability.md)
      - [x] C11: `ARCHITECTURE.md`.
      - [x] C12: the hand-written maps (web-app builds, the device index, the area... (done: plan/done/phase-13h-workability.md)
            - [ ] The media READMEs still paste the same ownership and "not supported"
                  paragraphs (`audio-process`, `audio-sample`, `filter-design`,
                  `contour`, `wav`); `libraries/media/README.md` now states the
                  convention, and the copies wait for D20's README pass.
            - [ ] The library names are listed twice: in `libraries/README.md`'s area
                  table and in each area README's table. B10 generates the first; the
                  area tables stay hand-written (they say what each library is for).
            - [ ] `examples/web-app/README.md` keeps its per-file prose under "Entry
                  files" rather than per build; the build table is on top.
            - [ ] Findings while writing them, for D8 and D13: `VTR_WEB_APP_TLS` changes
                  `native_connections` and `accept_loops` in shared headers (the rule in
                  `compositions.md` forbids it); `HOSTED_ONLY` was parsed and ignored
                  (removed by D13);
                  `VTR_UEFI_ARCH` holds non-UEFI profiles; `m1_test.py` and
                  `interop_test.py` build the x86-64 QEMU line by hand.
      - [x] C15: the small corrections. Done... (done: plan/done/phase-13h-workability.md)

### Wave 3: the checks (light builds; three workers by tool)

Each check's failure message carries its remedy and an example path (B17). A check
lands after the wave-1 item that clears its backlog, or as a ratchet over it.

- [x] `check_release.py`: B2 (`## Files` both ways, ratcheted), B5 (README identifiers... (done: plan/done/phase-13h-workability.md)
      - [ ] B5's name check is a heuristic: a name resolves if its last `::` segment is
            any word in the tracked code, CMake or tools (not the component's own
            namespace), and single plain words, UPPER_CASE and camelCase names are not
            checked. Paths and test names are checked exactly.
      - [ ] B18's README-heading half is in `check_release.py`, not in lint, and the
            fixed set (`readme_checks.HEADINGS`) adds `Benchmarks` last and the driver
            title "Ownership, interrupts, allocation" to `.claude/rules/readme.md`'s order;
            the rule file should name both and the two `Names:`/`Compliance matrices:`
            lines (C4).
- [x] `check_deps.py` and the `deps` stage: B1 (component rows), B6 (anchors), B7 (no... (done: plan/done/phase-13h-workability.md)
      - [ ] B11 (byte budgets, after C2).
      - [ ] B10's component rows of the area and backend tables (from the registry and
            a `Summary:` line per README); B1 checks that the rows exist.
- [x] lint (`tools/check.py lint`): B3 (size limits ratcheted), B4 (no review ids, phase... (done: plan/done/phase-13h-workability.md)
      - [ ] B15's tidy half is not adopted yet. The sizing run (both checks over main's
            linux-clang database, 2 jobs, stopped after 160 of 558 translation units, 55
            minutes on a machine at load 24): `readability-identifier-length` with a
            two-letter minimum for parameters gave 5,162 distinct warnings (3,417 in
            headers; `s`, `c`, `n`, `r`, `t`, `v` lead), which counts every definition
            and lambda, beyond the rule's public declarations: the text scan
            (`short-name`) holds the rule's part instead. `readability-non-const-parameter`
            gave one (`wide.hpp:458`, `char* last`). Enabling it in `.clang-tidy` needs
            the full run first (an unseen hit would fail the outer tier's tidy stage,
            which reruns every unit when `.clang-tidy` changes); about 3 hours at 2 jobs
            on a loaded machine.
      - [ ] B4 matches ids, phases, project dates (2026 to 2029) and "review 2026" /
            "M3 review"; it misses a bare id without a dash (`L5.16`, "items F3 and
            F4") and history told in words ("used to", "before the storage review").
      - [ ] B16 is narrower than the review's draft: a comment above a type, alias or
            concept fails only when its first word is a verb naming an uncommented
            function declared at the same scope within 60 lines below. The draft
            (any third-person verb above `using`, `struct`, `enum`, `concept`) flagged
            22 correct type comments ("Appends to a fixed buffer" above `class
            writer`) and no stranded one; other strandings are not caught.
      - [ ] The scanner is heuristic (`tools/lint/cxx.py`): a comment over a group of
            declarations documents only the first, macros that declare are not seen, a
            long-lived local's uses include a shadowing lambda's. It has no escape for
            a misread declaration: one would need a `known` list like
            `check-release/ratchet.json`'s.
- [ ] Then: B13 (the `PostToolUse` hook running B3, B4, B14 and B16 on the edited file),
      B12 with E1 (upkeep reports: shared test structs, uncalled public functions,
      clones, those inside one component or application, its tests and `sim/` included:
      nine copies of one twin read loop shared a bug) and C13 (`tools/check.py outline`).

### Build and test time (from research/build-and-test-time.md; first in the build slots)

- [x] F1 (S): `CMAKE_CXX_SCAN_FOR_MODULES OFF`... (done: plan/done/phase-13h-workability.md)
- [x] F2 (S): `check.py test` builds a... (done: plan/done/phase-13h-workability.md)
- [ ] F3 (M): `build-target:` labels on the script tests (200 on linux-gcc, 54 of 55 on
      qemu-aarch64-kernel); `check.py` refuses a whole-tree build for a named test unless
      asked.
- [x] F4 (S): drop `<memory>` from... (done: plan/done/phase-13h-workability.md)
- [x] F5 (S): `find_package(Python3)` once... (done: plan/done/phase-13h-workability.md)
- [x] F7 (S): `-fuse-ld=lld` on the hosted... (done: plan/done/phase-13h-workability.md)
- [ ] F8 (S): after each merge, the lead prebuilds main at low priority so the cache
      holds main's state for the next worker.
- [x] F9 (S): `max_size=60G` in the user's... (done: plan/done/phase-13h-workability.md)
- [ ] F13 (S), from the F work's self-review:
      - [ ] the configure step refuses an `ld.lld` that is not LLVM 20 (llvm-mos's LLD 24
            is first on PATH);
      - [ ] a lint refuses an unanchored `-L`/`-LE` label selection in scripts and
            workflows: every test now has a `build-target:` label, and an unanchored
            pattern silently drops tests;
      - [ ] F3 decides whether the binary tests' labels stay, now that `check.py` reads
            `CTestTestfile.cmake`.
- [ ] Q1 (M): one QEMU for every test, the pinned build (`tools/qemu/build-qemu.sh`,
      11.1.4, decision 0049), so every test has the newest machines and devices. Today
      only the kernel-image machines use it (`tools/test-runner/qemu_run.py`), while the
      x86-64 UEFI tests (`examples/web-app/tests/m1_test.py`, `interop_test.py`) and the
      other presets run Ubuntu noble's 8.2.2. apt has nothing newer, and the owner wants
      the latest features available.
      - [ ] Every QEMU call resolves its binary through one helper (`VTR_QEMU_PREFIX`,
            or the pinned prefix), and a check refuses a bare `qemu-system-*` in tests
            and tools.
      - [ ] Every QEMU test passes on 11.1.4. Differences from 8.2 are fixed, or
            recorded with the reason.
      - [ ] Moving to 11.2 once it is released is decided by decision 0049's process:
            the signature checked and the checksum recorded.
  - [x] Every QEMU call goes through... (done: plan/done/phase-13h-workability.md)
  - [x] The five QEMU presets' `ci.sh build-test`... (done: plan/done/phase-13h-workability.md)
  - [x] Two network tests fail under load... (done: plan/done/phase-13h-workability.md)
- [x] An image runs its own code inside an interrupt handler, on every no-OS HAL... (done: plan/done/phase-13h-workability.md)
      - [ ] One hook per image and per HAL: a second needs its own dispatch (a table
            of lines) in the image's hook.
      - [ ] AArch64's hook is per vector kind: an IRQ hook runs on every interrupt
            (the image tells the lines apart through the GIC itself). When a first user
            needs one line: a filter in the image's route reading the controller's
            highest-pending register without acknowledging (`ICC_HPPIR1_EL1` or
            `GICC_HPPIR`; the BCM2836/2835 pending registers on raspi3b), no HAL change.
      - [ ] x86-64 saves the SSE state only (`fxsave64`): a hook built with AVX
            clobbers the upper halves of the interrupted code's registers.
      - [ ] A Cortex-M IRQ the HAL does not own still counts as spurious after the
            hook, and the system route's IPSR check survives its mutation (no second
            system exception is taken in the image); RV32's `mscratch` handoff for a
            fault inside the hook survives its mutation (no hook faults). The tests
            that reach them (the self-review): a third Cortex-M image hooks SysTick and
            pends PendSV (`ICSR.PENDSVSET`), expecting PendSV's unexpected-panic; the
            RV32 fault report prints the sp the trap was taken on, and an
            `interrupt_hook_fault` image whose hook runs `unimp` expects it inside the
            trap stack.
      - [ ] No latency measurement or device test uses the hook yet.
- [x] F10 (S): `fat_test`'s crash-consistency... (done: plan/done/phase-13h-workability.md)
- [ ] F11 (M): `ci.sh inner COMPONENT --dependents`: the dependents' tests from the ninja
      graph, naming the outer tier when the closure is over budget.
- [ ] F12 (S): build-cost tools: `check.py build` prints its edge count before it builds;
      a `check.py ccache TARGET` mode (one compile with ccache's log, its verdict); edge,
      header fan-out and test cost scans from the research's scratch scripts.
- [ ] F14 (S, a build-slot batch): `fmath_test` takes 552 s on linux-aarch64 (qemu-user;
      `CTestCostData.txt`, 8 runs, mean 552.5 s), a test over a minute: 15.5 s on
      linux-gcc, 4.9 s on linux-clang, 47.9 s on linux-asan, under its `TIMEOUT 600`
      (`libraries/core/fmath/CMakeLists.txt`). It alone bounds the last line's
      linux-aarch64 stage (its scope's next longest, `gpsdo_test`, 372 s, then
      `sync_rings_test_3`, 261 s; `plan/tools.md` E28). Shrink or split its 19 cases
      under qemu-user (a sweep's step from `VTR_TEST_TIME_SCALE`, or a case per range)
      to under a minute there, keeping the full sweep on the native presets.
- [x] F6 (M): optimization levels for the debug presets. (done: plan/done/phase-13h-workability.md)
  - [ ] The six tests with a per-target `-O2` (`gpsdo_test`, `gpsdo_capture_test`,
        `gpsdo_ensemble_test`, `clocksim_hat_loop_test`, `sync_rings_test`,
        `gpsdo_hat_twin_test`) keep it, against "no test runs at a level its preset
        doesn't name": at `-Og` `gpsdo_test` took 84 s and `gpsdo_capture_test` 53 s
        (17 and 6 s at `-O2`). Removing them needs smaller scenarios, or the owner's
        acceptance of the override.
  - [ ] `-Og`'s debug quality in GDB is not measured.
  - [x] Finding: `ci.sh build-test linux-tsan`... (done: plan/done/phase-13h-workability.md)
  - [x] Finding: `fat_test` failed under... (done: plan/done/phase-13h-workability.md)
  - [x] Finding: linux-fuzz (ASan at `RelWithDebInfo`)... (done: plan/done/phase-13h-workability.md)
  - [x] Finding: `exfat_fuzz` traps within 2... (done: plan/done/phase-13h-workability.md)
  - [x] Finding: an unrecognized critical... (done: plan/done/phase-13h-workability.md)
  - [x] Finding: exfat's mutation "a growing... (done: plan/done/phase-13h-workability.md)
- From phase 15, The owner's items (from 13f's "QEMU 11 in CI"):
  - [ ] The workflows run on GitHub (they need the owner's push).
- From phase 15, The owner's items (from phase 10, "Fit the test tiers"):
  - [ ] The GitHub workflows run: not pushed (pushing is the owner's), so neither
        has run.
- Overlap (the cohesion review, 2026-12-17): the two items above are one, and no longer
  the owner's. Since 2026-12-15 the lead pushes `main` after each merge, so the
  workflows run on every push; `ci` failed on each of the five latest runs (`gh run
  list`, 2026-12-17). What is left is Claude's: make `ci` pass, then tick both.

### Wave 4: structural code work (the two build slots, in turn)

Comment-only items first; they can run beside the others, because each needs only its
component's inner tier.

- [ ] D1: "mirrored in `<path>`" comments at every fork; a `static_assert` or comparing
      test where one is possible.
- [ ] D2: the thirteen unwritten contracts, as code where possible.
- [ ] D11: comments by the code rule for the audio libraries and the lowest-coverage
      components.
  - [x] The eleven audio libraries' headers... (done: plan/done/phase-13h-workability.md)
  - [ ] `hal/e1000` and `hal/dwc2` (held back while the A5 worker changed their code).
  - [ ] `tls::detail::core`'s protected functions: `tls/connection.hpp` is at the
        1000-line size limit, so their comments wait for D15's split; `wide.hpp` is held
        at its recorded `header-bodies` size, so its function comments wait for its
        bodies to move to `detail/`.
  - [ ] The stage protocol as `wet_stage` and `detailed_wet_stage` concepts, with a
        `static_assert` in each implementer (a code change).
  - [ ] Findings the comments recorded, code unchanged: `audio_process::cascade::reset`
        keeps `fault_`; `audio_transition`'s `cancel` releases the target at once
        whenever the last published weight is 0 (after the first fade frame too, not
        only in warmup, as the README implies); `sim::world::run` returning false leaves
        the task's completion hook on its stack, dangling (now a Known hazard in the
        simulation README); `sim::op_payload::kind` is never read;
        `sim::rng::below` is biased by its modulo.
- [ ] D15: mark internals; `tls::detail::core`'s public surface out of `detail`.
- [ ] D16: name the constants.
- [ ] D20: README API lists become pointers; verification evidence moves to
      `tests/README.md`, mutations to `tests/mutations.json`.
  - [x] Every component README but the six... (done: plan/done/phase-13h-workability.md)
  - [x] Prose mutations that name their edit... (done: plan/done/phase-13h-workability.md)
  - [ ] Run every other moved spec and fix the reconstructions that survive: the edits
        were rebuilt from prose, so each is a claim until run (`--spec` per component;
        the QEMU and sharded ones use `cmd`, which cannot tell a compile error from a
        kill).
  - [ ] Mutations recorded only as categories or counts, still prose in
        `tests/README.md`: crypto (about 115), tls (116), tls-stream (14), x509 (142),
        gpsdo's ensemble and loop (31), mdns (8 stale; the 52 DNS-SD specs are lost), one
        or two each in aarch64, bcm2835, cadence, x86_64 and sd.
  - [ ] The audio libraries' mutations stay in the shared composition specs
        (`examples/contour-wav/*mutations.json`, `tools/audio-artifacts/mutations.json`,
        `tests/audio-model/mutations.json`), which the research reports cite; split them
        per component or record that as the convention.
  - [ ] The six READMEs the exemplar worker held: `hal/ti`, `ntp`, `http`, `http2`,
        `phy`, `servo`. `http2/tests/mutations.json` has 14 entries whose `from` no
        longer occurs in `src/connection.cpp`.
  - [ ] Findings: netstack's opening is about 40 lines of run-on prose;
        `gpsdo_hat_twin_test` takes about 7 minutes (over the one-minute rule); sd's
        "requests before init" has no single-site mutant and `flush` before init no
        test; `gem_mdc_divider`'s test does not probe the 40, 160 and 240 MHz rows.

Then code changes, two at a time, each with its gates and CHANGELOG:

- [ ] D5: shared test helpers; fakes used across components into
      `include/vtr/<name>/testing/`.
- [x] D13: dead items, `HOSTED_ONLY`... (done: plan/done/phase-13h-workability.md)
- [x] D14: limits refuse instead of truncating. (done: plan/done/phase-13h-workability.md)
  - [ ] `dhcp::build` cuts `request_fields::hostname` to 63 octets for option 12
        without a word (`dhcp.hpp`, the `opt(12, ...)` line).
  - [ ] `stability` telemetry cuts an estimator's `prefix` to `max_prefix` bytes
        (`telemetry.hpp`, `format_name`; documented, not refused).
  - [ ] `http2::connection_config::max_pending_pings` over the PING storage is capped
        by `pings_.size()` without a word (`connection_receive.cpp`).
- [ ] D12: the cheap renames.
- [ ] D19: `mdns_test.cpp`'s boolean scenarios record and check fields.
- [ ] D22: `allocators/pool.hpp`'s freestanding shape in a preset the inner tier builds.
- [ ] D10: each "two components, one job" row.
- [ ] D18: the smaller forks (gem and e1000, the i2c and spi simulators, the
      `mps2-an505` and `riscv32-virt` runtimes, the two `console_hold` copies).
- [ ] D9: one USB bulk packet-device core for `ecm_device` and `lan95xx`.
- [ ] D4: `usb/host.hpp` for two controllers; the abandonment case in the stream,
      datagram and packet contract suites.
- [ ] D3: `fat` and `exfat`: a shared `sector_cache` and value types; both headers split.
- [ ] D7: header splits by the header rule (`xhci`, `mdns/responder`, `http/pipeline`,
      `virtio/net`, then the B14 list); `class stack` grouped by protocol.
      - [x] The drivers: `hal/xhci`'s... (done: plan/done/phase-13h-workability.md)
      - [x] Rerunning the drivers' moved... (done: plan/done/phase-13h-workability.md)
      - [ ] Two of the drivers' mutation entries survive (not rerun at the base; code
            and tests unchanged by the move): xhci #4 (SET_CONFIGURATION marks every
            endpoint stale) and usb #33 (`bounced_`). Add the tests that kill them.
      - [x] The storage headers on the... (done: plan/done/phase-13h-workability.md)
      - [x] The network protocol headers on... (done: plan/done/phase-13h-workability.md)
      - [x] The header rule says how a split... (done: plan/done/phase-13h-workability.md)
      - [x] `tools/check.py build -p PRESET TARGET` reported `[ok]` in 0.2 s for the image... (done: plan/done/phase-13h-workability.md)
      - [x] `tools/size/size_check.py` reads... (done: plan/done/phase-13h-workability.md)
- [ ] D6: one address-family-parameterized listener and cookie path in netstack.
- [ ] D8: a `native_composition` for every board; board CMake in `platforms/<board>/`.
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [ ] Bus controllers are written six times and the freestanding runtime four (WR-H15,
        M): `platforms/mps2-an505/src/runtime.cpp`,
        `platforms/riscv32-virt/src/runtime.cpp`,
        `platforms/rp2350-gpsdo-hat/src/runtime.cpp` and
        `platforms/uefi-common/src/runtime.cpp`. The runtime's part goes with 12k's item
        3, which changes `mem*`; the controllers are shared before the boards that use
        them.
  - [ ] No shared manual-reset event (WR-I6, S): `sync` has `rings.hpp` and `sync.hpp`
        and no event, so five components keep their own copy of one subtle thing. A
        correctness item, not a speed one: one event in `sync`, the copies converted, its
        tests in `sync`.
  - [ ] http2 and http3 repeat each other (WR-N15, M): the prefix integers, strings and
        Huffman code moved to `field-coding`, but `detail/fields.hpp`,
        `detail/server_impl.hpp` and `detail/server_stream.hpp` exist in both
        (`libraries/net/http2/include/vtr/http2/`,
        `libraries/net/http3/include/vtr/http3/`), so a bug fixed in one stays in the
        other. After the lead's work in both settles, share what is the same.

## Correctness questions (A5)

These go to the M5 path as review findings, by the standing rule. Each is closed with a
test or a decision record. Builds are needed.

- [x] exfat's bounds check, absent from fat.... (done: plan/done/phase-13h-workability.md)
- [x] Any code finding that A2's workers... (done: plan/done/phase-13h-workability.md)
- [ ] Finding: `fat_test` fails under ASan, at `-O0` and `-O1`, on main's source as
      well: "chains and entries out of range never reach past the volume" reads past
      the checker's bitmap (`checker::marked`, `check.hpp`) during `repair`.

## Measuring (E)

- [ ] E1: the three scratch scans in `tools/` (with B9 and B12), plus document growth.
- [ ] E2: four session numbers (calls before the first edit, searches, text read, tool
      error rate) for leads and workers, before and after C2, and at each milestone.
      - [x] The method: `tools/sessions/stats.py`... (done: plan/done/phase-13h-workability.md)
      - [x] Before C2 (`stats.py --until 2026-12-13T19:25`, run at 19:30 UTC)... (done: plan/done/phase-13h-workability.md)

      - [ ] After C2: `stats.py --since <C2's merge time>`, once about ten lead
            sessions and fifty sub-agents have run on the new layout.
      - [ ] At M5.
- [ ] E5: the review's scorecard repeated at M5.
- From phase 13f, Carried from 13b:
  - [ ] QEMU 11 in CI: the GitHub workflows (`ci.yml`, `scheduled.yml`) run once the
        owner pushes them; verify their QEMU build and cache. The I²C controller check on
        QEMU 11 comes with the BSC I²C driver below.
        - [x] The I²C controller check: `kernel_bus_raspi3b_qemu`... (done: plan/done/phase-13f-peripheral-drivers.md)

## Overlap with `plan/upkeep.md`

The upkeep list's navigability items (the `fat.hpp` and `exfat.hpp` splits, the
remaining `## Files` sections) are carried by D3 and D17 here; `plan/upkeep.md` points
to this phase for them. This phase's standing work moved out on 2026-12-14 (the owner's
approval of the reorganization, change 2): the tool requests to `plan/tools.md`; the
ratchet backlogs (D7's other `header-bodies` headers and the `class stack` split among
them) to `plan/upkeep.md`'s "Code structure", the slow and load-sensitive tests to its
"Slow and load-sensitive tests", and E3 to its "Upkeep passes".

Exit criteria: every item above ticked or written `partial: <gap>` with the owner's
acceptance; the review's scorecard repeated (E5) and better than at 730e3108.

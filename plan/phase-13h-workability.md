# Phase 13h: agent workability

The findings of the agent-workability review
([plan/reviews/2026-12-13-agent-workability/](reviews/2026-12-13-agent-workability/README.md),
AW-1 to AW-44), as work items. The item ids are those of the review's backlog
([chapter 12](reviews/2026-12-13-agent-workability/12-recommendations.md)). Each item
there names its findings and its size; the details are there, not repeated here.

Added on 2026-12-13 at the owner's request ("update the plan to address all of its
findings as the next items"). This phase runs next, ahead of 13f's remaining items. It
does not gate M5, except item A5, whose correctness questions touch M5's drivers.

## Approvals

The owner's request schedules every item, including the instruction restructure
(C1, C2) and the header changes to preview libraries (D3 to D9), which the review left
for the owner to approve. Three things stay the owner's own:

- [ ] A4: settle the `proposed` decision records: accept them in bulk, or name the ones
      in doubt.
- [ ] E4: delete the merged branches and stale worktrees (deletion needs the owner's
      go-ahead).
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

- [x] A1, A3, A6, A8: the verified falsehoods in the plan and index documents, the
      stranded comments, `design/architecture.md`'s status table, the research and
      directory READMEs. One worker, because these share index files. A3's scan (a `//`
      block opening with a third-person verb above a non-function declaration) found
      five more, moved; it cannot see a comment above the wrong function.
- [x] A2: the 81 wrong comments and README lines, one worker per area note
      (`areas/01` to `areas/08`). Eight workers. Where a comment states the intent and the
      code differs, the worker records a code finding under A5 instead of editing.
      Done 2026-12-13: every row fixed, found already fixed, or recorded as one of seven
      code findings under A5; self-reviews in `plan/self-reviews/2026-12-13-13h-a2-*`.
- [x] A7: plan items ticked over `partial:`/`untested` text become unticked sub-items;
      13b's ticked body moves to `plan/done/`. One worker; it owns `plan/phase-*.md`.
      Done 2026-12-13 in phases 10, 11, 12, 13, 13b and 13f (13f's BCM serial buses, DMA
      and "Waits that still spin" items left to their workers). 13b's body is
      `plan/done/phase-13b-emulated-devices.md`; the eight gaps no other phase file
      carried went to phase 15 and 13f (the lead), so the stub holds only its close
      conditions. Closed gaps were deleted where the body showed them closed
      (for example the "adversarial review not run" notes on `nvme`, `exfat`, GEM and
      PHY, all reviewed since).
- [ ] D17: the 19 missing `## Files` sections, split across two or three workers by
      component. 16 written (crypto, quic, netstack, tls, http2, stability, http, x509,
      uring, aarch64, ntp, tcp, virtio, fat, exfat, e1000), a README with one for
      `tools/testing` (kind `tool`, which the release check does not read), and the
      `capture.hpp` line `gpsdo`'s omitted. `FILES_PENDING` is down from 33 names (15 of
      them stale) to three.
      partial: `async-io`, `bcm2835` and `aarch64-kernel` (7 files) are left for after
      the workers changing them merge; they are what `FILES_PENDING` still lists.
- [x] D21: re-point the sixteen `rfc9293.md` rows that cite `next_output`.
      Fifteen now cite `output_new_data`, `nagle_holds`, `output_handshake`,
      `output_window_probe`, `output_fin`, `ack_update_window` or `mark_urgent`; the
      keep-alive row (#93) still cites `next_output`, which holds that branch.
      - [ ] The 22 rows of six other TCP matrices that still cite `next_output`
            (rfc3168 8, rfc5681 4, rfc7323 4, rfc2018 3, rfc8985 2, rfc6298 1).
- [x] C14: the decision template's "Governs:" line, backfilled by script; numbered
      sub-decisions in the long records. `tools/decisions.py` (`governs --write`,
      `number`, `items`, `check`; tests in `tools/tests/test_decisions.py`, run by
      `ci.sh compliance` with the check). All 81 records carry the line; eight cited
      nowhere were filled by hand, and 0082 (`stream-filter`, not built) says
      `none cited`. Twenty records were numbered (0022, 0029, 0031, 0036, 0037, 0039,
      0040, 0042, 0045, 0046, 0047, 0051 to 0054, 0056, 0066, 0070, 0088, 0091);
      0009, 0032, 0064, 0065 and 0092 already used ordered lists, which count.
      `ci.sh compliance` fails a record merged without a `Governs:` line; the fix is
      `tools/decisions.py governs --write`.
      - [ ] 0048 and 0063 decide "A in each group": their sub-decisions are the `###`
            groups under Alternatives, not numbered.
      - [ ] 111 numbered lines run past 90 columns (not reflowed).
      - [ ] Dead paths inside record bodies (AW-41 counted 14) are not checked, only
            the Governs paths.

### Wave 2: the instructions (no build; C1 and C2 first, then wide)

- [ ] C1 and C2: sort every rule into enforced, ratcheted or advice; cut `CLAUDE.md` to a
      map of about 120 lines, with scoped rules in `.claude/rules/*.md`. One worker.
      Take E2's session numbers before it and after it.
- [ ] Then, in parallel, each into the files C2 created:
      - [ ] C3: `.claude/rules/code.md` (comments, names, outputs, constants and limits).
      - [ ] C4: the `new-library` skill (exemplars, reference files, README template).
      - [ ] C5: `vtr-worker.md`. Keep the self-review step added on 2026-12-13.
      - [ ] C6: the `adversarial-review` skill's five close-out questions.
      - [ ] C7: the skills `upkeep`, `merge-worker`, `add-board`, `session-review`,
            `measure`. `merge-worker` holds the merge, self-review and worktree-removal
            order.
      - [ ] C8: `plan/rules.md`'s additions. The timer policy is "arming cannot fail",
            from the intrusive timer heap under way on 2026-12-13.
      - [ ] C9: `tools/wait.py` caps its wait below the Bash limit.
      - [ ] C10: memory and `plan/rules.md` (the repository part).
      - [ ] C11: `ARCHITECTURE.md`.
      - [ ] C12: the hand-written maps (web-app builds, the device index, the area
            READMEs, `libraries/README.md`'s names table, `cmake/README.md`,
            `tools/test-runner/README.md`).
      - [ ] C15: the small corrections.

### Wave 3: the checks (light builds; three workers by tool)

Each check's failure message carries its remedy and an example path (B17). A check
lands after the wave-1 item that clears its backlog, or as a ratchet over it.

- [ ] `check_release.py`: B2 (`## Files` both ways, ratcheted), B5 (README identifiers
      resolve, after A2), B18 (convention scans).
- [ ] `check_deps.py` and the `deps` stage: B1 (component rows), B6 (anchors), B7 (no
      ticked item over a gap, after A7), B8 (no includes into another component's
      `tests/`, `examples/`, `fuzz/` or `detail/`, ratcheted), B10 (generated indexes),
      B11 (byte budgets, after C2).
- [ ] lint (`tools/check.py lint`): B3 (size limits ratcheted), B4 (no review ids, phase
      numbers or dates in comments and test names, ratcheted), B9 with E1 (public API
      comment coverage), B14 (oversized implementation headers), B15 (names and
      outputs; it needs a tidy run to size), B16 (comments above the wrong declaration).
- [ ] Then: B13 (the `PostToolUse` hook running B3, B4, B14 and B16 on the edited file),
      B12 with E1 (upkeep reports: shared test structs, uncalled public functions,
      clones) and C13 (`tools/check.py outline`).
- [ ] From the workers' self-reviews (2026-12-13), the tool gaps that this phase's own
      Python checks hit first:
      - [x] `tools/mutate.py --cmd CMD` (and a `"cmd"` field in `--spec` files), so a
            Python tool's unit tests can be the oracle. Each tool's mutations go in a
            spec beside its tests. A `.py` mutant that does not compile, a run of no
            test, an all-skipped run and a timeout are `[INVALID]` (`--self-test`).
      - [ ] `compliance.py check` and `check_release.py` report names they cannot look
            up in an unconfigured build tree as unchecked, not as failures.
      - [ ] `ci.sh deps` notices a linux-gcc manifest older than the CMake files or
            `cmake/registry.json`, and reconfigures or says so.
      - [ ] `tools/probe.py --headers H...` compiles each header alone, and `--like
            TARGET` takes a test target's include paths (A2 workers wrote loops; a twin
            header could not be compiled alone).
      - [ ] `tools/review_rows.py REPORT`: each row of a review table with the current
            text at its cited lines, so rows a later merge fixed show at once (A2 areas
            05 and 07: 8 of 18 rows were already fixed, found one at a time).
      - [ ] `ci.sh compliance` skips itself when no matrix and no cited file changed
            since its last pass.
      - [ ] `tools/release/bump.py` fails on an `## Unreleased (...)` heading instead of
            skipping it (four CHANGELOGs had one; made bare 2026-12-13).
      - [ ] Fan-out prompts give each parallel worker its own anchor line in a shared plan
            file (four A2 merges conflicted at one line).
      - [ ] `tools/decisions.py renumber OLD NEW` and a reserve step for a worker's
            decision number (the timer heap: 0092 to 0093 took about 110 edits).

### Wave 4: structural code work (the two build slots, in turn)

Comment-only items first; they can run beside the others, because each needs only its
component's inner tier.

- [ ] D1: "mirrored in `<path>`" comments at every fork; a `static_assert` or comparing
      test where one is possible.
- [ ] D2: the thirteen unwritten contracts, as code where possible.
- [ ] D11: comments by the code rule for the audio libraries and the lowest-coverage
      components.
- [ ] D15: mark internals; `tls::detail::core`'s public surface out of `detail`.
- [ ] D16: name the constants.
- [ ] D20: README API lists become pointers; verification evidence moves to
      `tests/README.md`, mutations to `tests/mutations.json`.

Then code changes, two at a time, each with its gates and CHANGELOG:

- [ ] D5: shared test helpers; fakes used across components into
      `include/vtr/<name>/testing/`.
- [ ] D13: dead items, `HOSTED_ONLY`, pre-release shims.
- [ ] D14: limits refuse instead of truncating.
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
- [ ] D6: one address-family-parameterized listener and cookie path in netstack.
- [ ] D8: a `native_composition` for every board; board CMake in `platforms/<board>/`.

## Correctness questions (A5)

These go to the M5 path as review findings, by the standing rule. Each is closed with a
test or a decision record. Builds are needed.

- [x] The AArch64 DMA-barrier idiom: gem against xhci, nvme, e1000 and virtio. GEM's
      outer-shareable DMBs are right (Linux's `dma_wmb`/`dma_rmb`/`dma_mb`); the C++
      fences elsewhere were `dmb ish*`, which do not order for a bus master. Decision 0095
      (proposed): one header, `hal/barrier`, used by GEM, DWC2, e1000, NVMe, virtio and
      xHCI, with the "return a slot" `dma_rmb`s that were missing everywhere but GEM's
      transmit reclaim. The register models fail a doorbell with no store-ordering
      barrier since the last (`VTR_BARRIER_TRACE`); `barrier_asm_check` checks the
      instructions (TCG, KVM and the models cannot tell `ish` from `osh`).
      - [ ] A missing `dma_rmb` (consume or return) is caught by no test, only by the
            source scan and review: a model cannot see the CPU's loads.
      - [ ] `hal/bcm2835`'s legacy DMA (control blocks before CONBLK_AD) and
            `hal/lan95xx` were left alone (their workers); the BCM DMA has no barrier
            over a coherent domain.
- [ ] The missing ECM transmit deadline in `lan95xx`.
- [x] exfat's bounds check, absent from fat. fat cannot read or write past its volume
      from a crafted image: every LBA comes from a layout `parse_boot_sector` bounds
      (total within the device, data region, cluster count, FAT size, fixed root,
      FSInfo below the reserved sectors) and from clusters checked by `valid_cluster`.
      A caller's handle (`file::entry.lba`) was not checked: a write through one naming
      a sector past the volume wrote there. `sector()` now refuses an LBA past the
      volume (`corrupt`), as exfat does (`fast()`'s overwrite path, which skips it, is
      reached only with a cluster `valid_cluster` passed); tests "a handle naming a sector past
      the volume..." and "chains and entries out of range never reach past the volume"
      (a disk with a fenced tail); `fat_fuzz` traps on any request past the volume, seed
      `fat12_short_volume` (a volume shorter than its disk, a chain one past the end).
- [x] Any code finding that A2's workers record (the seven below, as of 2026-12-13).
  - [x] Area 05: `gpsdo::discipline`'s `lock_dwell`, `warmup_min`, `warmup_max` and
        `holdover_after` are documented in seconds (`discipline.hpp:55-60`), and the
        warm-up history samples every 60 updates as if 60 s (`:265-274`), but all of them
        count `update()` calls: with `tau != 1` every duration is off by the factor
        `tau`. Either scale the counts by `tau` or document them as updates and refuse
        `tau != 1`; a test at `tau = 10` decides it. Scaled: each duration becomes
        ceil(seconds / tau) updates at construction, the history's spacing too, and
        `max_slew` (per second, also applied per update) allows `max_slew * tau`. Tests:
        acquire, lock and holdover at the same seconds for tau 1 and 10; tau 0.35 not
        rounded up; the slew limit. Five mutations killed (`tests/mutations.json`). The
        monitor's `step_run` and `recover` are documented as samples and stay counts.
  - [x] Area 06: `regs.hpp:22-23` states the policy "Barriers are the bus's policy:
        hal/ supplies the instructions a device needs", but the ring drivers (gem, xhci,
        nvme, e1000, virtio) issue their own fences or `dmb` inline, not through the bus
        or the machine backend. Settle it with the DMA-barrier item above: the barriers
        move behind the bus or `machine` (finding 4's recommendation), or the comment
        narrows to register access and names where DMA ordering lives. Closed with the
        DMA-barrier item: the comment now says `mmio_bus` emits no barrier and names
        `hal/barrier` (decision 0095), which every ring driver calls. Barriers behind
        the bus or `machine` were not taken (0095, alternative 4): every bus, domain
        and model would change, and `machine` is portable (no assembly).
  - [x] Area 03: `dhcp::build` (`dhcp/dhcp.hpp`, "at least 548 bytes") never checks `out.size()`:
        it clears 300 bytes and writes up to about 345 (the options with a 63-byte
        hostname), and `client::send` passes a pool lease's `spare()` whose size nothing
        compares with that. A composition whose pool buffers are smaller writes past the
        buffer. A size check (or a constructor check of the pool's buffer size), and a
        test with a short buffer, close it. `max_request_size` (344) is the bound: `build`
        returns 0 and writes nothing below it; the client counts `send_short_buffer`
        and sends nothing (its receive waits out the attempt, so no spin). Tests "build
        into a buffer shorter than max_request_size writes nothing", "the longest
        message build writes is max_request_size", "a pool of buffers too short for a
        message sends nothing, paced"; three mutations killed.
  - [x] Area 02: `libraries/net/tcp/README.md`'s "`connection` is 848 bytes (1488 by
        default)" is right today (measured 2026-12-13 with `tools/probe.py`, every
        `VTR_TCP_*` off and at the defaults) but nothing checks it: `tcp_footprint` checks
        only that the example links no component outside tcp's closure. Add a check so the number
        cannot drift (a test printing it against the README, or `static_assert`s per
        configuration). `tcp_test` "connection's size is the one recorded for this
        build" holds a table of the six test builds' sizes (LP64; the default and the
        minimal rows are the README's) and runs in each; a field added was killed.
  - [x] Area 01: `buffer::share` (`buffer/shared.hpp:126-130`) documents "Requires
        headroom() >= share_headroom<Counter>" but asserts only `>= sizeof(shared_control)`,
        a weaker bound; assert the documented one, or document the weaker one and say
        what the rounding in `share_headroom` is for. The weaker bound is the real one
        (the control block sits at the storage's start); the comments now say so and
        that the rounding keeps the payload aligned. Test "share needs only the control
        block's size of headroom, and panics short of it" (both mutations killed).
  - [x] Area 01: `exec::drain` (`event_loop.hpp:86`) says it runs "until no spawned task
        is left", but `live_tasks` counts only `executor::spawn`; `task_scope::spawn`
        children and `run`'s task are invisible to it (area note, finding 2). Count them,
        or say in `drain`'s and `task_scope`'s comments that a scope is joined, not
        drained. Documented (drain, task_scope, README): a scope's children are drained
        through a spawned owner, which joins before it ends, and are otherwise joined.
        Counting them was not taken: a scope already has join, and run()'s task must
        join its scopes before returning. Test "drain waits for a scope's children
        through the spawned task that owns it" (drain predicate mutation killed).
  - [x] Area 01: the datagram contract's IPv6 adapter (`simulation/tests/
        contracts_test.cpp:61-64`) says the contract runs unchanged "as it will over phase
        9's IPv6 sockets"; phase 9 closed and netstack's `udp6_socket` does not run
        `io::testing::run_datagram_case` (`netstack_test` runs it over IPv4 only). Run
        it there, or drop the claim. `netstack_ipv6_test` now runs the four cases
        ("UDP datagram contract: ...") between two IPv6 hosts; the adapter only names
        the link-local address in `local_endpoint()` (a udp6 socket reports `::`). The
        comment points there. Two mutations of `udp6_socket`'s receive killed.

## Measuring (E)

- [ ] E1: the three scratch scans in `tools/` (with B9 and B12), plus document growth.
- [ ] E2: four session numbers (calls before the first edit, searches, text read, tool
      error rate) for leads and workers, before and after C2, and at each milestone.
- [ ] E3: the `upkeep` pass (C7) after each batch of merges, its counts kept as a trend.
- [ ] E5: the review's scorecard repeated at M5.

## Overlap with `plan/upkeep.md`

The upkeep list's navigability items (the `class stack` split, the `fat.hpp` and
`exfat.hpp` splits, the remaining `## Files` sections) are carried by D7, D3 and D17
here; `plan/upkeep.md` points to this phase for them.

Exit criteria: every item above ticked or written `partial: <gap>` with the owner's
acceptance; the review's scorecard repeated (E5) and better than at 730e3108.

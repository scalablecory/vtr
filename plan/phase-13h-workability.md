# Phase 13h: agent workability

The findings of the agent-workability review
([plan/reviews/2026-12-13-agent-workability/](reviews/2026-12-13-agent-workability/README.md),
AW-1 to AW-44), as work items. The item ids are those of the review's backlog
([chapter 12](reviews/2026-12-13-agent-workability/12-recommendations.md)). Each item
there names its findings and its size; the details are there, not repeated here.

Added on 2026-12-13 at the owner's request ("update the plan to address all of its
findings as the next items"). This phase runs next, ahead of 13f's remaining items. It
is part of M5 (every phase but 14 and 15); item A5's correctness questions come before the
boards work, because they touch its drivers.

## Approvals

The owner's request schedules every item, including the instruction restructure
(C1, C2) and the header changes to preview libraries (D3 to D9), which the review left
for the owner to approve. Three things stay the owner's own (A4, settling the proposed
decision records; E4, deleting merged branches and stale worktrees; C10's part on the
owner's machine). They moved to phase 15's "The owner's items" (M6) at the owner's
direction, 2026-12-13.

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
- [x] D17: the 19 missing `## Files` sections, split across two or three workers by
      component. 16 written (crypto, quic, netstack, tls, http2, stability, http, x509,
      uring, aarch64, ntp, tcp, virtio, fat, exfat, e1000), a README with one for
      `tools/testing` (kind `tool`, which the release check does not read), and the
      `capture.hpp` line `gpsdo`'s omitted; the last three (async-io, bcm2835,
      aarch64-kernel) with the release check's B2, which removed `FILES_PENDING`.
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

- [x] C1 and C2: sort every rule into enforced, ratcheted or advice; cut `CLAUDE.md` to a
      map of about 120 lines, with scoped rules in `.claude/rules/*.md`. One worker.
      Take E2's session numbers before it and after it.
      Done 2026-12-13. The inventory is `.claude/README.md` (every rule of `CLAUDE.md`,
      `plan/rules.md`, the skills and `vtr-worker.md`, with its state, check and home).
      `CLAUDE.md` went from 345 lines (25.3 KB) to 164 (10.9 KB): the map, the
      invariants each naming its check, the tiers, the working rules and which document
      wins. Ten scoped files in `.claude/rules/` (`code`, `headers`, `tests`, `drivers`,
      `protocols`, `compositions`, `cmake`, `readme`, `plan`, `toolchain`), each with
      `paths:` and a heading per topic for C3 to C15 to append under. The `new-library`
      skill's code, test and README rules moved to them and it points there.
      - [ ] `CLAUDE.md` is 164 lines, not about 120: the owner's directions kept whole
            (floating point, the tiers, the quality bar's pointer, the merge order) and a
            "Checked:" note on each invariant take the difference. B11 sets the budget.
      - [x] Two rules the review drafted wait for their checks to be true: "no include
            of another component's `detail/` or `tests/`" (B8) and the header size rule
            (B14) are written in `headers.md` and `tests.md` as advice until then.
            Done 2026-12-13: both checks landed; `headers.md` names them as ratcheted.
      - [ ] Path-scoped loading is untested here: no session has yet run on the new
            layout (E2's "after" numbers will show whether the files load).
- [ ] Then, in parallel, each into the files C2 created:
      - [x] C3: `.claude/rules/code.md` (comments, names, outputs, constants and limits).
            Done 2026-12-13: R-3's text under the four headings, all advice; the
            inventory gains a `rules/code.md` table naming the B checks that would hold
            each part (B4, B9, B15, B16).
      - [x] C4: the `new-library` skill (exemplars, reference files, README template).
            One exemplar per kind (the six of R-6 plus `phy`'s README); the domain
            checklists, a conventions table and a README template as reference files;
            the steps "extract before the second of a family" and "`check.py list`
            before naming"; the `KIND` list with `platform` and `tool`. The template,
            `rules/readme.md` and `readme_checks.py`'s `HEADINGS` agree (`Names:`, the
            matrix line, `Benchmarks` last, the driver ownership title); mutations go to
            `tests/mutations.json` in `rules/tests.md` too.
            - [x] The exemplars pass every release check. Done 2026-12-13: no
                  `ratchet.json` entry is left for `ti`, `ntp`, `http`, `http2`, `servo`,
                  `phy`, `rpi-3b` (or `rpi-zero-2w`); a real `valid()` on each config
                  the scan named, refused where it is used, with a test and mutations in
                  each `tests/mutations.json`; `hal/ti`'s models are
                  `tests/dac8830_model.hpp` and `tests/tmp117_model.hpp`; test files
                  renamed with their ctest names kept; `names-line` accepts a board
                  platform's `Names: images ...`. check_release's `exemplars` check
                  fails when a component `exemplars.md` names holds an entry (unit tests
                  and `tools/tests/check_release_mutations.json`).
            - [x] `SKILL.md` is 114 lines (from 177): the exemplar table is
                  `exemplars.md`, step 0 points at `plan/rules.md`, `rules/readme.md`
                  points at `HEADINGS`, board compositions point at `add-board`.
            - [ ] `platforms/rp2350-gpsdo-hat/tests/twin.hpp` includes `hal/ti`'s
                  `tests/` models, which `rules/tests.md` forbids ("a test never includes
                  another component's `tests/`"): the models belong in
                  `include/vtr/ti/testing/` (held in
                  `tools/check-deps/foreign-includes.json`). Left as it was before the
                  rename.
            - [ ] Found here, not caused here: linux-clang `http_test` "a connection's
                  coroutine frames come from the allocator it is given" fails on main's
                  `server.hpp` too (largest frame 16552 B, over the 16384 B class; it
                  passed in main's linux-clang run of 2026-12-12; 16328 B on 2026-12-10).
                  The owner (2026-12-13): a frame should not carry byte buffers or large
                  tables; they come from the buffer pool, and large frames are not
                  encouraged. The work:
                  - [x] Measure each http coroutine's frame on gcc and clang, and name
                        what makes up the largest. Candidates: `request_head`'s 2 KiB
                        field table held across a suspension; the 512-byte head arrays
                        and other locals clang keeps in the frame because their address
                        escapes.
                        Done 2026-12-13 (DWARF frame types, `<fn>.Frame` for gcc and
                        `<fn>.coro_frame_ty` for clang). The clang 16552 B was HALO
                        placing an elided callee frame once per call site: eight
                        `send_error` sites (1064 B each) in `buffered_request`, three in
                        `one_request`, plus `request_head`'s 2128 B. 62fd1d8b did not
                        cause it: built at 62fd1d8b~1 and at 62fd1d8b, both fail at 16552
                        B (its diff is comments). With one `send_error` site per
                        coroutine and the response built in plain functions, the largest
                        fell to 5592 B, and with the arena below to 3552 B (buffered) and
                        5856 B (streamed); gcc 528 B and 1104 B.
                  - [x] The header collection comes from an arena (the owner,
                        2026-12-13), not a fixed table. `request_head` and
                        `response_head` drop their `fields[max_fields_storage]` (64
                        entries, 2 KiB). The parser writes fields into storage its caller
                        gives it: a per-connection span arena
                        (`vtr/allocators/arena.hpp`, mark and rewind per request), backed
                        by the connection's pool block. The limit is not a field count
                        (the owner, 2026-12-13): `max_fields` and `max_fields_storage` go,
                        and one byte budget for the header section bounds keys, values
                        and overhead together. The overhead is each field's entry in the
                        arena and the line framing. That budget is the arena's size, so
                        the configured limit and the memory a request may take are the
                        same number. A request over it gets 431 and nothing is
                        truncated; trailers count against the same rule
                        (`max_trailer`). Decide whether `max_head` becomes this budget
                        or stays as the bound on raw head bytes, and record it in the
                        README's Limits section. The 28 uses of `max_fields` in code,
                        READMEs and compliance rows change with it. Covers the http server and client, http2's adapter
                        (which uses `max_fields_storage`) and the fuzz targets. Measure
                        the per-request cost against today's uninitialized table, since
                        that table was chosen for parse speed (http README, Benchmarks).
                        Done 2026-12-13. `max_head` became the budget (README, "Limits
                        and frames"): the head's bytes plus `field_entry_bytes` per field.
                        What landed differs from the text above (the lead accepted it,
                        2026-12-13): not a per-connection arena rewound per request, but a
                        span arena per head over the read buffer's room behind it (the
                        bytes read after the head move up for the parse and back behind
                        the entries), so the entries live in the connection's pool block
                        and a detached buffer takes them with it. The budget is
                        `max_head`, not the arena's size; the head reserve below makes
                        the room for it. Reads leave a head
                        reserve (`max_head`, at most half the buffer) free; a buffered
                        chunked body may pass it by what it decoded, up to a trailer
                        reserve. http2's adapter points a bodiless request's head at the
                        decoded list and rebuilds a body request's fields in its buffer.
                        Tests `http_entries_test` (budgets, a full arena, entries behind
                        the head, pipelined reads to the buffer's end, a chunked body past
                        the reserve, the pipelined client) and a client case; mutations in
                        `libraries/net/http/tests/mutations.json` and http2's, killed.
                        - [ ] The parse cost before and after is not measured: the
                              machine's load stayed at 9 to 10 (another session's builds)
                              and `tools/perf/lock.py` did not get a quiet machine in 15
                              minutes. Compare `http_bench --filter "parse a"` on
                              linux-clang at the commit before the arena and after it,
                              and record both in the http README's Benchmarks.
                        - [ ] The adapter's trailer path (`head.trailer_fields`) has no
                              test: `http2::client` sends no trailers. Its mutation is
                              kept in http2's `tests/mutations.json` and survives.
                        - [ ] `research/cxx-exceptions-hot-paths/` builds the parser
                              against the live tree and no longer compiles (its copies
                              use `max_fields` and the old `feed`); left as the record of
                              its measurement.
                        A buffered chunked body is now at most the connection buffer less
                        its head and the trailer reserve (12 KiB of 16 KiB with the
                        defaults; it was the whole buffer), and a client's 4 KiB buffer
                        reads a response head into its first 2 KiB: accepted by the lead
                        without a config (2026-12-13), both documented limits answered
                        with an error, never truncated.
                        - [x] Caller-specified arenas, the owner's direction
                              (2026-12-13): "every request or response should have an
                              Arena associated with it for any allocations that need to be
                              made. the Arena is specified by the caller, so the caller can
                              control the ultimate lifetime of things." This supersedes the
                              buffer-carved arena above. Decided by Claude under the
                              delegation:
                              - The arena is an allocator concept (`vtr/allocators/`),
                                not one type. A span arena over caller memory, a pool
                                block and, after 13i, a heap-backed arena all fit it.
                              - **Server:** the composition supplies an arena source in
                                the server's config. Each request takes an arena from it
                                before its head is parsed. The field entries, trailers and
                                anything the handler allocates for that request (decoded
                                parameters, later 12d's JSON) come from it. Its lifetime is
                                the request's unless the handler takes ownership, for
                                example to keep a request past its response.
                              - **Client:** each request call takes the caller's arena
                                for its response. The response's fields and trailers live
                                there, valid for as long as the caller keeps the arena
                                (today a client's head fields die with its read buffer).
                              - **http2:** the adapter's requests and its client's
                                responses take arenas the same way. The rebuild of a body
                                request's fields into the request buffer goes away.
                              - **Budget:** `max_head` stays the head's byte budget (keys,
                                values and overhead). Running out of arena is the same
                                431 (server) or error (client), never a truncation.
                              - **Pay-for-use:** a composition that gives no arena source
                                gets a default one sized from `max_head`, so the
                                hello-world needs none. Nothing about the default adds
                                code when a source is given.
                              - The head reserve, the trailer reserve and the 12 KiB
                                chunked-body limit go with the buffer-carved arena. The
                                read buffer holds bytes only.
                              - Tests: an arena that outlives its connection (the fields
                                stay valid); one released early (a test shows the request
                                no longer uses it); an exhausted arena at each allocation
                                site; the frame budgets in `tests/frames.json` unchanged
                                or lower. 12d's `web` builds its routing and binding on
                                the same per-request arena (research/web-minimal-api.md,
                                once it lands).
                              Done 2026-12-13: `vtr/allocators/arena.hpp` has
                              `arena_allocator`, `arena_ref`, `arena_source`, `owned_arena`
                              and `block_arenas`. The source is an argument of `serve`,
                              `serve_connection` and `connection` (a template argument
                              defaulted to `default_arenas`), not a config field: a
                              pointer in `server_config` would compile the default in when
                              a source is given. Server, both clients, the http2 adapter
                              and its client take arenas; `request::arena()`,
                              `take_arena()`, `body_reader::arena()`; no arena is 503,
                              a full one 431 or a failed receive. `head_entries.hpp` and
                              its reserves are gone. Tests: `http_entries_test` and
                              `http2_adapter_test`'s arena cases; mutations in http's,
                              http2's and allocators' `tests/mutations.json`. Left:
                              - [ ] Parse cost before and after not measured: the load
                                    was 13 to 21 throughout (`tools/perf/lock.py status`).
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
                  - [x] Replace the test's "fits the 16 KiB class" with a per-coroutine
                        budget that fails on growth (a few hundred bytes over the
                        coroutine's own state), on both compilers.
                        Done 2026-12-13: `http_frames` runs `tools/frames/frames.py
                        check` on `http_test`'s DWARF against
                        `libraries/net/http/tests/frames.json` (each server coroutine's
                        measured frame plus 64 B, rounded to 64; a coroutine with no
                        budget, or a budget with no coroutine, fails too), on linux-gcc
                        (GNU-Debug) and linux-clang (Clang-RelWithDebInfo). A 256-byte
                        buffer added to `one_request` fails it on both (http's
                        `tests/mutations.json`); the tool's own tests and mutations are
                        in `tools/tests/`. The allocator test keeps its no-fallback check.
                        - [ ] Budgets cover the server's coroutines only: `client`,
                              `pipelined_client` and http2's are measured below but not
                              held to a budget.
                  - [x] The same scan over the other protocol servers (http2, tls,
                        netstack), with findings recorded. Done 2026-12-13
                        (`tools/frames/frames.py list`, both compilers):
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
                        tls has no coroutines of its own (sans-I/O; its streams are the
                        compositions'): nothing to measure there.
      - [x] C5: `vtr-worker.md`. Keep the self-review step added on 2026-12-13.
            Done 2026-12-13: R-9's six points (Read-before-Edit first, bounded reading,
            mutations in `tests/mutations.json`, the four report fields, the busy list in
            the brief, findings as unticked sub-items) and the 2026-12-13 self-reviews'
            agent-tagged recommendations (documents-only items and what they report,
            `//` edits in `.cpp` files, reserved decision numbers, `decisions.py check`
            and the removed-API grep after merging main, `--cmd` mutations for tools,
            surviving defensive mutants, `.claude/` documents versus configuration). The
            self-review step and every rule added on 2026-12-13 are kept.
            - [ ] Bounded reading says "the public header's comments"; point it at `check.py
                  outline` when C13 lands.
      - [x] C6: the `adversarial-review` skill's five close-out questions (section 2a,
            answered in the report; the timer question of decision 0093 kept).
      - [x] C7: the skills `upkeep`, `merge-worker`, `add-board`, `session-review`,
            `measure`. `merge-worker` holds the merge, self-review and worktree-removal
            order.
            Done 2026-12-13, in `.claude/skills/`. `merge-worker` also holds the brief
            (busy list, per-worker anchor lines, reserved decision numbers) and the checks
            after a merge; `CLAUDE.md`'s "Delegated work" bullet points to it.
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
      - [x] C8: `plan/rules.md`'s additions. The timer policy is "arming cannot fail",
            from the intrusive timer heap under way on 2026-12-13. Evidence:
            `plan/rules.md` items 8 and 9, "What a tick claims", "Resource policies",
            the two library obligations, the status vocabulary; rows in
            `.claude/README.md`. All advice except where a row names a check.
            - [ ] Stale "deadline cannot be armed" text outside `plan/rules.md`:
                  decision 0070 line 95, `usb/README.md` line 234, `rfc1035.md` row 23.
            - [ ] READMEs and plan files are not checked against the status
                  vocabulary; only matrices are (`compliance.py check`).
      - [x] C9: `tools/wait.py` caps its wait below the Bash limit.
            Done 2026-12-13: one call waits at most `--cap` (100 s; `--cap 0` for none),
            then prints `[waiting]` with the exact resume command (log `--offset`, the
            `--timeout` left) and exits 3, not R-5's 0, so `wait.py ... && next` does
            not run `next` early. `--match REGEX` waits for the processes whose command
            line matches, skipping itself and its shells; abbreviated options are
            refused. 15 tests in `tools/tests/test_wait.py`, each bounded by a small
            `--timeout`; eleven mutations in `tools/tests/wait_mutations.json` (55 s),
            all killed.
            - [ ] No CI stage runs `test_wait.py`: `ci.sh` runs `test_check_release.py`
                  (deps) and `test_decisions.py` (compliance) by name, not the directory.
      - [x] C10: memory and `plan/rules.md` (the repository part). Evidence:
            `plan/rules.md` "The owner's standing directions"; `CLAUDE.md`'s
            "Standing directions" line (C2) and the delegation pointer under "Scope";
            the ad-hoc conflict resolved for "decide and record" in
            `plan/adhoc/README.md` step 2. The machine part is the unticked item above.
      - [x] C11: `ARCHITECTURE.md`.
      - [x] C12: the hand-written maps (web-app builds, the device index, the area
            READMEs, `libraries/README.md`'s names table, `cmake/README.md`,
            `tools/test-runner/README.md`).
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
      - [x] C15: the small corrections. Done 2026-12-13: `CLAUDE.md`'s invariants name
            no phase (the error type, the hardware rule); `tools/README.md` opens with
            its command table (the ctest-label notes moved under a heading after it);
            `design/decisions/README.md`'s "accepted" now defers to `plan/rules.md`
            item 6. Already true before this item: `linux-fma` is in the README's preset
            list (`CLAUDE.md` points there), `plan/rules.md` no longer cites `peers.md`,
            and its status vocabulary uses `met`.

### Wave 3: the checks (light builds; three workers by tool)

Each check's failure message carries its remedy and an example path (B17). A check
lands after the wave-1 item that clears its backlog, or as a ratchet over it.

- [x] `check_release.py`: B2 (`## Files` both ways, ratcheted), B5 (README identifiers
      resolve, after A2), B18 (convention scans). The scans are in
      `tools/check-release/readme_checks.py`, their backlog in `ratchet.json` (521
      findings, only shrinks; an entry may carry an end date), each failing scan prints its
      remedy and an example (B17); `tools/tests/test_check_release.py`, 20 mutations
      killed. B2's backlog cleared (the last three sections written, `FILES_PENDING`
      gone); B5's matrix links written for seven READMEs and one stale name fixed. The
      open parts:
      - [ ] The ratcheted backlog: READMEs without the `Names:` line, headings outside
            the fixed set or out of order, test files not named for their component,
            config structs without `valid()` (`tools/lint/backlog.py names-line headings
            test-files config-valid` counts them). Convert a component when it is next
            opened (AW-25), or in a D-item pass.
      - [ ] B5's name check is a heuristic: a name resolves if its last `::` segment is
            any word in the tracked code, CMake or tools (not the component's own
            namespace), and single plain words, UPPER_CASE and camelCase names are not
            checked. Paths and test names are checked exactly.
      - [ ] B18's README-heading half is in `check_release.py`, not in lint, and the
            fixed set (`readme_checks.HEADINGS`) adds `Benchmarks` last and the driver
            title "Ownership, interrupts, allocation" to `.claude/rules/readme.md`'s order;
            the rule file should name both and the two `Names:`/`Compliance matrices:`
            lines (C4).
- [x] `check_deps.py` and the `deps` stage: B1 (component rows), B6 (anchors), B7 (no
      ticked item over a gap, after A7), B8 (no includes into another component's
      `tests/`, `examples/`, `fuzz/` or `detail/`, ratcheted), B10 (generated indexes).
      Done 2026-12-13: `tools/check-deps/docs_check.py` (B1; B6 as links, anchors and
      paths in code spans, ratcheted in `missing-paths.json`; B7 on `plan/phase-*.md`
      and `plan/upkeep.md`), `check_deps.py`'s foreign includes (B8, 31 cases in
      `foreign-includes.json`) with B17 remedies on its old messages too, and
      `tools/indexes.py` (B10: the review index from an `Index:` line in each report,
      the compliance and decision indexes). Each has a unit test in `tools/tests/` and
      a mutation spec beside it (42 mutations, all killed); `ci.sh deps` runs every
      `tools/tests/test_*.py`.
      - [ ] B11 (byte budgets, after C2).
      - [ ] B10's component rows of the area and backend tables (from the registry and
            a `Summary:` line per README); B1 checks that the rows exist.
      - [ ] The 47 paths in `missing-paths.json` (future components, paths relative to
            a component the text does not name, moved files) corrected or unquoted;
            `docs_check.py --prune` drops the fixed ones.
- [x] lint (`tools/check.py lint`): B3 (size limits ratcheted), B4 (no review ids, phase
      numbers or dates in comments and test names, ratcheted), B9 with E1 (public API
      comment coverage), B14 (oversized implementation headers), B15 (names and
      outputs; it needs a tidy run to size), B16 (comments above the wrong declaration).
      Done 2026-12-13: `tools/lint/source_lint.py` (a text scan, no build; one file in
      about 0.2 s, the tree in about 5 s) with the checks `size` (B3: the size rule now
      fails; `tools/size/exceptions.json` is its ratchet, recorded once at landing with
      19 files and 18 functions, then `--prune` only), `history` (B4: C++ comments, test
      names and CMake comments; 777 held in 305 files), `header-comment` and
      `type-comment` (B9: 17 headers, 1,009 types held), `header-bodies` (B14: 42
      headers held at their line count), `stranded-comment` (B16: none in the tree),
      `short-name` and `out-name` (B15's text scans: 4,997 and 39 held). Backlog in
      `tools/lint/ratchet.json`, shrink-only (a fixed entry fails until `--prune`; an
      entry of a file that is gone fails in `ci.sh deps`, which runs `--all`). Every
      failure prints file and line, every failing check one remedy with an example
      (B17). `--coverage` is E1's comment-coverage scan per component (today 37% of
      public types, 47% of multi-line public functions). `check.py lint` (and `gate`)
      runs them on the changed C++ and CMake files, `--format-only` included. Tests:
      `tools/tests/test_source_lint.py`; mutations:
      `tools/tests/source_lint_mutations.json` (48, all killed). B13 calls
      `source_lint.py --checks size,history,header-bodies,stranded-comment FILE`.
      - [ ] The ratcheted backlog of every check (short names, undocumented public types,
            history citations, headers of bodies for D7, out-parameter names, header
            comments for D11, size outliers): `tools/lint/backlog.py` counts it now.
            Convert a file when it is next opened, or in a D-item pass.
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
      clones) and C13 (`tools/check.py outline`).
- [ ] From the workers' self-reviews (2026-12-13), the tool gaps that this phase's own
      Python checks hit first:
      - [x] `tools/mutate.py --cmd CMD` (and a `"cmd"` field in `--spec` files), so a
            Python tool's unit tests can be the oracle. Each tool's mutations go in a
            spec beside its tests. A `.py` mutant that does not compile, a run of no
            test, an all-skipped run and a timeout are `[INVALID]` (`--self-test`).
      - [x] `check_release.py` reads every preset's test names from its CMake files
            (`tools/cmake_tests.py`), falls back to ctest where a tree is configured, and
            reports a preset it can read neither way as unchecked, not as failures;
            `ci.sh release` configures only linux-gcc (the manifest).
      - [ ] `compliance.py check` does the same for names it cannot look up in an
            unconfigured build tree.
      - [x] `ci.sh deps` notices a linux-gcc manifest older than the CMake files or
            `cmake/registry.json`, and reconfigures or says so: it names the newer file
            and configures again (80 s once, then 8 s).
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
      - [ ] After C3 to C15: each rule's state (enforced, ratcheted, advice) is a tag on
            its line in its home file, and `.claude/README.md`'s inventory is generated
            from the tags (the C1/C2 self-review: the state is kept twice and will
            drift); then CLAUDE.md drops its "Checked:" notes, toward ~120 lines.
      - [ ] The release ratchet (521 held, 2026-12-13) shrinks: one pass fills the 90
            `Names:` lines; one reorders the time and media READMEs' headings (~100);
            the test-file rule narrows to "no generic file name, the ctest target starts
            with the component" (~15 held, not 138); `check_release.py --findings`
            prints the ratchet JSON and `--prune` drops only fixed entries.
      - [ ] A decision record that retires a concept lists the retired phrases on a
            `Retires:` line, and `tools/decisions.py check` fails on a new hit outside
            history (`plan/history.md`, `plan/done/`, `plan/reviews/`,
            `plan/self-reviews/`, CHANGELOGs). Three "cannot be armed" texts survived
            0093's sweep. Also settle whether the Governs check covers `plan/`.
      - [ ] `tools/check.py gate` picks a platform's preset from its directory name
            (`cmd_gate`), so `platforms/rpi-3b` and `rpi-zero-2w` default to
            `kvm-x86_64`, where they don't build; read the registry's presets instead
            (the C7 worker, from the code; `add-board` says to pass `--presets` until
            then). A test with a board platform proves it.
      - [ ] `deps` without a configure: `cmake_tests.py` reads each component's `KIND`
            and `DEPS` from `vtr_library(...)` in the CMake files, so `check_deps.py`
            needs no manifest; until then, the tree-only checks run before the
            reconfigure (the deps worker: 75 s per CMake-touching merge).
      - [ ] `tools/indexes.py declare REPORT PREFIX`, so a new review's `Index:` line is
            one command (84 Read/Edit calls for 42 reports, 2026-12-13).
      - [ ] `tools/decisions.py`: exempt the area READMEs (`libraries/<area>/README.md`)
            from the Governs rule as it exempts the top-level indexes, then restore their
            decision citations; read the working tree, or warn on untracked files (it
            passed before a commit and found 29 problems after).
      - [ ] `fat_test` (80 s at load 20, 42 s quieter) and `gpsdo_test` (48 s) are near
            or past the one-minute limit: split or shrink their scenarios.
      - [ ] `run_serve_uefi` (kvm-x86_64) got no ready line within its 40 s (41.4 s, load
            about 25) in `ci.sh build-test` during the network-headers split; alone it
            passed in 15.3 s at load 23, with `web_app_uefi` identical per symbol to the
            base. The fifth QEMU test with a load timeout: the ready-line wait may need
            the load-scaled timeout the others want.
      - [ ] `a64_stack_overflow_qemu` (qemu-aarch64) took 177 s and missed its "vtr panic:
            unhandled exception" line in a six-preset `ci.sh build-test` under load; alone
            it passes in 6.2 s. Find what the run waits on under load and bound it.
      - [ ] `coro_exceptions_detached_qemu` (qemu-aarch64) timed out at 175 s in a
            four-preset `ci.sh build-test` under load (2026-12-14), with no line after
            the UEFI firmware banner ("coro chain ok", "coro scope ok" and the panic line
            missing); alone it passes in 6.7 s. Likely the UEFI boot stall filed under
            phase 13h's QEMU load failures (AAVMF stops before "BdsDxe: loading"); check
            that before looking in `libraries/core/coro`.
      - [ ] `kernel_smp_raspi4b_qemu` (qemu-aarch64-kernel) timed out at 357 s in the
            same build-test, stuck after "smp: 4 of 4 cores started" with no handoff line;
            alone it passes in 0.5 s. A run stuck for minutes is not slowness: it looks
            like a lost wakeup in the cross-core handoff or its doorbell under host load
            (a core waiting on an event already signalled). Reproduce under load (`stress`
            beside a loop of runs) and find the race.
      - [ ] `.clang-tidy`'s `HeaderFilterRegex` names `drivers/`, which does not exist,
            so tidy never reports in `hal/` headers: name `hal/` and ratchet the backlog
            it surfaces.
      - [ ] B15's tidy half: a full `readability-non-const-parameter` run against a
            fresh compile database, then enable it; a sampled `tidy_size.py` that refuses
            a stale database; `source_lint.py --survey CHECK [N]` for tuning a check.
      - [ ] `docs_check.py` flags placeholder tokens (`TIDY_RESULT`) left in plan files.
      - [ ] `test_wait.py`'s `test_waits_for_every_matching_process` saw 1 process, not 2,
            twice at load 17 to 30 in a worktree (it passes on main at load 15): find
            the race and make the test wait for both processes to exist.
      - [x] `mutate.py`: `--check --compile` (each mutant's file compiled alone), a
            per-entry `preset` so QEMU entries get the test's verdict, flushed `--spec`
            output, and `--union` for merging specs. Done 2026-12-14: `--compile` (with
            `--check`, only the compile), `--union SPEC [OTHER...]` (a conflicted spec's
            two sides too); the per-entry `preset` and the flush were already there.
      - [x] `mutate.py` runs each distinct oracle once on the unmodified tree and refuses
            the run when one fails (the 13h tool batch's self-review: a failing oracle
            made "18 of 18 killed"). Done 2026-12-14; `--no-baseline` skips it.
      - [ ] `check_release.py` enforces the 15-line Verification limit.
      - [ ] `mutate.py` builds an entry's test target before deciding it is a script
            test, and stops with "test binary not built" rather than building the tree
            and reporting INVALID; `--stale` lists entries whose `from` is gone;
            `--spec F --match TEXT` runs a subset. (Entries whose `from` is gone: done
            by `--check-spec`, below; `--match REGEX`: done 2026-12-14.)
      - [x] A mutation spec entry may be marked as an expected survivor (an unreachable
            branch, with its reason), so `mutate.py --spec` passes on a spec that records
            one (tls has one). Done 2026-12-14: `"expect": "survives"`, reported
            `[survives]`; killed, it fails the run.
            - [ ] Mark tls's survivor (and any other spec's recorded survivors) with it;
                  none was marked in this change.
      - [x] `mutate.py --check-spec`, run by `ci.sh deps`: every entry's `from` occurs
            exactly once in its file (14 http2 entries went stale after a file split
            with nothing to say so). `tests.md`: a spec must still apply after code
            moves. Done 2026-12-14 (with `--since REV` and `--append-to SPEC`); the
            nine stale entries it found (unwind 7, web 1, tls 1) were updated and rerun,
            all killed. Specs under `plan/` (review records) are not checked: 10 entries
            of `plan/reviews/2026-12-12-p13b-sd-lan95xx-mutations.json` are stale.
      - [ ] A file rename moves its entries in all three ratchet files (one tool, not
            hand edits).
      - [ ] `wait.py --cap` defaults to the timeout; `add-board` says a board README has
            the `Names: images ...` line.
      - [ ] `check.py` warns when a preset is unconfigured and says how much it will
            build.
      - [ ] Every `ci.sh` tier ends with a one-line verdict naming the failed stages, so a
            truncated read still shows a failure; `docs_check.py --files F...` for
            text-only work.
      - [ ] `ci.sh deps` skips its build-manifest stages when the diff has no code or
            CMake (211 s for a text-only branch); `check.py list` with no argument says
            how many components it shows (42 of 99).
      - [ ] `check.py test` and `gate` build only the targets the selected tests depend
            on. Label the rpi-3b script tests (`build-target:`); a one-driver worker
            built 2706 targets (939 s) and the whole clang tree (1841 s) for 5 tests.
      - [ ] `size_check.py --headroom COMPONENT`: files at or near their size entry, so
            a brief can say "split first, as a move".
      - [ ] D9: one deadline on the oldest send, re-armed at each completion, in place
            of a timer per slot (about 1 to 1.5 KB per lan95xx device for 16 slots);
            measure `sizeof(device)` before and after for both drivers.
      - [ ] `tools/sessions/stats.py --by-day`, and a count of rule-file loads, for E2's
            "after" numbers.
      - [ ] `tools/decisions.py renumber OLD NEW` and a reserve step for a worker's
            decision number (the timer heap: 0092 to 0093 took about 110 edits).

### Build and test time (from research/build-and-test-time.md; first in the build slots)

- [x] F1 (S): `CMAKE_CXX_SCAN_FOR_MODULES OFF` in `cmake/vtr.cmake` for every preset
      (decision 0005: no modules), then reconfigure. Every gcc compile is uncacheable
      today (`-fmodules-ts`, 18,667 ccache misses), and the scan edges cost 753 s.
      Landed: a gcc compile is a ccache miss and write, then a direct hit from a second
      checkout; `check.py lint` regenerates `build.ninja` before clang-tidy instead of
      building the whole linux-clang tree (no module map to build first).
- [x] F2 (S): `check.py test` builds a binary test's target in a fresh tree. ctest gives
      no command before the executable exists, so it builds the whole tree (939 s and
      2706 edges, against 18 for `lan95xx_test`). Either infer the target, or have
      `vtr_test`/`vtr_benchmark`/`vtr_example`/`vtr_fuzz` add a `build-target:` label.
      Landed: both (the labels, and `CTestTestfile.cmake` for a hand-written `add_test`);
      label selections anchored (`-LE '^long$'`). A fresh linux-clang tree's
      `check.py test lan95xx_test`: configure 5.2 s, build 0.9 s (9 edges, ccache hits).
- [ ] F3 (M): `build-target:` labels on the script tests (200 on linux-gcc, 54 of 55 on
      qemu-aarch64-kernel); `check.py` refuses a whole-tree build for a named test unless
      asked.
- [x] F4 (S): drop `<memory>` from `coro/frame.hpp`, `io/stream_util.hpp` and
      `sim/devices.hpp` (77k preprocessed lines each; about 450 CPU-s per tree and
      preset), and add a lint rule against heavy standard headers in public headers.
      Landed: none of the three reaches `<memory>`, `<ostream>` or `<format>` now
      (`-fsyntax-only` of each alone on gcc: 2.0, 2.1, 2.3 s before; 0.8, 1.0, 1.3 s
      after, load 11 to 14); `check.py lint`'s `heavy-include`, its backlog 4 items in
      2 files.
  - [ ] The backlog: `<memory>` in `allocators/std_adapter.hpp`, `<chrono>`,
        `<fstream>` and `<thread>` in `bench/bench.hpp`.
- [x] F5 (S): `find_package(Python3)` once at the top level (126 calls, about 127 s of
      each 130 to 160 s configure and regeneration). Landed: found once in
      `cmake/vtr.cmake`, the other 44 calls removed, `check.py lint`'s `find-python`
      refuses a new one; a fresh linux-gcc configure fell from 89.8 s to 11.3 s wall
      (41.7 to 3.8 s user, load 13 to 19).
- [x] F7 (S): `-fuse-ld=lld` on the hosted presets; measure link time before and after.
      Landed: `CMAKE_LINKER_TYPE=LLD` (preset `hosted-lld`) on the seven hosted presets;
      `linux-gcc` adds `-B/usr/lib/llvm-20/bin/`, because GCC takes `ld.lld` from `PATH`,
      where it is llvm-mos's. Relinking linux-gcc's 507 executables: BFD 25.2 s wall
      (sum 248 s, median 0.39 s), LLD 9.3 and 9.7 s (sum 92 and 94 s, median 0.14 s),
      load 13 to 16.
- [ ] F8 (S): after each merge, the lead prebuilds main at low priority so the cache
      holds main's state for the next worker.
- [x] F9 (S): `max_size=60G` in the user's `ccache.conf` (the default 5 GiB applies to
      any call without the launcher's settings); reconfigure main's trees that have no
      launcher (linux-fuzz, qemu-cortex-m, qemu-riscv32, linux-coverage).
  - [x] Main's four trees reconfigured from their presets (configure only): each has the
        launcher now.
  - [x] `README.md` ("Building") says what the user's `ccache.conf` should hold.
  - [x] `max_size = 60G` in `~/.config/ccache/ccache.conf`, written with the owner's
        approval on 2026-12-13; `ccache -k max_size` reports 60.0 GB.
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
  - [x] Every QEMU call goes through `qemu_run.qemu_binary()`, which defaults to the pinned
        build, and `tools/tests/test_qemu_binary.py` refuses a bare `qemu-system-*`. Its
        two mutations in `tools/tests/qemu_binary_mutations.json` are killed.
  - [x] The five QEMU presets' `ci.sh build-test` on 11.1.4 (2026-12-13, load about 14):
        - qemu-aarch64-kernel, qemu-cortex-m and qemu-riscv32 passed every test;
        - kvm-x86_64 failed 1 of 42 and qemu-aarch64 failed 1 of 34, each in a
          networked test that passes alone on both 11.1.4 and 8.2 (next sub-item).
  - [ ] From the RP1 SPI and I²C self-review (2026-12-13): `tools/wait.py` honours
        `--timeout` (it returns after 100 s whatever is given) or documents its cap;
        `mutate.py` counts a mutant stopped by a `static_assert` as killed.
  - [x] An image runs its own code inside an interrupt handler, on every no-OS HAL
        (x86_64 `vtr_isr_dispatch`, AArch64 `vtr_a64_exception`, RV32 `vtr_rv_trap`,
        Cortex-M `vtr_cm_irq`, and SysTick, which goes to `vtr_cm_unexpected` today): a
        hook an image registers, `noexcept`, with an image per preset that raises its
        timer interrupt and runs it. Device tests and latency measurement use it; 13j
        E6's two ISR sub-items depend on it (from the E6 self-review, 2026-12-14).
        Evidence: each HAL's `interrupt_hook.hpp` (`VTR_X86_64_INTERRUPT_HOOK`,
        `VTR_AARCH64_INTERRUPT_HOOK`, `VTR_RISCV_INTERRUPT_HOOK`,
        `VTR_CORTEX_M_INTERRUPT_HOOK`) defines a strong route over the HAL's weak alias
        (`vtr_isr_route`, `vtr_a64_route`, `vtr_rv_route`, `vtr_cm_route_system` and
        `vtr_cm_route_irq`); x86-64 saves the SSE state around the hook, RV32 runs it on
        the interrupted stack. `interrupt_hook_qemu` (`tests/freestanding/interrupt_hook.cpp`)
        on the five no-OS presets: the hook runs in the handler on the timer (SysTick on
        Cortex-M), another line is the HAL's alone, x86-64's SSE state survives it, and
        RV32's trap stack stays under half used. Pay for use: an image without a hook keeps
        each route an alias of the handler (`interrupt_hook_unused_footprint`,
        `footprint.py --alias`; `unwind_frames` byte-identical on kvm-x86_64, the same
        size on AArch64 and RV32). Mutations in `hal/x86_64`, `hal/aarch64` and
        `hal/riscv`'s `tests/mutations.json`, and Cortex-M's in `hal/cortex_m`'s.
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
  - [x] From the second tool batch's self-review (2026-12-14), before any further
        `mutate.py` feature: split it into a tools/mutate/ package (`apply`, `oracle`
        with the baseline, `compile`, `spec`, `cli`; `tools/mutate.py` stays the entry
        point; `ROOT` and `SAVE` become parameters, as `--at` rebinds them; the 50 entries
        of `tools/tests/mutate_mutations.json` move their `file`); then `--quiet` (only
        lines not `[killed]`, and the summary), `classify()` not reading a timeout line
        quoted in a unittest failure message as the oracle's, and `--check-spec --stats`.
        `tests.md`: a tool's own mutation spec runs its tests under that tool, so its
        environment and verdict markers stay out of the tests' failure messages.
        (Done 2026-12-14: tools/mutate/ with `apply.Tree(root, save)` in place of the
        globals; tests `tools/tests/test_mutate_*.py`, one per module; the spec's 68
        entries all killed.)
  - [ ] From the 12d host-options self-review (2026-12-14): `check.py list --tests NAME
        -p PRESET`; `mutate.py` prints the first build error of an INVALID mutant; the
        vtr-worker file says to run emulated cross-preset build-tests first or alone on a
        shared machine (aarch64's `m1_uefi_idle` timed out at load 20); `tests.md` gives
        the `(void)name` advice its own bullet. (The before-and-after `.text` mode is the
        size-delta tool above.)
  - [ ] From the 12d web router fixes' self-review (2026-12-14): an image-size delta tool
        against a base ref with a filtered symbol diff (one tool with the Intel NICs' and
        the web-app router's size requests); `check.py test` says when a script test forces
        a whole-preset build; `check.py list` falls back to ctest test names (`list
        m1_uefi` finds nothing today).
  - [ ] From the 12d HTTPS-on-host self-review (2026-12-14): `check.py test` refuses a
        test with no `build-target` label unless asked to build the whole tree (one cost a
        276 s full build); `lint --format-only` skips deleted paths instead of crashing;
        a `footprint.py diff` gives before-and-after size tables in one command.
  - [ ] From the 13j Block devices self-review (2026-12-14): `source_lint.py --headroom`
        shows how close a header is to its ratchet before editing (three headers went
        past their limit); `check.py list --test`; `check.py lint --changed`;
        `mutate.py --check-spec --since main`; a build-test FAIL line shows the failing
        test's time against its timeout and the machine load; a shared `settle` helper in
        async-io's `testing/thrown.hpp` (the catch-and-record pattern is in six test
        files); `tests.md`'s volatile-function-pointer advice narrowed to `noexcept` and
        terminate paths; the vtr-worker file says to configure every build-test preset in
        the background at the start (an unconfigured preset cost 156 s).
  - [ ] From the 12d Intel NICs self-review (2026-12-14): tools/footprint/sizes.py
        gives one line per image with `.text`, Berkeley text, data, bss and `.efi` size
        (with the web-app router self-review's `--against REF`); `tools/cmake_tests.py
        --diff REV` lists the ctest names a CMake change added or removed; the decisions
        rule says a citation from outside a record's Governs line extends the line in the
        same commit; `platforms/web-host/uefi`'s `uefi.hpp` templates move into
        `uefi_run.hpp` when the next item adds to it; a brief asking for sizes names the
        measure.
  - [ ] From the 13h tool batch 3 self-review (2026-12-14): `ci.sh deps --profile`
        prints each step's seconds (whole-stage times swing about 10 s with load);
        `registry.py --diff REV` prints the components whose namespace regex changed;
        `tests.md` says a parser's mutation entries are written with its tests, one per
        condition.
  - [ ] From the 12d web-app router self-review (2026-12-14): `tools/footprint/sizes.py
        --against REF` (before and after sizes in one table); a per-namespace text-bytes
        attribution tool; a test that `compliance.py` and `cmake_tests.py` read the same
        set of ctest names (compliance missed tests in `.cmake` files); the vtr-worker
        file says to take a size baseline before editing anything.
  - [ ] From the GCC co_await self-review (2026-12-14):
        - [x] `mutate.py --match` checks the whole spec first (done 2026-12-14: any
              selection, `--match`, `--only` or `--since`, runs `--check-spec` on its whole
              spec first, prints the problems, runs the selection and exits 1; tests
              `test_mutate_cli.py`, 3 entries in `mutate_mutations.json`, killed).
        - [ ] `tools/probe.py --like TARGET` compiles and links one file as a ctest target
              would; `tests.md` names `--check-spec` for a Python tool's spec; the
              vtr-worker file says GCC's bugzilla refuses automated clients; the C++
              expression helpers move from `source_lint.py` (1075 lines) into `cxx.py`;
              the 15 `await-operand` backlog sites are rewritten (none changes its result
              under GCC); `await-operand` reads a lambda with a trailing return type in a
              loop condition as an initializer list (no test).
  - [ ] From the 13j tls_stream self-review (2026-12-14):
        - [x] `ci.sh deps` checks that every compliance matrix and survey test citation
              names an existing `TEST_CASE` (a text scan, seconds; a renamed netstack test
              broke three rows that only `ci.sh compliance` saw, after the merge). Done
              2026-12-14: `compliance.py cases` (about 1.5 s), sharing `check`'s citation
              parsing; a survey's names also resolve against the `check('...')` names of
              a component's test script (tls's `interop_test.py`, 17 survey rows). It
              found one stale survey citation (`surveys/rfc8446.md` #182), fixed. Tests
              `test_compliance.py`, `test_ci_sh.py`; specs `compliance_mutations.json`,
              `ci_sh_mutations.json`, killed.
        - [ ] a header-only library's gate skips or shortens the standalone build (207 s
              for tls-stream).
  - [ ] From the 12d URI fixes' self-review (2026-12-14):
        - [x] `check_release.py` checks each README "(N cases)" against the test (a stale
              `web_fetch_test` count went unnoticed). Done 2026-12-14 as the `case-counts`
              scan of `readme_checks.py`: a static count of the `TEST_CASE`s in the test's
              linux-gcc sources (`cmake_tests.test_sources`), no binary; README.md and
              tests/README.md. It found `stability`'s stale count (17 for 19), fixed.
        - [x] `tools/tests/test_wait.py` is flaky under load (it failed a gate's deps step
              once and passed on rerun). Done 2026-12-14: the two `--match` tests killed
              their sleepers on a 0.3 s and a 0.5 s timer, which a late interpreter start
              could beat; they now act on wait.py's `[wait]` line.
        - [ ] the decision-record rule says an amendment's items sit under a `## Decision`
              heading for `decisions.py` to number them.
  - [ ] From the 12d hello-web self-review (2026-12-14):
        - [x] `cmake_tests.py` names the missing and duplicate tests when the counts differ
              (done 2026-12-14: `difference()`; a name registered more times on one side
              was reported as "same names, another order").
        - [x] `check.py gate` runs `ci.sh deps` first and stops on failure (done 2026-12-14,
              after the format and lint step, before any configure).
        - [x] `registry.py`'s `namespace_of` drops a `testing/` header's namespace only when
              another component owns it (exact, where today a namespace opened only in a
              testing header goes untracked). Done 2026-12-14 (`owners()`); every footprint
              gate's forbid regex on the linux-gcc manifest is unchanged (99 components),
              and so is `namespace_of` of every directory with a CMakeLists.txt under
              libraries/, hal/, platforms/ and examples/ (125, every preset's components).
        - [ ] the virtio transport, virtio-net and PCI device constructors say their
              arguments must outlive them (`headers.md`; it cost three UEFI boots);
              `tests.md`'s "Shared helpers" names where a fake goes when it needs
              dependencies the component under test may not have (`simulation`, as
              `sim_network`); a header moved between components is followed at once by
              `check_deps.py` and the footprint tests.
  - [ ] From the mutate split's self-review (2026-12-14): `mutate.py --narrow SPEC`,
        finding each entry's smallest set of killing test files, then narrowing
        `tools/tests/mutate_mutations.json` at its next full rerun (about 9 minutes loaded
        to about 3); `--union` and `--append-to` keeping the target spec's entry layout
        rather than one line per entry. The brief's `--quiet` and call-text lines are done.
  - [ ] From the 12d run-command self-review (2026-12-14): a shared helper in `qemu_run.py`
        that kills a guest still holding a test's forwarded port, for every QEMU test that
        can leak one; the import-by-path and literal-scratch-path brief lines are done.
  - [ ] From the 12d web coroutine handlers self-review (2026-12-14): `frames.py budget`
        writing budgets (done 2026-12-14: `budget SPEC BINARY KEY`), and specs covering
        several binaries; a standalone build of one
        component in `check.py` (GCC's `-Wmismatched-new-delete` showed only there and cost
        two six-minute gates; `build/standalone/<name>` takes about 40 s). The brief's
        lint-every-new-file line is done.
  - [ ] From the 13j E8 Streams self-review (2026-12-14): `hal/arm/tests/mutations.json`'s
        three failing entries: the `pl011.hpp` "transmit interrupt masked" mutant does not
        build (it drops `more`'s only read; write `(void)more;`), and the two
        `hal/aarch64/src/machine.cpp` QEMU entries (SPI enable, level SPI re-enable)
        survive, needing an oracle that sees the interrupt (a checked device-interrupt
        count in every demo mode, or `bind_irq` against a GIC model) and a check that
        `--cmd` rebuilds the image from the mutated file; a deterministic test for a send a
        requested cancel cuts short (uring's `cancel_asked`); a shared test helper
        recording a thrown code (about 60 lines repeated in four test files); a script
        listing a function's call sites; `no_shell_edits.py` letting a write into the
        scratchpad through (the `errors.md` audit rule is done). `mutate.py --since` and `--check-spec` and `build-test --keep-going`
        are filed above.
  - [ ] From the 12d web router self-review (2026-12-14):
        - [x] `tools/cmake_tests.py` keeps empty list items as CMake's `list(LENGTH)` does
              (done 2026-12-14: `list()`, `foreach(IN LISTS)` and `if(IN_LIST)` keep
              them; an unquoted expansion still drops them, as CMake does).
              - [ ] `web_refused_expect`'s item 0 (`"compiles"`, a workaround) may now be
                    `""`, with its comment; web was another worker's then.
        - [ ] a callgrind script counting instructions per operation, so a busy machine
              still gives usable ratios; `check.py lint --component` covering committed
              files; the short-name lint reading a lambda in a struct's base list as a
              one-letter member; a note in the footprint rule that sanitizer builds link
              their own `operator new` and static initializers, so a hosted gate forbids
              only the component's own symbols.
  - [ ] From the 13j E8 redesign-core self-review (2026-12-14):
        - [x] `mutate.py --spec F --check` (every `from` validated without building) and
              an `"expect": "survives"` field reported with exit 0 (done 2026-12-14).
        - [ ] `check.py tidy FILE...` (tidy on the translation units that include a
              header, before the gate); `check.py users NAME` (callers of a type grouped
              by component); `source_lint.py --since main`; `check_release`'s
              `config-valid` ratchet keyed by component and struct, not header path;
              `errors.md` or `tests.md`: a lease-released check in a handler holds the
              lease in an object outside the `try`.
  - [ ] From the 12d URI and arenas self-review (2026-12-14; the source_lint brief line
        is done):
        - [x] `mutate.py --check-spec` (entries whose `from` text is gone) and `--since
              REV` (done 2026-12-14).
        - [ ] `check.py test` warns when the selected tests build the whole tree; one
              `vtr::alloc::detail` namespace only (a second clashed with `pool.hpp`'s
              inline one); the new-library skill builds `-k` after a change to a widely
              included core header, before the gate.
  - [ ] From the 13j E7 elision self-review (2026-12-14):
        - [x] `frames.py check --propose` (measured plus 64, rounded up to 64) and
              `ci.sh build-test --keep-going` (done 2026-12-14).
        - [x] `frames.py list --instances` and `list --nested` (done 2026-12-14; `--nested`
              marks a callee nested N times in one frame `xN`).
        - [ ] A scan listing every test that reads an allocator's counters, run before changes to `coro` or the
              allocators; tools/bench/ab_bins.py alternating two saved binaries under the
              lock and printing the before/after table with the load; the `measure`
              skill's busy-machine fallback (once at the current load, both sides
              alternated, provisional, a rerun item); `code.md`: an elided callee lives
              as long as its caller, so size frame pools from spawned roots; briefs that
              fence off a component say what to do when a change there is unavoidable;
              the shell-edit hook resolving a `$VAR` that names the scratchpad.
  - [ ] From the 13j E8 boundary self-review (2026-12-14):
        - [x] `ci.sh deps` fails on `-fno-exceptions` or `-fno-rtti` set outside `cmake/`
              (done 2026-12-14: `tools/check-deps/exception_flags.py`; the barrier asm
              check and the http-parser comparison dropped the flags, and the root
              CMakeLists.txt's no-table frame carries `exceptions-off:` with its reason);
              `frames.py diff BEFORE AFTER`; `mutate.py --append-to SPEC`.
              - [ ] `benchmarks/compare/http-parser`'s recorded numbers were taken with
                    exceptions off; the next run of it records them with exceptions on.
        - [ ] `check.py lint` runs check_release's test-file naming rule.
  - [ ] From the 13j E7 self-review (2026-12-14): `tools/bench/collect.py --filter` (the
        measure skill says it passes one through; it has none) and `--compare`;
        tools/tree_at.py; a `frames.py elided` report of which callee frames were elided
        (done 2026-12-14: `frames.py elided BINARY [REGEX]`).
  - [ ] From the 13j E6 self-review (2026-12-14): tools/size/image_sizes.py with
        `--compare`; tools/footprint/runtime_bytes.py; `ci.sh build-test --fresh P...`;
        each toolchain file sets a `VTR_ALLOC_MAX_CPUS` CMake variable so the
        cxxabi-state gate stops parsing `CMAKE_CXX_FLAGS`; the merge-worker skill says a
        brief that sets a check's criterion cites the probe it came from, and names which
        gates have numeric baselines.
  - [ ] From the RP1 PWM, I²S and ADC self-review (2026-12-14): `check_release` reads
        untracked, non-ignored files too (or the gate warns first about untracked files);
        `mutate.py --spec F --match REGEX` (done 2026-12-14); a `ci.sh finish` runner for the report-time
        checks with one summary line each; `designware_i2s_test.cpp` (774 lines) split.
  - [ ] From the 13j E5 self-review (2026-12-13): tools/unwind/show_frame.py (one
        function's prologue with its decoded exidx or CFI); `map_sizes.py` promoted from
        `research/cxx-exceptions-rtti-noos/` to `tools/footprint/`; `mutate.py --spec F
        --validate` lists entries whose `from` doesn't match exactly once (done
        2026-12-14 as `--spec F --check`); a tidy failure
        on a cross-only source names `TIDY_CROSS`.
  - [ ] From the 13j E4b self-review (2026-12-13): `mutate.py` reports each mutant's
        result as it finishes and has a mode that builds every mutant before running any
        (done 2026-12-14: each line is flushed as it lands, and `--compile` compiles each
        mutant's translation unit first; it does not link or build the test);
        `check_deps`'s refusal of a quoted include in `libraries/` says to move the header
        to `include/vtr/<name>/detail/`.
  - [ ] From the 13j E4 self-review (2026-12-13):
        - `mutate.py` gets a compile-only pre-pass, so a mutant that doesn't build shows
          up in seconds (done 2026-12-14: `--compile`; a header's mutant in a partition
          entry: 4 s);
        - tools/footprint/by_library.py, a library's share of an image from the link
          map;
        - `check.py lint` routes tidy for a source missing from linux-clang's compile
          database to a preset that has it, replacing the `TIDY_CROSS` entries;
        - the new-library skill: boot a one-throw (or one-call) smoke image before
          writing host tests around a hand-built input format;
        - a tests rule: a check that only matters on 32-bit gets a 32-bit oracle where
          one exists, rather than a recorded survivor;
        - an upkeep pass renames the project accessors named `value()` (gpio, bcm2835,
          rp1, the gpio sim, buffer, sync) and empties the `value-call` backlog in
          `tools/lint/ratchet.json`.
  - [ ] From the RP1 GPIO self-review (2026-12-13): the two GPIO asm-check scripts
        (`hal/bcm2835/tests/gpio_asm_check.py`, `hal/rp1/tests/rp1_gpio_asm_check.py`)
        become one parameterized tool; `check_release.py` gains a names-only mode that
        needs no build; `mutate.py --append` records an entry only after it ran and was
        killed (done 2026-12-14 as `--append-to SPEC --why TEXT`).
  - [ ] From the RP1 endpoint self-review (2026-12-13):
        - a tests rule and a lint pattern against `.error() ==` on a result that may
          hold a value (undefined; it hid a surviving mutant). Use `error_or(...)`;
        - a constant that rests on another OS's driver behaviour rather than a public
          specification carries `// unverified: <source>`, so phase 15's checklist is a
          grep; hal/rp1's clocks and block constants get the tags first;
        - a fuzz seed generator lives in its component's `fuzz/`, never the scratchpad;
        - once `mutate.py` can check specs without building (it can since 2026-12-14:
          `--check-spec`), remove the parameter aliases in
          `hal/rp1/include/vtr/rp1/detail/chip.hpp` kept only for stable `from` text.
  - [ ] A build directory notices a changed toolchain file. A configured tree keeps its
        old toolchain flags until `cmake --preset P --fresh`, so after 13j E2 changed
        the freestanding toolchains, about 20 `*_unwind_tables` tests failed in a stale
        tree (found by the RP1 endpoint worker, 2026-12-13). `cmake/vtr.cmake` records a
        hash of the toolchain file and fails configure, naming `--fresh`, when it
        differs.
  - [ ] From the 13j E2/E3 self-review (2026-12-13): `mutate.py --only N`; `mutate.py`
        sets `PYTHONDONTWRITEBYTECODE` for its oracles (a stale `.pyc` let a mutant keep
        running after its restore) and deletes the restored file's `.pyc` on restore, for
        a `--cmd` oracle that resets its environment (the interrupt-hook self-review: a
        same-size mutant of `footprint.py` failed five gates) (both done 2026-12-14; the
        `.pyc` is also deleted when the mutant is written); `tools/bench/collect.py --wait`; `check.py gate`
        stops at its first failed build; a tests rule that a bound's test states the
        number, not the constant.
  - [ ] From the exfat benign-sets self-review (2026-12-13):
        - specifications are cited from their verbatim text, not a fetched summary: a
          rule in `.claude/rules/` for protocols and file formats, and a kept copy with
          its provenance (Microsoft's exFAT specification is Markdown in its win32
          docs repository) under research/;
        - a tools/size/headroom.py reporting the lines left under each ratchet and size
          entry (`source_lint` and `size_check` say `[ok]` at exactly the limit);
        - `--prune` takes a path, so it lowers only the entries a change touched;
        - `mutate.py --at REV`, to show a surviving mutation predates a change (done
          2026-12-14: a worktree of REV kept in `build/mutate-at/`);
        - a `repair_report::misplaced_removed` counter in exfat, and one `classify()`
          for its scan, with D3.
  - [ ] From the F6 findings' self-review (2026-12-13):
        - `libraries/platform/acpi/fuzz/tables_fuzz.cpp` copies its input into a global
          16 KiB buffer, which hides an over-read inside it: copy to a heap buffer of
          exactly the input's size (the rule is in `.claude/rules/tests.md`, "Fuzz
          targets");
        - the fat and exfat checkers' `marked()` and `mark()` are safe for any cluster
          number, not only for callers that checked first;
        - a tools/fuzz/seed.py that writes binary seeds, since Write cannot;
        - a preset per entry in `mutate.py` specs (an ASan-only mutation needed `cmd`)
          (done: an entry's `"preset"`; `--check-spec` looks its test up there);
        - briefs name the gates already failing on main.
  - [ ] From the caller-arenas self-review (2026-12-13):
        - `mutate.py --check-specs`, run in `ci.sh deps` with no build: each entry's
          `from` occurs exactly once in its file, its test is registered, and its filter
          matches a test case (three entries on main had gone stale through reformats
          and a move). Done 2026-12-14 (`--check-spec`, the test and filter from
          `tools/cmake_tests.py`); it found the three QEMU entries of
          `platforms/rpi-3b/tests/mutations.json`, which now name their preset;
        - `mutate.py` and `check.py build` refuse to run while the other holds the same
          checkout; `.claude/agents/vtr-worker.md` says why (a clang tree build was lost
          to a mutation run on the same sources). It also says: find callers with grep,
          not a tree build, and run `check.py lint` before a gate;
        - http2's frame-by-frame test peer moves into its `tests/harness.hpp`.
  - [ ] From the F6/F10 self-review (2026-12-13). A heap overflow in `fat` went unseen
        because no tier anyone runs includes ASan:
        - `ci.sh inner NAME` also runs the component's tests under linux-asan (`fat_test`
          takes 8 s there);
        - the outer tier runs linux-asan (265 s of ctest wall time at `-O1`) when its
          prebuild keeps that tree built; otherwise record why not;
        - done (2026-12-13, the F6 findings' fix): `ci.sh build-test` runs `run.py
          ctest`, which fails on an empty selection and passes `--no-tests=error`;
        - a tools/perf/ctest_times.py that sums and compares ctest logs;
        - `.claude/agents/vtr-worker.md`: code moved to a new file must pass `source_lint`
          (ratchet entries don't move with it); build only the targets a measurement
          needs, not the whole tree;
        - the six per-target `-O2` overrides: `sync_rings_test`'s goes after one ASan
          and TSan check; the five GPSDO and clock tests get scenarios that fit about
          20 s at `-Og`, with the long versions labelled `long`.
  - [ ] From the 13j E1 self-review (2026-12-13): a `decisions.py governs --diff` mode,
        so a rewrap is told apart from a real change; the merge-worker skill's brief
        asks for existing paths only in a Governs line, with planned ones in the text.
  - [ ] From the load-failures self-review (2026-12-13):
        - a reproduction stop rule in `.claude/agents/vtr-worker.md`: about 30 runs under
          the condition that failed (named in the brief), plus one harsher condition;
          then record the non-reproduction and add diagnostics so the next failure
          explains itself;
        - a new tools/repro.py: a loop runner that keeps every run's log and records the
          load;
        - `qemu_run.Guest` dumps the QEMU monitor state before killing a guest on
          timeout (opt-in by an environment variable);
        - `qemu_run.output_file()` listed in `.claude/rules/tests.md`'s shared helpers.
  - [ ] From the web minimal-API research self-review (2026-12-13):
        - `qemu_run.py` stops as soon as `--expect` matches: a 13 s boot took 32 s of
          wall time;
        - `check.py lint --format-only` formats C++ under research/ too, so probes can be
          formatted without `clang-format -i`. Then format research/web-minimal-api/;
        - `research/FORMAT.md` says how a `file:line` that a sub-agent read is checked
          before it is cited (the planned `cite_check.py`, or re-reading);
        - split research/web-minimal-api.md before 12d's routing item starts: the
          design (about 600 lines), prior art, and measurements;
        - a symbol-size tool that demangles GCC's names, and a compiler-by-flags matrix
          mode for `tools/probe.py`.
  - [ ] From the http frames self-review (2026-12-13):
        - `frames.py check` warns when one callee's frame is nested more than once in
          a caller's frame (HALO per call site; the DWARF has the nested frames);
        - `tools/perf/lock.py` refuses, or gives an estimate, when the load stays high.
          The `measure` skill sets a cut-off, after which the measurement is recorded
          as a gap instead of waited on (15 minutes were lost at a load of 9 to 17);
        - `check.py lister TEST`: compares the deps lister with ctest for one test,
          without running a gate. `.claude/rules/cmake.md` lists the CMake variables
          the lister understands;
        - a registry query listing the namespaces a component owns and the header that
          opened each (a forward declaration of `vtr::alloc` once made `http` own it).
  - [ ] From the 12d error-handler self-review (2026-12-14):
        - [x] a footprint gate can fail on size (`--max-text`), not only on symbol names,
              so a change to a shared header that grows every program is caught (the
              `raise` hook added 1 to 1.6 KB to programs that never opted in, and no gate
              saw it); the text-delta before and after is `footprint.py diff` above.
              `footprint.py check --max-text BYTES` bounds an image's `.text` sections,
              `--max-text REGEX=BYTES` the code symbols a pattern matches
              (`tools/tests/test_footprint.py`, mutations in
              `tools/tests/footprint_mutations.json`).
              - [ ] No gate passes it yet: a `--max-text` budget on a program that opts
                    out of the `raise` hook (hello-web's images, an example's), set from
                    its measured `.text` plus a margin. The images were off limits to
                    this worker and a budget needs them built.
        - [x] `check.py build` takes comma-separated targets, as `check.py test` does
              (`tools/tests/test_check_build.py`; mutations in `check_mutations.json`);
        - the web tests' run-loop fixture, now copied four times, is extracted (with
          12d's run-loop item).
        The vtr-worker brief: measure what an opted-out program pays while choosing a
        design, not after it lands.
  - [x] From the 13h storage-splits self-review (2026-12-14):
        - [x] tools/footprint/symdiff.py: a per-symbol size delta of two builds of one
              image, names folded, the check a split runs (or `footprint.py diff
              --symbols`). Landed as `footprint.py diff A B --symbols [--top N] [--ignore
              REGEX] [--same]` (`tools/tests/test_footprint.py`, `SymbolDiff`; mutations
              in `tools/tests/footprint_mutations.json`); `.claude/rules/headers.md` names
              it as a split's check.
        - [x] `tools/lint/move_entries.py`: moves ratchet, size-exception and
              mutation-spec entries with the code they name when a body moves to another
              file. `--from OLD --to NEW [--dry-run]`, decided by what each file yields
              now; `.claude/rules/headers.md` names it for a split
              (`tools/tests/test_move_entries.py`; mutations in
              `tools/tests/move_entries_mutations.json`).
              - [ ] Not yet run on a real split: the next header split is its first use.
        - [x] `check.py list --exact NAME`, and `size_check.py --prune --paths P...` so a
              prune leaves other components' entries alone (`tools/tests/test_check_list.py`,
              `tools/tests/test_source_lint.py`; mutations in `check_mutations.json` and
              `source_lint_mutations.json`). The vtr-worker file's "run every test" line
              uses `--exact`.
              - [ ] `source_lint.py --prune` is tree-wide still; a `--paths` for it is
                    open.
  - [x] From the 13h driver-splits self-review (2026-12-14), more split tooling (two
        workers asked; before the remaining headers):
        - [x] tools/lint/split_header.py: moves a header's out-of-line bodies to
              `detail/<file>_impl.hpp` without `inline` on templates, then calls
              `move_entries.py` (landed above) for the specs and lint findings. Landed as
              `split_header.py HEADER [--dry-run] [--keep-short N]`; it refuses what it
              cannot move safely and names the reason (`tools/tests/test_split_header.py`,
              whose fixture compiles and runs the same before and after; mutations in
              `tools/tests/split_header_mutations.json`). `.claude/rules/headers.md` names
              it as the split procedure. Tried in a scratch copy on fmath.hpp, e1000
              nic.hpp, servo two_dac.hpp and http client.hpp: each split header compiled
              with its component's tests (g++-14 `-fsyntax-only`).
              - [ ] Not yet used on a committed split, so its output has not had a
                    footprint diff. Formatting is left to `check.py lint --fix
                    --format-only`.
              - [ ] A `constexpr` function the rest of the header uses stays in place, so
                    fmath.hpp would go from 1,047 to 646 non-blank lines, 53% bodies, and
                    stay over the limit. Splitting it needs the dependent declarations
                    reordered by hand.
              - [ ] Members of non-template classes keep their bodies (the rule allows
                    it). Moving them to `src/` is by hand.
        - [x] `footprint.py diff --symbols` against a revision (`--base REV`), building the
              base in its own directory. Landed as `footprint.py diff --symbols --base REV
              TARGET [-p PRESET] [--workdir DIR]`: a git worktree and build directory under
              DIR, removed after, and a build here (`tools/tests/test_footprint.py`,
              `BaseDiff`, with git, check.py and ninja mocked; mutations in
              `tools/tests/footprint_mutations.json`).
              - [ ] Not yet run against a real build (this worker built no C++): its first
                    use is the next header split.
        - [x] `check.py gate A,B,C`, several components in one call. Lint, `ci.sh deps`
              and the freestanding link probe run once; each component's tests, release
              and standalone steps run for each, with a verdict line per component
              (`tools/tests/test_check_targets.py`, `GateSeveral`; mutations in
              `tools/tests/check_mutations.json`). Not yet run on real components (no
              build here).
  - [ ] From the 13h tools-batch-4 self-review (2026-12-14):
        - [x] a duplicate-aware ratchet diff (tools/lint/ratchet_diff.py; a set difference
              once dropped a repeated item), and `source_lint.py --record FILE...` to put
              backlog entries back without hand-written JSON. Landed: `ratchet_diff.py
              [--base REV] [--head REV] | --files OLD NEW`, and `--record [--checks A,B]
              FILE...`, which prints its changes in the same form
              (`tools/tests/test_ratchet_diff.py`, `test_source_lint.py`; mutations in
              `tools/tests/ratchet_diff_mutations.json`).
        - [x] `mutate.py --spec A,B,C` with one summary. One baseline over all the
              specs' oracles, entries labelled `SPEC#N`, `--match`, `--since` and `--check`
              across them; `--only` refused with several (`tools/tests/test_mutate_cli.py`;
              mutations in `tools/tests/mutate_mutations.json`);
        - [x] `check.py build`'s still-dirty check covers custom steps (the `.efi` post-link
              step), not only compile and link. The `.efi` and ESP are POST_BUILD commands,
              part of the link step the check already covered; it now also fails on a
              custom command's output that `ninja -d explain` finds missing, older than an
              input or built by another command line, and leaves out one dirty only after
              an always-run target (`tools/tests/test_check_build.py`, a fixture
              build.ninja run by ninja; mutations in `tools/tests/check_mutations.json`).
              Run read-only on main's linux-gcc and kvm-x86_64 trees: no custom output
              flagged;
        - [x] `move_entries.py` takes several destination files in one run: `--to NEW
              [NEW...]`, each taking in turn what it yields (`tools/tests/test_move_entries.py`;
              mutations in `tools/tests/move_entries_mutations.json`);
        - `size_check.py` uses source_lint's parser (`cxx.Source`) instead of its own
          scanner. Not done: the two scanners disagree tree-wide, and most of the
          differences are `cxx`'s errors, not size_check's. Over the 1,494 tracked sources
          (2026-12-14), size_check finds 396 bodies `cxx.declarations()` does not, `cxx`
          126 the other does not, and 4,786 shared bodies get different names. Four
          over-limit sets differ. `cxx` misses three `extern "C"
          LLVMFuzzerTestOneInput` bodies over the limit (netstack's `stack_input_fuzz`
          and `stack_input6_fuzz`, tcp's `connection_fuzz`): it reads `extern "C" int f()
          {` as a linkage block, then counts the lambdas inside as functions. It also
          reads `libraries/storage/fat/tests/fat_test.cpp` from line 83 to 1,319 as one
          function. Other misses: a member with a trailing `requires` before its body
          (bcm2835 `gpio.hpp`'s `poll`), the members after some constructors with
          brace initializers (`examples/web-app/app.hpp`), and `TEST_CASE` names without
          their literal (size_check keys `exceptions.json` by them). The comparison
          script is not kept; it set `size_check.functions()` against
          `cxx.Source.declarations()` per file.
          - [ ] Fix `cxx`'s scanner first (`extern "C"` function heads, a trailing
                `requires`, `TEST_CASE` names with the literal, the fat_test misparse).
                Then re-prune source_lint tree-wide, since its findings change, and
                compare again;
        - [x] phase files cite the command that counts a backlog, not a hand-written count
              (the header count read 32, 24 and 30 in one day). `tools/lint/backlog.py
              [CHECK...] [--rev REV]` counts every ratcheted backlog (source checks, size,
              README scans) (`tools/tests/test_backlog.py`; mutations in
              `tools/tests/backlog_mutations.json`); the open backlog sub-items of this
              phase and 13j's `value-call` cite it. Counts recorded as history in ticked
              items are left as they were.
        The lead's brief: a fix to what a check sees lands before work that prunes
        against it, and a scanner fix re-prunes tree-wide, never one component.
  - [ ] From the 13h split-tooling self-review (2026-12-14):
        - `split_header.py --try`: after the split, in a temporary copy, compiles the
          header's test sources and reports what moved and the line counts;
        - `mutate.py --check-spec --touching FILE...`: the specs in other components that
          quote an edited file (a `split_header` spec quoted `move_entries.py` and only
          `ci.sh deps` found it stale);
        - tools/lint/scanner_diff.py: the size_check-against-`cxx` comparison above, kept,
          for when `cxx` is fixed;
        - `split_header.py` reuses `cxx`'s declaration scan instead of its own (six scanner
          bugs came from the rebuild);
        - `test_check_build.py` runs real `ninja -n -d explain` on its fixture, so a change
          in ninja's wording fails loudly;
        - a kernels mode in `split_header.py` (refused `constexpr` bodies to a
          `detail/<file>_kernels.hpp` included first), only if more of D7's headers are
          like fmath; fmath itself splits by topic (`.claude/rules/headers.md`).
  - [ ] From the exception-traces research self-review (2026-12-14):
        - `probe.py --callgrind`: instructions per iteration of a marked loop, which load
          does not change;
        - tools/footprint/symbols.py: an image's symbol-table size (raw and front-coded);
        - `check.py lint --format-only` reports untracked files it skips, and
          `decisions.py check` lists the records it read new since main;
        - `research/FORMAT.md` says how to cite a web source read through a subagent.
  - [ ] From the 12d throw-capture self-review (2026-12-14):
        - `check.py build -p PRESET` with no target refuses unless given `--all` (a worker
          lost 17 minutes to a whole linux-clang tree build when it wanted one test);
          CLAUDE.md's line already says to name targets;
        - `mutate.py --check-spec` takes the `A,B,C` list form `--spec` takes;
        - `probe.py --compile-like TARGET FILE --include-first DIR`: one file recompiled
          with a target's flags against another header;
        - `ci.sh build-test --show REGEX`: the named tests' verdicts and times per preset;
        - the vtr-worker first-build step runs `check_release.py` for the component (its
          test-naming rule failed a first gate).
  - [ ] From the 12f decision-0106 self-review (2026-12-14): `tools/probe.py --cxx
        both` (one call, g++-14 and clang++-20, both results), and a tool that fetches one
        RFC section and quotes it verbatim (tools/rfc.py RFC SECTION; a second fetch was
        needed for RFC 9110 9.3.6).
  - [ ] From the network-headers split self-review (2026-12-14):
        - `footprint.py diff` compares every image of a preset against a base build
          directory in one run, and ignores the throwaway-credential arrays that each
          configure regenerates (`web_app::credentials::intermediate`, `leaf`);
        - `move_entries.py` takes several `--to` files in one run (a split into two
          detail files printed STALE for entries the second run moved);
        - `check.py syntax HEADER`: `-fsyntax-only` on every translation unit that
          includes a header, from the compile database, without ninja (forks' syntax
          checks took about 15 minutes each at load 22 to 31);
        - `docs_check.py` takes file paths, to check only what a change touched.
  - [ ] From the 13j Packet devices self-review (2026-12-14):
        - `check.py test` passes a case filter through to a test run inside a network
          namespace wrapper (the TAP tests);
        - [x] `check.py lint` runs `mutate.py --check-spec` on the specs of the components
              a change touches, so a moved `from` line is found before the mutation run.
              It checks a changed spec and every spec with an entry quoting a changed
              file (`tools/tests/test_check_lint.py`; mutations in
              `tools/tests/check_mutations.json`); about 2 s when specs are touched.
        - [x] `ci.sh build-test` reruns a QEMU test that timed out alone and reports a
              timeout that passes alone as a load timeout, apart from failures. When
              every failure of the run is a `qemu`-labelled test's timeout, `run.py
              ctest` reruns each alone; one passing is a `load timeout (passed alone in N
              s)` line under the preset's `[ok]`, one failing alone fails it. A run with
              any other failure is left as it is (`tools/tests/test_ci_labels.py`,
              `LoadTimeouts`; `tools/tests/test_ci_sh.py`, `LoadTimeout`; mutations in
              `check_mutations.json` and `ci_sh_mutations.json`).
              - [ ] The outer and last-line tiers' preset stages (`stage_preset`) do not
                    rerun a timed-out QEMU test alone; only `build-test` does.
        - the caller census before a family conversion is `check.py users NAME` above;
          the vtr-worker brief for a conversion asks for it first.
  - [x] From the owner (2026-12-14): plan What's left. `tools/plan.py left [PHASE...]
        [--milestone M] [--depth N] [--ids]` lists each open phase file's open items with
        counts, in the status table's order; `write` regenerates `PLAN.md`'s generated
        "What's left" section (one line per open phase with its counts and first three
        open items; a "Not started" status row over ticked items marked); `check`, in
        `ci.sh deps`, fails on a stale section and on a phase file in `plan/` with no
        open item. The generated-block markers moved from `indexes.py` to
        `tools/generated_block.py`, shared by both. Tests `tools/tests/test_plan.py`;
        mutations `tools/tests/plan_mutations.json` (25, all killed).
        - [ ] `plan/phase-13b-emulated-devices.md` has no open item: a stub whose body is
              in `plan/done/`, kept by its own text until the last line and the M5
              review, which "Closing a phase" now replaces. Its close is the owner's to
              approve; until then `plan.py check` lists it in `WAITING`
              (`tools/plan/report.py`) and prints a note.
        - [x] Status rows that say "Not started" over ticked items (12d, 12f, 13g, 13h,
              13j at this commit): the lead's sentences to update; the section marks
              them, and `plan.py check` notes them without failing. 13h, 13g and 13j
              rewritten at the merge (c3fd4f9c); 12d and 12f were no longer flagged.
        - [ ] From its self-review: `plan.py check` also notes "Done" and "Started" rows
              that disagree with the counts; `left --ids` takes the review-id prefixes
              from `indexes.py`'s report declarations, so only real ids are listed.
        - [ ] From the reorganization self-review: `plan.py sections PHASE` (open and
              ticked per heading); `plan.py find "FIRST LINE"` (wanted twice: the 0108
              self-review asked for it as `show`, after its item moved mid-task) (an item's phase, parents
              and open sub-items); `plan.py moves FILE` (a proposal's anchors unique, and
              each phase's count after its moves).
  - [ ] Research tooling, from the three research self-reviews of 2026-12-13:
        - tools/research/fetch.py (new): downloads files at a pinned revision and keeps
          a manifest of what was fetched;
        - tools/research/pdf_text.py (new): text from a PDF, with its columns kept
          apart, because `pdftotext` interleaved a paper's two columns into a wrong
          section number;
        - tools/lab/host_caps.py (new): which kernel modules, device nodes and test
          peers (hostapd, btvirt, `mac80211_hwsim`, `/dev/vhci`) this machine has;
        - docs_check checks that `research/README.md`'s table stays sorted by path;
        - tools/research/cite_check.py (new): each `file:line` cited from another project
          checked against a local checkout at its pinned commit. Two research documents
          had citations written from notes, and both had them wrong;
        - an inspect mode for `qemu_run.py` that runs `info qtree`, `info mtree` and
          `info registers` on a machine.
  - [ ] tools/qemu/qemu_caps.py (new), over QMP: a device's options and a CPU model's
        properties for the pinned build. `-cpu host,help` prints no `hv-*` properties,
        so the research worker had to grep QEMU's source for them.
  - [x] Two network tests fail under load, independent of the QEMU version:
        - `m1_uefi_e1000e_shipped` (kvm-x86_64, 21 s);
        - `mq_http_uefi_more_pairs` (qemu-aarch64, 9 s, "mq_http_test: a fetch failed").

        Reproduce each under `ci.sh build-test` with the machine loaded, keep the log, and
        fix the cause. A test that fails only under load is a defect, not a timeout to
        raise.
        - [x] `m1_uefi_e1000e_shipped`: reproduced 1 run in 10 at load 14 to 18 ("no
              \"link up\" from the image"; the serial log read "link p" and began with a
              stray "u"). The cause was in `m1_test.py`: QEMU shared the output file's
              offset with the test, so a write between `count_output`'s `seek(0)` and
              `read()` went to offset 0. `qemu_run.output_file()` opens the file
              `O_APPEND`; `tools/tests/test_output_file.py` shows the write lands at the
              end (mutation in `tools/tests/output_file_mutations.json`, killed). It then
              passed 40 runs in a row at load 9 to 23.
        - [ ] `mq_http_uefi_more_pairs` "a fetch failed" did not reproduce: 0 of 123 runs
              at load 7 to 24, with QEMU pinned to one busy CPU and with 64 fetches at
              once, and 0 in 9 runs of the preset's whole ctest. The test now prints what
              a failed fetch received (an empty, cut-off or 503 answer), so the next
              failure says which.
              - [ ] It failed again on 2026-12-14, in a four-preset `ci.sh build-test`
                    under load (10.9 s), by another path: the fetches passed ("96 of 96
                    answered, ... 15 answered 503 and retried"), but its wrk phase got
                    one non-2xx answer among 22,022 ("Non-2xx or 3xx responses: 1").
                    Alone it passed in 12.2 s. Find whether wrk's non-2xx is a 503 the
                    test should accept under load, or a lost answer.
        - [ ] qemu-aarch64 UEFI boots stall under load: AAVMF stops after its
              clear-screen, before "BdsDxe: loading", until something wakes QEMU's main
              loop. A monitor command sent after 180 s let the boot go on at once, and the
              image then served normally. It hit 4 of 123 `mq_http_uefi_more_pairs` runs
              and, in 1 of 8 runs of the preset's ctest, both `a64_null_deref_qemu` (one
              vCPU, no MTTCG) and `m1_uefi_https_shipped`. It looks like a timer wakeup
              that QEMU 11.1.4's main loop missed, not vtr code: find it in QEMU's main
              loop and timer code, then report it upstream or work around it.
        - [ ] `examples/web-app/tests/interop_test.py`, `examples/https/tlsfuzzer_test.py`
              and `examples/https/testssl_test.py` read a child's output file with
              `seek(0)` while the child writes to it: the same race. They move to
              `qemu_run.output_file()`.
        - [ ] `ci.sh build-test` keeps each run's log (a timestamped name, or the
              previous one rotated) instead of overwriting it: the two failures this
              item started from were lost when the next run overwrote their logs.
        - [ ] `kernel_bcm_raspi3b_qemu` (qemu-aarch64-kernel) failed 1 of 2
              `ci.sh build-test` runs under load: "system timer: a compare landed after
              its time", 4 of 5 matches, status 1. The demo arms a 20 ms compare
              (`platforms/aarch64-kernel/demo/bcm_demo.cpp:30`) and counts a compare the
              time already passed as a failure, so a vCPU stall over 20 ms fails it. It
              passed 5 of 5 runs alone (0.4 s). The demo retries a passed compare, or
              arms one far enough ahead that a stall cannot pass it.
- [x] F10 (S): `fat_test`'s crash-consistency cases (30 of its 41 s) become their own
      test; `tests.md` says at what load and preset the one-minute limit is measured.
      `fat_crash_test`; on linux-gcc at `-Og` 15.7 s, `fat_test` 3.4 s (load 8 to 14).
  - [ ] Finding: `fat_test` fails under ASan, at `-O0` and `-O1`, on main's source as
        well: "chains and entries out of range never reach past the volume" reads past
        the checker's bitmap (`checker::marked`, `check.hpp`) during `repair`.
- [ ] F11 (M): `ci.sh inner COMPONENT --dependents`: the dependents' tests from the ninja
      graph, naming the outer tier when the closure is over budget.
- [ ] F12 (S): build-cost tools: `check.py build` prints its edge count before it builds;
      a `check.py ccache TARGET` mode (one compile with ccache's log, its verdict); edge,
      header fan-out and test cost scans from the research's scratch scripts.
- [x] F6 (M): optimization levels for the debug presets. Decided by Claude, 2026-12-13,
      under the owner's delegation:
      - linux-gcc builds at `-Og`, GCC's level for the edit-compile-debug cycle, which
        keeps variables and stepping usable;
      - linux-asan and linux-tsan build at `-O1`, the level the sanitizers' own docs
        recommend, with frame pointers kept for their traces;
      - linux-coverage stays at `-O0`, so line counts stay exact;
      - linux-clang stays `RelWithDebInfo`.

      Why: the tiers' time limits are the owner's rule, and twins run 10 to 23 times
      slower at `-O0` (`m1_sim_igb`: 5.10 s user on gcc, 0.49 s on clang). The sanitizers
      still catch at `-O1` what they catch at `-O0`. And `-Og` and `-O1` exercise the
      optimizer's view of undefined behaviour, which `-O0` hides.

      How:
      - per preset, in `CMakePresets.json` (`CMAKE_CXX_FLAGS_DEBUG`), not per target,
        so no test runs at a level its preset doesn't name;
      - test, ASan and TSan times are measured before and after on the same load and
        recorded in research/build-and-test-time.md;
      - new `-Wmaybe-uninitialized` or other warnings that `-Werror` turns into failures
        are fixed in the code where real. A false positive is suppressed at its site,
        with a comment, never preset-wide.

      Kept as-is if the measured test time falls by less than half.

      Measured (research/build-and-test-time.md, section 5a): linux-gcc's test sum 4,408 s
      to 1,226 s (wall 619 to 167 s); the 36 heaviest ASan tests 2,902 s to 490 s; the
      full ASan suite 1,987 s at `-O1`; TSan unchanged within the load's noise.
  - [ ] The six tests with a per-target `-O2` (`gpsdo_test`, `gpsdo_capture_test`,
        `gpsdo_ensemble_test`, `clocksim_hat_loop_test`, `sync_rings_test`,
        `gpsdo_hat_twin_test`) keep it, against "no test runs at a level its preset
        doesn't name": at `-Og` `gpsdo_test` took 84 s and `gpsdo_capture_test` 53 s
        (17 and 6 s at `-O2`). Removing them needs smaller scenarios, or the owner's
        acceptance of the override.
  - [ ] `-Og`'s debug quality in GDB is not measured.
  - [x] Finding: `ci.sh build-test linux-tsan` selects `-L '^tsan$'`, a label no test
        carries, so it builds the tree and runs no test; the outer tier's `TSAN`
        selection (`tools/ci/run.py`) is right. Fixed: `build-test` runs `run.py ctest
        PRESET`, the tiers' `PRESETS` selection; a selection listing no test fails there
        and in a tier's stage, and `tools/tests/test_ci_labels.py` checks each `-R`
        selection against the tests the preset registers.
  - [x] Finding: `fat_test` failed under ASan ("chains and entries out of range never
        reach past the volume"): the checker looked a directory entry's first cluster up
        in its bitmap before range-checking it, so a cluster past the volume read past
        the caller's bitmap. Fixed in `check.hpp`, with a test that fails without ASan;
        the fuzz target's bitmap is now the volume's exact size on the heap, with two
        seeds that reach the path (exfat's fuzz target the same; its checker had no such
        read).
  - [ ] Finding: `ntp_full_interop_chrony` takes 100 to 103 s on linux-gcc at either
        level (it waits on chrony), over the one-minute limit; it failed in the `-O0`
        run (load 12).
  - [x] Finding: linux-fuzz (ASan at `RelWithDebInfo`) has no `-fno-omit-frame-pointer`.
        Added in `CMakePresets.json`.
  - [x] Finding: `exfat_fuzz` traps within 2 minutes on its repair invariant: after
        `repair()`, `check()` still counts orphan entries (4 of 4 left on the input found).
        `scan_step` counts a secondary entry that follows a non-file primary (bitmap,
        up-case, label, GUID: `s.foreign`) as an orphan, but repairing it keeps such an
        entry, so check and repair disagree. Decide which is right (exFAT 1.00 section
        6.3: benign primaries have secondaries, critical ones do not), make both agree,
        and add the input as a seed once it passes. Both were partly wrong: the input's
        entry is an unknown benign primary (0xBE) with SecondaryCount 4, whose four
        secondaries are its set (6.3.2, kept unmodified by 8.2), so check() no longer
        counts them; a secondary past a benign primary's count, or after a bitmap,
        up-case or label entry (no SecondaryCount, 7.1 to 7.3), is an orphan that
        repair() now deletes. One classification, `scan_state::orphan()`, serves both;
        `exfat_check_test` covers it, and the input is the seed `repair_benign_set`.
  - [x] Finding: an unrecognized critical primary entry is skipped like a benign one.
        exFAT 8.2 makes one in the root invalidate the volume and one in another
        directory (or any critical primary but a file there) invalidate that directory;
        neither mount nor check() reports it. Now the mount fails with `unsupported` on
        an unknown critical primary in the root, so repair never runs there: deleting an
        entry whose meaning this library does not know could lose what a newer
        implementation keeps in it. `check_report::invalid_directories` counts a
        subdirectory holding a critical primary other than a file, and repair deletes
        such an entry (its secondaries then go as orphans), which keeps the directory's
        files; listing skips it. Tests in `exfat_check_test`, eight mutations killed.
  - [x] Finding: exfat's mutation "a growing directory's set is copied into its parent,
        not updated in place" (`tests/mutations.json`) survives `exfat_test`, at this
        branch's base as well (so not from the checker tests' move): no test now fails
        when the set is updated in place. Killed by the new case "a growing directory's
        set is copied into its parent, the old one deleted" (the set's position changes
        and its old file entry is unused).

### Wave 4: structural code work (the two build slots, in turn)

Comment-only items first; they can run beside the others, because each needs only its
component's inner tier.

- [ ] D1: "mirrored in `<path>`" comments at every fork; a `static_assert` or comparing
      test where one is possible.
- [ ] D2: the thirteen unwritten contracts, as code where possible.
- [ ] D11: comments by the code rule for the audio libraries and the lowest-coverage
      components.
  - [x] The eleven audio libraries' headers, with the stage protocol written out in
        `audio_process/cascade.hpp`; pools, wide, coro, uring, simulation,
        `quic/connection.hpp` and `tls::detail::core`'s state fields and the fields its
        derived classes write. Comments only, each header compiled alone.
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
  - [x] Every component README but the six below: Verification at most fifteen lines,
        the evidence in `tests/README.md`, API restatements replaced by header pointers,
        dated "not measured" notes naming the benchmark; the six long openings
        (`riscv`, `tcp`, `dns`, `machine`, `cortex_m`, `core-cache`) shortened.
  - [x] Prose mutations that name their edit moved to `tests/mutations.json` (784
        entries in 43 components), each statically checked (its `from` occurs once, its
        test and filter exist). Run: fmath 10, cadence 39, sync 7 (`cmd`, the sharded
        test), rpi-3b 3 (QEMU), all killed after three reconstructions were corrected
        (two did not build, one changed an MDC row the test does not probe).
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
- [x] D13: dead items, `HOSTED_ONLY`, pre-release shims. Done 2026-12-13, each item
      re-verified first: `vtr_library`'s `HOSTED_ONLY`; `executor::schedule()`;
      `sim::op_payload::kind`; `stream_cases::fill` (now `pattern_byte`, used by the six
      copies of the pattern); `write_all_gather`'s two `(void)a;`; `tmp117::cfg::eeprom_busy`
      (the polled bit is named `unlock_eeprom_busy`); `request_fields::broadcast` defaults
      to false; `x509::decode_ecdsa_signature` (survey row 88 cites crypto's DER tests);
      `audio-process`'s shims (the positional `bind`, the `basic_progress` specialization,
      `overlap`, the `conflicts`/`conflict_fault` serial-child protocol, the pre-detail
      layout assertion, now a pay-for-use one). Mutations in the components' specs.
- [x] D14: limits refuse instead of truncating. The mdns hostname (`valid_hostname`,
      `max_hostname`), `monitor_config::recover` (`source_monitor::valid`, 3 to
      `max_recover`), the TLS client's extension record (`extension_types`, any type); `dhcp::build`
      was done by A5 (`max_request_size`, commit e5db186f). `http::limits::max_fields`
      capped at `max_fields_storage` is superseded by the http frame work of this phase
      (the owner: the header limit becomes total header bytes; `max_fields` and
      `max_fields_storage` go). Other truncations of the same shape found:
  - [ ] `dhcp::build` cuts `request_fields::hostname` to 63 octets for option 12
        without a word (`dhcp.hpp`, the `opt(12, ...)` line).
  - [ ] `stability` telemetry cuts an estimator's `prefix` to `max_prefix` bytes
        (`telemetry.hpp`, `format_name`; documented, not refused).
  - [ ] `http2::connection_config::max_pending_pings` over the PING storage is capped
        by `pings_.size()` without a word (`connection_receive.cpp`).
- [ ] D12: the cheap renames.
- [ ] D19: `mdns_test.cpp`'s boolean scenarios record and check fields.
- [ ] D22: `allocators/pool.hpp`'s freestanding shape in a preset the inner tier builds.
- [ ] D23 (phase 13j's first boundary): `noexcept` checks for callbacks and handlers, with
      `static_assert(std::is_nothrow_invocable_v<...>)` in the concepts that accept them,
      in `io`, `executor`, `timer`, `http` and `http2`.
- [ ] D10: each "two components, one job" row.
- [ ] D18: the smaller forks (gem and e1000, the i2c and spi simulators, the
      `mps2-an505` and `riscv32-virt` runtimes, the two `console_hold` copies).
- [ ] D9: one USB bulk packet-device core for `ecm_device` and `lan95xx`.
- [ ] D4: `usb/host.hpp` for two controllers; the abandonment case in the stream,
      datagram and packet contract suites.
- [ ] D3: `fat` and `exfat`: a shared `sector_cache` and value types; both headers split.
- [ ] D7: header splits by the header rule (`xhci`, `mdns/responder`, `http/pipeline`,
      `virtio/net`, then the B14 list); `class stack` grouped by protocol.
      - [x] The drivers: `hal/xhci`'s `xhci.hpp` (1,727 lines to 513, its bodies in
            `detail/xhci_impl.hpp` and `detail/xhci_events.hpp`), `hal/virtio`'s
            `net.hpp` and `blk.hpp`, `hal/cadence`'s `gem.hpp`, `hal/lan95xx`'s
            `lan95xx.hpp`, `hal/dwc2`'s `dwc2.hpp`, and `libraries/platform/usb`'s
            `cdc_ecm.hpp` and `testing/sim_host.hpp`, each a pure move into `detail/`:
            their `header-bodies` entries and the two size exceptions are gone, the
            short-name and history findings moved with the bodies, and the mutation
            entries point at the detail files. Out-of-line template members carry no
            `inline`, and the two non-template `either_cancel` constructors stay in their
            class; every image's `.text` total is then identical to the base's on
            kvm-x86_64, qemu-aarch64-kernel and qemu-aarch64 (with `inline`, kvm-x86_64's
            virtio images grew by 240 to 1,280 bytes). Compared by section totals, not
            per symbol.
      - [x] Rerunning the drivers' moved mutation entries (`--match detail/`) found five
            not killed, none caused by the move. Three fixed in the specs: xhci #3 and
            #15 were INVALID (their `to` left `iface` and `usable` unused, an error under
            -Werror); with `(void)iface;` and `&& false` both are killed. lan95xx #3 has
            `"expect": "survives"` (its `why` gives the equivalence) and runs as an
            expected survivor.
      - [ ] Two of the drivers' mutation entries survive (not rerun at the base; code
            and tests unchanged by the move): xhci #4 (SET_CONFIGURATION marks every
            endpoint stale) and usb #33 (`bounced_`). Add the tests that kill them.
      - [x] The storage headers on the `header-bodies` ratchet, each a pure move into
            `detail/`: `partition.hpp`, `sd/card.hpp`, `sd/testing/sim_card.hpp`,
            `sdhci.hpp`, `nvme.hpp`, `fat/check.hpp`, `fat/fat.hpp` (three detail files)
            and `exfat/exfat.hpp` (three). Out-of-line template definitions carry no
            `inline`: clang gives an explicit `inline` an inlining hint that an in-class
            body lacks, which grew `storage_demo_uefi` by 5440 bytes of `.text`. Without
            it `storage_demo_uefi` and `rpi_3b_sd` match main per symbol; GCC's
            `sd_test` and `sdhci_test` objects are about 1.1 KB larger (no GCC image
            includes those headers). Every changed component's tests pass on linux-gcc
            and linux-clang.
      - [x] The network protocol headers on the `header-bodies` ratchet, each a pure move
            into `detail/` in its own commit: `mdns/responder.hpp` (1,620 lines to 532;
            `detail/responder_impl.hpp` and `detail/responder_answer.hpp`), `dhcp.hpp`,
            `dhcp6.hpp`, `dns/resolver.hpp`, `ip/icmp6.hpp`, `ntp/engine.hpp`,
            `phy/phy.hpp`, and `tls`'s `client.hpp` and `server.hpp`. Template
            definitions carry no `inline`; the non-template parsers and builders keep
            theirs. `tools/lint/move_entries.py` moved the ratchet, size and mutation
            entries; `--prune` dropped the nine `header-bodies` entries, mdns's file-size
            exception and the two `type-comment` entries the class comments fixed. Every
            `.elf` image of kvm-x86_64, qemu-aarch64-kernel and qemu-aarch64 matches the
            merge base per symbol (`footprint.py diff --symbols --same`), but for
            `web_app_uefi_tls`'s two certificate arrays, which differ by a byte because
            each configure makes fresh throwaway credentials. GCC -Og inlines a body
            declared inline (an in-class one is) and not an out-of-line template
            definition, so `mdns`'s `kinds_of` and `tls::server`'s `retry_invariant` stay
            in their classes: then twelve linux-gcc example executables (`web_app_linux*`,
            `web_app_tap*`, `m1_sim*`, `hello_web*`, `https`, `sntp_tool`,
            `reverse_proxy`) match the base per symbol too.
      - [ ] The other headers on the `header-bodies` ratchet (`tools/lint/backlog.py
            header-bodies` counts them; `tools/lint/split_header.py` splits one; six of
            them recorded by the size_check scanner fix below),
            `http/pipeline` among them, and `class stack` grouped by protocol.
      - [x] The header rule says how a split is checked: no `inline` on template
            definitions in `detail/`, and the clang images that include the header are
            compared per symbol with main's (`.claude/rules/headers.md`, "What goes
            where"). A script could do the comparison: a split's images, at main and
            at the branch, per symbol. The rule names the commands: two `check.py build`
            runs, then `footprint.py diff MAIN BRANCH --symbols --same`.
            - [ ] Building the images at main as well is by hand (a `git switch` or a
                  second worktree); a script that builds both and compares is open.
      - [x] `tools/check.py build -p PRESET TARGET` reported `[ok]` in 0.2 s for the image
            targets `storage_demo_uefi`, `rpi_3b_sd` and their `.elf` paths while
            `ninja -n -d explain` found them dirty, and left the ELF stale; `ninja -C
            build/PRESET TARGET` rebuilt them. Find why and make it build what it names.
            Found: it had built them. The session's transcript shows the dirty
            `ninja -n` ran right after a `git switch`, before any build; the 0.2 s builds
            were ccache hits (the presets' compiler launcher), and the ELF `check.py`
            left matched the one `ninja` rebuilt, byte for byte. The images differed from
            main for a real reason (the `inline` hint). So the line now says what ninja
            did (`N steps`, `up to date`), and a dry run after the build fails it when a
            compile or link step of a named target is still out of date
            (`tools/tests/test_check_build.py`, a hand-written build.ninja; mutations in
            `tools/tests/check_mutations.json`).
      - [x] `tools/size/size_check.py` reads a `template <class V>` head before an
            out-of-line definition as a class scope and does not measure the functions
            under it; `fat/detail/check_impl.hpp` writes `typename V` to get around it. A
            scanner fix changed results tree-wide, so it needs its own item. A member
            template's head (`template <class F> void doom(...)`) or a class template's
            `class L` parameter does the same: in `xhci/detail/xhci_impl.hpp` and
            `xhci_events.hpp` the size and short-name checks see almost none of the
            bodies (12 of the 13 short-name locals listed for `xhci.hpp` went unseen there
            and were pruned as fixed, though the code is unchanged). Fix the scope
            classifier and record what it then finds. Done: the
            class-key test skips `template <...>` lists (nested ones whole), and
            `check_impl.hpp` says `class V` again. The scanner now finds 531 more
            function bodies, all member or out-of-line templates; what they hold was
            already in the tree and is now recorded, not new debt: one function over
            the size limit (`http_test.cpp`'s `stream_handler::stream`, 164 lines, in
            `tools/size/exceptions.json`), six headers over the `header-bodies` limit,
            and `short-name` findings in 44 files: 63 items recorded, 20 of them renamed
            from an unknown (`?`) or wrong function (`requested`, `empty`), so 43 more
            (`tools/lint/ratchet.json`).
            Tests: `tools/tests/test_source_lint.py` (`Size`); mutations in
            `tools/tests/source_lint_mutations.json`.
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
- [x] The missing ECM transmit deadline in `lan95xx`. Each send has `tx_limit`
      (`transmit_limit`, 2 s) as `cdc::ecm_device`'s: a slot's own cancel source and
      `T::deadline`, `stop()` canceling each slot (`torn`, not a timeout), the slot and
      its lease freed only at the terminal completion, `tx_timeouts` counted. Tests
      "sends a device never takes time out at tx_limit and free their slots", "a send the
      device takes within tx_limit is not canceled", "a send canceled by stop is not a
      timeout" (the model's `nak_out`); mutations in `hal/lan95xx/tests/mutations.json`.
      - [ ] A send canceled at its deadline after some packets moved leaves the device
            inside a frame; whether it resynchronizes at the next short packet or
            misframes until a restart is undocumented and unmodelled (README, Known
            hazards). Decided (the lead, 2026-12-13): assume it misframes. A timeout
            after any bytes of the transfer moved stops the device, so the supervisor
            runs detach and start (Lite Reset). One with nothing moved only frees the
            slot. Phase 15 may relax this once a board shows the device resynchronizes.
            Implement it with a model case and a mutation.
      - [ ] The slot kept until a controller that ignores the cancel lets go is tested
            for `ecm_device` over the DWC2 model (`dwc2_test`), not for `lan95xx`: the
            code path is the same, and D9 shares it.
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
      - [x] The method: `tools/sessions/stats.py` (`--until`/`--since` select sessions
            by start; tests in `tools/tests/test_session_stats.py`). It counts tool calls
            by id, so its numbers are lower than chapter 8's, which counted lines.
      - [x] Before C2 (`stats.py --until 2026-12-13T19:25`, run at 19:30 UTC):

            | Median per session | Lead (18) | Sub-agent (159) |
            |---|---|---|
            | Calls before the first edit | 13.5 | 28 |
            | Searches | 125 | 35 |
            | Text returned by Read | 0.268 MB | 0.204 MB |
            | Tool error rate (pooled) | 1.60% (1.74%) | 1.61% (2.21%) |

      - [ ] After C2: `stats.py --since <C2's merge time>`, once about ten lead
            sessions and fifty sub-agents have run on the new layout.
      - [ ] At M5.
- [ ] E3: the `upkeep` pass (C7) after each batch of merges, its counts kept as a trend.
- [ ] E5: the review's scorecard repeated at M5.

## Overlap with `plan/upkeep.md`

The upkeep list's navigability items (the `class stack` split, the `fat.hpp` and
`exfat.hpp` splits, the remaining `## Files` sections) are carried by D7, D3 and D17
here; `plan/upkeep.md` points to this phase for them.

Exit criteria: every item above ticked or written `partial: <gap>` with the owner's
acceptance; the review's scorecard repeated (E5) and better than at 730e3108.

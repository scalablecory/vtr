# Phase 13h: agent workability: ticked items

The ticked items of [phase 13h](../phase-13h-workability.md), an open phase,
moved here on 2026-12-14 (plan/rules.md, "What a tick claims"), each with its
original text, in its original order, under the phase file's headings. The
phase file keeps a one-line stub for each. An "Under:" line names an open
parent that stayed in the phase file; an unticked sub-item of a ticked item
stayed there too, under its stub.

## How it fans out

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
      - [x] Two rules the review drafted wait for their checks to be true: "no include
            of another component's `detail/` or `tests/`" (B8) and the header size rule
            (B14) are written in `headers.md` and `tests.md` as advice until then.
            Done 2026-12-13: both checks landed; `headers.md` names them as ratcheted.
- Under: Then, in parallel, each into the files C2 created: (open)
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
            - Under: Found here, not caused here: linux-clang `http_test` "a... (open)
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
                  - [x] The same scan over the other protocol servers (http2, tls,
                        netstack), with findings recorded. Done 2026-12-13
                        (`tools/frames/frames.py list`, both compilers):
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
      - [x] C6: the `adversarial-review` skill's five close-out questions (section 2a,
            answered in the report; the timer question of decision 0093 kept).
      - [x] C7: the skills `upkeep`, `merge-worker`, `add-board`, `session-review`,
            `measure`. `merge-worker` holds the merge, self-review and worktree-removal
            order.
            Done 2026-12-13, in `.claude/skills/`. `merge-worker` also holds the brief
            (busy list, per-worker anchor lines, reserved decision numbers) and the checks
            after a merge; `CLAUDE.md`'s "Delegated work" bullet points to it.
      - [x] C8: `plan/rules.md`'s additions. The timer policy is "arming cannot fail",
            from the intrusive timer heap under way on 2026-12-13. Evidence:
            `plan/rules.md` items 8 and 9, "What a tick claims", "Resource policies",
            the two library obligations, the status vocabulary; rows in
            `.claude/README.md`. All advice except where a row names a check.
      - [x] C9: `tools/wait.py` caps its wait below the Bash limit.
            Done 2026-12-13: one call waits at most `--cap` (100 s; `--cap 0` for none),
            then prints `[waiting]` with the exact resume command (log `--offset`, the
            `--timeout` left) and exits 3, not R-5's 0, so `wait.py ... && next` does
            not run `next` early. `--match REGEX` waits for the processes whose command
            line matches, skipping itself and its shells; abbreviated options are
            refused. 15 tests in `tools/tests/test_wait.py`, each bounded by a small
            `--timeout`; eleven mutations in `tools/tests/wait_mutations.json` (55 s),
            all killed.
      - [x] C10: memory and `plan/rules.md` (the repository part). Evidence:
            `plan/rules.md` "The owner's standing directions"; `CLAUDE.md`'s
            "Standing directions" line (C2) and the delegation pointer under "Scope";
            the ad-hoc conflict resolved for "decide and record" in
            `plan/adhoc/README.md` step 2. The machine part is the unticked item above.
      - [x] C12: the hand-written maps (web-app builds, the device index, the area
            READMEs, `libraries/README.md`'s names table, `cmake/README.md`,
            `tools/test-runner/README.md`).
      - [x] C15: the small corrections. Done 2026-12-13: `CLAUDE.md`'s invariants name
            no phase (the error type, the hardware rule); `tools/README.md` opens with
            its command table (the ctest-label notes moved under a heading after it);
            `design/decisions/README.md`'s "accepted" now defers to `plan/rules.md`
            item 6. Already true before this item: `linux-fma` is in the README's preset
            list (`CLAUDE.md` points there), `plan/rules.md` no longer cites `peers.md`,
            and its status vocabulary uses `met`.

### Wave 3: the checks (light builds; three workers by tool)

- [x] `check_release.py`: B2 (`## Files` both ways, ratcheted), B5 (README identifiers
      resolve, after A2), B18 (convention scans). The scans are in
      `tools/check-release/readme_checks.py`, their backlog in `ratchet.json` (521
      findings, only shrinks; an entry may carry an end date), each failing scan prints its
      remedy and an example (B17); `tools/tests/test_check_release.py`, 20 mutations
      killed. B2's backlog cleared (the last three sections written, `FILES_PENDING`
      gone); B5's matrix links written for seven READMEs and one stale name fixed. The
      open parts:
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
- [x] F4 (S): drop `<memory>` from `coro/frame.hpp`, `io/stream_util.hpp` and
      `sim/devices.hpp` (77k preprocessed lines each; about 450 CPU-s per tree and
      preset), and add a lint rule against heavy standard headers in public headers.
      Landed: none of the three reaches `<memory>`, `<ostream>` or `<format>` now
      (`-fsyntax-only` of each alone on gcc: 2.0, 2.1, 2.3 s before; 0.8, 1.0, 1.3 s
      after, load 11 to 14); `check.py lint`'s `heavy-include`, its backlog 4 items in
      2 files.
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
- [x] F9 (S): `max_size=60G` in the user's `ccache.conf` (the default 5 GiB applies to
      any call without the launcher's settings); reconfigure main's trees that have no
      launcher (linux-fuzz, qemu-cortex-m, qemu-riscv32, linux-coverage).
  - [x] Main's four trees reconfigured from their presets (configure only): each has the
        launcher now.
  - [x] `README.md` ("Building") says what the user's `ccache.conf` should hold.
  - [x] `max_size = 60G` in `~/.config/ccache/ccache.conf`, written with the owner's
        approval on 2026-12-13; `ccache -k max_size` reports 60.0 GB.
- Under: Q1 (M): one QEMU for every test, the pinned build... (open)
  - [x] Every QEMU call goes through `qemu_run.qemu_binary()`, which defaults to the pinned
        build, and `tools/tests/test_qemu_binary.py` refuses a bare `qemu-system-*`. Its
        two mutations in `tools/tests/qemu_binary_mutations.json` are killed.
  - [x] The five QEMU presets' `ci.sh build-test` on 11.1.4 (2026-12-13, load about 14):
        - qemu-aarch64-kernel, qemu-cortex-m and qemu-riscv32 passed every test;
        - kvm-x86_64 failed 1 of 42 and qemu-aarch64 failed 1 of 34, each in a
          networked test that passes alone on both 11.1.4 and 8.2 (next sub-item).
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
- [x] F10 (S): `fat_test`'s crash-consistency cases (30 of its 41 s) become their own
      test; `tests.md` says at what load and preset the one-minute limit is measured.
      `fat_crash_test`; on linux-gcc at `-Og` 15.7 s, `fat_test` 3.4 s (load 8 to 14).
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

- Under: D11: comments by the code rule for the audio libraries and the... (open)
  - [x] The eleven audio libraries' headers, with the stage protocol written out in
        `audio_process/cascade.hpp`; pools, wide, coro, uring, simulation,
        `quic/connection.hpp` and `tls::detail::core`'s state fields and the fields its
        derived classes write. Comments only, each header compiled alone.
- Under: D20: README API lists become pointers; verification evidence moves to (open)
  - [x] Every component README but the six below: Verification at most fifteen lines,
        the evidence in `tests/README.md`, API restatements replaced by header pointers,
        dated "not measured" notes naming the benchmark; the six long openings
        (`riscv`, `tcp`, `dns`, `machine`, `cortex_m`, `core-cache`) shortened.
  - [x] Prose mutations that name their edit moved to `tests/mutations.json` (784
        entries in 43 components), each statically checked (its `from` occurs once, its
        test and filter exist). Run: fmath 10, cadence 39, sync 7 (`cmd`, the sharded
        test), rpi-3b 3 (QEMU), all killed after three reconstructions were corrected
        (two did not build, one changed an MDC row the test does not probe).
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
- Under: D7: header splits by the header rule... (open)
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
      - [x] The header rule says how a split is checked: no `inline` on template
            definitions in `detail/`, and the clang images that include the header are
            compared per symbol with main's (`.claude/rules/headers.md`, "What goes
            where"). A script could do the comparison: a split's images, at main and
            at the branch, per symbol. The rule names the commands: two `check.py build`
            runs, then `footprint.py diff MAIN BRANCH --symbols --same`.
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

## Correctness questions (A5)

- [x] The AArch64 DMA-barrier idiom: gem against xhci, nvme, e1000 and virtio. GEM's
      outer-shareable DMBs are right (Linux's `dma_wmb`/`dma_rmb`/`dma_mb`); the C++
      fences elsewhere were `dmb ish*`, which do not order for a bus master. Decision 0095
      (proposed): one header, `hal/barrier`, used by GEM, DWC2, e1000, NVMe, virtio and
      xHCI, with the "return a slot" `dma_rmb`s that were missing everywhere but GEM's
      transmit reclaim. The register models fail a doorbell with no store-ordering
      barrier since the last (`VTR_BARRIER_TRACE`); `barrier_asm_check` checks the
      instructions (TCG, KVM and the models cannot tell `ish` from `osh`).
- [x] The missing ECM transmit deadline in `lan95xx`. Each send has `tx_limit`
      (`transmit_limit`, 2 s) as `cdc::ecm_device`'s: a slot's own cancel source and
      `T::deadline`, `stop()` canceling each slot (`torn`, not a timeout), the slot and
      its lease freed only at the terminal completion, `tx_timeouts` counted. Tests
      "sends a device never takes time out at tx_limit and free their slots", "a send the
      device takes within tx_limit is not canceled", "a send canceled by stop is not a
      timeout" (the model's `nak_out`); mutations in `hal/lan95xx/tests/mutations.json`.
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

- Under: E2: four session numbers... (open)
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

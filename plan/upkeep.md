# Upkeep

Standing work on the repository itself: file sizes, README structure, search and tool
speed. It belongs to no phase and gates no milestone (the owner, 2026-12-13; these items
were a section of phase 12 before). An item is done in a commit of its own, beside
whatever phase is open, when the files it touches are quiet. Ticked items stay as the
record.

## Navigability (review 2026-12-11)

*5 done: [in full](done/upkeep.md).*

- [ ] Extract the bounded C ABI `memchr` loop shared by
  `platforms/uefi-common/src/runtime.cpp`, `platforms/rp2350-gpsdo-hat/src/runtime.cpp`,
  `platforms/mps2-an505/src/runtime.cpp` and `platforms/riscv32-virt/src/runtime.cpp`.
  Preserve each toolchain's builtin suppression and ABI declaration; exercise the shared
  production provider with native boundary tests. The no-GC probe repair adds the two
  missing MCU providers without restructuring the existing runtime translation units.

From `plan/reviews/2026-12-11-navigability.md` (ad-hoc branch `nav-review`, merged
7b194d2b). These are the eight recommendations, in the review's order of value for effort.
Placed by Claude under the delegation, 2026-12-11.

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
        and `virtio/net.hpp`: carried by "Code structure" below (13h's D7 until
        2026-12-14).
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
- [ ] Each component README opens with a short summary and a feature list instead of one
      long sentence (`tcp/README.md`'s is about 130 words). Update the `new-library`
      template to match (finding 5). Partial, 2026-12-11: the template, and the fourteen
      READMEs that got a `## Files` section (above). Open: the rest, the pending list's
      components first (`tcp` among them).
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [ ] READMEs behind the tree (WR-T11, S): six still say what the tree no longer does.
        `http2`'s README line 8; `web-host`'s line 658 (a second TLS server, where line
        308 says one); `fat`'s line 150; `ntp`'s line 175 and `udp`'s line 30 (no IPv6);
        `http`'s line 438 (HTTP/2 and 3 as future). Correct them; no tool finds the next.
  - [ ] A second machine's numbers beside the 2014 reference machine's (WR-T3, S; a
        habit, not a batch): crypto, tls and field-coding already have 5950X numbers
        beside. When a README's benchmark table is next measured, add the second
        machine's column.

## Code structure

*1 done: [in full](done/upkeep.md).*

- [ ] `libraries/net/network/include/vtr/net/detail/one_core.hpp` knows a type of one core
  by a mark, by a list and by a look into plain structs: one of the three goes when the
  next type is added (self-review of `web::serve` on every core, 2026-12-29).
- [ ] `libraries/net/netstack`: the table of the lists `turn` and `blocked` goes into
  `src/stack_streams.cpp`, and `stack.hpp` is split at `conn_slot` (write levels 3
  self-review, 2026-12-31).

From the selected exchange-source self-review (2026-12-21):

- [ ] Guard newly allocated objects through ownership-vector admission in ordinary
  `io_backend::make` (`libraries/io/simulation/include/vtr/sim/backend.hpp`). Its raw
  `new` followed by `owned_.emplace_back` loses the object if vector growth throws.
  Selected `make_selected` already guards this boundary; ordinary `make` is unchanged.
  Add an independent destruction/fault oracle and preserve ordinary consumer costs
  when repairing the shared ownership helper.

From the selected source-wait self-review (2026-12-21):

Ratcheted backlogs: each shrinks as files are next opened and is never done. Moved from
phase 13h on 2026-12-14 with the owner's approval (the reorganization, change 2), each
under a line naming its old parent; `tools/lint/backlog.py` counts them.

- From phase 13h, `check_release.py` (B2, B5, B18):
  - [ ] The ratcheted backlog: READMEs without the `Names:` line, headings outside
        the fixed set or out of order, test files not named for their component,
        config structs without `valid()` (`tools/lint/backlog.py names-line headings
        test-files config-valid` counts them). Convert a component when it is next
        opened (AW-25), or in a D-item pass.
- Names and helpers found by the 12g display-sink work (2026-12-16):
  - [ ] `host_events`' `Rtc` parameter now also gates the NTP status state: rename it at
        the next split of `event_log.hpp`.
  - [ ] A simulator helper that runs to just before a deadline, so a twin checks "just
        before expiry" without computing the step by hand.
  - [ ] `text_grid::marked_log_sink` keeps its own flag state beside
        `log::line_clock<true>`: move it onto `line_clock` with the next text-grid change.
- Mirrored code waiting for a second user (2026-12-16):
  - [ ] `dns/detail/race.hpp`'s detached child promise mirrors about 40 lines of
        `coro/when_all.hpp`; extract a child promise templated on a group type (hooks
        `child_ended()` and `keep(exception_ptr)`) into `coro` when a second racing
        user appears (an HTTP client or TLS connect), rechecking `when_all`'s frame
        budgets and elision.
- From phase 13h, `check_deps.py` and the `deps` stage (B1, B6 to B8, B10):
  - [ ] The 47 paths in `missing-paths.json` (future components, paths relative to
        a component the text does not name, moved files) corrected or unquoted;
        `docs_check.py --prune` drops the fixed ones.
- From phase 13h, lint (`tools/check.py lint`: B3, B4, B9, B14 to B16):
  - [ ] The ratcheted backlog of every check (short names, undocumented public types,
        history citations, headers of bodies for D7, out-parameter names, header
        comments for D11, size outliers): `tools/lint/backlog.py` counts it now.
        Convert a file when it is next opened, or in a D-item pass.
- From phase 13h, F4 (`<memory>` out of three hot headers):
  - [ ] The backlog: `<memory>` in `allocators/std_adapter.hpp`, `<chrono>`,
        `<fstream>` and `<thread>` in `bench/bench.hpp`.
- From phase 13h, D7 (header splits by the header rule):
  - [ ] The other headers on the `header-bodies` ratchet (`tools/lint/backlog.py
        header-bodies` counts them; `tools/lint/split_header.py` splits one; six of
        them recorded by the size_check scanner fix below),
        `http/pipeline` among them, and `class stack` grouped by protocol.
- From phase 13h, D7's "The header rule says how a split is checked":
  - [ ] Building the images at main as well is by hand (a `git switch` or a
        second worktree); a script that builds both and compares is open.
- From the 12g (f) self-review:
  - [ ] Label the tests `tools/check-deps/unlabelled-tests.json` still holds
        (`build_target_labels.py linux-gcc --check` counts them): each builds the whole
        tree when named.
- From the 0114 step 2 self-review:
  - [ ] One serial-log reader shared by the QEMU tests (by position, `\r\n` normalized).
  - [ ] Move the arena's spare tests out of `arena_test.cpp` into a file of their own.
- From the 12g (i2) connection chunks self-review:
  - [ ] Split `netstack_tables_test.cpp` into a stack-level file and a `slot_chunks`
        file.
- From the 12g arena self-review:
  - [ ] The allocators README says `vtr::alloc::detail` is taken by `pool.hpp`'s inline
        namespace, so other detail headers use their own (`pool_detail`, `arena_detail`).
- From the 12g page-heap chunks self-review:
  - [ ] `chunk_page_heap::take_all`'s comment gives the wrong reason for its tag bump
        (the bump is not what makes a stale pop fail; mutant #39 survives as
        equivalent): restate it.
  - [ ] A `chunk_page_heap` row in the allocators benchmark.
  - [ ] `pop`, `push_chain` and `recycle` are near-copies of `page_heap`'s: extract them
        when 0113 step (c) retires `page_heap` on the constrained targets, or share
        them then.
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [x] `core-cache` is removed (WR-C6; 2026-12-24, with 12l's batch 2). It had no user
        outside itself; decision 0040's second amendment says what is given up. The other
        allocators the review counted each have users.
    - [ ] Its name is left in the `TSAN` pattern of `tools/ci/run.py`, where it matches
          nothing, and in that file's tests.
  - [ ] The ring's doorbell fences once for each message (WR-C9, S; documentation only):
        `should_ring` starts with `A::fence()`
        (`libraries/core/sync/include/vtr/sync/rings.hpp`), and the headers' examples
        (`hal/linux/uring/include/vtr/uring/doorbell.hpp`) show one push. Document "push
        all, then ask once".
- [ ] `libraries/net/http2/tests/http2_edges_test.cpp` mirrors helpers of
      `http2_connection_test.cpp` (split off at its 1,500-line limit): move the shared ones
      into one test header (11 h2 fixes, 2026-12-25).
- [ ] Clang 20 left the virtual functions of a class template out of
      `web_client_memory_test`, which calls the client from a generic lambda ("undefined
      symbol" for each, with the class's table there); GCC links it. `web-client` has a
      table of functions instead (`detail/open_answer.hpp`). Two small programs of the same
      shape, one with coroutines, link: reduce the real one, with virtual functions put
      back, for a draft in `bug-reports/clang/` (2026-12-26).

## Slow and load-sensitive tests

*4 done: [in full](done/upkeep.md).*

Tests over the one-minute limit, and tests that fail only under load: found one at a
time, forever. A test that fails only under load is a defect, not a timeout to raise.
Moved from phase 13h on 2026-12-14 with the owner's approval (the reorganization,
change 2), each under a line naming its old parent.

- [ ] `load_course_test` failed once at load 4 beside a build (`server.tool_in_line < 0.1`,
      2026-12-30), then passed 5 of 5: it asks that no other program takes the tool's
      processor within 300 ms. It should compare both sides, not one with a fixed number.
- [ ] `hello_web_link_local_qemu` failed once on the Windows PC at load 35 (2026-12-28):
      the firmware took 31.8 s to start the image, the address was on the console 2 s
      later, and the test had given up by 40 s. It counts from QEMU's start; wanted: from
      the image's first line. 36 s and green at load 10.
- [ ] `test_cable_trial.py`'s sweep failed once at load 35 (2026-12-28): its shell program
      never saw a cable that was out for 0.3 s, since each look runs `ip` and `grep`. 3 of
      3 green at load 10. Wanted: it reads the carrier from `/sys`, or the shortest outage
      is made of looks and not of seconds. Failed a second time in `ci.sh deps` under load
      (2026-12-29), and passed 3 of 3 alone.
- [ ] `test_hello_linux_keep.py` failed once among the tool tests of a commit while other
      builds ran (2026-12-29), and passed at the next try. Not explained.
- [ ] `fat_torn_test` (12 cases) takes 41.3 s alone, and more than 120 s in the outer tier
      at load 11 (2026-12-25). Shrink or split it under a minute at load. The same for
      `kept_power_test` (6 cases) 42.9 s alone, past 120 s at load 10 on a thermally
      throttled machine the same evening; `gpsdo_days_runs` 20.4 s alone, past its 60 s at
      load 13 (2026-12-25); `theme_wide_refused_2` 19.2 s alone, past its 60 s in the
      outer tier (2026-12-26).
- [ ] Eleven tests of `drive` take over a minute on linux-asan (2026-12-27, in `drive`'s
      gate on the Windows PC), the longest `drive_erase_exfat_test_4` with 178 s and
      `drive_tree_exfat_test` with 177 s; `drive_tree_test`, `drive_step_exfat_test` (its
      four parts), `drive_files_test`, `drive_erase_test_4`, `drive_guests_exfat_test` and
      `drive_step_test_1` 72 to 162 s. Not compared with an earlier run. On 2026-12-28
      also `drive_flush_exfat_test`, `drive_copies_test` and `drive_copies_exfat_test`, 65
      s each, and `fat_exfat_format_test` 64 s on linux-clang. That evening on 4 threads,
      shared with other work, also on linux-gcc: `drive_flush_exfat_test` 88 s,
      `drive_flush_test` 68 s, `drive_bad_days_test` 63 s. Wanted: fewer cuts that try the
      same state again, or a split, before any more tests there.
- [ ] `m1_kernel_zcu102_idle` takes 61 s (2026-12-25, in `aarch64-kernel`'s gate on the
      Windows PC; 62.25 s on 2026-12-23 and 61.47 s on 2026-12-24). It counts the timer
      wakeups between two of the image's counter dumps, which are 30 s apart. Dumps 15 s
      apart in this test's image would bring it under a minute, but it boots the shipped
      image, so the period has to be a setting of that image first.

- [ ] `simulation_stop_sweep_test` has not run on windows-clang since `dns-failures` changed
      it (2026-12-24): Windows Defender took the fresh program for
      `Trojan:Win64/Disdroth.EM!MTB`, a guess of its machine learning, and deleted it at its
      start. ctest says "Invalid argument" and the file is gone. Nothing of ours is changed
      to please it, and its settings are the owner's. It passes on Linux with both compilers
      and ASan. Close this when it has run on Windows.
- [ ] Local `dies()` panic checkers in `pools_test.cpp`, `time_test.cpp`,
      `timer_owner_test.cpp`, `executor_test.cpp`, `steering_test.cpp` and
      `http2_streaming_test.cpp` (grep `dies(`) move onto `vtr/testing/panics.hpp`.
- [ ] `libraries/core/allocators/README.md`: two paragraphs over 90 columns (around lines
      20 and 89), left by 0113 (a) to keep its merge clean; rewrap once io-prototype's
      allocators change is settled.
- [ ] `http_bench`'s cases and comment name a 480-byte head; it is 458 bytes (a brief
      quoted the wrong size from it). Rename the cases with their README rows.
- [ ] The hello-web twins each write their own GET client (connect, send, read, take the
  status and body) over the shared `examples/hello-web/sim/read_all.hpp`: make it one,
  over plain TCP (IPv4, IPv6) and TLS.
- [ ] GCC 14.2 with `-fsanitize=address,undefined` together reports "store to null pointer"
      at `async_frame.hpp:175` and `:178`, falsely; Clang 20 (`linux-asan`) doesn't. The
      program, and what is open: [gcc-null-report.md](adhoc/gcc-null-report.md).
- [ ] `postgres` and `memcached` each have the memory and the driver of a client's
      connection: `block`, `receive_buffer`, `out_bytes`, `send_all` and `read_some`, about
      130 lines, with a note at both ends (`mirrored in`). Two users are too few for a
      component of its own; the third client takes them out.
- [ ] Hexadecimal and base64 of bytes are written again in places that could use
      `crypto::hex` and `crypto::base64url` (the plain base64 has no public one yet):
      `crypto`'s `src/password.cpp`, `postgres`' `src/sign_in.cpp` and `src/session.cpp`,
      `web-server`'s `detail/own_password.hpp`, `src/sign_in.cpp` and
      `src/own_identity.cpp`, `x509-crypto`'s `own_certificate.hpp`, web-host's
      `self_signed.hpp`, `http`'s `detail/request_head.hpp`.
- [ ] The mDNS ready line's rule lives in four copies (UEFI `host.cpp`, Linux
      `host_mdns.hpp`, `examples/web-app/rpi_app.hpp` and `kernel.cpp`), each comparing
      and copying the name through `string_view` (155 bytes of x86-64 against 26 for the
      once-only flag). One helper beside the observer interface in the mdns library,
      keyed on the responder's rename count passed to `state_changed` (26 to 36 bytes),
      replaces them; every observer takes the count.
- [ ] `https_testssl_1` and `https_testssl_2` take about 71 s each on linux-gcc (the 12g
      https shared-pool worker, 2026-12-16), over the one-minute limit: split the
      testssl.sh checks across more tests or narrow each run's checks.
- [ ] `hello_web_qemu` (kvm-x86_64) fails when the clock is set before the IPv4 address
      comes: `check_boot_screen` takes "clock synchronized" only as the last BOOT row, and
      NTP over IPv6 can be earlier. 1 of 13 runs on the Windows PC, 2026-12-31, on a
      branch whose image had each symbol at main's size.
- [ ] `hello_web_qemu` (kvm-x86_64-1core) failed once, unexplained: the guest got no DHCP
      lease and "mDNS resolution of vtr.local timed out" (branch `pool-release` at
      42905fa17, load about 25, 2026-12-24, on the Windows PC). dnsmasq logged
      its DHCPACK at 01:13:09 and nothing more until 01:13:48, then one router solicitation
      and its SIGTERM; the guest printed nothing of the ACK and took a link-local address at
      01:13:21. That order fits a dnsmasq held inside the turn of its loop that sent the ACK
      (2.91 reads the signal pipe, then DHCP, then ICMPv6), but nothing shows what held it,
      or that it was held. Not seen again: with captures, 0 of 142 boots of the branch and
      0 of 71 of its base (902538a10), five at once beside a compile, load 8 to 27; before
      that 0 of 14 each beside busy loops. So few runs do not prove the two equal, and the
      compile ran at nice 19, unlike the failure's. Next: `hello_qemu_test.py` keeps a
      capture of `tap0`, dnsmasq's whole log and its `wchan` when it fails. The logs and
      the scripts that took them (`run.py`, `watch.py`) are on that PC, in
      ~/.cache/vtr/pool-release-dhcp.

- From phase 13h, the tool gaps of the workers' self-reviews (2026-12-13):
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
  - [ ] `test_wait.py`'s `test_waits_for_every_matching_process` saw 1 process, not 2,
        twice at load 17 to 30 in a worktree (it passes on main at load 15): find
        the race and make the test wait for both processes to exist.
- From phase 13h, Q1's "Two network tests fail under load":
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
- From phase 13h, F6 (optimization levels for the debug presets):
  - [ ] Finding: `ntp_full_interop_chrony` takes 100 to 103 s on linux-gcc at either
        level (it waits on chrony), over the one-minute limit; it failed in the `-O0`
        run (load 12).
- From phase 12d, "the host compositions and `vtr_app`":
  - [ ] `m1_uefi_idle` under a minute (67 s; two 30 s counter dumps): a 20 s
    `dump_period` in one place, `check_idle` taking its window from two dumps'
    `vtr.uptime_ms` (about 45 s, the claim unchanged); the GEM image's PHY-poll bound
    follows the same period.

## Mutation specs

Entries a `--since main` rerun found not doing their job (the charconv callers' worker,
2026-12-15). Each is fixed, so that it builds and is killed, or kept with
`"expect": "survives"` and the reason in its `why`.

- Do not build on linux-gcc: the mutant leaves a variable or parameter unused, which
  `-Werror` refuses (`(void)name;` in its `to`, `.claude/rules/tests.md`):
  - [ ] `libraries/time/hatproto/tests/mutations.json` #0 (`frame.hpp`, the frame's CRC
        check: `want` unused).
  - [ ] hatproto #5 (`payloads.hpp`, a list's count against the remaining length:
        `record` unused).
  - [ ] hatproto #6 (`payloads.hpp`, a list's count against its maximum: `max` unused).
  - [ ] `libraries/time/nmea/tests/mutations.json` #10 (`fields.hpp`, latitude and
        longitude stop at the poles and the antimeridian: `limit` unused).
  - [ ] nmea #11 (`fields.hpp`, a coordinate's four or five integer digits: `dot`
        unused).
  - [ ] `libraries/time/stability/tests/mutations.json` #11 (`confidence.hpp`, Theo1's
        EDF grows linearly past t = 8: `e4` unused).
- Survive `total_edf_test`:
  - [ ] stability #8 (`confidence.hpp`, a Theo1 table node: white FM, m = 2, t = 4).
  - [ ] stability #9 (`confidence.hpp`, a Theo1 table node: flicker FM, m = 8, t = 1/2).
  - [ ] stability #16 (`total.hpp`, a value of the MTOT bias table: flicker PM, m = 5).

## Upkeep passes

- [ ] E3: the `upkeep` pass (C7) after each batch of merges, its counts kept as a trend.
- [ ] Dependency self-tests emitted unclosed-file `ResourceWarning`s at
      `tools/check.py:1035`, `tools/tests/test_decisions.py:165` and
      `tools/interim.py:85`. The Tidy reporting self-review also exposes the
      `Ledger` and `excerpt` readers in `tools/ci/run.py`; retain their persisted
      ledger and diagnostic-log tests. Fix the file lifetimes with their tool tests in a
      separate tool item; the warnings do not change the audit's check outcomes.

      On 2026-12-28 `interim.py` still gives them; `test_decisions.py` does not.

The notes of the passes of 2026-12-19 and 2026-12-21 are in
[plan/done/upkeep.md](done/upkeep.md).

One row per pass (the `upkeep` skill, step 4): the tree scanned and each scan's count.
The trend says whether the tree drifts. Size: failures / files and functions excepted.
Lint: failures / ratcheted files per check (`history`, `type-comment`, `short-name`,
the rest, summed across checks).
Coverage: the `all` row (types, functions, one-line). Release: ratchet entries
(`names-line`, `headings`, `test-files`, `config-valid`, `known`). Compliance: problems;
met / partial / unmet / untested / deviation rows. Gaps: `partial:` or `untested` lines
under a ticked item. Worktrees: listed / branches merged into main of all branches.

| Date | Tree | Size | Lint | Coverage | deps | Decisions | Compliance | Release | Gaps | Ad-hoc | Worktrees |
|---|---|---|---|---|---|---|---|---|---|---|---|
| 2026-12-14 | 08e09f0f | 0 / 16+16 | 0 / 298, 292, 693, 81 | 53%, 51%, 26% | 0 | 0 failures, 53 of 93 proposed | 0; 1322 / 28 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 1 (phase 12's P12S-36, an accepted untestable defence) | 10 listed, 3 with worktrees | 26 / 83 of 100 |
| 2026-12-17 | 3d3b7f14 | 0 / 11+17 | 0 / 295, 291, 726, 62 | 58%, 53%, 31% | 0 (in the push chain) | 0 failures, 59 of 103 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 23 `partial:`/`untested` lines in open phases, not classified under ticks this pass (carried over) | 3 listed in the tail, 1 with a worktree | 11 / 82 of 86 |
| 2026-12-19 | a3f3eebe | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 32% | 0 | 0 failures, 3 of 106 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 10 listed, all merged, 0 with worktrees; 0 disagreements | 8 / 3 of 7 |
| 2026-12-19 | 104c363a | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 32% | 0 | 0 failures, 3 of 106 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 10 listed, all merged, 0 with worktrees; 0 disagreements | 8 / 3 of 7 |
| 2026-12-19 | 019808f8 | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 32% | 0 | 0 failures, 3 of 106 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 10 listed, all merged, 0 with worktrees; 0 disagreements | 8 / 3 of 7 at base |
| 2026-12-19 | 06423f03 | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 32% | 0 | 0 failures, 3 of 106 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 10 listed, all merged, 0 with worktrees; 0 disagreements | 10 / 4 of 8 at base |
| 2026-12-19 | ccba82bd | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 32% | 0 | 0 failures, 3 of 106 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 10 listed, all merged, 0 with worktrees; 0 disagreements | 10 / 4 of 8 at base |
| 2026-12-21 | 3040b62d | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 31% | 0 | 0 failures, 3 of 107 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 11 listed, 1 active, 0 with worktrees per tool; 0 document disagreements | 23 / 6 of 20 at base |
| 2026-12-21 | f2e23806 | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 31% | 0 | 0 failures, 1 of 109 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 11 listed, 1 active, 0 with worktrees per tool; 0 document disagreements | 30 / 10 of 25 after scratch commit |
| 2026-12-21 | 7082d60a | 0 / 11+17 | 0 / 294, 291, 726, 62 | 59%, 53%, 31% | 0 | 0 failures, 1 of 111 proposed | 0; 1423 / 30 / 12 / 2 / 24 | 82, 77, 47, 30, 3 | 22 matching lines; 1 unticked gap under a ticked ancestor (13h C1/C2) | 11 listed, 1 active, 0 with worktrees per tool; 0 document disagreements | 37 / 16 of 31 after scratch commit |

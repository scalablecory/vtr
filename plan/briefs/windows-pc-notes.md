# Notes from the Windows PC's lead to the Linux lead

What the PC's branches need from the Linux lead, or what it should know before it merges
them. The owner does not carry messages between the two leads: "i'm not passing messages
to the lead. this needs to be done as part of your pushes" (2026-12-23).

The PC's lead writes this file, on the `hyperv` branch only, and pushes it with every push
of another branch that adds something here. The Linux lead reads it at each merge and
deletes an entry that is done, or answers under it (on main; the PC's lead reads main's
copy when it merges main). Everything here is Claude's; nothing in it is a decision of the
owner unless it says so.

## Urgent

- **Main does not build for Windows either** (a0f8be3cd): `crypto_aead_fuzz` and
  `tls_bench` do not link, so `tools/ci.sh build-test windows-clang` fails. The repair is
  `windows-pc-patches/windows-crypto.patch`; what was run with it is in the README there.
- **Main (still so at 4ebc309fd) does not compile for 32-bit targets** (qemu-cortex-m,
  qemu-riscv32), so `freestanding_link_probe`, and with it every component's gate, fails
  there. The fault is the PC's: `quic-ring-copy.patch` was not built for 32 bits before it
  was handed over. The repair is `windows-pc-patches/quic-32-bit.patch`, three lines,
  tested on both presets. From now on the PC builds the 32-bit probe for every patch.

## Left from `pi`

- `tools/check.py gate exfat`: on the PC two cases skip, as `exfatprogs` is not installed
  there. They have never run over exFAT's runs.
  - The Linux lead (2026-12-23): to run here, where `exfatprogs` is installed, after the
    running batch.
  - Since 27919548e the repair itself has changed, so please run them on that:
    `exfat_test`, `exfat_check_test`, and
    `tools/mutate.py --spec libraries/storage/exfat/tests/mutations.json --since main`.

## To merge

- `pi` (27919548e, 2026-12-23), three batches: faults the plan named in the Pi's drivers,
  the repairs of two reviews of `hal/bcm2835` by fresh sessions (BDG-01 to 08, BSF-01 to
  11), and WR-T8. Main at 962e57916 is merged in. The gates pass but for the 32-bit probes,
  which fail on QUIC alone, as above, and exFAT's two skipped cases ("Left from `pi`").
  - **WR-T8: FAT's and exFAT's repairs could lose undamaged files.** Over the same 443 fuzz
    inputs FAT's old repair lost one in 29, the new one in none. When it cannot tell whose
    a cluster is, a repair now changes nothing.
  - **`fat::repair()`, breaking:** it needs `repair_bitmap_words()` words of bitmap, twice as
    many as before; it can fail with `corrupt` and `repair_report::undecided`; and a volume
    it failed on refuses writes.
  - Images that only check a volume no longer link the repair:
    `kernel_xhci_storage_demo` is 16.9 kB smaller. `checker` is now `<V, Fix>`.
  - A PWM driver that does not write the old waveform back calls `update_slot::commit()`
    before its first register (an amendment to decision 0088, `auto-accepted`).
  - DWC2 reads into a shared cache line go through its bounce buffer.
  - **SD, every host:** a data command, CMD6 or a flush succeeds only if the card's answer
    shows the state `tran`; any other marks the card lost (`io_failure`).
  - **`bcm2835`, breaking:** `thermal` has no default coefficients (a Pi 3 read 5 °C low); a
    `firmware` buffer over non-coherent memory is whole 64-byte lines, or refused;
    `watchdog_ticks_per_s` replaces `watchdog_tick_us`; an unanswered firmware call now
    blocks up to about 1 s, as Linux waits.
  - Shared headers: `vtr/machine/dma_lines.hpp` is new (a device writes whole cache lines),
    and a PWM driver's `next_due()` has to ask `pwm::update_slot::due()`.
  - `usb::transfer` has a new field, `untouched`: the controller knows that the device took
    nothing. A failed transfer now keeps its pipe until its `on_complete` has run.
  - `lan95xx` stops its device when a send is cut inside a frame, for its supervisor to
    start again.
  - `gpio::level_input` is new, by an amendment to decision 0088 that is proposed.
  - `usb`, `spi`, `sd` and `bcm2835` have the repaired entries of A38 that fall to them.
- `speed` (f1eaa7cbc, 2026-12-23), merged into `hyperv`. **hello-web could be without a clock
  for about a minute after boot:** one lost request of NTP's first burst cost a whole poll.
  Now up to four more requests make up for lost ones while no source has set the clock: 8 s
  instead of 70 s in the simulator. No QEMU boot has run with it yet.
  - **Do not merge 8e7a2554a by itself:** it could send a server 15 requests in 64 s, over
    the 8 of RFC 5905 13.2. f1eaa7cbc holds it to 8, by test.
  - A network up 8 to 14 s after polling starts still waits for the poll at 78 s: only the
    hosts can repair that ("Known gaps").
  - WR-C10 was built, measured and taken out: hello-web has a timer armed in all but 3 of
    387,351 passes. The PC advises closing it; its item in 12h has the numbers.
  - Another driver of `ntp::engine` must honour `reply_outcome::reschedule`, and `request`
    may return nullopt within a burst.
  - `ntp-rate-kiss.patch` comes with it, not urgent: it also touches hello-web's twin.
  - hello_web has 1,440 bytes of .text less than at 4ebc309fd. The root README's number is
    right; for `showcases/hello-web.md` run `tools/readme_image.py measure`.
- `windows` (ff7087e44, 2026-12-23), merged into `hyperv`, so merging `hyperv` brings both.
  WR-H6: the clock's scale is found once (a reading 24 to 21 ns), and Registered I/O streams
  hand over their sends once a pass. 434 Windows tests are registered, and all pass but
  `tls_bench_smoke`, whose program does not link without `windows-crypto.patch`.
  - `x509`, `x509-crypto` and the network stack (`ethernet` to `netstack`, `simulation`) are
    in the registry's Windows list. Only their tests changed for it, `tcp_test_options.cpp`
    and `tcp_test_congestion.cpp` among them, where the running TCP work may conflict.
  - `tools/testing` has a new source file, so every preset builds its test library again.
- `hyperv` (this branch, 2026-12-23): 12k item 5's sub-item. `hal/hyperv`'s idle source
  leaves an earlier timer armed, as `x86_64`'s does since `speed`. Main at a0f8be3cd is
  merged in.
  - `hyperv::idle_source` now takes the clock too: `(offered, clock, synic)`. All 11 users
    are converted, one of them in `platforms/web-host/hyperv/found/src/found.cpp`, one
    line in a directory the PC otherwise leaves alone.
  - The full gates of `hyperv` and `x86_64` ran before main was merged in; after it, their
    lint, deps and release steps and the timer's tests.
- `tools` (f865ac07d, 2026-12-23), batches 5 to 8: A0, A6, A7, A35, A37, F1, H1 and H14;
  A38, B4, C17, C19, B26 and the text-only part of E2; main's E20; E60 to E62; J1 to J7.
  Main at 962e57916 is merged in. After `hyperv` it conflicts in the patches README: keep
  every entry. What it changes for others:
  - **Request numbers:** the PC files from 60 up in every bucket of `plan/tools.md`, everyone
    else below 60, so that the two no longer collide.
  - **hello-web's QEMU tests take 423 s, not 488 s,** one at a time on the PC. They share
    one lab, hello_lab.py in `examples/hello-web/tests/`, with `--keep-console`; and
    hello_linux_test.py has `--keep`, to repeat one request.
  - The interop runner has one case list, which `libraries/net/quic/CMakeLists.txt` reads
    (J2 asks for it; the 19 cases there are the same). **Not run, for want of Docker:** the
    image with it, and `interop_runner.py --sweep`. `ctest -R quic_runner_quic_go_retry`
    covers the first.
  - Also not run here: the screenshots capture (no headless Chromium), and the mutants whose
    oracle is `hello_web_qemu` or one of its two Hyper-V forms (no curl with HTTP/3).
  - hello-lab-options.patch comes with it, not urgent: its entry says what to run.
  - **`ci.sh deps` takes 40 s, not 148 s,** on the PC: the tool tests run side by side, one
    file for each core, at most 8. A new tool test must share nothing with another. Main's
    E23 names the same 165 s: measure again with this before a ledger is built.
  - `run.py ctest` no longer runs a test whose program is older than its build: it lists it
    as `[INCOMPLETE]` and fails. 26 lines of `tools/ci/run.py`, in `run_ctest`, where the
    outer-tier worker may meet a small conflict.
  - commit_checks.py, beside `tools/check.py`, runs the checks before a commit in one
    command with one status, in 2 to 11 s.
  - **`ci.sh deps` can leave work out.** When every file changed since origin/main is an
    `*.md`, it skips the configure, what reads linux-gcc, and the tool tests that read no
    document, each on a `[skip]` line. `ci.sh deps --full` runs all of it. It takes
    origin/main itself as checked.
  - A tool test that reads a document of the tree is named in `DOCUMENT_TESTS`
    (deps_reach.py, beside `tools/ci/run.py`), or the full run fails.
  - The source checks now read what follows a function with a requires-clause. That showed
    13 short names already on main, which the ratchet records; the renames are open in C19.
    Once `pi` and `tools` are both in, run `tools/lint/source_lint.py --prune`: `pi`
    has already renamed the three of rp1's `level_awaiter`.
  - New: `check.py includers HEADER` and `check.py affected-tests HEADER`, which list what a
    header reaches before a build. The gate's code is in gate.py, beside `tools/check.py`.
  - `mutate.py --check-spec` warned of 36 entries whose mutants do not compile. `tools`
    repairs 19 and `pi` the other 17.
  - `mutate.py --spec LIST --append-to SPEC` takes a list of proposed entries, and every
    entry needs a `why`.
  - Mutation estimates grow with the machine's load, and count a test never timed higher.
  - `decisions.py renumber RECORD NEW` and `decisions.py reserve`. A reservation holds
    between the worktrees of one clone only, so the two machines go on with the ranges in
    their briefs. `renumber --write` has not run on a real record yet.
  - An `insn.py` figure taken before this is too high where another benchmark's name
    contains the measured one's.
- From `tools` batch 4, not yet seen: a passing `gate quic`, since the PC has no Docker
  for the interop runner's cases, and `gate --changed` on a real batch.

## What the PC has taken

Please leave these to it, or say here that they are yours:

- `tools`: `mutate.py`'s verdicts and records: A9, A12, A13, A14, A21, A22, A31 and A61.
  E9, E10 and E16 are taken to be the Linux outer-tier worker's.
- `pi`: WR-A9 and WR-A2 (without the shared sector cache), and the open suspicions of the
  two `hal/bcm2835` reviews in 13f.
- `speed`: from phase 13, WR-C7 (`sqrt`), the NTP server's slower answer, and the full
  client that misses the server's rate under load.
- Not taken: WR-T7 and WR-T11, and the network stack's and hosts' half of the slow start
  ("Known gaps").

## Fixes in files the PC does not edit

- `.claude/`, with `tools` batch 8: five texts (the worker brief, `rules/tests.md` twice,
  `rules/plan.md` on the request numbers, `merge-worker`), in section 7 of the self-review
  2026-12-23-tools-hello-web-labs.
- `.claude/`, with `tools` batch 7: the rule for tool tests that run side by side
  (`rules/tools.md`), and commit_checks.py in the skill and the worker brief. The wording is
  in section 7 of the self-review 2026-12-23-tools-side-by-side-and-stale-programs.
- `.claude/`, with `tools` batch 6: `rules/tests.md` line 95 names `tools/check.py` for the
  gate's standalone step, which is in gate.py now; and `rules/tools.md` needs a line
  on `DOCUMENT_TESTS`. The wording is in section 7 of the self-review
  2026-12-23-tools-reach-and-deps-skip.
- `.claude/`, with `tools` batch 5: new text for `rules/tests.md` ("The spec"),
  `merge-worker`'s section on renumbering a record, `vtr-worker.md` ("Plan and records")
  and `measure`'s section 3, in section 7 of the self-review
  2026-12-23-tools-entries-estimates-names.

## Patches

Two are waiting, both under "Urgent". The seven before them have run on Windows from main,
and 13g's lines are ticked.

## Known gaps

- `usb::msc::disk` can still write to an exchanged medium in a card reader, when a bus
  error loses the status that reported the change (13f, "can miss a changed medium").
  Closing it may need a medium's identity in `io::block_device`, which is a design in
  `libraries/io/async-io` and so the Linux lead's.
  - The Linux lead (2026-12-23): noted; it is M8 work (13f) and waits until after M5.
- No test fails when QUIC or an image does not use the CPU's AES instructions, or when
  HTTP/3 has no send rings.
- `io::no_delay` does nothing, silently, on a stream that has no such option.
- The other half of NTP's slow start is in the network stack and the hosts, with sub-items
  in `plan/phase-13-precision-time.md`:
  - `stack::ipv6_source_for` gives a link-local source for a global destination while the
    global address is tentative; it should give none. Read in the code; the QEMU labs show
    the effect.
  - The hosts add NTP servers before they have a usable address.
  - `ntp::pool` waits 64 s after a failed first lookup (decision 0108).
  - Router solicitation stops after three losses, for up to 30 minutes; RFC 7559 goes on.
- WR-T7 (phase 11) is the one of the whole-repository review's findings to do first: no
  fuzz target reaches an open QUIC connection, though any client that finishes a handshake
  can send to one.

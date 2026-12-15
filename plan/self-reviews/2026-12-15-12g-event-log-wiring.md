# Self-review: 12g (d), the event log's remaining wiring

## 1. Header

- Date: 2026-12-15.
- Task: phase 12g (d)'s open sub-items for the event log. Five parts:
  - NTP events in the log and on the status line;
  - static DNS and TLS reports, at zero cost without the log;
  - TLS lines tested end to end;
  - mDNS events;
  - the coverage lost when `/now` became the NTP clock.
- Branch: `worktree-agent-aa162d8a48d6d434a`, final commit d2046dc3.
- Merge: d70c0b15.
- Lead's merge notes: no conflicts and no code fixes. The lead filed two open sub-items from my screendump:
  - the status line shows the last adjustment's size ("offset 314104570.269 s"), not the current combined offset;
  - the UEFI wall clock starts about ten years off, and should be seeded from the firmware's RTC.

## 2. Process

- **Order.** Reports first (all three hosts), then the NTP lines in the twin, then the test program, then QEMU. That order was right: the static `Reports` parameter decided every part's shape. With the run of what already existed added first, the order would also have been efficient.
- **Too late:**
  - I ran the existing `hello_web_qemu` on qemu-aarch64 only after changing it. The brief said to run what exists first. Running it first would have shown the 1 s status refresh before I wrote the new `STATUS_LINE`, and saved one failed 80 s aarch64 build and run.
  - I ran `source_lint` on changed headers only at the end. Two one-letter parameters (`a`, `e`) in `host_events` meant a rename and a reformat pass after every build. The mutation entries survived it only because none quoted those lines.
- **Should have read first:**
  - `text_grid/log_sink.hpp`'s `paint`. It would have told me how often the status line is read (`status_period`). Instead I wrote an open sub-item, "repainted only when a line is logged", that was false and had to be withdrawn.
  - `tls::server::server_name()`'s comment ("the configured name"). It would have shown that "handshake for vtr.local" could never appear on the hosts. Both events tests failed on it the first time.

## 3. Inefficiency

- **The first kvm-x86_64 configure and build** of four images in this worktree took 112 s. The two `footprint.py diff --base main` runs each built main in a fresh worktree, but the second only took seconds (the base build was cached). That cost was fine.
- **Simulator timing.** In the twin's status-line case, `run_until` with an always-false predicate does not advance time to its limit. "synced 3 s ago" never matched, and I spent several iterations with debug probes (fprintf, `CHECK_EQ(x, "")`) before I understood why. A one-line note in `sim_network.hpp`'s `run_until` comment, or a `run_for(duration)` helper, would have saved about 20 minutes.
- **Failure values.** `check.py test`'s summary does not show `CHECK_EQ`'s values for every failure. I ran the binary directly to see them.
- **Mutations.** The `--since main` run (25 entries, 13 oracles, QEMU among them) took most of a long background wait. That was right, and its one survivor was a real design flaw (next section).

## 4. Rework

- **Step offset and stratum.**
  - What I first wrote: the step line said "stratum 1" and used `system_offset()`, the value from before the step.
  - Cause: I assumed `server_status.stratum` is meaningful when unsynchronized. It defaults to 1. The fix was to report the step itself, with stratum 0.
- **Start-up warnings.**
  - What I first wrote: "pending → unfit" logged as a warning for every source at boot.
  - Cause: I chose levels by state name before watching one start-up. Unfit is now debug.
- **TLS handshake line.**
  - What I first wrote: "handshake for vtr.local".
  - Cause: I misread `tls::server::server_name()`, which returns only a configured name, and wrote the expected output from the brief's wording instead of from what the code reports. The line no longer shows a name, and that is an open gap.
- **aarch64 screendump race.**
  - What happened: the step came 0.3 s before the console went quiet, and the status line, read once a second, had not caught up.
  - Cause: the test waited 0.5 s, a paint interval, not a status period. It now waits 1.2 s, and its comment names `log_sink.hpp`.
- **Stratum after a step.**
  - What happened: a survivor (`if (stratum != 0)` removed) showed that my code kept a stale stratum across a step. My entry's `why` claimed the opposite.
  - Cause: I wrote the `why` from intent, not from the code. The code now always sets the stratum.
- **The offset value the lead flagged.**
  - What happened: the screendump said "offset 314104570.269 s", ten years. The status line shows the last adjustment's size, and with no slew yet that is the step. Nothing failed, because:
    - my `STATUS_LINE` regex accepts any number: `-?(?:\d+ ns|\d+\.\d{3} (?:us|ms|s))`;
    - the twin's case checks only the shape (" offset ", ".000 s") after the step, and "no ' s  synced'" after a slew;
    - I read the value in the log and took it as "the step, as designed" rather than asking whether a user wants to see it.
  - What the test should have bounded: once a slew has happened, the status line's offset is under a second, and the ten-year first step is a firmware clock problem to file. I had the number in front of me twice (x86 and aarch64) and judged it by the regex, not by the reader.

## 5. The work product

- **`Reports` as a template parameter wired by `report_to`.** Static, zero-cost (proved by symbol diff), and no part depends on `log`. The `report_to`-after-construction step is a second phase every host has to remember. I added a mutation on each host's wiring line, so forgetting one is caught on sim, Linux and UEFI. Passing the reports in the constructor would remove that phase, but the parts are built before the log part in the tuple. Not worth reordering now.
- **The fetcher's run-time `dns_hook`** is the one non-static report. A typed fetcher would need `web::fetcher`'s type to depend on the options, which handlers name. Leave it until a program fetches without the log.
- **`hello_web_events`** is a test-only program in `examples/hello-web/tests/`. It keeps `hello.cpp` a demo, and one program covers the awaited routes, the realtime Date and TLS.
- **The copied client TLS helpers** in `events_twin_test.cpp` should move to a shared twin header. That is a small job, but needs a home that both twins may include.
- **`event_log.hpp`** grew with the NTP functions. It is under its size limits, but it is the next candidate for a split: the NTP formatting could go to `ntp_events.hpp`.
- **The status line's offset** should come from the NTP snapshot's combined offset (the lead's sub-item), not from the last adjustment. `ntp_status` would take the service's snapshot. That is the right shape, and it removes `sync_.offset`.

## 6. Scripts and tools

- **`footprint.py diff --symbols ... | grep -v GCC_except_table | grep -v '^ *+0 '`** I ran four times. A `--nonzero` flag (hide entries whose size did not change, and the exception-table label churn) would give the answer in two lines.
- **The hook-free comparison** was done by hand: delete the call, rebuild, `diff --symbols --same old.elf new.elf`, restore. A `footprint.py diff --symbols --mutant FILE --from A --to B IMAGE` mode, which builds a mutant like `mutate.py` does and restores it, would make "zero cost" a one-command, repeatable claim that a spec could hold.
- **The QEMU status line.** I grepped `build/<preset>/Testing/Temporary/LastTest.log` for "status line is" after each QEMU run. `hello_qemu_test.py` could print it in its final ok line, so `check.py`'s summary shows it.
- **`check.py test`'s summary** omits `CHECK_EQ`'s values for some failures. Printing the "values:" line of every failed check would have saved several direct runs of the binary.

## 7. Instructions

- The brief: "Expected test output is written from the formatter's code". I followed it for the format, but not for the *values* the reporter passes (`server_name()`, the stratum). The rule could add: "and from the value each argument holds on the host under test (read the getter's comment)".
- The worker brief: "On QEMU, run what exists before changing it." I skipped it for aarch64 because the NTP worker had not run it there. That made it more important, not less.
- Nothing asks a test of a displayed number to bound its value. `.claude/rules/tests.md` could say: "A regex over a displayed number bounds it (a range a user would accept), not only its form."

## 8. Recommendations

- [rule] `tests.md`: a check of a displayed quantity bounds its value, not only its form. The status line's ten-year offset passed a shape-only regex on two architectures.
- [script] `footprint.py diff --symbols --nonzero`, and a `--mutant` mode for zero-cost claims.
- [script] `check.py test` prints every failed `CHECK_EQ`'s values in its summary.
- [code] `sim_network::run_until`'s comment says it does not advance time to the limit when no event is due; or add `run_for(duration)`.
- [code] The status line's offset from the NTP snapshot (the lead's sub-item), and the UEFI clock seeded from the RTC.
- [prompt] For a test of a log line, name the getter whose value fills it, so the worker reads its comment first (`tls::server::server_name()` here).

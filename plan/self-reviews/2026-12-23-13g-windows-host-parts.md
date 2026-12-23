# Self-review: the parts of a Windows web host

## 1. Header

- 2026-12-23. Phase 13g, "A Windows web host", its first five sub-items: the doorbell, the
  entropy source, the portable libraries, the log's console and the network's settings
  (`iocp::doorbell`, `random-windows`, the registry's Windows list, `log-windows`,
  `iphelper`), with core's panic hook.
- Branch `windows`, from 397aa2bd4 to f818a7233; merged with `hyperv` in e63f0a70b.
- The lead's notes: accepted. The two branches had both rewritten
  `plan/briefs/windows-pc-patches/README.md`, which conflicted; nothing else.

## 2. Process

- **The error page should have been the first question.** The item's goal is `hello.cpp`,
  unchanged. I took the sub-items as listed and found only in the third that web's default
  error page cannot link on Windows. Linking `hello.cpp`'s libraries against a stub `main`
  on the first day would have shown every missing piece at once.
- **"What ends this program?" was asked by the lead, not by me.** I had tested the
  destructor and a panic of `log-windows`. `std::exit`, Ctrl+C and closing the window were
  left, and one of them hung in `close()`. For any object that owns a thread or a system
  setting, the ends of a process are a list to walk before the tests are written.
- **Probes before code paid each time.** A 40-line program that printed Windows' adapter
  list showed three made-up name servers on nearly every interface. No page I had read
  says a resolver must drop them.
- The portable libraries were built all at once with `-k`: one build of 119 targets gave
  twelve causes, which were then fixed in one pass. That order was right.

## 3. Inefficiency

- **A minute of silence that was not a hang of ours.** `charconv_exact_oracle` stopped at
  its 60 s limit. Four probes went by before the cause was clear: WSL's relay to a Windows
  program stops for good when its input and output pipes are both full. Neither half of
  the input hung alone, and that was the clue: volume, not a value. Any test that pipes
  more than about 300 KB both ways meets it.
- `check.py test` runs one test at a time: all 322 on Windows take 3 min 45 s, mostly
  process starts.
- `mutate.py --estimate` says about 3.5 minutes for each Windows entry; the measured time
  was 11.6 s. "70 minutes" for `iphelper` was 4.5. An estimate that wrong is no help in
  deciding whether to ask first.
- `--since` chose 66 entries of `rio`, whose files had not changed, because its tests
  link `iocp`.

## 4. Rework

- **`close()` hung on `SetConsoleMode`.** Cause: I assumed only writes to a stuck console
  block. The writer thread restores the mode now.
- **Three entries of `iphelper`'s spec** proved nothing at first. In one the test skipped
  under the mutant, since "no default route" was decided by the code under test. It asks
  Windows now. A skip's condition must not come from what is being tested.
- **`rewrap.py` joined the README's `Untrusted input:` and `Footprint gate:` lines**,
  which the release check reads as lines. I saw it only because the harness showed the
  file.
- **`throw-trace` went into the Windows list and out again**: its tests rest on the
  Itanium ABI. Its CMake file would have told me before the build.
- I wrote a commit's hash from memory into the patches' README and caught it a step later.
  Hashes are to be copied from a command's output.

## 5. The work product

- `iphelper` is two things: reads, and a watch. The reads' choices are apart from the
  calls (`src/select.hpp`), so most cases need no particular machine. Worth keeping.
- `change_watch` calls its function several times inside its constructor. That made it
  testable without changing a setting, but it is a surprise; the header says so.
- `holds_in_child`'s time limit replaces four copies of `fork` and `alarm`. `http_test` is
  the last, in a patch.
- Not proven: that destroying a watch stops it, and that a real change is reported. A
  virtual machine whose network a test may change would settle both.

## 6. Scripts and tools

- **Every test of a preset.** I wrote a loop over the registry's Windows list and
  `ctest -N` to get the names, and used it three times.
  `check.py test --all -p windows-clang` with ctest's `-j` would replace it and the 3 min
  45 s.
- **Patches for another machine.** Applying them in order to a scratch copy was done by
  hand twice. `tools/patches.py check DIR`, with the order read from the README, would do.
- `rewrap.py` should leave alone a line that starts with one of the README's field names.
- `mutate.py --estimate` should use the last measured time of a preset.

## 7. Instructions

- "Older mutation entries only where `--since` selects them": it selects by the link, so a
  library's change selects its users' whole specs. The lead's later rule, that unchanged
  code does not need them again, is the usable one.
- `.claude/rules/tests.md` says how to skip, not that the skip's reason must be found
  independently of the code under test.
- The brief's rule that no test may change a setting was clear, and is why two claims stay
  open.

## 8. Recommendations

- rule (`tests.md`): a `SKIP`'s condition comes from the system or the build, never from
  the function being tested.
- rule (`compositions.md`): before a host's parts are built, link the application's
  libraries for that host and list what is missing.
- rule (`drivers.md` or `code.md`): for an object that owns a thread or changes a system
  setting, list the process's ends (return, `exit`, signal or console event, panic, kill)
  and test each.
- script: `check.py test --all`, several at once.
- script: `mutate.py --estimate` from measured times; `rewrap.py` and field lines.
- code: `web_error_test` for a runtime that keeps no traces, with the next batch.

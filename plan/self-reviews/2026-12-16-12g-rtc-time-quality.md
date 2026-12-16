# Self-review: the wall clock gives the RTC's time until NTP's, with its quality

1. **Header.** 2026-12-16. Task: phase 12g, "The wall clock gives the RTC's time until
   NTP's, with its quality", with the owner's addition that log and status lines show that
   time. Branch `worktree-agent-a5d01a7854bb58e4b`, merged as `716e0595`. Lead's notes:
   merged, push pending deps; no fixes reported.

2. **Process.** I sent the plan, waited for approval, and built the library first
   (`wall_clock`, `time_page`, their tests). That order was right. Then I wrote the whole
   host side (event log, status line, both host parts, the QEMU test's regexes, the
   decision record, five READMEs) before compiling anything, and that was wrong. The
   lead's condition was "prove it with `footprint.py diff --symbols` at the first build",
   but my first diff came after a large uncommitted change. Done again, I would build
   `hello_web_events` with only the empty-base selection in place, diff it, and write the
   twin and documentation after it read +0. I ran hello_web_qemu only after the twin
   passed. It should have run once as a baseline at the start, and again as soon as the
   first `~` line existed, since the screen check is the only consumer of the console
   format outside C++.

3. **Inefficiency.**
   - The footprint went +16, then +192, then +0. Each `--base main` diff took 1 to 3 min
     (two builds of the image).
     - +16: `[[no_unique_address]]` flag members in `console_sink` and `host_events` still
       changed `log_part::log_part` (+24, `run_with` -19). New bools in `ntp_sync` also
       changed its layout. I switched to empty bases and moved the bools into padding.
     - +3: still one constructor. I moved the marks out of `ntp_sync` into a separate
       `ntp_marks` argument.
     - +192: came later from a cleanup. I merged the two time-of-day bodies into
       `write_time_of_day(out, utc, bool)` to fix a stale mutation entry. Clang outlined
       it (1,210 bytes) in the image that never prints `~`. I had not rerun the diff after
       that refactor; I saw it only in the final diff before the report.
     - +0: an always-inline template over the fraction.
     - Lesson: a refactor of a header the non-opting image includes needs the diff again,
       not just tests.
   - The first kvm-x86_64 build ran while `mutate.py` was editing `wall_clock.cpp`,
     `time_page.cpp` and `log_sink.cpp` in the same tree. The build ended "still out of
     date" after 79 s and was thrown away. The worker file says to leave alone the sources
     a running spec mutates, and that covers builds of other presets too. I read it as
     covering only edits.
   - The screen_text replay miss cost the most. `CONSOLE_LINE` in
     `tools/test-runner/screen_text.py` did not match `~HH:MM:SS.cc`, so the replay
     dropped RTC-stamped lines. The check passed whenever those lines had scrolled off the
     display, and failed (thousands of cells off by a row count) when they had not.
     - My first QEMU run passed, so I committed. The mutation baseline then failed, and I
       spent about 6 runs (roughly 15 s each plus builds) and a saved screendump to find
       it.
     - The screenshot showed a correct screen. The clue was "expected U+0031" at column
       0, the replay's row starting with a digit where the screen had `~`.
     - `console.hpp` names the display's sink as printing the same format, but not
       `screen_text.py`, which parses it. So the grep I did for the console format's
       readers (`write_timestamp`) never reached the Python regex.
   - The first `VTR_SAVE_SCREEN_DIR` attempt failed on a missing directory (the tool does
     not create it). That cost a 15 s QEMU run.

4. **Rework.**
   - The gcc build failed on `lg.sinks().get<0>()` in a template fixture (missing
     `template` keyword). Clang-only habits; a 30 s round.
   - `web_wall_clock_test` expected `unix_ns` to the nanosecond, but `now()` keeps 32 bits
     of the 2^-64 fraction. Fixed by checking `since_sync` and whole seconds.
   - Stale mutation entries: 16 found by `--check-spec`, then 3 more after
     `lint --fix --format-only` reflowed `log_sink.cpp`'s lambda onto one line. I wrote
     the `from` text before formatting, which `tests.md` warns against.
   - Two INVALID mutants: `if (false)` left `centiseconds` unused, and
     `.past_holdover = false` left `at` and `holdover` unused. Both were the documented
     `-Werror` trap; I fixed them with `&& false`.
   - One entry I first marked `"expect": "survives"`: the clearing of `rtc_mark` in
     `ntp_adjusted`. On tracing, `ntp_wall_time` always follows and clears it, so the line
     was redundant. I removed the line instead of keeping a survivor.
   - Two merges of main conflicted in `examples/hello-web/README.md` against the
     error-page worker's prose (two long paragraphs) and in the web CHANGELOG. They were
     resolved by hand; about 10 minutes.

5. **The work product.**
   - **Compile-time selection** goes through three mechanisms for one bool:
     - `log::approximate_flag<Marks>` as a base;
     - a separate `text_grid::marked_log_sink` subclass, because `log_sink`'s write is
       out of line in `src/`;
     - `host_events<..., Rtc>` with `ntp_marks_at`.

     It works and reads +0, but the grid sink's protected members (`screen_`, `opts_`,
     `utc_`, `wake`) are now API surface for one subclass. A template `log_sink<Marks>`
     would match the console. It is not worth doing now: the sink's body would move into a
     header.
   - **Status-line inputs:** `ntp_marks` beside `ntp_sync` is a second struct for the
     same status line. It exists only because a field in `ntp_sync` cost bytes in a
     constructor. It is clear enough in the comment.
   - **Test placement:** the twin's past-holdover case runs a simulated day in 0.1 s; that
     is fine. Its "/ntp says past holdover" check sits in the twin. The unit test covers
     it too, so the twin line is a composition check, not the proof.
   - **`write_time_of_day`:** `[[gnu::always_inline]]` is a footprint workaround. Its
     comment says why; a future cleanup that drops it will see the +192 only if someone
     reruns the diff. A footprint gate on `hello_web_events` against a symbol budget
     would make that automatic.

6. **Scripts and tools.**
   - Proposal, a script: `footprint.py diff --symbols --base main X` after every header
     edit was the loop here. A `footprint.py watch HEADER... --images A,B` that names the
     images including a header (from the compile database) and diffs only those would have
     caught the +192 at the refactor. Input: changed headers. Output: one line per image,
     +N or +0.
   - Proposal, a script: a console-format consumer index. `console.hpp`'s format has
     readers in C++ (`text_grid`) and Python (`screen_text.py` `CONSOLE_LINE`,
     `hello_qemu_test.py`'s regexes). A `tools/lint` check that a "mirrored in" note names
     every file defining a `CONSOLE_LINE`-like regex would have pointed me at
     `screen_text.py`. The cheaper fix is a mirror comment on both ends; I added only the
     Python side's reference.
   - `VTR_SAVE_SCREEN_DIR` could create its directory. (A tool fix.)
   - `mutate.py --check-spec` could run inside `check.py lint --fix` when the fix
     reformats a file a spec quotes: three entries went stale silently that way.

7. **Instructions.**
   - The worker file: "While only `mutate.py` runs, leave alone the files its spec mutates
     and the sources its oracles build or read". It does not say that a build of another
     preset reads those same sources; I lost a build to it. It should say "and build
     nothing that compiles them, on any preset".
   - The worker file's pay-for-use paragraph says to run `footprint.py diff --symbols` "at
     the first build of the change". It is silent on refactors after that. My +192 came
     from a later cleanup. Add: "and again after any refactor of a header the non-opting
     image includes".
   - `.claude/rules/code.md` "A table, constant or format that another file must match
     names that file, at both ends". `console.hpp`'s timestamp comment names only the
     display sink, not `screen_text.py`; the rule was right, the existing comment wasn't.

8. **Recommendations.**
   - [code] `console.hpp`'s `write_timestamp` and `write_approximate_timestamp` comments
     name `tools/test-runner/screen_text.py` (`CONSOLE_LINE`) as a mirror.
   - [agent] The vtr-worker file's `mutate.py` rule covers builds on other presets of the
     sources a spec mutates.
   - [agent] The pay-for-use paragraph: rerun the symbol diff after any refactor of an
     included header, not only at the first build.
   - [script] `footprint.py` mode that diffs only the images including a changed header.
   - [script] `hello_qemu_test.py`: create `VTR_SAVE_SCREEN_DIR` if missing.
   - [code] A footprint gate on `hello_web_events` pinned to main's symbol sizes for the
     log and status headers, so an outlined helper fails a test.
   - [skill] `measure` or `add-board`: when a console line format changes, grep
     `tools/test-runner/` for its regex before the first QEMU run.

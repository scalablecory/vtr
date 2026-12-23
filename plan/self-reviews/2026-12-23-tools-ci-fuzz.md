# Self-review: refusals, stage logs, two slow tests and the fuzz campaign

## 1. Header

- 2026-12-23. `plan/tools.md` items G1, E1, E3, E4, E5, I1, I2, and `indexes.py open DIR`
  (added by the lead during the batch). Brief: `plan/briefs/windows-pc-tools.md`.
- Branch `tools`, 14cd00668 to 7a21526d6, accepted by the PC's lead with no changes asked.
- The lead's notes: explain the browser left running during a measurement window.

## 2. Process

- Smallest item first was right: G1 and E1 gave the test shapes that E3 and E5 reused.
- For E4 I found each cause first and then forced it (a SIGINT raised inside the write, a
  page answered 2.5 s late). Passing reruns would have shown nothing: the tcp_control case
  had passed five of them when it was filed.
- For I1 I should have read who shares a corpus before I designed the merge. I found the
  four TCP targets only when I looked for `--no-merge` in the CMake files, after the first
  version of the tool was written.
- I wrote `campaign.py` twice within a few minutes, because the first version had an
  option with an optional value (`--smoke [S]`) that could swallow a target's name. The
  command lines should be written down before the parser.

## 3. Inefficiency

- The dashboard's mutation entries take about 25 s each and cannot run on this PC without
  a relay to Windows' Chromium. Building the relay and running those 18 entries took more
  time than the fix. It did find a real error (section 4).
- `mutate.py --estimate` said about 3 minutes for `ci_run` and 11 minutes for the batch's
  branch entries together. Forty of them ran in 9 s.
- `py_lint.py FILE...` on the branch's changed files printed 92 lines of old findings, for
  files whose only change was the executable bit. `--changed main` gives the real answer.

## 4. Rework

- **The dashboard's test clock could hang.** It stood still once the page was at rest, so
  a mutant that never filled the page made `wait_until` loop for ever: `[INVALID]` after
  115 s. Each reading now moves it on. The cause was a clock written for the passing case.
- **A mutant survived.** The case for a shared corpus used the inputs "a" and "ab", which
  the merge keeps anyway. It needed an input that the merge would drop.
- **"Nothing of mine is running" was wrong.** At the PAUSE I answered from `pgrep` on my
  worktree's path, `ps` and my list of background jobs. A test run was still alive, with a
  node process and four headless Chromium processes on Windows, from 10:29 until about
  11:01, all through the window.
  - `mutate.py` runs a `cmd` oracle with `subprocess.run(shell=True, timeout=...)`. At the
    limit Python kills the process it started, which is `sh`. dash does not replace itself
    with the command here, so `python3 -m unittest` goes on, with init as its parent. I
    checked this afterwards with a `sleep`: it was alive after the timeout.
  - The mutant that timed out was the one that hung for ever, so its run would never have
    ended by itself. When I stopped the browser it went on to its next case and started
    another one; then it ended.
  - Stopping the run with SIGINT does the same, since the signal went to `mutate.py` alone.
  - My check missed it because an oracle's command line is
    `python3 -m unittest -q tools/tests/...`: it does not hold the worktree's path. A
    check has to read each process's working directory (`/proc/PID/cwd`), and to look at
    Windows processes too when a job starts any.
  - The load average was about 0.6 when I looked during the PAUSE, so the effect was
    small; I did not measure it.

## 5. The work product

- `tools/ci/run.py` is over 1000 lines, and this batch added to it. Its command line and
  its last line (`Usage`, `parse`, `verdict`) could be a file of their own. Not now: other
  requests of bucket E change the same functions.
- `ci.sh` keeps the last 20 logs of each stage, but `run.py`'s own `ci-*.log` files are
  still overwritten by the next tier. Worth doing with the next E item.
- `campaign.py --smoke` prints a line after the table. If the workflow ever uses it, that
  line should go to stderr, so the table can still be pasted.

## 6. Scripts and tools

- A check for "is anything of mine running": every process whose working directory is in
  a worktree, with its age and command. For example `tools/wait.py --tree DIR`, one line
  per process. It would have found the orphan at the PAUSE.
- `mutate.py` leaves an oracle's children alive after a timeout or a signal. This is a
  defect, and the next batch fixes it.

## 7. Instructions

- `.claude/agents/vtr-worker.md` has two sentences that this batch made untrue:
  - "Its first run in a worktree builds the whole linux-fuzz tree (about 30 minutes), and
    its merge drops hand-written seeds: check that they are still in the corpus." The tool
    now builds only the named target (about 18 s for `http3_frame_fuzz` without ccache),
    and the merge keeps hand-written seeds.
  - "Run `ci.sh deps` alone: a concurrent run overwrites `build/ci-logs/deps.log`, and a
    failure's only record with it." Each run now has its own log in `build/ci-logs/runs/`.
- The same file, on PAUSE: "stop your builds and ctest runs ... reply `paused`". It does
  not say how to check that nothing is left.

## 8. Recommendations

- **agent:** replace the two sentences above. For PAUSE, say: list the processes whose
  working directory is your worktree before you answer.
- **script:** the process check of section 6.
- **code:** `mutate.py` ends its oracle's whole process group (batch 2). The same call,
  `subprocess.run` with a timeout, is in `tools/check.py` `run`: check it too.
- **rule (`.claude/rules/tests.md`):** a stand-in clock moves on at each reading, so a
  mutant cannot turn a wait into an endless loop.
- **rule (`.claude/rules/tools.md`):** a script with a `#!` line under `tools/` is
  executable (`py_lint.py` checks it).

# Self-review: the console's cut line and the shared formatter (12g part (i))

- Date: 2026-12-18
- Task: the flaky `hello_web_qemu` (a console line cut short at boot) and the duplicate
  console formatter the live log added to `hello_web`
- Plan item: `plan/phase-12g-showcase.md`, "A live log view" (the two open sub-items)
- Branch: `worktree-agent-a1dc5e372036919fa`, last commit 2278d331
- Merge: the lead merged it onto main; its notes reported no conflicts or fixes, with the
  1-core and aarch64 QEMU runs still going before the push.

## Process

- I should have searched the earlier worker's session transcript for the failed console
  first. Instead I spent about 4 minutes on 8 runs of `hello_web_qemu` and 4 more on an
  instrumented copy of the test. None of the 13 runs failed, so they told me nothing.
  The transcript held the failed console. It named the cause at once: a synchronous
  "IPv6 address" print and the certificate reissue ended the mDNS line in flight.
- Item 2's `insn.py` comparison was wrong the first time. I compared a `text_target`
  output with the benchmark's inlined `null_out` and got +525 instructions, 17%. The
  serial path's output is the out-of-line `line_window::write`, so the fair baseline was
  an out-of-line output; against it the cost is 2 instructions. Before measuring a
  change, I should have asked which shape of the existing path it replaces.

## Inefficiency

- **Pass counts that prove nothing.** The 13 baseline runs and the 10 proof runs took
  about 7 minutes and could not show the fix. A failure rate under 1 in 13 here makes a
  10-run proof meaningless. The brief asked for it, and I recorded it as weak evidence.
- **The aarch64 timeouts.** Two silent 120 s timeouts on qemu-aarch64 cost 4 minutes,
  then about 4 more of reruns: one direct, one under `ctest -V`, and four through
  `check.py`. All six passed. A timeout leaves no console: ctest kills the script
  before it prints anything, so I could learn nothing from the two failures.
- **Footprint baselines.** `footprint.py diff` rebuilt main's tree for each diff
  (about 50 s on x86, longer on aarch64). That was fine. `--base HEAD` for the
  no-opt-in image was the right isolation, but the image I picked (`hello_minimal`)
  does not link the paced console at all. `nm` first would have told me so.

## Rework

- **The `only_end_left` condition.** It first included `window_.last()`, a mutant no
  test could kill. I removed it because a message's control characters are escaped.
  Listing the mutants before writing the condition would have caught this.
- **The long-line restart test.** As first written, it let the whole line out in its
  second window. The UART model's depth needed setting per phase. I had written the
  expectation without tracing the window sizes.
- **The moved-sink test** became a template over the paced type, so both outputs are
  covered.

## The work product

- **`text_target`** is a plain object-and-function pair in `text.hpp`. Two other places
  could use it:
  - The Linux host's stderr console still holds a second formatter copy.
  - `text_grid::log_sink` formats its own way; it might share too, though I did not
    measure it.
- **The restart's fragment line** is a wart. A reader sees a partial line, then the
  host's print, then the whole line. Two cleaner designs:
  - The port could tell the paced console how many bytes of the line went out before
    the synchronous write, so it could mark the fragment.
  - The host's synchronous prints at address changes could go through the logger
    instead.
  Neither is worth doing before M5.
- **`paced_output`** is a two-type concept in `detail`. A bool parameter would read
  worse at the use site, so I kept the type.

## Scripts and tools

- **`tools/qemu_console_of.py TRANSCRIPT|LOG PATTERN`** (proposed): find a console
  around a pattern in agents' session transcripts or saved ctest logs. I wrote an inline
  `python3 -I -c` twice to unescape JSONL and strip SGR codes.
- **`hello_qemu_test.py`:** a timeout should leave the console behind. Writing the
  console to a file as it arrives (`$VTR_QEMU_CONSOLE_DIR`) would have made the aarch64
  timeouts debuggable. Today only a self-reported failure prints it.
- **`insn.py --pair A B`:** measure two benchmarks of one binary and print the
  difference, instead of two filtered runs.
- **`tools/perf/insn.py`** is not executable (Permission denied); it must be run with
  `python3`.

## Instructions

- **"Prove the fix by running `hello_web_qemu` … 10 times and recording the pass count"**
  (the brief). This proves nothing when the failure is rarer than the runs show here.
  For a race, a brief should ask for the failing console and a test that reproduces the
  interleaving.
- **The agent file's "Measure an image that links the changed code (`nm` it first)".**
  I followed it, but only after the diff, not before.

## Recommendations

- **script:** `hello_qemu_test.py` streams its console to a file, so a ctest timeout
  leaves it.
- **script:** a transcript and log search for a console pattern.
- **prompt:** a flaky-test brief asks for the failed console first and a deterministic
  reproduction, not a pass count.
- **code:** the Linux host's console formats through `text_target` too, if hosted size
  ever matters.
- **tool:** mark `tools/perf/insn.py` executable.

# Self-review: the kernel's part of a trace, and three smaller tools

**Header.** 2026-12-31; phase 12r, requests H66, H79, H81 and H82
(`plan/tools/h-perf.md`). `suite_trace.py` with "THE KERNEL'S PART", `load`'s
`tool_was_busy`, `suite_check.py --list` with its count of cells,
`footprint.py diff --by-component`. Written before the merge. No real system call had been
watched by then.

**Process.** The page before the code was right: the lead's answer took away the way that
I had begun to probe and settled what stands on the page without the numbers. The order
after it was wrong in one place. The part that needs nothing was committed after its unit
tests alone, and its trial on the three servers came after H81, H79 and H82. The first
trial showed a fault at once.

**Inefficiency.**

- The first probe opened some 2,400 events by guessed numbers, and closing them took 2.5
  minutes. It was of no use, as the way was refused. A question for the lead costs less
  than a probe of something that the system keeps closed.
- The load tool was built for three presets, and its own mutants then made it "not of the
  sources that are there": a mutant that is taken back leaves a newer time on the file.
  The three trials were refused and started again.

**Rework.**

- vtr's ring was missing on its page. The kernel tells nothing of a ring while it works on
  it: 15 of 400 looks found none. Worse, a ring that is missing at the first look alone
  would have had all operations since its start in these five seconds, without a word. The
  unit test had an idle ring, which always answers. The ring is asked again for a tenth of
  a second now, and what is never told is named.
- A test of `suite_trace` asked for processor time of the program's own, made by a loop
  over a system call. By the kernel's ticks all of it can fall to the other side: it
  failed once. It adds both sides now, and passed 12 of 12. The cause is suspected, from
  the code, and was not counted.
- `--by-component` first had 88 KB of hello-web in "vtr:: itself": `platforms/web-host` is
  a header set and no component, so nobody owned its namespace. One look at a real image
  showed it.
- My page said that the kernel's own io_uring events are refused to us. That was from
  memory and not tried.

**The work product.** `--by-component` goes by namespace, so `tls`, `tls-connect` and
`tls-stream` are one line. The debug information could tell them apart by file, which is
dearer and not asked for. `suite_check.py` has under 30 lines left to its limit: its next
option needs the split that waits with `suite.py`'s.

**Scripts and tools.** A file in `/proc` of a busy program can be empty at times. What
reads one is tried a few hundred times on a program under load before it is believed: a
loop of ten lines did that here.

**Instructions.** "Before a tool's first real run" is well covered in
`.claude/rules/tools.md`; what was missing is only that I did it late.

**Recommendations.**

- rule (`.claude/rules/tools.md`): a count taken as the difference of two looks says what
  happens when one look finds nothing. "0 before" is the worst default.
- script (`tools/mutate.py`): gives a file its old time back when its text is the old one,
  so that programs built before stay current. It needs a look at what ninja then believes
  of the mutant's own objects.
- prompt: none.

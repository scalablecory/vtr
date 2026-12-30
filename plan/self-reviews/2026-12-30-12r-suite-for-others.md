# Self-review: the benchmark suite, made ready for somebody else to run

**Header.** 2026-12-30, phase 12r, the shares by all five ways, vtr's shipped build, the
judge's entry for vtr, the faults of the two whole tables, and the Linux lead's command
tried in a fresh checkout. Branch of the suite's worker, handed over at d87163aac,
0b9fed49d, 6482ad3cc and 78139377d, the last merged in cc82f5e65. The lead's notes: the
whole tables ran from these commits and found the faults of the last two rounds; one share
of ASP.NET Core that missed twice is accepted as chance; the last merge had no conflict
and needed no fix.

## Process

- The trial from a fresh checkout came last. It took 20 minutes and found four things that
  no test had seen, among them a pass that looked like a failure. The command was there a
  day before. It should have been tried that way the day it was written.
- A look at what comes out is another thing than a look at the exit status. I had run the
  check with a few rows many times and read its status, and never saw its table as
  somebody who does not know what "?" means there.
- The share of a processor that a server uses was treated as a number with a tolerance.
  It is a mean of something that moves, and ASP.NET Core's moves much. The spread of its
  looks should have been measured before the first tolerance was written down. It was
  measured after the second whole table.

## Inefficiency

- Two whole tables of the lead's ran before the shares were settled. Each miss came back
  to me as a cell to explain. A run of the shares row alone, several times for each
  server, would have shown all of them at once.
- The load tool's digest includes its tests. An edit of a test alone asks for two builds
  before the table can run.
- I limited a test run to two processors, and 16 cases failed since the suite takes four.
  The second run cost half a minute, but the first output was long.

## Rework

- **One field that was missing ended a server's column.** `suite_check.py` read
  `server_cpu` where the load tool had left it out, and 28 cells of Tokio on Windows were
  never tried. The case was one cell; the repair is that no fault of one cell ends the
  others, and that "?" is not a pass.
- **The second try at a share** was changed twice: first a warm server, then a run as long
  as the spread asks for. The first repair took the cause that was in sight.
- **78 symbols missing from a Rust package on Windows.** cargo does not see that an
  unpacked crate has lost files. `build.py` looks now; the Linux page says what to do.
- **A trial announced one minute and took two and a half.** When the shares got all five
  ways, the function that counts the loads kept its own sum of them, and nobody compared
  it with a clock.
- **A made-up program outlived its test.** It waited for a file in a folder that the test
  deletes at its end. 15 of them, from another worker's runs, were still there when the
  lead looked.
- **The test of that repair was wrong too.** I had run it by itself three times, and not
  through `check.py`, where a program that has ended can stay as a zombie. It failed there
  each time, and I committed it as green.
- **A second trial into the first one's folder** was refused, after a newer commit. The
  page did not say that a newer commit takes a new folder.
- A merge got git's own message without the trailers and had to be amended: `git merge`
  without `-m` commits at once.

## The work product

- `suite.py --try`, `suite_check.py` and `suite_all.py --try` all say whether things work,
  each in its own form. A reader of the last one sees all three forms in one output. One
  form for "it works" would be worth more than any further row; not before the baseline.
- A page about a trial is as long as one about a measurement, though its numbers mean
  nothing. It could end after the list of what failed.
- `suite_page.share_rows` is the one list of a start's loads. Whatever counts them should
  ask it.

## Scripts and tools

- `build/all-builds.sh`, a script of mine, builds what the tables on both systems need and
  ran at least four times. As `suite_all.py --only build --windows` it would be the
  tool's.
- `suite_check.stale_of` answers "can the table start?", but only from Python. I called it
  by hand before each hand-over; an option `--ready` would print it.
- ccache hides the time of a cold build: a fresh checkout on a computer that has built
  before says nothing of a new one. With `CCACHE_DISABLE=1` and three jobs, vtr's two
  programs and the load tool took 3 min 37 s at 94b9482ef, configuring included: 71 s for
  the load tool, 50 and 96 s for the shops. The load was 2.6 at the start, no build of
  another worker's then, and one compiler of another's at the end.
- The check of ASP.NET Core's archive found one fault more, because I also deleted a
  program to see `build` refuse: it looked at the note beside the program alone.

## Instructions

- "As if you had never seen the tool" was the most useful line of the batch.
- The lead asked me to end 15 processes that another worker had started, and my own rules
  say to stop only what I started. Asking their owner took one message, and it ended them.
- "No repeat of `done` for a small thing: say what is left" kept the repairs after the
  trial to the tests of the files that they changed.

## Recommendations

- **rule:** a program that somebody else will run is tried from a fresh checkout by its
  page alone, the day the page is written, and its whole output is read.
- **rule:** before a tolerance is written for something measured, its spread is measured
  on each thing that it will judge.
- **rule:** a stand-in program ends with the program that started it, whatever else it
  waits for.
- **rule:** a time that a tool announces is compared with a clock once after each change
  of what it does.
- **rule:** a new script case is run through `check.py test` before its commit, not only
  by itself: what starts it and what adopts its programs differ.
- **code:** `suite_check.py --ready`, and the Windows builds in `suite_all.py`.
- **agent:** the merge line names `git merge -m` or `-F`; without either the trailers are
  missing.

## Afterwards: the Linux computer had dotnet all the time

5c5e58792, merged in fc9d581b6. The owner asked why that computer needs a package for
ASP.NET Core when dotnet is installed on it. It needed one because `build.py` knew
Windows' `dotnet.exe` alone.

**Why nobody asked.** What was true of the PC was written down as true of Linux.

- The first brief asked for a list of what must be installed, ".NET and Rust for Linux"
  in it, and said what is there "on this PC now". The other computer had no such line.
- `build.py` came on 2026-12-28 with the SDK that the PC has. That was right for the PC.
- The owner's yes to the installs left out a .NET SDK for Linux. That is a limit on what
  we install on the PC. I read it as "there is no SDK on Linux".
- My first draft of the page (b7f597f63, 2026-12-29) had this way in it: an SDK for Linux
  and "a few lines in `build.py`". I set it aside because it "needs a yes of its own", so
  I took for granted that it had to be installed. The same draft listed the computer's
  number of cores as something to find out, and dotnet not.
- From then on the archive was the plan, and the work went into making it safe: a note of
  its sources, a refusal of other ones, both commands in the message, a trial, a SHA-256.
  Each step was checked, and none asked whether the archive was needed.

**The question that would have found it.** In the brief, beside "on this PC now": "What is
on the other computer already? Who can tell us?" On the page, before its table of
installs: "What do these commands print?", with `dotnet --list-sdks`, `rustc --version`,
`lscpu` and `ldd --version`. The owner or the Linux lead could have answered in a minute.
For me it was a sentence of my own that should have become a question: "cannot be built
there" says something about a computer that I had never seen.

**What it cost.** The way with the archive, its messages and its tests, two archives, and
new builds of all programs of Tokio and ASP.NET Core, since `build.py` is part of their
digests. The archive stays as the way out for a computer without an SDK.

**Still open.** The build with a real SDK of Linux has not been tried. The other rows of
the table (PostgreSQL, memcached, Rust, curl) are still "install this", though that
computer may have some of them, and the suite looks for them in its own folder alone.
That is on purpose for the versions, which should be the PC's, but the page does not say
so.

- **rule:** a page or a brief for another computer begins with what is there, asked of
  somebody who can look. What nobody has looked at is written as a question.
- **agent:** a limit on what we may install says nothing of what is there.
- **code:** `suite_all.py --only build` could print what it found, not only what is
  missing. Its output would then be the answer to the question above.

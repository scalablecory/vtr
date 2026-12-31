# Self-review: the Linux computer's page, tried in a fresh Ubuntu machine

1. **Header.** 2026-12-30. Phase 12r, "One command from a fresh checkout to the page", and
   phase 16 item 12. Branch `worktree-agent-acbb9b4b088dcfcaa`: b8f7cc4a8 merged as
   8c83f2b37, then 50ffcea00, on main too. Text alone. The second batch was one run at
   the frozen ef6a90f56, with nothing committed: `build` and `contract` passed, `trial`
   ended it, and `check`, `connections` and `measure` passed with `--without trial`. The
   trial was not repeated on a quiet computer, so whether its 0 needs a busy one is not
   known. The lead gave out what the runs found; nothing of mine had to be repaired after
   the merge.

2. **Process.** The machine paid from the first hour: the apt lines, the builds with
   Ubuntu's SDK and the locked packages were all in doubt, and all worked. The order was
   wrong. I took the run at b489a35f5, in two pieces and with a folder moved away
   between them, as proof that the command works, and wrote so on the page. The first run
   without a stop then failed in `contract`, and the third in `trial`. A run from the
   state "packages installed" to the end was the only one that counted, and should have
   come before the page's sentence. I should also have pasted the block a second time and
   looked at what it leaves running before the lead asked: that found the worst line of
   the page, one that turned off databases which the owner may use.

3. **Inefficiency.**
   - The run at main before the repair of `/queries?queries=500` took 26 minutes, and
     everything after its build was made again an hour later.
   - One late call was looked at for about 40 minutes, with 10 repeats of a whole part.
     The third failure, on another server, said more than all repeats: what they shared
     was the way in which the case counted.
   - Several commands ran past two or three minutes in the foreground and were moved to
     the background, and one of my repeats was still running when I deleted its data.

4. **Rework.**
   - I told the lead that mutation entries of vtr's server rested on a case that fails by
     itself. There are none; a `grep` before the message would have said so.
   - I wrote "Exit 0" for the last run before I had read its log. The 0 was that of the
     `date` behind it, and the suite had ended with 1. The worker's file has that rule in
     so many words ("its own, not that of a `tail` or `echo` behind it").
   - My first guess for the late calls (a new connection) and the second (pieces of an
     answer whose delays add up) were both wrong, and a look into PostgreSQL's log and
     into `asking.Relay` took a minute each. Both were called guesses until then.
   - `paste.py --each` cut a statement in two at a `\` as soon as the page had one.

5. **The work product.** The page is better for what it says about the rest of the
   computer. Its `--try` promised more than it held: it had one second of load, in which a
   slow server with 2,000 connections may answer nothing. That is the row that
   ended the last run, and it was the slowest in both earlier runs too (18 and 561
   requests a second): the number was before my eyes twice, and I called it a cold start
   and went on. A number near 0 is a question to the code that takes its logarithm.

6. **Scripts and tools.** `machine.sh`, `timed.py` and `paste.py` are in my `build/`, 167
   lines together. A run at each frozen commit needs them, and they go with the worktree.
   Proposal: `benchmarks/suite/machine/fresh_ubuntu.py COMMIT`, which starts the kept
   disk "packages installed", clones the commit, gives the page's command and prints a
   line for each step with its seconds and the suite's own exit status, about 15 lines in
   all. It would have spared the wrong "Exit 0", four clones by hand and the reading of
   five logs. The disk is made by the page's own block, so the page is tried with it.

7. **Instructions.** "Tell me first about a step over ten minutes" and "repeat the whole
   command once" did not fit: every run of the command takes an hour. The brief asked for
   4 processors and for `--division 1/2/4`, which takes 7. The worker's file has "a
   failure is run 12 times"; for a failure within a step of six minutes, which comes once
   in some runs, 12 repeats of the case alone miss what the step around it does.

8. **Recommendations.**
   - script: `fresh_ubuntu.py` as in 6, given at every commit at which "Not ready" might
     go.
   - rule: a page that gives a command says that it works only after one run of that
     command from the page's own beginning, without a stop, at one commit.
   - rule: a statement for somebody else's computer is given twice, with the list of
     running services, listening ports, sources and defaults before and after.
   - code: each step of `suite_all.py` that keeps finished starts is tried with a start
     that breaks its page: "the same command goes on" was not true there.
   - code: a case that measures is no count. Where a test tells a number of events from a
     time, a pause of the computer becomes an event.

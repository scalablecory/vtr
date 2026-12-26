# Self-review: first programs that meet something real, second part (12l)

1. **Header.** 2026-12-26, phase 12l, "First programs that meet something real", second
   batch, branch `worktree-agent-ac01638701995fa86`, 3fb73d141 to bd6c4cf35, then
   87b022abb. The lead merged bd6c4cf35 locally with a conflict in `PLAN.md` only, and its
   round was still running when this was written. After the merge it asked for one change:
   `crypto_backup`'s key had the umask's rights before they were narrowed.
2. **Process.** The tool came first (`careless.py`), then the programs, then the readers.
   That was the right order, but the tool was trusted too early: it had 14 tests and 16
   killed mutants when a reader found four faults in it. What I would change:
   - Ask of the tool what I ask of a program: what does it leave behind, and what does it
     say when nothing works? Both faults that mattered were there (item 4).
   - Give each program to a reader when it runs, not all of them at the end. The same
     fault (status 0 on lost output) was in several, and was repaired in each.
   - Write the list of item 6 before the first program. It is the list of what the readers
     found, and most of it needs no reader.
3. **Inefficiency.**
   - A release and lint gate was started before the third reader had reported, and was
     stopped and run again: one to two minutes. `ci.sh deps` ran twice, 141 s and 133 s.
   - The drivers of `parse`, `uri` and `charconv` failed on Windows for reasons of WSL's
     relay, not of the programs: the order of stderr and stdout, and `/dev/full` seen as a
     pipe. One run by hand with a directory as its input hung and had to be stopped.
   - `iocp`'s client with half an order waited out `curl`'s 20 s until it had
     `--max-time 2`.
   - Three edits went wrong at their ends: a doubled fragment in `charconv`'s guide, and
     lines over 100 characters twice.
   - After the merge, an Edit whose text ended in `rights =` and a space lost the space,
     which the agent file warns of. The next Edit did not match, and I had put the tests,
     the mutants and the gate into the same call: about three minutes ran on a file that
     was half changed. The dependent run belongs in the next call.
4. **Rework.**
   - **I called a build clean that had failed.** `usage.py refresh` ran in the background,
     and I read its log before it had ended. `crypto_backup` had not compiled (GCC 14 has
     no `append_range`). `careless.py` named it later. The cause: reading a log instead of
     the exit status.
   - **`careless.py` left six servers running.** A driver's kill reached only the Python
     stand-in, not the program behind it. A reader noticed. I compared their program,
     their directory and their start time with my run's before I stopped them by PID. The
     tool now ends what it started, whatever way it ends.
   - **`careless.py` said `ok` where the good command failed too**, so that its refusals
     of bad input meant nothing. It now runs the good command first, and says `untested`.
   - Two of the tool's new mutants survived at first, as another guard did the same work,
     or as the test's input reached every limit. Better inputs killed them.
   - **The key's rights.** I had seen "narrow, then write" as enough, since no byte of the
     key was in the file before. But who opens the file in that moment keeps it open, and
     reads the key when it comes. The test of the first version, had there been one, would
     have looked at the file at the end, and passed. The new one stops the program at
     every call of the system.
5. **The work product.**
   - `crypto_backup`'s `save` is now 30 lines, with two systems in it. A program that
     keeps a key should not have to write that. `net::system_network`'s `write_secret`,
     being built now, does the same for a server; a call for a program without a network
     would belong beside `box::key`. Worth an item in 12m, not a change now.
   - `x509`'s example `x509_device.cpp` has the older form of the same `save`: the rights
     are narrowed after the file is there, a full disk leaves half a file, and it is a
     device's private key. I left it, as `x509` is another worker's. **It is open.**
   - The watcher in `crypto_backup.py` (40 lines of `ptrace`) is a tool in the wrong place
     as soon as a second test wants it.
   - `parse_first` still drops what follows the first mail without a word, and the audio
     programs do not say that they silenced samples that are no numbers.
6. **What the readers found that I could have found.** Three readers looked at the
   programs. Nearly all that they found falls into seven kinds, and each has a question
   that takes a minute:

   | Kind | What was there | The question |
   |---|---|---|
   | Lost output | status 0 with a full disk, or `/dev/full` | does it look at the last write and the close? |
   | Cut input | a terminal's line ends at 4095 characters; half a request taken for a whole one, as "ended", "full" and "complete" were one return | which three ways of ending does this loop have, and does the answer tell them apart? |
   | Half a file | left behind, and in the way of the next try | what lies there after a failure, and does the second run work? |
   | Names | the box bound to the path as typed; `take.wav.part` overwritten; the program's own key taken as input | is it the same under `./x`, from another folder, and for each file that the program makes itself? |
   | Numbers | `1,5` read as 1, `10x` as 10 | is the whole word read? |
   | Size | a file in `/proc` says 0 and has content | does it read to the end, or to the size? |
   | Reach | sentences true of the example only; a model given data that it does not fit | what would the reader's own data do here? |

   What needed a reader: that a complaint on stdout is lost in a pipe, that links came out
   of `grep` still escaped for HTML, and whether the prose helps. These come from using
   the program for something, which I had not done: I had run it.
7. **Scripts and tools.** What `careless.py` should try next, the most useful first:
   - **Output that cannot be written**: stdout to `/dev/full`, and a limit on the size of
     a file. `bad` is status 0, or a file left behind. This alone finds the first and
     third kind above.
   - **The same command twice**, and again after a failure.
   - **The program's own files**: each file that the good run made is given as the input,
     and is emptied, cut, or a directory at the next run. That closes the first open part
     of N104. The derived names (`.part`, `.locked`) are put there before the run; `bad`
     is when one is changed.
   - **What a driver writes into a pipe**: empty, cut at each quarter, without its last
     line end, one line of 5000 characters. That closes the second part.
   - **Words**: one too many, a number with `,5` or `x` behind it, an empty one.
   - **Spellings of a path**: `./x`, from another folder, through a symbolic link.
   - **Files without a size**: a FIFO, and `/proc/version`.
   - `look` when a complaint is on stdout and the status is not 0.

   Rights belong to it too, but not by looking at the end: with umask 0, `look` at each
   new file that others can read is cheap, and the moment in between needs the watcher.
8. **Instructions.**
   - The skill has the right rules, in a list of about thirty bullets under "Write the
     examples, then the guide". I had read them, and still made faults that they name
     ("for each `(void)` and each result dropped"). A list that long is not worked
     through. The questions of item 6 want to be a table that is filled in for each
     program.
   - "Before its guide is written, `careless.py NAME` runs it" reads as if a clean run
     were enough. It says nothing of what the tool does not try.
   - "An Edit whose strings end in a space loses it" is in the agent file, and it happened
     here too, as it did in the first batch. A sentence does not stop it. A hook could.
9. **Recommendations.**
   - skill (`usage-guide`, section 2): from the first draft, each first program has the
     seven questions of item 6 answered, one line each, in the batch's notes, and is used
     once for a task of the writer's own, with its output in a pipe.
   - skill (`usage-guide`): a file with a secret is made with its rights, not given them
     after, and its test looks at it while it is made.
   - agent: a reader starts when the first program of a batch runs. The first batch
     recommended this as well.
   - agent: a background job is read after its completion notice, by its exit status
     first. A run that depends on an Edit goes in the call after it.
   - script: `careless.py`, the first four lines of item 7, which close N104's open part.
   - script: a hook that refuses an Edit whose old text ends in a space, or that says so.
   - code: `x509_device.cpp`'s `save`, as `crypto_backup.cpp` has it now, with its test;
     the watcher moves to `tools/testing` or `tools/usage` with that second user.
   - code (12m): one call that keeps a key in a file, for a program without a network.

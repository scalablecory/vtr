# Self-review: room on the card is asked for before a packet is made

## 1. Header

- **Date:** 2027-01-01. Phase 16, step 2 of [the card's
  batch](../adhoc/phase-16-card-batches.md) (0293's step 6), with two looks by a reader
  and the repairs of both.
- **Branch:** `hv-lanes`, 085e752c8, merged as df2a178cd.
- **The lead's notes:** no conflict, and no repair of theirs. They read the two parts that
  the report named, and both were right. Their round ran linux-clang, five images,
  Windows, size and the dependencies.

## 2. Process

**The change was small and what it told others was not.** That a refused datagram is no
longer "sent" is a few lines in netstack. Everybody above it then heard a "no" for the
first time: QUIC, DNS, NTP, DHCP, ping. I listed the callers, and still wrote the first
version with one word for two states: the card is full, and this hop's address can't be
asked for. QUIC holds all its clients back at the first, so one dead neighbor stopped a
healthy download. The reader found it. A table of "who hears this word, and what do they
then do to others" before the first line would have shown it, since QUIC's row says "holds
everybody".

**The same fault is there once more, and I saw it only when the owner's direction came.**
`no_buffer_space` also means "the pool has no frame". So the repeat that I wrote into DNS
and into QUIC's client for a full card runs when memory is out as well, which 0295
forbids. An error that two causes share should have been split at the first step, when all
its callers were open in front of me anyway.

**The second look was worth its time.** Its first finding was the other half of my own
repair: I had taken `unresolved` apart for IPv6, and IPv4 kept its old rule beside it. One
function for both (`wait_for`) is what the repair should have begun with.

## 3. Inefficiency

- **`check.py done` can't end for a batch this wide.** It was given twice, 9 min 09 s in
  all, and said NOT FINISHED both times for `precheck` alone, whose tests had long passed.
  Alone it took 266 s, 205.6 of them clang-tidy of 43 files. The gate's lint had run
  clang-tidy over 508 files of the same 23 components before, in 583.1 s, and no code
  changed between them. Nothing remembers that a file passed tidy.
- **The gate's lint step over 23 components took most of ten minutes** to look at 508
  files, of which 43 had changed.
- **120 s, three times over, for one test of mine:** it waited by virtual time beside a
  task that never stops yielding, and there time stands still. `hall.hpp` says so in a
  comment that I had not read to its end.
- Main was merged three times in the last hours of the batch, because others landed. Each
  merge cost a commit check and a look, and the second and third touched nothing of mine.

## 4. Rework

- **My own edits, thrown away.** I ran `git checkout --` on `libraries/net/tcp` and two
  files of netstack to get rid of one trial, and it took the uncommitted edits of another
  item with it. They were minutes old and nobody else's, and I wrote them again. Cause: a
  trial and an item in the same uncommitted tree, and a command that names a directory.
  The item should have been committed first, "not run" in its message.
- **Two runs that tested nothing.** A list of test names had four that don't exist, so
  neither preset ran a test. A list of components made by a regular expression had `tests`
  in it, so the gate refused, and the exit status that I saw was 0, that of the `echo`
  behind it. Both were seen because I read the logs, and the second only after another
  job had begun. The rule against an `echo` behind a run stands in the worker file.
- **A mutant that lived** showed that I had the wrong line in mind: a connection without
  room has no turn because of `held`, and not because of the list it stands in. Two
  entries on the right line took its place.
- **A test that asked too much:** a full card never ends a TCP connection, for 1,200 s.
  After a minute the neighbor's address is forgotten, and the connection ends some minutes
  later. The test was wrong, and the page has a row for it now.

## 5. The work product

- **Split the word.** "The card is full" and "there is no frame" should be two values. The
  work for 0295 begins with this, so nothing is to be done here.
- `next_datagram` answers "held" for both reasons, and `serve` asks `has_room()` a second
  time to tell them apart. The lead had asked for a word of its own. When room comes back
  between the two questions, the driver waits for the end of one send. Once a missing
  buffer is a crash, the second question goes by itself.
- `wait_for` is a template, and an image has it twice, 456 and 596 bytes. One over the
  address's bytes would save most of one. Worth it only beside other work on size.
- **Not measured:** what the pause of 1 ms at a full ring costs a large download on a fast
  card. It is a suspicion, and step 1 changes the same place.
- **Not filed until now:** the reader suspects that DNS lookups that wait each hold a
  buffer of a small shared pool. By 0295 a pool is no limit, so it may go away with that
  work.

## 6. Scripts and tools

- **A memory for clang-tidy**, by the contents of a file, its headers and its command, as
  the tests and mutation entries have one. `gate`, `precheck` and `done` would share it.
  Here it would have saved up to 205 s, and `done` would have ended.
- **`check.py gate --changed`:** the components that the branch changed, as `done` finds
  them already. I made that list by hand twice, and wrongly once.
- **`check.py test --changed -p PRESET`:** the tests whose source the branch changed, on
  another compiler. I made that list with `grep` over the CMake files.
- `mutate.py --since origin/main --near-hunks 5 --skip-proven` was the right size: 28 of
  2,470 entries, in under ten minutes.

## 7. Instructions

- "`tools/check.py done` is that end: it chooses, stops itself, and says what it left
  out." For precheck it doesn't choose: it takes every component of the batch or doesn't
  finish.
- "When it says `NOT FINISHED`, give it once more, and no third time." The second run
  began `precheck` again and lacked time again. When the part that is missing is known to
  take longer than what is left, running it alone at once is better.
- The worker file says that a result counts when its own exit code is read. It doesn't say
  that a run which selected nothing looks the same as one that passed, when one reads only
  the summary.

## 8. Recommendations

- **tool:** remember clang-tidy's verdicts across `gate`, `precheck` and `done`.
- **tool:** `done` prices `precheck` before it starts, and says at once when it can't fit.
- **tool:** `gate` and `test` take the branch's own components and tests (`--changed`).
- **agent:** before an error value gets a new cause, list who hears it and what each does
  to *others*. Two causes with different remedies are two values.
- **agent:** no `git checkout --` on a path with uncommitted work of an item. Commit the
  item first, and undo a trial with Edit or from a commit of its own.
- **code:** the two meanings of `no_buffer_space` (0295's work).

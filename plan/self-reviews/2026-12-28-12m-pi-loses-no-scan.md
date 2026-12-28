# Self-review: a Raspberry Pi 3 that loses no scan (12m)

1. **Header.** 2026-12-28. Task: the open sub-items of `raspberry-pi`, `dwc2` and
   `serial-port` in phase 12m: slow tests, a read in doubt, a lost Enter, `write()` and
   `ask()` of the serial port, the older Pi examples. Decisions 0277 (new) and 0273 items
   13 and 14. Branch `worktree-agent-a92bd952f9b0b7e69`, final `d687c8955`, merged as
   `42e39a3a0` without conflicts; the lead changed only the claim. The check round over
   every platform had not run when this was written.

2. **Process.**
   - **What each found that the others could not.**

     | who | found | why only they |
     | --- | --- | --- |
     | the USB reader (on `1641cb113`) | a device whose toggle did not go back at a halt loses its first digit in silence, which main had told: a regression of mine; the model kept toggles over an unplug; MDATA, which neither driver nor model named | they asked what the device may be, and brought a random program with halts and unplugs. My sweep had devices that kept to the specification, and my model shared my assumption |
     | the serial reader, first look (on `a34454b57`) | ten points: the answer of a question whose task is gone, an old line still in the UART, a second line, an ETX, noise that holds the port for ever, and a test that was busy for 0 ms | they took my example's own shape (a program that paints) and a list of what a device sends. My cases all had one device that answered once, and a program that waited |
     | the random wire, on seeds beyond its first 300 | after one late answer each quick question gets the answer before its own | it takes three questions in a row and two moments that fit. Nobody writes that case by hand; neither the reader's ten points nor the lead's rule named it |
     | the serial reader, second look (on `9f38c49ee`) | a long patience holds each label for 603 s, or for ever; a second line later than the pause; my model's excuse was too wide | the model had one patience, 200 ms, and gaps up to 80 ms: it could not leave its own ranges. And whoever writes an excuse does not see how much it excuses |
     | tracing one seed of the reader's | their clause was measured at the device, and not where the port gives the question away | they had put an exception in for a UART that stands still; the trace gave a rule without one |

     So a model finds orders of events within its ranges, and a reader finds ranges that
     are missing. Neither takes the other's place.
   - I would write the table "everybody who may still owe or send something, against each
     way in which a question can end" before `ask()`, and the random wire before its first
     reader. The worker file asks for both. I sent a table for `write()`, and `ask()` was
     a few lines in it. Most of the ten points are cells of the missing table.
   - Committing each step and sending the hash worked well: the readers started at once,
     while I went on with fuzzing, images and other entries.

3. **Inefficiency.**
   - **The gate of `bcm2835,usb`: 20 min 13 s.** The cold build of linux-clang took
     209.4 s (863 steps) and of linux-asan 271.5 s (816): 8 min 1 s together. The link
     probes built for another 126 s (506 steps), in part cold. Without the two cold
     builds it had taken about 12 minutes. `deps` took 296 s in it and 107 s in the next
     gate; I did not look why, and that is no cold build of these presets.
   - **What the price had said:** 8 min 55 s to 18 min 44 s, so the run passed the upper
     estimate by 1 min 29 s. Below it stood that the three presets "may still have to be
     built", with the `warm` command, but not how long that takes, nor whether the
     estimate has it in. The price of all three components gave `tests linux-asan
     bcm2835` 2 min 50 s; it took 5 min 0 s. So the price warned in words and was wrong
     in its number. The words were enough: I did not run `warm`, and should have, while
     the reader was reading.
   - A first gate of three components was refused by its price after I had put it in the
     background, and cost a turn. It was the tool's own split: `--price` for all eight
     components had said "and then: `tools/check.py gate bcm2835,dwc2,usb`", a part that
     the gate then refused (upper estimate 25 min 48 s).

4. **Rework.**
   - `ask()` was written four times: with a panic for a second task, with turns, with the
     quiet wire, with the doubt and the cap. Cause: I had thought of the port's states and
     not of what the wire still holds.
   - The first model excused each wrong answer until 100 ms after the last late one was
     due (`last_late`), and took any question in that time. It still found the late-answer
     chain, by luck of its seeds: none in 1 to 300, four in 301 to 1442.
   - The number 300 came from the rule quoted in section 7. For a fault that needs three
     events in a row that is too few. 5,700 seeds took 15 s, a process for each.
   - A mutant survived (the wait for a canceled reader): the case had nothing old in the
     UART, so it did not need the line that it was written for.
   - `6155e7805` was committed while its test did not compile on Clang (an unused
     capture), with a message that spoke of green runs. One command ran the tests, dropped
     the build lines with `grep -v`, and committed whatever the tests said. The compiler's
     error was in the output that I read after the commit; the amend came 51 s later.
   - The example's model of a lost digit did what no Pi does, and failed when the driver
     became right.

5. **The work product.**
   - `exchange()` is the body of three calls and holds the turn, the quiet wire, the
     sending and the answer in some 100 lines. The wait for a quiet wire would read better
     as a function of its own; it has no result but the end of the wait. It costs a frame
     in each `ask()`, so measure it first. Not worth it now.
   - `unsent_`, `unanswered_`, `doubted_` and `owed_` are one small state ("what is still
     owed") spread over four members. A struct with `asked()`, `out()`, `line()` and
     `quiet_from()` could be tested without a port, as `judge()` is for the USB pipe.
     Worth it when the next rule comes.
   - `longest_owed` is 10 s by choice; no device has been measured.
   - A program that only reads pays 236 bytes of symbols and 56 of `.rodata` for the marks
     of `stop()` and the panic for a port that goes under a writer. Strict pay-for-use
     says zero. I reported it and did not remove it.

6. **Scripts and tools.**
   - I ran one search over seeds outside its number by a shell loop, a process for each
     seed (15 s for 5,700). Wanted: `VTR_SEEDS=301-30000` for `sim::search`, which prints
     the seeds that break a rule and the first three stories. It would have replaced
     `seeds.sh` and eight runs of it.
   - `mutate.py --append-to` ran and appended well. `commit_checks.py` refused a message
     file older than the last commit, rightly.
   - The price of a gate should say "cold: linux-asan, about 5 min" as a number in the
     estimate (`check.py` knows what is not built).

7. **Instructions.**
   - "It is run once with 300 seeds before its number is chosen"
     (`.claude/rules/tests.md`) gives no hint when 300 is too few, and I took it for
     enough.
   - "Never filter a check's output to its last lines or to those that match `FAIL`"
     (`vtr-worker.md`) does not name a filter that drops `] build` lines, which takes the
     line of a failed build away too.
   - "the reader gets that table before there is code" (`vtr-worker.md`) was clear, and I
     kept it for half of the item.

8. **Recommendations.**
   - rule (`tests.md`): run a new search once for as many seeds as fit in a minute, not
     300; and list the ranges of its dice beside what the interface accepts (a patience of
     `duration::max()`, a gap longer than the pause).
   - rule (`tests.md`): what a model forgives is written as clauses that each name one
     event by its own clock, never as a time span after the last bad event; a second
     person narrows it.
   - code (`simulation`): a range of seeds from the environment, as in section 6.
   - script (`check.py gate --price`): cold presets as minutes in the estimate, and
     no part proposed that the gate itself would refuse.
   - agent (`vtr-worker.md`): a commit and the tests that its message speaks of go in two
     calls, or are joined by `&&` without a filter between them.
   - agent (`vtr-worker.md`): run `check.py warm` for the closing gates while a reader
     reads.
   - code (`serial-port`): the state "what is owed" as a type of its own, with the next
     change of `ask()`.

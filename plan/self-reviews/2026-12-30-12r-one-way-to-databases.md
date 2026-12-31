# Self-review: one way to the databases, and an installer that may delete

1. **Header.** 2026-12-30, phase 12r, "The databases' own machine" in
   `plan/adhoc/phase-12r-details.md`, steps 3 to 6; the lead's messages 144 to 148.
   - `one-way-to-databases` (`3b6d91466`, last merge of main `e6faeb34b`), merged as
     `bbc578bdb`. Servers on Windows and Hyper-V are refused without `--databases`.
   - `installer-rights` (`7252bfc1a`), merged as `9ce0ae3b1`. `install.ps1` gives
     administrators the rights to our old tasks' files before it deletes the tasks.
   - The lead reports no conflicts and no fixes; 24 suite, database and lamp tests passed
     on linux-clang, and three tool tests. The whole tables at that commit run after this
     is written, so whether the removed path was needed anywhere is not known here.

2. **Process.**
   - The removal was written the afternoon before it could land, and main was merged into
     it three times. The piece that needed no install (the lock of a machine's name) had
     to be brought forward in a branch of its own; `2026-12-30-12r-machine-in-use.md` has
     that. What is left to say: `environment_for()` needed no install either. Alone on
     main, it would have taken five places out of the later merges.
   - The installer had a fake scheduler, 13 planted faults and two looks of a reader
     before it ran for the first time, and failed at its first real step. All of that
     asked who can do too much: who may write each file at each step. Nobody asked who can
     do too little. The fake let an administrator delete everything.
   - I would now begin such a program with a look, by commands that only read, at what the
     older version left on the real computer: owner and rights of each thing that is to be
     changed. The task's file named the user alone, and one `icacls` would have said so.

3. **Inefficiency.**
   - `check.py done` counted 9 min 45 s for the last merge, which itself took 4 min 16 s.
     The rest is, to the second, the 5 min 29 s of the run at `c37eef3ec`, two merges of
     main earlier. So the branch that waited had less than 5 minutes for a merge that
     brought 20 changed files, and two tests of 50 and 34 s were not reached. They passed
     by name.
   - Each merge had me look for the same thing by hand: main's new lines that use what the
     branch removed.

4. **Rework.** Each with its cause:
   - **Main's new lines used what I had removed, three times, twice without a conflict.**
     A new case started Windows servers without `--databases`; a repair was made to a case
     for `refuse_taken()`, which was gone; then the share cells used `on_hyperv.IN_WSL` in
     a test and in two mutation entries. A clean merge says nothing about a removal: the
     lead's message 147 repeated my "no conflict" as good news, and the next merge broke a
     case.
   - **The plan said that nobody had shown the two machines reach each other** when a
     table had shown it hours before. I had the sentence from my own step list and did not
     ask.
   - **The background job of `done` ended with status 0** while `done` had ended with 3:
     my line went on with `tail` and `grep`. It printed the status too, which is why I saw
     it. A background line should end with the run's own status, as the worker file says.

5. **The work product.**
   - One function makes the environment of every program that the suite starts, and a test
     refuses a second place that names WSLENV. That is the right shape.
   - `place.of()` answers two questions: where the databases are, and, with `elsewhere`,
     whether that will do for this server. `suite_check.lanes()` has a parameter
     `elsewhere` with another meaning (the databases are, not the server). Two names would
     be better; worth it with the next change there, not alone.
   - `test_a_part_gives_the_tool_the_processors_of_databases_that_are_elsewhere` still
     tries `--hyperv` without databases elsewhere, which cannot happen any more. That half
     should use `--machine`, the one trial that has them in WSL.
   - `install.ps1`'s new step has run against the fake scheduler alone. The cure was shown
     by hand on the real one, with `icacls` and `schtasks`, not by the script.
   - Step 6 of the plan still says that the branch "is merged only then", after the whole
     check. It was merged before it. The lead ticks that step with tonight's result; the
     sentence should go at the same time.

6. **Scripts and tools.**
   - **`check.py removed REV`** (proposed): the names that a branch removed since REV
     (functions, constants, options), and each line of the tree that still has one, specs
     and documents included. Output: a line for each find. It would have shown `IN_WSL`
     and `refuse_taken` before the tests did. It does not find the first case, which used
     no removed name but a removed permission.
   - `check.py done` could start its count again when a merge of main brings code, or say
     how much of the count is from before the merge.
   - `build/cells.py` (scratch) counts the cells that a table will ask, and those that it
     will say cannot be asked, without starting anything. As `suite_check.py --list` with
     `--windows` or `--hyperv` it would tell the expected numbers for a computer.

7. **Instructions.**
   - "What an administrator runs begins with a table of who can write each file at each
     step". It lacks the other half: what the program itself must be allowed to do at each
     step, on what the version before it left.
   - "After a merge of main, build the users of each interface that your branch changed
     (`check.py list --users`)": for Python there is no build that would fail. The
     sentence could name the grep for removed names and the script tests.

8. **Recommendations.**
   - agent: for a program that an administrator runs, the table has a second column, what
     it needs the right to do. Before the first install, the rights of what is there are
     read on the real computer.
   - agent: a fake of a system starts with the least rights, not with all.
   - agent or skill `merge-worker`: "a trial merge is clean" is not said of a branch that
     removes something, unless its tests ran on that merge.
   - script: `check.py removed REV`.
   - script: `check.py done` tells the time from before a merge of main apart.
   - script: `suite_check.py --list` says how many cells a run will ask.
   - code: `--machine` in place of `--hyperv` in the half of the test named above.

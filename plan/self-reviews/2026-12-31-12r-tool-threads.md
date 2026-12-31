# Self-review: more threads of the load tool for a machine

**Header.** 2026-12-31; phase 12r, "The shop as an image"; `suite_check.py` with
`--tool-threads`, `shares-eight`, the network lines of each core and a full tool as a
result. Handed over at 60a87af2c, merged by the lead's round t327 without a conflict or a
fix. Nothing of it had run on Hyper-V when this was written.

**Process.** The parts were read first and then written in one go, with the tests beside
them, which fitted the size. The option was tried through `main()` only late. Before that
I saw by reading that the program which starts the parts reckons with two cores fewer
than the part itself, since it asks for the databases' machine before it is there. A
check of the number of cores in that place would have refused a right command. Whatever a
start is refused for is to be tried through `main()` first.

**Inefficiency.**

- `check.py done` took 5 min 36 s and failed in `load_server_cpu_test`, which reads none
  of the changed files. It ran into its 60 s at a load of 8.6. Alone it takes 50.7 to
  52.6 s, so any busy computer fails it. Three runs to see that took 2 min 36 s.
- A change of Python alone ran the load tool's C++ tests, since they are of the same
  component: 26 of the 33 tests that `done` chose.

**Rework.**

- 14 old mutation entries quoted lines that I had moved or renamed. A function taken out
  of `start()` changed the indentation of two of them, and `:MOST_THREADS]` became
  `:most]` in three. Each was an edit by hand.
- A test used a module that it did not import. The check catches every fault of a cell,
  so the case failed as "False != True" and the name of the fault was only in the cell.
- The phase file is at 40,957 of 40,960 bytes. I shortened the text of open items to get
  a line in, which is work that says nothing about the suite.

**The work product.**

- That the tool was full, and at which rate, is read from the sentences that it prints,
  because the batch was to have no build. Its result file should have the numbers. Until
  then a changed sentence in `load/shares.cpp` turns the result back into a fault, and no
  test holds the two together: the test's text is copied by hand.
- The tool says "busy" from 70 % on. The page then names it as the limit, with the
  percentages beside it. A reader who skips them can take 71 % for full.
- The two numbers of threads that are proposed, 8 and 6, are counts of cores and no
  measurement.

**Scripts and tools.** `mutate.py --check-spec` names each stale entry. It could also
offer the new quote when the same line is there with another indentation, which would have
saved two of the 14 edits.

**Instructions.** The brief said what may not be touched, who runs what, and which
sentence stays a fault. No question was needed.

**Recommendations.**

- code: `load`'s result file gets the tool's busy shares and its rate for a share that was
  not reached, and `share_cell.name_the_tool()` reads these.
- code: `load_server_cpu_test` is split or shortened to half of its limit.
- plan: `plan.py settle 12r` before the next batch writes into that file.
- script: `--check-spec` offers the quote for a line that only moved sideways.

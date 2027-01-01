# Self-review: step 4 of the write levels in HTTP/1.1, io_uring and RIO

- **Date:** 2026-12-31. **Plan item:** phase 16, decision 0293's step 4, without HTTP/2.
- **Branch:** `worktree-agent-a730b7caad52f9d16`; commits a98141dc4, 9208e9c99, 911c8e4dd,
  cb21b317a, f7fd803cd, 95e02e065 and three merges of main.
- **Merge:** f885b61c2 (round t338). The lead had no conflicts and made no fixes.

## Process

- The table of HTTP/2's states and its fresh reader came before any code there. The reader
  found eight faults in the table. His first (a write of no bytes releases nothing) was in
  my own HTTP/1.1 code of the day before: a head longer than its room with no body behind
  it was held for good. The question "who else gives `write_all` an empty region?"
  belonged before a98141dc4, not after a reader's look at another library.
- The busy form of the units table (8 and 64 streams without a pause) was counted on the
  old code first. So the next step has numbers to be held against, and not only a wish.

## Inefficiency

- Main was merged three times before this batch was on it, each time with a run of the
  measured image sizes in the showcase. Two of the three conflicts were numbers that a
  tool writes.
- `done` ended red for B67's two tests, as main does. Each batch reads that log again.
- The first run of the conformance tool used a `shop` that was built before the change. It
  said "passed" of the old program.

## Rework

- f7fd803cd repairs a98141dc4 (above). Cause: I tested the levels of pieces that are
  there, and no case had a last piece without bytes.
- I told the lead that the rooms were on main when they were on their branch only, and
  corrected a merge commit's title for it. Cause: `git log --all` read as if it were
  main's.
- **The 16 bytes of 13bc331be.** Step 3 made a secure client connection 59,104 bytes and
  no longer 59,088, and `web_client_cost_runs` was red on main from then on. No check of
  that round ran it: `tls-stream` changed, and `list --users tls-stream` doesn't name
  `web-client`. The check that shows it is `gate tls-stream --only sizes`: asked now for
  that commit's two headers, its choice (`tools/size_tests.py`) is `web_client_cost_runs`,
  `postgres_cost_runs` and `ntp_keeper_frames`. This batch found it with the same step for
  its own components.

## The work product

- `http`'s reply builder holds the rule "the last piece has bytes, or there is no piece"
  in one place, at its end. `io::write_all` with nothing to write still releases nothing,
  and says so nowhere that a caller would look. A `VTR_ASSERT` isn't right (many write
  nothing on purpose); a sentence in its comment is. The file is another worker's at the
  moment.
- HTTP/1.1's `owes_` and HTTP/2's will be two flags with one meaning. After HTTP/2's step,
  see whether a small type can hold both.

## Scripts and tools

- `conformance.py` could say when the program that it tests is older than its sources, or
  build it, as `insn.py` does since it met the same fault.
- `readme_image.py` could settle a conflict in the lines that it writes by itself: take
  either side, measure, write. Three times in this batch it was done by hand.
- `build/step3/end4.sh`, my list of footprint, sizes, users, QEMU, windows-clang and deps
  in one background job, was run three times. `check.py done --plan` names the parts; a
  mode that runs what a change to a stream asks for would replace the script.

## Instructions

- "What runs with each item" names the kvm test list for the images. It doesn't name
  `gate --only sizes`, which found what the images could not show.

## Recommendations

- **agent:** beside "A change to a type in every coroutine frame", add: a new member of a
  stream (`tls-stream`, `tcp`, `async-io`) runs `check.py gate NAME --only sizes` at its
  first build.
- **code:** `io::write_all`'s comment says that a write of nothing releases nothing.
- **script:** `conformance.py` builds its program, or refuses an old one.
- **script:** `readme_image.py` takes a file with conflict markers in its own lines.

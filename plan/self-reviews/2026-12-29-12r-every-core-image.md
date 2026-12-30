# Self-review: a program on every core of an image

2026-12-29, phase 12r, "On every core with one channel, its core handing frames to their
owners" (decision 0289, items 30 to 34). Branch `worktree-agent-a7990e0a6c02aeb59`, last
commit 70495548b, merged as 15501f389. The lead: no conflict, no fix; linux-clang, asan,
tsan, windows-clang and four QEMU tests pass after the merge. Before it, the lead ran the
image on a real Hyper-V, where it worked at the first start.

## Process

- The design of one page first was right: its answer changed the order (Hyper-V before a
  queue for each core with virtio) before any code was written for the other.
- A table of what a stranger may send, against which core gets it, should have come before
  `core_card.hpp`. A datagram of several frames was missing from the design, and a reader
  found it: 3 of 13 visitors were heard. So was the loss of the address, which each core
  judged by its own clock. Both are cells of that table.
- linux-asan belonged at the first build of `net_every_core_test`, not after the merge of
  main. It found the null address in the ping's request, and then the same in its reply.

## Inefficiency

- The first mutation run took ten minutes and left 10 of 25 alive. Four of these had a
  wrong filter or no sanitizer preset, which a look at each entry beside its test would
  have shown. Written with their tests, as the worker file asks, they would have cost
  seconds each.
- `check.py done` spent its first run without finishing the precheck, and its second found
  a missing line in a CHANGELOG. A precheck of the components that I had in mind had
  passed; `sync`, which I had changed for `guarded`, was not in my list.
- `footprint.py diff` was given `hello_web_uefi`, which is no target, and gave up on it
  after the other checks of the same job had run.

## Rework

- `net_crew_threads_test` stood still with Clang (3 of 12) and under ThreadSanitizer: the
  first frame was sent before all cores were open. Cause: the test began with an event
  that only an open core can take.
- The ping without data was repaired in the request alone. The reply, 50 lines below, had
  the same sentence. Cause: I repaired the line that ASan named and did not look for its
  class.
- The second look before a core sleeps had a test with real threads alone. It passed with
  the look removed, since the moment is rare. A case with one thread and a fixed order
  kills it.

## The work product

- `core_card.hpp` holds the card, the way of a frame and the address on each core: three
  subjects in 369 lines. The address (`core_address`) would stand better in a header of
  its own. Worth doing when the queue for each core comes, which changes the card alone.
- `crew.hpp` (547 lines) has the frames and the ports in one class. The ports use nothing
  of the frames. The same moment is the right one.
- `datagram_ways` and the early parts have fixed sizes (16 and 8) without a measurement.
  Too few lose datagrams under load; nobody has tried how many a busy machine needs.
- Core 0 handles every frame. That is the design for one channel, and its cost has not
  been measured, on purpose.

## Scripts and tools

- `check.py precheck` without a name could take the components that the branch changed, as
  `done` does. It would have found the CHANGELOG before the ten minutes began.
- `footprint.py diff` could refuse an unknown target at its start, with the names nearest
  to it.
- `mutate.py` could say of a survivor whether its filter's cases reach the mutated line at
  all (a build with coverage). Wrong filters and weak tests look the same today.
- `h3_fetch.py`, `http3_first.py` and `next_bus.py` look for curl in
  `~/.local/opt/curl-8.24.0` and skip HTTP/3, though the benchmark's folder,
  `~/.local/opt/vtr-bench`, has one that works. I reported the skip as known until the
  owner named the path.

## Instructions

- "It takes the failed test first and repeats nothing that passed": the worker file does
  not say what to do when `done` fails with seconds left. I ran the failed part alone and
  said so.
- "When it says `NOT FINISHED`, give it once more, and no third time" does not say whether
  a repair after the second run allows another one.

## Recommendations

- tool: `check.py precheck` with no name takes the branch's components.
- tool: `footprint.py diff` refuses an unknown target before it builds.
- code: the three tests also look for curl in `~/.local/opt/vtr-bench`, by one function.
- agent: what to run when `done` fails with less time left than it needs.
- agent: a skip that `known_skips.json` calls expected is checked against what is
  installed before a report repeats it.
- rule (tests): a test with real threads for a rare moment has a twin with one thread that
  puts the two events in that order.
- code: `core_address` and the ports of `crew` to headers of their own, with the queue for
  each core.

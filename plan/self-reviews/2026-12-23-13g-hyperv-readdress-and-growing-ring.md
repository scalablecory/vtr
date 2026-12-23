# Self-review: Hyper-V batch 12, a replaced adapter and a ring that grows

## Header

- Date: 2026-12-23. Task: batch 12 of phase 13g (M9): a network adapter replaced while the
  image runs, HTTP/3's send ring that grows for a long answer, HTTP/3 on the real host;
  and two defects a review of the whole tree found, in `dhcp` and `acpi`.
- Plan item: `plan/phase-13g-virtual-machines.md`, the Hyper-V compositions; the ring is a
  patch for the Linux lead in `plan/briefs/windows-pc-patches/`.
- Branch: `hyperv`, not merged to main when this was written. The PC's lead accepted the
  batch at fe5828843, with no change to the choices in `dhcp`.

## Process

- The answer for a replaced adapter was one call each in `dhcp` and `netstack`. Asking the
  lead before touching `dhcp` was right: its warning about INIT-REBOOT changed the design,
  and RFC 2131 4.3.1 then ruled out the wish for the old address too.
- With `take_lease` open for the new call, its arithmetic was not read. The renewal
  without a pause at T1 = 0 was a few lines from code this batch relied on, and another
  session found it. A library opened for a feature deserves a look at each value its peer
  sends.
- main was merged at the end, when it had moved by 15 commits in the same QUIC files as
  the patches. A merge before the patch was written would have saved its second conflict.

## Inefficiency

- The patches were rebased by hand onto main's QUIC work, about a dozen edits, most of
  them in documents: a CHANGELOG line and the case counts in two READMEs conflicted, not
  the code.
- A test name that does not exist stopped a whole list before its first test, on two
  presets, and was noticed only when the job ended. It happened twice:
  `http3_adapter_test`, and `netstack_ipv6_readdress_test`, which is a source file of
  `netstack_ipv6_test`. The second had gone into the hand-over list. `check.py list` takes
  a second and was not asked.
- `mutate.py --only` counts from 0. The first two selections were off by one.

## Rework

- The twin first demanded that mDNS probe again after the change; the responder starts
  anew instead. Cause: a check written from memory, not from the responder.
- Two lines of `set_mac` were dead: their mutants survived. They were removed.
- The mutant for a lease that runs out while its address is probed survived: the address
  is configured and removed within one step of the executor, and the test looked between
  steps. The host adapter counts now. A state shorter than a step needs a counter at the
  interface.
- `netstack`'s gate failed on a test file's name after all its tests had passed.
- In a README an edit added a space to an unrelated line; the next edit took it out.

## The work product

- The readdress and the lease that ends are the same event to a connection, and only the
  first resets its connections. The second was left open as a finding. One function for
  "this address is gone" would have covered both, and is the next task.
- `dhcp_test.cpp` has 1,493 lines and no room for another topic, so each topic since has a
  file and a scripted server of its own: three servers now write the same reply. They
  should share one header in `tests/`.
- Three patches wait on each other's order, and all eight on main. Each merge of main
  costs a rebase until they land.

## Scripts and tools

- Applying the patch series, testing with it and putting the tree back was done by hand
  again, on a detached commit for each patch, which `git show` then turns back into the
  patch. That is the shape for the `tools/patches.py` the last self-review asked for:
  `rebase DIR` as well as `check DIR`.
- `check.py test` could name every unknown test and still refuse at once; a job of several
  commands should stop at the first refusal.

## Instructions

- `vtr-worker.md` says to merge main before the first full two-compiler run. The patches
  are not in the tree, so nothing tested them against main until the end; the rule does
  not mention work kept as patches.

## Recommendations

- code: one reply writer for `dhcp`'s test servers, in `tests/`.
- tool: `tools/patches.py check` and `rebase`, as above.
- agent: when a parser's caller is changed, list what a peer may send in each field it
  reads (zero, one, the largest) before the tests are written.
- rule (`tests.md`): a state that begins and ends within one executor step is counted at
  the interface, not sampled by the run loop.

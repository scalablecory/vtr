# Self-review: `probe-again`, a driver called a second time

## 1. Header

- Date: 2026-12-24, on the owner's Windows PC (WSL2).
- Task: two findings of 12l batch 13c. `pci_transport::probe` on an object that had probed
  another device kept the first one's registers, and the simulated Hyper-V host did not
  notice memory lent twice. Also: the siblings in `hal/` read for the same fault.
- Branch `probe-again`, b93761381, merged as 0f7d00894.
- The lead's notes: the merge conflicted in `PLAN.md` only, which is generated. The 77
  older `vmbus` mutations were run after the merge.

## 2. Process

- Reading every `probe`, `init`, `start`, `open` and `attach` of `hal/` before the first
  edit paid. The siblings shut a running device down at the start of `init`, and that is
  how I saw that `virtio`'s two drivers did not, which was worse than the defect I was
  sent for.
- The rule for the model came from writing down who knows what: the host stops using
  memory at one moment, and the guest learns of it at another. My first version scanned
  the host's own list of shared memory as well, for each page. Keeping one record, and
  asking when the guest was told, made it shorter and faster.
- I ran the stricter model over the existing tests before I wrote its own tests. Had it
  found something, that would have been the first thing to know.

## 3. Inefficiency

- Two whole gates. The first failed after nine minutes on one line: a public header
  changed and neither the guide nor the CHANGELOG said why the guide stands.
  `check.py gate hyperv --only release` takes 8 s and would have said so right after the
  first commit.
- Two footprint diffs of two presets each, the second only because I had moved three lines
  into a function to get under the 150-line limit. `source_lint.py` before the first diff
  would have saved it: `init` was at 149 lines when I started.
- A 60 s fuzz campaign left some 170 new corpus files that I then deleted. `--no-merge` is
  the option for a run that is only a check.

## 4. Rework

- Three of 20 mutants survived at first. For two of them (`netvsc`, `storvsc`) the mutant
  was no fault: I put the old line back and left the new one in place, which then repaired
  it. To restore an old order, the mutant has to move the line. The third was a weak test:
  the second device lacked the very structure through which a leftover would have shown.
- The new `virtio` cases first went into `virtio_test.cpp`, which is at its recorded size.
  They moved to `virtio_reinit_test.cpp`.
- I put `plan.py resolve` and the merge's commit into one command again, and the hook
  refused it, although my notes say to keep them apart.

## 5. The work product

- `probe` panics while a queue is set up. That is a hard answer to a mistake that a
  program makes at start-up, and right here: the alternative is a device that writes to
  memory nobody guards. `e1000` and `nvme` have the same trap and should get the same
  answer, so the condition could be one line in `pci`'s documentation of what a transport
  promises.
- `init` grew by the inlined `shutdown()` (283 bytes in `hello_web` on kvm-x86_64).
  Marking `shutdown()` as not to be inlined might win most of it back. Not tried.
- The siblings in 13f are found by reading alone. Two of them (`designware`, `rp1`) may
  turn out to be stated somewhere as the caller's duty; the item asks for a test first.

## 6. Scripts and tools

- `mutate.py` cannot say "move this line up there" except by quoting everything between.
  An entry with two replacements in one file (`"edits": [[from, to], ...]`) would have
  made both survivors right the first time.
- `campaign.py` could print how many files it added to a committed corpus. I saw them only
  in `git status`.

## 7. Instructions

- `.claude/agents/vtr-worker.md`: "Run the release and lint steps of each component that
  gained a file right after its first commit". It holds as well for a component whose
  public header changed, because of the guide's line, and does not say so.
- The same file asks for "each changed mutation spec ... `--since main --skip-proven`". A
  change to a shared test model selects the whole spec (87 entries here), which is not
  what a limit of ten minutes allows. A model's change needs a word of its own: which part
  to run.

## 8. Recommendations

- agent: the release step after the first commit also when a public header changed.
- agent: a check run of a fuzz target uses `--no-merge`.
- rule (`tests.md`): a mutant that restores an old order moves the line, and does not copy
  it.
- script: `mutate.py`, several replacements in one entry.
- code: `e1000` and `nvme` as in 13f, with `virtio`'s answer to a probe under a running
  driver.

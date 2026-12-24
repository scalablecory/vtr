# Self-review: faults and gaps the plan named in the Raspberry Pi drivers

- Date: 2026-12-23
- Task: a cut send in `hal/lan95xx`; RP1's lost GPIO edge; the `level_input` concept;
  DesignWare SSI's SSTE and `rp1::spi_block`'s selects; `bcm2835::dma`'s quarantine; 16
  mutation entries whose mutants did not build
- Plan items: `plan/phase-13f-peripheral-drivers.md`, "Carried from 13b", "RP1 GPIO, pin
  mux and pads", "RP1 DesignWare SSI", "RP1 DMA controller"
- Branch: `pi`; commits 71b3430cd, 4a1a36462, 02b26f977, faa27b3b6 and the two after it
- Lead's notes: written before the merge, so none yet.

## Process

- Checking each named fix before building it paid most. Of five items, two described no
  fault: SSTE was written 0 already, because CTRLR0 is written whole, and
  `bcm2835::dma` had its quarantine since an earlier batch. A third named a fix
  that would have added a fault: RIO_IN cannot tell an edge before IRQRESET from one after
  it, so the second would have been reported twice.
- Item 5 should have been checked first. It took one grep (`wedged`), and the answer
  changes what the coordinator can plan.
- Writing the BCM2835's level waits found a real fault next to them: an edge just after
  GPEDS was cleared was reported by two polls. It showed only because I had to ask what
  each register read means between two other accesses, as I had just done for RP1. The same question belongs in every edge driver's first design.
- The order "model case that loses it, then the fix" worked. A model that moves a pin after
  a chosen register access (`move_at`) covers each gap of a poll in a table of four rows.

## Inefficiency

- `level_input` was built as two copies' worth of moves: RP1's awaiter was moved to the
  library, then eight RP1 mutation entries went stale and were re-pointed by hand. Moving
  first with `move_entries.py`, then editing, would have kept most of them.
- Several lint passes of the level work went to names (one-letter parameters) and to a
  "public function" finding whose cause was the scanner, below. No time was recorded.
- The closing run took 660 s, of which `deps` was 140 s and the standalone tests of
  bcm2835 49 s. Nothing in it failed, since `precheck` had run before.

## Rework

- `sent()` in lan95xx was refactored after its tests passed (`send_failed` split from it),
  so the linux-gcc runs from before had to be repeated at the close. Cause: I started from
  the plan's case (canceled at a deadline) and then found that a stall, a bus error and a
  missing zero-length packet leave the device inside a frame too.
- A redundant check in this batch survived its mutant and was removed.
- Some of my own mutants did not build at first, as the 16 entries repaired at the end.

## The work product

- `level_waiters` is one pointer and a walk. That suits a bank with few waits; a board
  that waits on 20 pins at once pays a walk of 20 a poll. Not worth changing now.
- The BCM2835's bank is now three template flags deep (`Edges`, `Levels`, the bus). The two
  could be one option type; with two flags it is not worth it.
- The BCM2835's `arm` still has a window (an edge just before the detectors are on). It is
  on the plan and in the README. Reading GPLEV again after the enables would close most of
  it, and needs the same reasoning as `clear_status`.
- xHCI's `untouched` is wrong when the ACK of the first packet was lost: the device is then
  not stopped, though it may be inside a frame. It is an open sub-item.

## Scripts and tools

- `tools/lint/cxx.py`'s `_classify` takes the `{` after `void f() requires X` for an
  initializer (`size_check._FUNC_TAIL` does not match the clause), so the statement runs on
  to the next `;`. A `private:` in between is lost, and so is the member after it; the
  rest count as public. I moved a declaration to get past it. A test: a class with
  `void f() requires X { g(); }`, then `private:`, `void p();` and `int q_;` lists
  `q_` as public and `p` not at all.
- `mutate.py --check-spec` as it is on `origin/tools` (a mutant that leaves a name unused
  is named without a build) found 16 dead entries at once.
- To run that version before it is merged, I extracted my tree and the branch's `tools/`
  with `git archive` into the scratchpad. It took seconds and touched no worktree.

## Instructions

- "a fix it names is a suggestion, so check it against the datasheet and the code first"
  (the brief) is the most useful line I had. It could stand in `vtr-worker.md`'s
  "Designing the change".
- `vtr-worker.md` says that a self-review comes after the merge; this brief asked for it at
  the close. The second saves a resume, and loses the lead's merge notes.

## Recommendations

- agent: in "Before you start", grep for each fault the item names before planning it; an
  item written before a batch may be fixed by it.
- rule (`drivers.md`): for a status register that is read and then cleared, write down what
  an event in each gap between the accesses does, and give the model a way to put one
  there.
- script: fix `cxx.py`'s access label after a member with a `requires` clause.
- code: the BCM2835's `arm` window, with the next GPIO work.

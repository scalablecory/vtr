# M5 reader append: worker self-review

Date: 2026-12-19. Task: phase 11b's reader prerequisite for native HTTP.
Branch: `codex/m5-reader-append`. Main merge: `e8c7d0de`.
Lead merge notes: no conflicts or source fixes; named GCC and Clang tests and
main dependencies passed. This retrospective is text only.

## Process

The initial brief correctly warned against duplicating the old `io-prototype`
branch, but treated that branch as the continuation base. Merging current main
into it produced about 55 conflicts, including add/add conflicts in stream,
reader, parser and uring files. Main already carried independently evolved
prototype components, newer concrete arenas and a different cancellation API.
The merge was aborted without resolving files. The lead authorized a current-main
branch implementing the missing bounded append reader while retaining main's
token/outcome contract. The original prototype branch remained intact.

Compare current contracts and the canonical phase item before selecting a base.
The old branch plan was useful historical design context but not current status.
Native server work, direct read_into and automatic growth remain open; this unit
does not imply the prototype verdict or contract adoption.

## Inefficiency

The speculative merge cost little machine time but created avoidable integration
noise. A bounded diff of public headers and current-main commit history would
have identified the divergence first.

The closing mutation selection estimated 69 minutes. The observed run took
roughly 10 to 11 minutes, without a separate exact stopwatch measurement. All
87 mutants compiled and 46 baseline oracles passed; 84 mutants were killed and
three existing expected survivors remained. This single observation is not enough
to justify changing the estimator.

Python stdout buffering hid progress for several minutes. Repeated short polls
provided no useful information; longer waits and an unbuffered Python invocation
would have made the existing progress messages available without restarting.

## Rework

The lead requested append-specific held remainders, delimiter seams and
cancellation coverage after the first test. Those were genuine policy branches
the initial test did not reach. A new fixture initially expected the next input
byte to be present after joining only the held remainder; its failed assertion
showed the expectation was wrong. The corrected test distinguishes joining held
bytes without reading from the subsequent fill supplying the final byte.

The lead also caught carry-only ownership descriptions in the shared header and
the need/until member bounds. Those comments now distinguish retained append
storage from carry buffers. Existing mutation anchors required updates after
the policy guards changed; all-spec validation passed after those updates.

The live ctest names were `async_io_test` and `simulation_exchange_test`, rather
than the old prototype's filenames. Read live registration before planning runs.
An attempted mutation `--stats` invocation was rejected before executing because
that option belongs to check modes; the corrected run executed once.

## The work product

The policy is a template parameter with no new instance fields. Existing carry
behavior stays selected by default. Append retains caller-owned bounded storage,
copies received bytes and takes, and returns no_buffer_space when a requested
copy exceeds the source's buffer capacity. It is not automatic arena growth.

No production image instantiates this reader: the discovered callers were tests.
Accordingly there is no opt-in production-image footprint claim, and creating a
dummy production caller solely to obtain one would have obscured the actual scope.
The component gate passed its existing footprint consumer and five freestanding
link probes; those checks do not measure an opt-in image's append implementation.

## Scripts and tools

The existing plan tool and lead-owned regeneration worked as intended. The first
dependency run stopped on the expected stale generated plan; after handoff and
regeneration the full dependency check passed. There is no need for a new script.
Use `python3 -u tools/mutate.py` for future long runs captured through pipes so
progress prints appear promptly. This changes invocation, not mutation semantics.

## Instructions

The worker instruction "Read ... the full text of your plan item in its phase
file" is the right starting point. The initial branch choice gave stale ad-hoc
status too much authority. The brief should explicitly distinguish historical
prototype designs from the current canonical phase and current public contract.
The one-writer and generated-plan handoffs prevented concurrent source mutation.

## Recommendations

- **Prompt:** before choosing an old prototype base, compare its public contract
  and current-main history; use current phase status to determine missing work.
- **Prompt:** for a new reader policy, name storage ownership, full-window held
  remainder, prefilled seam and cancellation cases before the first test.
- **Agent:** invoke long Python validation commands unbuffered when their output
  is captured through pipes; use longer waits rather than repeated short polling.
- **Prompt:** when documenting a new policy, audit both shared header prose and
  individual member contracts for assumptions belonging only to the old policy.

Recommendations are observations for the lead to file or decline, not changes to
repository instructions made by this review.

## Lead disposition

All four recommendations accepted, 2026-12-19. The merge-worker brief guidance now
checks old prototype contracts/history against current phase status, and names reader
ownership, held-remainder, seam and cancellation coverage together with shared/member
documentation. The worker instructions now request unbuffered long Python validation
and retaining the live run when output is buffered. No estimator change or new tool
is filed: this run did not record an exact elapsed duration.

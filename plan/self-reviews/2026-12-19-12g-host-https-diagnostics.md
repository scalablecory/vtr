# Host HTTPS diagnostics: intermediate delivery self-review

## 1. Header

2026-12-19; phase 12g, M5, "Diagnose intermittent host HTTPS handshake failures".
Branch: codex/m5-host-https-failures. Delivery merged as 319a9b0f; lead evidence
ab7af8ae. No conflicts or source fixes. Lead checks passed: deps 94 s, compliance
2 s, named build five steps 2.7 s, diagnostics 0.4 s, M1 HTTPS 20.5 s, hello 8.6 s.
This reviews diagnostic delivery only; all three causal investigations remain open.

## 2. Process

Tracing registered compositions first prevented attributing these failures to a nearby
unused server. After that trace, I should have inspected failure-output retention before
running repeated interoperability experiments. Hello discarded the server stderr that
could distinguish an alert from transport failure; M1 clipped its failed-client output.
Repairing those observation gaps earlier would have made subsequent CI runs more useful.

## 3. Inefficiency

The 1000 sequential handshakes, 800 concurrent requests, 100 mixed client batches and
five further M1 runs found no failure. They bounded some hypotheses but supplied no
causal regression. Five M1 runs alone cost about 103 s. A detached 4edce413 baseline
was configured and built but never exercised: a new current-main CI failure established
that the later trace fix had not closed the issue. No further baseline build was needed.

## 4. Rework

The first diagnostic change lacked permanent forced-failure fixtures. The lead requested
file-backed per-client stderr and mutation proof, which became the stronger delivery.
My scratch evidence accumulated contradictory earlier statements about pending artifacts
and unverified cloud versions. Lead review caught them; I replaced those statements and
clarified that shutdown counters may include cancellation of remaining handshakes.

## 5. Work product

The changes preserve response stdout independently from diagnostics, retain bounded tails
in CTest output, and clean up owned curl children. Five fixtures and seven killed mutants
cover phase, retention, bounds and stdout separation. No runtime fix is implied by their
success. Extracting small helpers inside the existing harnesses kept the observation
change local; a general diagnostic framework would add little here.

## 6. Scripts and tools

Repeated ZIP/JUnit extraction would benefit from a small tool accepting artifact path and
test name, printing provenance, failure output and selected counters. My scratch load
script overwrote its own logs between experiments; future causal experiments should retain
one directory per invocation with binary revision, command, counts and terminal outcome.
The final tracked spec scan counted the new mutation file correctly; pre-commit global
counts excluded that untracked spec, so explicit-spec results and global totals differ.

## 7. Instructions

The brief's "A warm pass after unrelated timing/code changes is not a causal fix" was
essential and correct. I followed its closure boundary but spent too long collecting
passes before improving diagnostics. No instruction required a scope exception; the lead
explicitly authorized this intermediate delivery and retained the original task.

## 8. Recommendations

- Prompt: retain bounded client/server failure stages before requesting repeated CI runs.
- Tool: add a bounded artifact/testcase extractor with explicit run and revision fields.
- Agent: update superseded evidence in place instead of appending contradictory status.
- Code: wait for the next actual failure transcript before choosing a runtime correction.

Main was merged first (fast-forward to ab7af8ae). No builds, tests or further investigation
were started for this review. Scratch plan, active worktree and detached baseline remain.

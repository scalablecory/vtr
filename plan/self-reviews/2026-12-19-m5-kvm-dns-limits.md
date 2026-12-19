# M5 KVM DNS limits self-review

## Header

2026-12-19; repair the KVM DNS scenarios' limits check in
plan/phase-12g-showcase.md. Branch: codex/m5-kvm-dns-limits. Implementation:
f1f166d7; evidence follow-up: 2ce8ca57; lead merge: b68e2b50; generated plan
refresh: 56a2aef7. The lead reported no conflicts or code fixes. Its postmerge
outer run passed deps in 88 s, resolving the worker's stale generated-plan failure;
the full postmerge KVM result was still pending when this review was requested.

## Process

The saved console and concrete CMake callers identified a harness defect:
hello.cpp selects HTTPS, while the three DNS scenarios deliberately omit HTTPS
probes. Resource validation had treated the requested probes as the image profile.
All six harness callers now declare --image-https; --https retains its probe role.
The TLS presence/absence assertion and the remaining resource checks are unchanged.

The offline test drove actual main to the limits boundary with mocked namespace,
process and console operations, using the registered DNS arguments and exact failed
limits line. Reverting the caller to its original secure argument was killed before
the repaired boots. This met the offline-before-second-boot rule without recreating
the DNS protocol in a second model. Checking CMake early also established that the
three scenarios exist only on x86; an invented AArch64 invocation would not have
proved registered native coverage.

I would read smaller rule sections first. The initial combined document read was
truncated, and two guessed fixture/size-tool paths did not exist. Using rg --files
first would have avoided those misses.

## Inefficiency

Repeated short checks of the build log and session produced little information.
The useful evidence was the named check.py result: hello_web built in 124 steps,
45.2 s; dns6 passed in 14.89 s, dns6_late in 21.96 s, dns4 in 18.27 s according
to their individual test logs. No full-tree worker build was needed. Source size
checking passed before edits, so extracting code solely to accommodate a presumed
limit would have added work without improving this fix.

The worker deps run stopped in 8 s at stale PLAN.md after docs and index checks.
That was a predictable ownership handoff, not a code failure. The brief correctly
reserved generated PLAN.md for the lead; reporting the gap explicitly let the lead
refresh once and validate the merged state.

## Rework

No implementation rework or lead code correction was necessary. A separate evidence
commit recorded the generated-plan/deps gap after the first fix commit. In future I
would anticipate that exact check failure in the initial evidence wording, while
still running the required check and recording its actual result. Main was merged
before final worker checks and again before this review; both merges were clean.

## The work product

The change is confined to test configuration and the harness caller. There are no
runtime/image source changes, DNS fault-timing changes or new HTTPS probes. The
explicit profile flag preserves both TLS budget assertions instead of accepting TLS
unconditionally. Every existing caller was converted, including the report image.

The three offline tests include the full 2 x 2 x 2 profile/probe/TLS-presence matrix,
registered DNS arguments through main, and resource negatives for counts, head,
TCP buffers, HTTP buffers, bodies, sum and RAM. The fixture stops immediately after
limits validation; it proves caller wiring and resource assertions, not DNS traffic,
boot readiness or later HTTPS behavior. The three real QEMU cases supply the DNS
evidence. Its CMake parser handles the current declarations, not arbitrary CMake;
future declaration refactoring may require adapting this fixture.

tools/tests/hello_qemu_limits_mutations.json killed all three entries, individually
and again with --only branch: restore the original probe/profile confusion, disable
the TLS assertion, and disable the resource sum check. The existing composition
spec selected 0 of 381 branch entries and passed its specification check. The new
test helper and its mocks do not warrant extraction into another shared API now.

## Scripts and tools

The repeated ad-hoc operations were reading DNS caller declarations, looking up
test-log timings and checking build progress. A possible tools/check.py result mode
could take a preset and named tests and print registered command, build target,
status and exact recorded time in one short report. That would replace manual
log-path searches; it is a suggestion, not implemented work.

Existing check.py named builds and mutate.py --cmd were sufficient. No new runtime
artifact measurements, screenshot capture or library gate was needed: a harness-only
repair changes neither image code nor its selected resources. Lint, offline caller
tests, killed mutations and actual named boots addressed the changed behavior.

## Instructions

The plan rule says, "Run `tools/plan.py write` as the last step before any commit
touching a phase file"; this brief explicitly reserved PLAN.md generation for the
lead. The brief took precedence and the worker left generation to the lead, with
an unchecked deps follow-up. Making that exception visible in the standard worker
handoff would prevent someone from treating the predictable stale check as a reason
to modify the lead's generated file. No permission pause was necessary.

## Recommendations

- Agent: retain the explicit generated-plan ownership and expected deps handoff in
  worker briefs that reserve PLAN.md for the lead.
- Script: consider a concise named-test recorded-result mode in check.py if manual
  log-path lookups recur across workers.
- Prompt: retain exact failed console evidence, real caller requirements and explicit
  prohibition on changing DNS timing; these constrained this repair effectively.
- Code: keep selected image features separate from probe selection in future harness
  options; review all callers when adding or changing such a declaration.

# 2026-12-19: freestanding probe no-GC coverage

Task: phase12g's documented all-library no-GC coverage. Branch:
`codex/m5-link-probe-gc`; source merge `dc629e8d`, validation record `0d7b95f6`.
Lead notes: no conflicts or integration source fixes; merged deps passed in 104 s,
four KVM probe checks passed, published image measurements matched, and single-core
hello_web/m1 checks passed. Main was fast-forwarded before this review.

## Process

Inspecting the generated link line exposed the effective final GC option. Selecting
no-GC then exposed genuine missing ABI references. Reading throw-trace's optional
capture interface before adding providers avoided disguising its intentional wrap
contract. The MCU memchr omissions required real providers and native ABI tests.
I should have checked test guards and mirrored-copy obligations before the first commit.

## Inefficiency

Complete dependency discovery took 102.2 s, 104.8 s and finally 102 s after index
regeneration. The missed guards/mirror records caused the second complete gate.
Repeated short polling bought nothing; longer bounded waits were better.

## Rework

I started a test family before inspecting the returned whole-tree plan and interrupted
it with exit 130. It supplies no passing evidence. New image labels, plus labels for
existing constrained mutation oracles, restored named prerequisites. Some initial plans
also used stale metadata until explicit configuration. The lead caught unconditional
test-image creation; real ON/OFF configurations now verify the corrected guards.
Stale main probe artifacts were excluded from before-cost claims; only the verified
KVM hello_minimal baseline and owned MCU before-images support deltas.

## Work product

The consumer property preserves default GC and whole-archive coverage. The retained
link replay has baseline success, exact missing-symbol rejection and GC success controls.
The memory tests exercise actual providers through volatile ABI pointers. Extracting
the four mirrored memchr loops remains recorded upkeep; a broad runtime refactor was
not justified here. Hosted sanitizers do not cover these architecture runtime units;
the report accurately retains that omission.

## Scripts and tools

Repeated generated-option inspection could become `check.py link-policy TARGET`: print
the final GC selection and whole-archive ranges from the generated command. A
`check.py test --require-named` option could reject fallback whole-tree builds, preventing
the interrupted attempt even after an operator overlooks the plan. Neither is implemented.

## Instructions

The brief's "Inspect check.py --plan with fresh metadata before each script-test family"
was correct; I failed to enforce the inspection boundary before execution. The CMake
rule's "the new test targets disappear while ordinary targets remain" was also adequate;
I applied it late. No new repository restriction follows from these mistakes.

## Recommendations

- **Agent:** check guards, labels and copy records before the first implementation commit.
- **Script:** consider refusing whole-tree fallback when named-only execution is required.
- **Prompt:** retain the explicit distinction between existing artifacts and verified
  current baselines, and the no-live-jobs handoff for generated indexes.

Tests, builds and mutations for this review: none, text only.

## Lead disposition

Existing fallback and runtime-selection tool requests were promoted and extended;
a separate link-policy command was declined in favor of the existing report request.
The worker brief now requires a separate plan-inspection invocation and an acknowledged
pause for lead-owned generation. No extra guard/copy rule was added: current CMake
and mirrored-copy instructions already cover those obligations. Baseline provenance
requirements already exist in the merge-worker brief and remain applicable.

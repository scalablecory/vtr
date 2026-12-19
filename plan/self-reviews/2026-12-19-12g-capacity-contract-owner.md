# Capacity compiler-contract ownership self-review

2026-12-19; phase 12g, “Repair compiler-contract ownership for the root-defined
capacity fixture”; branch `codex/m5-contract-owner`; delivery `c4be4f88`, merge
`c2c909d3`. Lead reported no conflicts or source fixes, corrected the plan's stale
introductory wording in `bcb663a0`, and pushed after dependency checks passed.

## Process

I should have traced source selection as well as ownership before proposing to move
the fixture. The ABI-only registration belongs to cxxabi, but relocating the source
under libraries would also select it for hosted tidy, where its native-only contract
is absent. Moving only registration solved ownership without changing that policy.
The actual KVM metadata crash was reproduced before implementation; subsequent full
metadata collection covered all five native presets rather than only synthetic data.

## Inefficiency

I read too much rule text in one command and truncated useful output. Bounded reads
would have been clearer. The first deps invocation stopped after five seconds on the
reserved generated plan index; coordinating regeneration before that invocation would
have avoided it. The successful worker deps took 96 seconds, including 1,211 tool tests
in 75.866 seconds. There were no full-tree builds or duplicated full tool discovery.

## Rework

The initial source relocation and its path-reference changes were reversed after the
lead identified hosted tidy membership. That was my missed integration boundary.
Adding a retained root-backtrace caller regression after the first focused mutation
run required repeating the affected 24-entry tool scope. The lead also corrected my
plan tick's retained present/future wording, which described the pre-fix state.

## Work product

Keeping the source in tests/freestanding and registration beside the stress archive
avoids new declaration syntax and broad ownership exceptions. The fixture-tree CMake
test checks registration and tests-OFF exclusion; existing caller fixtures retain
invalidation and currentness checks. No further code change is recommended now.
Cold GitHub confirmation remains an explicit open child after local validation.

## Scripts and tools

After merge, the lead's first `--plan` read stale CTest labels and named the old image
prerequisite. Explicit `check.py build -p kvm-x86_64 build.ninja` refreshed metadata;
the next plan correctly named only the stress archive. A deterministic metadata
freshness check in `check.py test --plan`, with either refresh or an explicit stale
diagnostic, would prevent reporting prerequisites from a prior registration.

## Instructions

The brief's “Lead owns generated PLAN.md” was clear and followed; the resulting
stale-index failure was a coordination cost, not an approval refusal. The existing
worker instruction “A spec must still apply after the code moves” covers mutation
paths but does not explicitly remind authors that a move can change lint/tidy source
classification. That missing reminder would have helped here.

## Recommendations

- **Agent/rule:** before source relocation, inspect directory-based collector and
  profile membership in addition to references and mutation paths.
- **Script:** make `check.py test --plan` establish or report CTest metadata freshness.
- **Agent:** rewrite a closed defect's introduction as observed history and current
  behavior instead of retaining stale instructions beneath its tick.

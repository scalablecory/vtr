# M5 exception trace lifetime self-review

## 1. Header

2026-12-19; phase 12g T2, decision 0107 item 6; branch
codex/m5-trace-lifetime. Final implementation/report commit: 784cab5b. Lead merge:
2cd4204c; main merged into this worktree at 9e220a1b before this review. No conflicts
or lead runtime/source fixes were required.

The lead subsequently measured hello_web, updated the showcase/root README, closed
the selected-cost child and cold Tidy verification, and recorded three intermittent
HTTPS failures and the separate preexisting no-GC probe problem. Its small tool fix
renamed readme_image.py's misleading .bss label from buffers/pools to zero-initialized
storage. Those were lead changes, not my implementation or validation runs.

## 2. Process

The initial budget investigation was necessary: four retained primaries exhaust the
ordinary four-slot pool before any later throw. Five slots suffice for eight sequential
fresh throws and individual dependent rethrows. The accepted design used an isolated
typed five-slot runtime, preserving the default four-slot owner and core-local
exception_ptr restriction. A separate default-three-plus-eight image eventually proved
the ordinary compiled capture branch too. I should have planned both paths initially.

Baselines came before code: actual selected and unselected runtime consumers on x86
and AArch64, with ELFs/maps retained and selection checked using nm. That sequence
caught real cost instead of hiding it behind an unlinked consumer. The first fully
templated conversion added 80 bytes of unselected rodata through assertion file and
pretty-function strings. Preserving concrete default types and original out-of-line
diagnostic sites restored exact zero section growth without suppressing diagnostics.

Hosted lifetime required a shared bounded table, not thread-local records. Every record
access is synchronized; backtrace, awaited walks and original destructors stay outside
the lock. Cleanup removes an entry before invoking its saved destructor. The two-core
stand-in compiled actual image capture/accessor sources over real portable pools,
complementing actual five-profile boots rather than claiming host-only portability.

I should have enumerated public index failure cases, tests-disabled configuration,
and both compiled capacity paths before implementation. Lead review found missing
direct index assertions and the tests-OFF target-selection regression. Both became
focused tests with killed mutants before completion.

## 3. Inefficiency

I sent a checkpoint-only final after baseline collection and needed an explicit resume.
The task was still authorized and incomplete; progress belonged in a status message.
The later measurement PAUSE was a legitimate turn boundary and was handled separately.

I initially ran branch-new/edited mutation entries as if they were the closing scope.
The lead pointed back to tests.md's existing since-main requirement. The final scope
was 124 entries, with 115 killed and nine expected survivors. Earlier branch results
helped development but did not replace that scope audit.

Mutation estimates were misleading enough to complicate scheduling: Linux/Cxxabi/
throw-trace estimates were 16/32/66 minutes; actual scoped runs were 35.46/119.89/
115.33 seconds. The existing plan/tools.md request already identifies guessed build
and boot constants. It should receive these observations, not a duplicate request.

The no-tests fixture first lost a preset setting when configured from the toolchain
alone and failed on missing TLS credentials. Explicit CI throwaway credentials made
the configure-only fixture match the presets' supported development context. No image
was built. Passing the complete intended configuration initially would have avoided
that false failure.

## 4. Rework

- A lookup mutant survived because I compared later records with snapshots obtained
  through the same faulty lookup. The oracle now first checks the concrete caught
  object's address. Self-consistency was insufficient evidence of identity.
- Allocator reuse could conceal missing cleanup: a later allocation might invalidate
  the leaked record at the same address. Null-destructor and cross-thread release
  checks now refill with differently sized exceptions. The full-table reentrant
  destructor check additionally requires cleanup before the original object's storage
  can be reused.
- Template extraction initially put non-template caught-stack/init-primary bodies in
  the detail header without an include guard. Lead review correctly applied the
  existing headers.md rule. Those bodies returned to runtime.cpp and the template
  header gained pragma once; refreshed footprints retained zero opt-out growth.
- Root lifetime targets were created when tests were OFF, although their stress
  archive was conditional on tests being ON. An isolated configure reproduced unknown
  cxxabi-stress. The new targets now share the test guard. The real-root fixture checks
  ordinary targets remain and all lifetime/stress references disappear; removing the
  guard is killed.
- The required M1 --plan exposed a 156-step whole-tree fallback. Its missing
  build-target label was fixed before execution, reducing the combined named image
  build to 15 steps. The existing worker instruction worked; no new rule is needed.

## 5. The work product

The small default release body is deliberately mirrored with the generic implementation
to preserve diagnostics and footprint. Change-both comments and four/five-slot release
mutants protect it. This is preferable to moving the entire state machine into duplicate
implementations or accepting hidden default overhead. I would retain this shape now.

The tests separately establish bounded admission, original/null/reentrant destructor
behavior, producer-thread exit and consumer release, slot reuse, primary/dependent
mapping, core-local refusal, and supported configuration selection. Future changes
should retain these independent oracles rather than collapse them into one large
successful-retention scenario.

Nine expected survivors are explicit limitations, not killed mutants: four Linux
lookup/interceptor/mapping cases; two defensive capture guards; two name-table cases;
and the redundant when_all child boundary. In particular, the same-core image copy
interruption is unmodeled; hosted synchronization is proved separately by TSan and a
missing-lock mutant. The specs and tests/README.md record each reason.

The lead's actual hello_web measurement was EFI 1,437,184 bytes, BSS 581,669 and a
17,920-byte ring; minimal remained 337,408 bytes. Its published Clang memory table was
unchanged. This distinguishes configured-core trace storage from buffers/pools and
from the active core count. My controls establish actual GC-enabled consumer costs;
they do not prove no-GC whole-library linkage. The lead's discovered linker flag-order
problem remains a separate recorded validation item, not a T2 fix or a waived claim.

## 6. Scripts and tools

I repeated nm, link-map searches and Ninja link-graph inspection to establish exactly
one runtime archive and capacity-encoded accessors on five profiles. A proposed
runtime-selection report could take preset/binary/map paths and expected capacity,
then print one row per profile with archive selection, capacity symbols and sections.
It should inspect the actual link graph as well as retained map members, and label GC
mode explicitly. This would replace ad-hoc inspection without pretending symbol
presence establishes whole-archive coverage.

A proposed mutation-scope ledger could compare since-main indices with completed
per-entry results and print missing coverage before a final report. It should preserve
expected survivors and distinguish compiler-unchecked script/native oracles from
invalid mutations. This would have caught my branch-only closing-scope mistake early.

The estimator improvement is already open in plan/tools.md. Extend that item with
measured per-preset build/baseline/mutant costs and a distinction between cached and
cold runs. Do not introduce another estimate command: --indices and --estimate already
exist and were adequate for enumerating the work.

## 7. Instructions

The relevant rules already existed. I did not need more general instructions:

- tests.md: "After a code edit, rerun with `--spec F --since main`". I applied the
  development branch selection too broadly instead of following this closing rule.
- headers.md: "Template bodies go in `detail/`, non-template bodies in `src/`."
  I should have separated the extraction by definition kind before committing it.
- The worker instruction to inspect --plan before script tests prevented the M1
  fallback. It needs enforcement by practice, not another duplicate paragraph.

There is a wording trap worth clarifying: vtr-worker.md separately requests a
composition's --only branch run. That is narrower than the library since-main rule
and did not exempt this library/runtime change. The brief or agent rule could state
that distinction explicitly without reducing either required scope.

## 8. Recommendations

- Agent: apply the existing since-main closing rule explicitly; treat branch-only
  mutation runs as development evidence for library changes.
- Tests rule: consider a short identity-oracle example showing why snapshots through
  the implementation under test can accept a consistently wrong record. Search found
  connection identity guidance, but not this lookup-specific failure mode.
- CMake skill: add a proportional tests-OFF configure check when introducing targets
  conditional on test-only dependencies. It should verify both omission and retention
  of ordinary targets, without building the tree.
- Tool: consider the scope ledger and runtime-selection report above; extend the
  existing estimator item rather than duplicating it.
- Code: retain the small mirrored diagnostic-sensitive release sites and their paired
  capacity tests. No further implementation change is recommended by this review.

This turn performed only the main merge, document reading, and this text review. No
tests, builds, mutations, measurements, push or cleanup were performed.

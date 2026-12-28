# Tidy target profiles and coverage self-review

Date: 2026-12-19. Author: the `vtr-worker` for `codex/m5-tidy-targets`.
Plan item: [phase 12g, M5 validation](../done/phase-12g-showcase.md#m5-validation),
"Repair the outer tier's runtime and MCU tidy failures (2026-12-18)".
Implementation commits: `b39a4e23`, `e0323c66`. Reviewed merge: `b68037bc`.
Main was merged before writing this review. The lead reported no conflicts or
postmerge implementation corrections. Postmerge deps passed in 198 seconds;
Clang's selected tests passed 1,129 with two known disabled tests out of 1,131.

The complete 807-source AST tidy stage is still running at the time of this review.
Its result is pending, the parent validation item remains open, and neither this
review nor the focused proofs establish a complete outer or M5 pass.

## Process

The useful first distinction was between a runtime defect and an analysis profile
defect. The hosted compile database had no commands for the failing ABI units.
The outer runner duplicated an incomplete source classification, while component
lint already had `TIDY_CROSS`. Reusing that map, then extracting its ownership into
`tools/tidy_profiles.py`, avoided maintaining two classifications. Additional
native-only machine, unwind and RP2350 probe sources also needed explicit owners.

The MCU failure needed effective cached commands, rather than just the current
toolchain source. `CMAKE_CXX_FLAGS_INIT` does not refresh existing cached flags.
Moving mandatory allocator definitions into regenerating compile definitions
preserved unrelated flags. Fresh and stale-cache probes showed CPU=16384 and
PAGE=0 in actual commands, with a custom flag retained. The stale Cortex-M failure
was reproduced before the repair; no runtime code or warning policy changed.

I should have swept every source's metadata ownership before implementing absent
command rejection. That sweep found 15 intentional compiler fixtures outside the
compile database. Explicit source-bearing CTest labels, exact command arguments
and current passed test fingerprints made their coverage honest. An unlabelled
missing source still fails. Negative variants run through their compiler contracts;
they are not counted as successful AST analyses.

## Inefficiency

The initial combined instruction read was truncated. Narrow sections would have
preserved the relevant requirements without re-reading. The existing bounded-read
instruction already addresses this mistake.

I launched deps before the extraction and fixtures had settled. One run failed
because a path-loaded `check.py` could not import the extracted module. Other early
runs could not certify the final test source. The final sequence finished mutation
work before launching the final full tool tests; overlapping mutation writes with
tests that read the same source would make their results unreliable.

No whole-tree native build was needed. Initial fresh profile configurations cost
about two seconds each; later fresh MCU configurations took 3.4 and 4.5 seconds
under load, and Linux Clang metadata took 9.8 seconds. The only prerequisite build
was the named `vtr_throw_trace` target: seven steps in 0.6 seconds. Registered
compiler contracts took roughly 10 to 27 seconds across runs. Final worker deps
took 238 seconds, including 1,171 tool tests in 159 seconds. These are observed
validation costs, not quiet-machine performance comparisons.

## Rework

The first design would reject all missing compile entries. The ownership sweep
showed why that was incomplete: five native runtime sources and one target probe
needed native profiles, while 15 other sources belonged to registered compiler
tests. The lead approved explicit metadata and ledger-backed coverage rather than
a filename exclusion or permanently unstable fallback for those fixtures.

The dependency closure initially had a masking oracle. After changing a source,
the fixture cleared stat caches but left a directory fingerprint cached. Its next
header-change assertion could pass because the earlier source change became
visible when the directory cache was finally cleared. The header mutant survived.
Clearing both caches at the first change established a clean second baseline;
the isolated header mutant then failed for the intended reason.

Premerge review found two further omissions. The original cache dictionaries kept
only the last compile command and object for a multiply compiled source. Tests
now change the first of two commands and the first object's header while keeping
the last variant unchanged. All commands and the union of their recorded header
graphs are fingerprinted; an unknown graph in any variant prevents stability.
The other finding was relative response files: their base must be CTest's
`WORKING_DIRECTORY`, with the build directory as fallback. A fixture changes a
response file in a separate working directory without changing its command.
These corrections landed before merge; the lead made no postmerge code fixes.

## The work product

The final source has 21 focused fixture tests and 24 killed mutations. Twenty-two
Python mutants passed compilation; the two CMake mutants execute real fixture
configurations. All ten original failing units and six additional native units
passed real Tidy commands. All 67 compiler contracts passed again on the final
source in 22.67 seconds, and repeated ownership classification was stable.

The intended complete coverage is 807 AST sources plus 67 compiler contract tests
covering 15 fixtures. Contracts require passed results, not skipped results.
Their fingerprints include declarations, commands, transitive manifest component
directories and response files. AST fingerprints include every compile variant,
cross arguments and recorded headers. A read-only root sweep found no missing
variant dependency graph in any of the five selected profiles.

The small `tidy_cache.py` extraction keeps variant handling cohesive and reduces
the runner below its line limit. `check.py` shrank through the shared-map move,
although its pre-existing size debt remains. A wider runner split is not necessary
to accept this repair; future additions should avoid consuming its remaining room
with unrelated responsibilities. Complete-stage acceptance remains the lead's
pending work, using `tools/ci.sh outer --only linux-clang,tidy`.

## Scripts and tools

Repeated read-only inventory commands joined tracked sources, profile ownership,
compile database membership, Ninja dependency graphs and CTest source arguments.
A proposed `explain-tidy` mode in `tools/ci/run.py` could take a checkout and emit
one summary per profile plus exceptional sources: command variant count, missing
graphs, contract owners and current passed coverage. It would have exposed the
fixture distinction and duplicate-command issue before implementation. No such
mode was added in this task.

Focused proof scripts invoked the actual supported Tidy commands and wrote one
log per source. Compiler contracts reused the existing test runner and ledger,
explicitly bypassing its full-tree build step after the named archive prerequisite.
That was integration evidence for the selected contracts, not a complete preset
build or full tidy stage.

## Instructions

The brief's "correct intended analysis profile/metadata first" direction was
essential: it kept a stale cache from turning into an allocator workaround. Its
"don't blacklist 10 files" direction also exposed the broader ownership question.
The worker rule to "Show that a test fails without the behaviour" applies to cache
oracles as well as runtime tests; the surviving header mutant demonstrated why
each assertion needs a baseline unaffected by a previous fixture change.

The instruction that review happens "Only then, with the whole session and its
outcome in view" was followed here after the lead resumed the merged worker.
The full-stage outcome is explicitly pending rather than inferred from merge or
focused proofs. No instruction change was implemented during this review.

## Recommendations

- **script:** Add a compact Tidy ownership explanation mode using existing compile,
  Ninja and CTest metadata, including every command variant and contract owner.
- **rule:** For cache fixtures, change an earlier variant or dependency while keeping
  the final variant unchanged; resolve relative files in the declared execution
  directory. A single-entry fixture misses both reviewed failure modes.
- **agent:** Serialize mutation writes and final tool tests that read the mutated
  sources; repeat final validation only after the source and its oracles settle.
- **prompt:** Keep analysis profile, AST coverage, compiler contract coverage and
  complete-stage acceptance separate in briefs and reports. Fresh configuration
  and focused passes do not establish a whole-stage result.

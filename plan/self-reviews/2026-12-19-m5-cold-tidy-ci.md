# Author self-review: cold GitHub Tidy prerequisites

## Header

Date: 2026-12-19. Author: Codex worker. Task: M5 cold checks bootstrap, under
[Prepare Tidy's prerequisites](../done/phase-12g-showcase.md). Branch:
`codex/m5-cold-tidy-ci`. Implementation commits: `4010162a`, `2d3c0f12`,
`4a57cde7`. Lead merge: `e63b3eae`; lead phase/PLAN evidence: `dc38ee93`.
No merge conflicts or lead code fixes. Main was merged before this review.

The lead reported successful postmerge metadata configuration from `/tmp`, five
GitHub fixtures in 2.061 s, and dependencies in 95 s. The new cloud flow remains
unrun; the parent item and its cloud verification child remain open.

## Process

The warm local outer pass could not establish cold GitHub readiness. The workflow
restored only ccache, while Tidy consumed native compile databases and a current
Linux Clang compiler-contract ledger. A separate job could not provide that ledger
with this checkout's timestamps. Reading the workflow and stage caller together
identified the missing state without weakening the consumer's checks.

I should have inspected the actual failed cloud run before finalizing the setup
dependencies. Its missing Valgrind header was a direct prerequisite of moving full
Clang coverage into checks. Instead, the lead had to request that correction before
merge. I also initially placed full Clang before cheap checks; the lead corrected
the order before the implementation merged.

The final order is cheap checks, native metadata, full Clang, then Tidy, each as a
separate GitHub step. GitHub failure propagation supplies the dependency boundary;
the outer runner intentionally continues independent stages within one invocation.
Clang left the matrix, preserving coverage without duplicating the full build.

## Inefficiency

Implementation checking windows were 10:44:06–10:51:15 UTC and
10:52:59–10:53:49 UTC. These are elapsed work windows, not check runtimes.
The standalone full suite passed 1,183 tests in 71.645 s, but the subsequent deps
run repeated the suite and failed in 88 s because the newly tracked fixture
triggered a source scan. After correction, deps passed in 92 s, including the full
suite in 72.225 s. Thus I paid for standalone discovery plus two deps runs; relying
on staged-file focused checks followed by one complete deps run would have saved
the standalone full suite and the failed rerun. I also started deps while standalone
discovery was still active, duplicating work concurrently without useful evidence.

Initial context reads were too broad and produced truncated output. Several short
process polls bought no information; longer bounded waits would have been clearer.
No full native builds or worker outer/last-line runs were performed.

## Rework

The installer fixture originally spelled a package as a standalone quoted QEMU
command. Its initial untracked state escaped the tracked-source guard; after commit,
deps correctly flagged it. I expressed the expectation as whitespace-separated
package data, retaining the guard without exemptions. Focused GitHub/QEMU tests then
passed nine cases in 2.424 s, and all six original mutations were rerun and killed.

The AArch64 native toolchain needed standard headers previously selected only by
the expensive QEMU option. Adding those headers to cross setup avoided installing
or building QEMU merely to configure metadata. The helper derives its four native
profiles from `TIDY_CROSS`, rather than maintaining another profile list.

The premerge Valgrind correction added the existing Ubuntu package to unconditional
host dependencies. Local package ownership metadata showed
`valgrind 1:3.22.0-0ubuntu3` owns `/usr/include/valgrind/memcheck.h`. The fixture
executes the real installer entry under mocked sudo, checking both no flags and
cross/peer flags. No installation was executed on the development machine, and no
crypto code or test algorithms changed.

## The work product

The small metadata helper leaves missing-profile and stale-contract failures intact.
Actual native configurations produced 197/187/143/144 database commands for
KVM/AArch64/Cortex-M/RISC-V, with only CMake compiler-identification objects and no
target builds. Five focused fixtures passed in 2.414 s after the package correction;
all seven entries in `tools/tests/github_tidy_mutations.json` were killed. They cover
missing preparation, missing contracts, ignored failures, setup flags and headers.
Python/source/size/docs checks and the complete mutation-spec check passed.

The fixture substitutes heavyweight Clang/Tidy and installation while running real
CMake and the production workflow commands/helper. That proves ordering and cold
metadata preparation, not complete runtime behavior or a successful cloud job.
The fixture's narrow single-line workflow extraction is adequate for this workflow;
if commands become multiline, its extraction should change with that caller.

## Scripts and tools

Read-only GitHub tools exposed run 50476767694 at `1969d94f`: checks explicitly
reported five missing profiles; GCC, Clang and FMA builds reported missing
`valgrind/memcheck.h`. KVM ran 163 tests with 95 passing and 68 failing in 142 s.
The cloud dependency summary named
`Build.test_a_custom_command_left_undone_fails`, but omitted the traceback. Looking
up the local assertions could not establish which assertion failed in the cloud.
Those other failures are filed separately by the lead, not accepted deferrals here.

A proposed read-only `github-ci-summary` helper could take repository/run IDs and
return failed jobs, first diagnostics and explicit missing-diagnostic notices. It
would replace repeated manual filtering of fetched log text, without claiming a
diagnostic exists when only a summary is available.

## Instructions

The worker brief says "Commit before a gate" because tracked-file checks matter.
I followed that before deps, but the earlier standalone suite gave a misleading
sense of completeness while new files were untracked. A focused preflight after
staging new test files would have exposed the package-literal issue sooner.

The brief also says "Before implementation, review a concrete caller". The caller
review worked for the compile databases and ledger, but I did not extend it far
enough into the full-Clang build's installed prerequisites. The explicit prohibition
on development-host setup execution was useful; mocked installation and package
ownership metadata supplied evidence safely. No instruction required a real cloud
green claim, and the remaining verification boundary must stay explicit.

## Recommendations

- [agent] For CI bootstrap work, inspect available failed cloud logs before choosing
  install flags, alongside the workflow's state producers and consumers.
- [script] Consider the bounded read-only GitHub failure summary described above,
  especially preserving assertion traces and failed native-test diagnostics.
- [prompt] State whether staged new files must participate in tracked-source checks
  before a full suite; avoid independent full discovery immediately before deps.
- [code] If this workflow gains multiline commands, update its fixture extraction
  alongside that change. No general workflow parser is needed for the present shape.
- [plan] Keep cold cloud verification open until the actual new job runs. Continue
  the separately filed pinned-QEMU/diagnostic and build-check investigations before
  returning to the remaining M5 application work.

These are proposals only. This review implements none of them.

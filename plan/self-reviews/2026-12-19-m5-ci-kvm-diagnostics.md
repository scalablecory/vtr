# CI KVM bootstrap and diagnostics self-review

Date: 2026-12-19. Task: M5 cold KVM pinned provisioning and failure diagnostics.
Plan: phase 12g validation, pinned QEMU and cold checks diagnosis prerequisites.
Branch: `codex/m5-ci-kvm-diagnostics`. Implementation: `7ec48308`; lead merge:
`fb3c0e59`; generated plan refresh: `754b2d26`. No conflicts or lead code fixes.
The lead reports deps passing in 94 seconds after regeneration; the rest of its
outer run and status remain pending at this review. Cloud verification remains open.

## Process

The useful first step was tracing the workflow's system-QEMU setup to the runner's
pinned prefix requirement, then comparing the nightly cache. Keeping provisioning
conditional on KVM preserves host jobs' cost. The two workflows now share the pinned
prefix and cache key through matching configuration and keep-in-sync comments.
This small duplication is reasonable; a shared workflow framework would add machinery
without reducing the actual installation boundary.

I should have inspected the artifact download API contract before proposing the
publication route. The lead prompted that check. The existing list/download tools
provide artifact IDs and a reusable file reference for full ZIP bytes, respectively;
that establishes an available retrieval interface, not successful transport for this
new workflow. The README now explains retrieval. A future cloud failure must supply
the actual artifact and original traceback before the custom-build assertion changes.

## Inefficiency

The first combined rules/workflow reads were too large and truncated useful output.
Narrow ranges and exact searches would have reduced rereads. I also ran outer status
on an unconfigured worker tree, which only confirmed expected missing local builds and
added no acceptance evidence.

The worker's single deps attempt stopped after five seconds on stale generated
PLAN.md, before full tool discovery. The brief correctly reserved regeneration for
the lead. Reporting that boundary avoided duplicating discovery beside deps. The
lead regenerated the plan after merging and obtained the full 94-second deps pass.

## Rework

The initial artifact steps omitted an explicit missing-file policy. After the lead's
feedback I added `if-no-files-found: ignore`, so bootstrap failures without test logs
do not create a misleading missing-artifact error. Updating the artifact fixtures and
their mutation anchors followed that change. I also removed a redundant fixture block
assignment and strengthened cache-order/key assertions before final verification.

## The work product

Failure-only artifact steps select complete owned CI logs, CTest LastTest logs and
JUnit XML. They leave prerequisite steps separate and fail-fast, retain the original
failure, and avoid terminal excerpt truncation. They do not collect the environment.
The production capture fixture executes a failing child with assertion context longer
than the terminal excerpt and verifies retained bytes and nonzero status. Publication
selection is checked against those captured files.

The setup fixture executes production setup and the workflow command selection while
mocking package installation, network peer fetching and source building. Cache hit,
miss and installer failure are covered, but those mocks cannot establish QEMU source
build correctness or cold runner success. Likewise, local artifact path selection
does not execute GitHub's upload action. Keeping those boundaries explicit is more
useful than expanding local mocks into a pretend cloud service.

Six new mutations were killed: omitted pinned setup, source setup on host jobs,
omitted checks logs, omitted outer logs, masked child failure and discarded capture.
The existing seven Tidy mutations also died. The final focused run passed 22 tests in
2.418 seconds, with wall time 2.54 seconds. Python lint and whitespace checks passed.
Clock samples at 11:12:49 and 11:13:30 UTC were taken during verification; they do not
bound the full checking session, so no total checking duration is claimed.

## Scripts and tools

Existing production setup, capture, mutation and deps tools were sufficient. No new
summary framework was needed. The workflow fixture deliberately interprets only the
small command/cache/artifact forms it checks, as the existing Tidy fixture does.
If workflow complexity grows, a shared fixture executor could remove repeated parsing;
that is not needed for this patch. The artifact retrieval instructions should be
tested against the first real failed run before declaring the transport verified.

## Instructions

The brief's requirement, "Lead owns PLAN generation; leave unchanged/report stale-plan
deps exit if necessary," correctly predicted the deps blocker and gave a clear handoff.
The tool rule "Reuse the full tool suite in deps" prevented an unnecessary separate
discovery run. No instruction required weakening tests or treating local fixtures as
cloud evidence. The worker process could state earlier that plan changes can stop deps
before discovery, making the lead's post-regeneration full run an explicit handoff.

## Recommendations

- Prompt: inspect existing artifact retrieval contracts when selecting a diagnostics
  carrier, and distinguish the API contract from observed upload/download success.
- Agent: make the generated-plan/deps handoff explicit when a worker cannot regenerate
  PLAN.md; report whether full discovery was reached.
- Code: keep cache synchronization comments until a real maintenance problem warrants
  extracting shared workflow configuration.
- Script: consider a shared narrow workflow fixture executor only if more workflow
  tests repeat the same parsing; retain real production capture and mocked installation
  boundaries.
- Plan: keep cold provisioning, artifact transport and the unknown custom-build
  assertion open until actual cloud logs establish their outcomes.

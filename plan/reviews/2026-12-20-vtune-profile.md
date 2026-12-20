# VTune profiling adversarial review

Index: ids `VTP-`. Subject: Ad-hoc VTune profiling wrapper.

Read in full: `tools/perf/vtune.py`, `tools/perf/vtune_support.py`,
`tools/tests/test_vtune.py`, `.claude/skills/profile-vtune/SKILL.md`, decision
0118 and the lock dependency. Applicable tools/plan rules and the review skill
were read. No builds, hardware collections or machine settings were changed.
Mutation testing and CI belong to the primary author. Transient mutations were
excluded, and the scoped sources were reread after the author's stable notice.

## Confirmed findings

### VTP-01: nonfinite sample metrics pass the success check (low)

`tools/perf/vtune_support.py:96`: `float('nan') <= 0` and
`float('inf') <= 0` are false. A fixture summary containing CPU Time `nan`,
Instructions Retired `inf`, and Collector Type
`Driverless Perf system-wide sampling` returns successfully from `read_summary`.
The capture caller consequently can mark invalid metrics complete. Reject
nonfinite values as well as nonpositive values. Repro regression case is in the
adjacent `.patch`; it fails against the reviewed implementation.

### VTP-02: SIGTERM leaves the collector alive (moderate)

`tools/perf/vtune_support.py:27`: group cleanup runs only when Python raises
an exception from `wait`. Default SIGTERM terminates Python without doing so.
A fixture controller started a wrapper calling `execute` on a sleeping child,
waited for the child's pid file, sent SIGTERM to the wrapper, and observed
wrapper exit -15 while `os.kill(child_pid, 0)` still succeeded. The controller
then killed the fixture child process group. This affects job cancellation:
the workload can continue beyond its deadline after the wrapper releases the
measurement lock. Arrange controlled SIGTERM cleanup and retain a fixture test.
SIGKILL remains an unavoidable external termination boundary.

## Contract coverage gaps

### VTP-03: the process-group timeout promise has no descendant case

`tools/tests/test_vtune.py:204`: the timeout test starts one sleeping process
and checks that process's return code. It never creates a descendant; replacing
`killpg` with parent-only termination would preserve its verdict. Test a real
descendant and prove it stops, including cleanup if the assertion fails.
The SIGTERM scenario in VTP-02 also needs its own case.

## Close-out questions

1. Unwritten contracts: none found beyond the documented caller responsibility
   for deterministic inputs and building immediately before collection.
2. Contracts without cases: the helper docstring's “kill and reap the process
   group on timeout/interruption” lacks descendant and interruption cases
   (VTP-03). Successful reports also do not require any hotspot rows or prove
   usable stack attribution; summary metrics establish activity only. Add an
   explicit supported boundary or validation before claiming attribution.
3. Callers repeating an old belief: `capture` trusts `read_summary` to reject
   unusable activity metrics (VTP-01). The skill's interruption statement needs
   qualification or the SIGTERM fix (VTP-02).
4. Rows citing a dispatcher: none; no compliance matrix is introduced here.
5. Wrong or stale comments/docs:

| path:line | says | code does |
|---|---|---|
| `.claude/skills/profile-vtune/SKILL.md:62` | Interrupted collectors are killed as a process group | Python exceptions trigger cleanup; SIGTERM leaves the group alive |

Checked and found correct: fixed argv warmup/repetitions, affinity forwarding,
existing-label refusal, explicit environment overrides, report process filtering,
and the warning that provenance does not prove binary freshness.

Owner status actions: retain partial status for failure/lifecycle validation until
VTP-01 through VTP-03 have regression coverage. No roadmap phase status change is
requested. The primary author owns carrying these ids into the ad-hoc plan and
regenerating the review index. No implementation files were edited by this review.

## Fix verification, 2026-12-20

At the author's request, independently reread the revised implementation and
tests after the mutation run ended. `python3 -m unittest tools/tests/test_vtune.py`
passed all 15 fixture tests in 4.027 seconds. This includes real collector and
descendant processes for both timeout and SIGTERM; the fixtures check that
neither process remains running and independently clean up broken behavior.

VTP-01 is resolved: both required metrics now require finite, positive values.
An independent fixture sweep rejected NaN, positive/negative infinity, zero and
negative values in each field (10 combinations). VTP-02 is resolved for the
reviewed cancellation scenario: SIGTERM raises through the exception cleanup
path, which kills the collector group and reaps its parent. VTP-03 is resolved
by the new descendant timeout and SIGTERM cases. SIGKILL remains outside the
cleanup guarantee.

The additional hotspot validator is called before saving a successful run.
Independent probes rejected empty files, header-only reports, NaN/infinite/zero
CPU time and an empty function name, while accepting a named positive sample.
This establishes a usable attributed row; it does not prove debug symbols or
complete stack attribution, which remain documented collection limitations.
The primary author reports all 10 mutation cases killed; this verification did
not duplicate that mutation run. No new blocking findings, hardware profiling,
builds or implementation edits were made during verification. The owner may
close VTP-01 through VTP-03 in the ad-hoc plan.

## Lock dependency verification, 2026-12-20

Independently reviewed the acquired-flag change in `tools/perf/lock.py`, its
new waiter fixture and its guard-removal mutant after the stable-source notice.
The real competing-process regression passed: a timed-out waiter preserves
both the holder note and reported state. Additional isolated probes confirmed
that a successful holder still clears its note and that an acquired lock
refused for machine load also clears its own note. No global lock was touched.
The targeted test emitted the fixture helper's existing unclosed-stdout
ResourceWarning; its assertions passed. The primary reports the new mutant
killed. No new implementation issue found within this dependency fix's scope.

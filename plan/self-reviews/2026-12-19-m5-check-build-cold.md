# M5 cold custom-output check self-review

## Header

2026-12-19; plan/phase-12g-showcase.md, "Diagnose the cold checks job's
Build.test_a_custom_command_left_undone_fails failure"; branch
`codex/m5-check-build-cold`; implementation `b239a8cf`, merged as `43d5c737`.
The lead reported no conflicts or code fixes and regenerated PLAN.md in
`0ab8b1de`. This review first fast-forwarded to that main revision.

The lead reports merged-tree deps passed in 95 s. The preceding full outer took
488 s and failed only the independent intermittent hello_web_events_linux
post-limit 503; a named rerun passed in 1.2 s, leaving that gap open. Separate
cold GCC prerequisite, corpus and peer-skip findings remain outside this fix.
Push is held until the events fix and full outer rerun pass. These are reported
lead results, not new checks performed by this text-only review.

## Process

The decisive comparison was the unchanged fixture under two real Ninja binaries.
System `/usr/bin/ninja` 1.11.1 passed; the isolated PyPI ninja 1.13.2 wheel's
`/tmp/vtr-m5-ninja/bin/ninja` reported
`1.13.2.git.kitware.jobserver-pipe-1` and reproduced the exact assertion before
edits. Its dry run explained the stale output using `recorded mtime of`, which
the existing regex omitted. The small grammar addition preserved the output
membership filter and the distinction between intrinsic stale reasons and
always-dirty dependencies.

The runner manifest lists Ninja 1.13.2, but the failed job never logged its
PATH-selected binary. The wheel reproduction establishes a concrete compatible
failure mechanism; it does not identify the cloud binary. Keeping the wheel
suffix, manifest version and unknown cloud path separate was necessary.

## Inefficiency

The first combined instruction read was truncated. Narrow reads would have
avoided revisiting the worker and tool rules. A broad web search returned old
Ninja source discussions before the runner manifest and actual executable probe
settled the relevant grammar. Reading the manifest first would have focused the
variant comparison sooner. The temporary venv installed an unpinned current
package; the result happened to match the manifest's 1.13.2. An explicitly
versioned probe would be easier to repeat, without changing project installers.

The raw size check also reported check.py's existing 1000-line limit excess,
while tracked source lint accepted its ratchet. This was baseline evidence,
not grounds for an unrelated split.

## Rework

An initial apply_patch repeated an unchanged regex line and had no useful effect;
the next patch added the required prefix alternative. No source rollback or
manual mutant edits were needed. All 18 build-oracle mutations were killed on
each binary before final restored tests. The final focused runs passed 13 tests
in 0.124 s and 0.116 s. Worker deps stopped after 5 s at generated PLAN.md,
as the brief anticipated; the lead's regeneration and full deps completed that
verification without a duplicate worker discovery run.

## The work product

The change belongs in the existing explanation parser. Caller-level fixtures
cover all supported stale prefixes and unrelated, symbolic and merely dirty
explanations; a real Ninja fixture covers changed commands and completion.
Existing missing-output and always-run cases remain intact. No helper API changed.

The new unrelated-mtime membership mutation duplicates an existing mutation:
one replaces `if path not in outputs:`, the other replaces that guard plus its
`continue`. Both disable the same guard and use the same test oracle. The new
negative fixture is useful, but a later cleanup could keep one mutation and
expand its rationale. This is a recommendation, not an additional edit here.

## Scripts and tools

The external probe used one focused unittest command and one raw dry-run command
on a fixture owned by the test. A reusable probe could accept a Ninja executable,
print its resolved path/version, run the existing build fixture, and print only
the relevant explanation and verdict. That would remove the ad-hoc Python
command assembling Build.setUp/build/tearDown and preserve binary provenance in
one short artifact. It should accept an already installed tool rather than
silently install or select a production version.

## Instructions

The brief's "Do not assume apt version selected" was the most useful constraint:
the apt installation alone would have directed investigation toward a binary
that passed locally. "full tool discovery once through ci.sh deps, not
separately" also prevented redundant full suites. No instruction required a
change for this task. The broad initial read conflicted with CLAUDE.md's
"Keep output out of the context" and was an execution mistake.

## Recommendations

- Prompt: retain the distinction between package installation, runner manifest
  inventory and the actual selected executable/version.
- Script: consider the small explicit-executable build-check probe described
  above if another Ninja version investigation needs it.
- Code: consolidate the duplicate membership-guard mutation while retaining
  the unrelated recorded-mtime negative fixture.
- Agent: use bounded instruction reads and version the external probe package
  explicitly after verifying the manifest; leave production installer policy
  unchanged.

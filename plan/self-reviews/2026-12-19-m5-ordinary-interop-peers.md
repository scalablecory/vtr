# Ordinary interoperability peers self-review

Date: 2026-12-19. Task: M5validation, ordinary HTTP/2 and QUIC peers for four
cases under the eleven reported skips in phase 12g. Branch:
`codex/m5-ordinary-interop-peers`. Lead merge: a3d506fc; generated plan: 62415548.
Main was merged before this review. Lead reported no conflicts or code fixes,
full deps passing in 96 seconds, and all four original tests passing on GCC and
Clang. Actual new GitHub verification remains open.

## Process

The useful starting evidence was the saved cloud output: curl had already run,
h2spec was absent, and QUIC reported missing prerequisites. That kept the change
on delivery rather than protocol assertions. Inspecting the production workflow
and setup caller before selecting a profile also avoided installing unrelated
QEMU source builds in GCC or checks/Clang.

I should have traced executable selection through the unchanged interoperability
scripts before writing the prerequisite probe. Both the caller and the eventual
consumer need to select the same executable; installing the right package does
not establish that. The final implementation resolves curl from PATH and reports
its path and features before artifact download.

## Inefficiency

The initial combined rule/document read produced truncated output. Narrow reads
of the applicable sections would have preserved more useful context. I also
looked for a tools interop README that did not exist; the verified tools README
was the actual documentation location.

The curl correction required repeating the eight original functional runs, even
though their binaries were current. The repetition supplied useful evidence but
was avoidable with the selection trace above. No whole-tree build, QEMU build,
service installation or container preparation was needed. Real wheel preparation
was roughly six MB, with serial download/install work; later verification reused
the owned artifacts rather than downloading them again.

## Rework

My first helper checked `/usr/bin/curl` while the tests used PATH. The lead caught
this before merge. A shadowing curl could therefore pass setup and then cause
the tests to skip. I changed the probe to the selected executable and added a
fixture proving a non-HTTP2 shadow fails before download, plus mutation proof.
The final eight ordinary-peer mutations were killed.

I revised the wrong-executable mutation to change only the version probe, rather
than redirect the fixture's artifact downloader to real system curl. This keeps
the oracle focused on selection and avoids unnecessary fixture network work.

## The work product

The separate ordinary profile reaches the actual GCC full-test and checks/Clang
callers. Fixtures exercise all 16 combinations of the four setup flags, absence
from unselected profiles and failure propagation. Existing caller fixtures were
converted, rather than leaving a new flag outside their production command path.

Provenance has three distinct layers. Decision 0048 supplies both h2spec archive
and executable identities. The existing Python 3.12.3 venv supplied a candidate
aioquic 1.9.3 dependency set, not trusted artifact provenance. Each selected
wheel hash was then independently matched to primary PyPI version JSON and
committed in the complete ten-package lock. The installer requires binary wheels,
hashes and isolated installation, checks dependencies, and prints imported origin.

The real installation used a fresh owned HOME with pip caching disabled. The
negative import fixtures used fresh venvs and a separate fake host package path;
installed host packages could not rescue a missing fixture package. Actual local
evidence was Mint/Noble with Python 3.12, not an Ubuntu image or GitHub runner.
That distinction and the pending cloud run remain explicit in the phase evidence.

The helper's small shell shape is appropriate for this scope. A stronger future
fixture could validate package artifact rejection with a tiny locally constructed
wheel, complementing the mocked installer failure and real isolated import probe.
That would be worthwhile if this delivery mechanism gains more packages or callers.

## Scripts and tools

The existing named test plans prevented default-target fallback, and check.py logs
retained the exact 146/146 h2spec totals and QUIC assertions. Mutation specs gave
repeatable proof for the profile, identities, hash requirement and curl correction.

A small prerequisite-report command could accept a declared interpreter and peer
list, then print selected paths, versions, origins and capabilities in one bounded
report. It would replace repeated manual executable/version inspection without
turning installation into validation. A log-summary command taking preset and
test names could report counts, skips and timings from complete retained logs.

## Instructions

The brief's warning, "Version inventory != executable selection", was correct
and directly applicable; I failed to apply it to curl initially. No rule change
would substitute for tracing that consumer. The reserved-PLAN instruction also
worked: worker deps stopped at stale PLAN after five seconds, I reported that
boundary, and the lead regenerated it and obtained the full 96-second deps pass.
I did not duplicate full discovery outside deps.

## Recommendations

- Agent: include selected executable identity in the initial concrete-caller trace
  for every newly provisioned peer, alongside package/interpreter identity.
- Script: consider the bounded prerequisite-report and retained-log-summary commands
  above if another provisioning task repeats these manual inspections.
- Tests: consider a tiny offline wheel fixture when extending the hashed-wheel
  installer, keeping negative cases independent of global packages and network.

This review is text only: no new tests, builds, mutations, push or cleanup ran.

# Error-page TCP continuity self-review

## Header

2026-12-19; M5, phase 12g's "Prove TCP continuity in
`hello_qemu_test.check_fail`" item; branch `codex/m5-error-page-keepalive`.
Implementation merged as `c78d5d7c`; generated plan update `85c37ed1`.
Merged main `09859076` before this review. Lead reports no conflicts or code fixes.
Postmerge deps passed in 95 s and both mutations were killed. Registered main
AArch64 passed in 22.0 s after a six-step, 40.2 s current-image rebuild; x86-64
passed in 16.1 s with a confirmed up-to-date named build. Those are lead-reported
results, distinct from the worker's measurements below.

## Process

The useful order was defining the transport claim, reproducing the old false
positive on real loopback TCP, then changing the helper. The old helper accepted
advertised closure after either failing route and after the following item response.
The fixture demonstrated all three before implementation. Explicit connection,
disabled reopening, and socket identity checks after fully drained responses then
passed the same tests. Existing page checks and fresh-connection liveness remained.

I should have checked each proposed image's provenance before any VM boot. An
unchanged source tree and an existing image do not establish that image was built
from that tree. The lead's reuse authorization assumed current artifacts; I accepted
that assumption without verifying the ARM artifact independently. The worker's
x86-64 baseline and repaired runs passed in 15.8 and 15.2 s. There was no unfixed
AArch64 baseline run; the first ARM run already used the repaired helper.

## Inefficiency

The first AArch64 boot reached and passed both strengthened error-page probes, then
failed the dashboard equality check. Offline inspection of the EFI bytes found the
old 3559-byte dashboard instead of the current 3523-byte source, first differing at
byte 71: the old title was "vtr hello-web" and the current title was
"vtr · System observatory". The old ARM image mtime was Dec 18 04:19, versus the
x86 image's Dec 19 02:30. This was an artifact mismatch, not a server defect.

That inspection came before a second ARM boot. An owned named `hello_web` build
configured in 1.1 s and built 124 steps in 42.4 s; the full registered scenario
then passed in 19.9 s. Checking the embedded bytes first would have avoided the
failed boot while still requiring that build. No dashboard check was weakened.

My initial reads combined several long rule files and produced truncated output.
Smaller sections would have made the requirements easier to retain and verify.
Focused tests were used; full tool discovery was not separately repeated alongside
deps. The worker deps attempt stopped after 5 s at the reserved generated PLAN.md
check; the lead regenerated and completed deps after merge.

## Rework

An initial mutation restored automatic reopening and removed only the first socket
guard. It survived because the following response's identity guard still rejected
the replacement socket. That was redundant protection doing its job, not missing
fixture coverage. I replaced it with restoration of the complete old helper block
and retained a separate mutation removing the following-response guard. Both final
entries were killed, including after the merge with main.

I briefly overlapped a named C++ build with the Python-only mutation command. The
build did not consume the mutated harness, but this was an execution slip under the
existing no-build-during-mutation rule. It was not permission to create an exception.
The commands should have been separated by collecting mutation completion first.
The final mutation run happened after the build completed. No lead code correction
was needed.

## The work product

The small helper change follows `events_qemu_test.throw_then_fetch`'s established
transport pattern. Keeping it local avoids an unnecessary shared interface change.
The real loopback fixture substitutes only destination routing and a short owned
timeout; HTTPConnection and TCP connection behavior remain real. It checks retained
and closed connections, separate liveness, bare bodies, complete valid pages, and
removal of required page fragments and named frames. Seven focused keepalive/limits
tests passed in 1.709 s. Bounded server socket waits and shutdown prevent abandoned
clients from leaving the fixture running indefinitely.

The test reads page requirements from the harness when choosing corruptions, while
the valid page bodies are literal fixtures. That combination catches disabled checks
and stale valid fixtures without copying the full rendering implementation. The
complete-block restoration mutation is long but directly expresses the actual old
defect. A new production flag or generalized helper would cost more than it saves.
No further refactor is justified for this item. M5 itself remains incomplete.

## Scripts and tools

The ad-hoc provenance inspection could become a read-only
`tools/readme_image.py embedded-file` mode. Inputs: an EFI path and an expected
source file path. Output: source byte count and digest, whether its exact bytes are
embedded, and, when an explicitly supplied start/end delimiter identifies an older
payload, that payload's byte count and first differing offset with short excerpts.
It should return nonzero for an absent exact match, without claiming that matching
one payload proves the entire image current. For this task the inputs would have
been the ARM `hello_web.efi`, `examples/hello-web/dashboard.html`, and HTML document
delimiters; output would have exposed 3559 versus 3523 bytes before the first boot.
It would have avoided one VM rerun, not the necessary current-image build.

The existing named build command already provides the stronger whole-target
currentness check when its build tree belongs to the agent. There is no need for a
second build wrapper. For foreign read-only artifacts, a future build receipt could
record target, source revision, relevant input hashes and output digest. Its checker
would take a receipt plus artifact path and emit current/stale/unknown with the
specific mismatched input. Designing that is worthwhile only if artifact reuse
continues; file existence or mtime alone must not be its acceptance condition.

## Instructions

The brief said main and branch image-building inputs were identical and permitted
reuse of known artifacts. That establishes source equivalence, not artifact
provenance. A future brief should explicitly distinguish those claims and state
what evidence makes each individual artifact current.

The existing worker rule says "while one runs, edit no source and build no preset
in this tree" for mutation/build writers. It was adequate; I failed to serialize
the launches. No rule expansion or unrelated safety machinery is needed.

Reserving PLAN.md generation for the lead worked as specified: the worker reported
the stale-plan failure instead of changing a reserved file or pretending deps ran
through discovery. The lead's regenerated plan and full deps pass closed that gap.

## Recommendations

- Prompt: require per-architecture provenance evidence before authorizing an image
  as current; source equivalence and artifact existence are separate facts.
- Script: consider the read-only embedded-file comparison above for image/source
  mismatches; prefer the existing named build when an owned build tree is available.
- Agent: collect mutation completion before launching a build, even when the mutated
  Python file appears unrelated to C++ compilation; enforce the existing rule in
  execution rather than adding another rule.
- Agent: choose a complete restoration mutant when several guards protect the same
  invariant; do not invent unrelated behavior to make each redundant line necessary.

These are recommendations only; no tool, rule, code, build, push or cleanup change
was made as part of this review.

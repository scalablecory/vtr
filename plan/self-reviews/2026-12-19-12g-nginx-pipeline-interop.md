# Self-review: nginx pipeline interoperability

## Header

2026-12-19; M5, phase 12g, the cold GCC prerequisite child concerning
`http_pipeline_interop_exchange` connection refusal on port 18089. Branch:
`codex/m5-nginx-interop`. Implementation merged as `a780c0b9`; lead follow-up
`3a7b290b` regenerated PLAN and changed the new pure-Python fixture test's label
to `build-nothing`. No conflicts or other implementation fixes. Main was merged
before this review. The lead reported deps passing in 96 s and both pipeline
variants plus the fixture passing on GCC and Clang with actual nginx exercised.

## Process

The decisive experiment was running the original nginx configuration as UID 1000
inside the owned Ubuntu 24.04 container. Running it as root first left nginx alive
and did not reproduce the failure. The nonroot run immediately produced exit 1
and the complete diagnostic: `mkdir() "/var/lib/nginx/body" failed (13: Permission
denied)`. The package was `1.24.0-2ubuntu7.23`, on the image digest supplied in the
brief. This established an actual unwritable distro temporary path rather than
assuming the connection refusal meant insufficient startup delay.

I should have matched the CI process's privileges in the first experiment.
Next time, enumerate the executable, package defaults, effective UID and owned
directories before interpreting any successful startup. Root success is weak
evidence for a hosted test that normally runs without privileges.

Before adopting inherited listeners, I tested nginx's `NGINX` fd handoff with the
actual package as UID 1000 and received an HTTP response. The implementation
retains ownership through exec, closes the parent's listener, and requires a full
HTTP response rather than treating the inherited listening socket as readiness.
The separate observer connection leaves nginx accepting the pipeline client's
connection. The fixture and actual peer both demonstrated that transition.

## Inefficiency

The first container installation was ephemeral. I then installed the same bounded
package set in a retained owned container for nonroot and extraction experiments.
Starting with that retained container would have avoided duplicate preparation.
No host service installation or whole CI bootstrap was needed.

My first instruction read printed enough text to be truncated. Narrow section
reads would have preserved the useful constraints with less context noise. I also
used repeated short process polls while mutation runs were finishing; a longer
bounded collection call would have been clearer.

The first GCC pipeline pass did not exercise nginx because the extracted executable
was not yet on PATH. All final GCC and Clang runs explicitly used
`/tmp/vtr-m5-nginx-bin`, and output from the concurrent runs proved the nginx
branch ran. Establish that PATH before the first baseline in future.

Dependency checking cost 97 s before the phase tick. The final run stopped after
3 s solely on stale generated PLAN, as the brief anticipated; I did not regenerate
the lead-owned file or repeat discovery. The lead's postmerge deps passed in 96 s.
The final named tests took 0.7 s per pipeline variant, 2.9 s for seven fixtures,
and 0.2 s per existing server interop variant on both compilers.

## Rework

The lead found three weaknesses in my initial fixture evidence. A single
`recv(4096)` assumed a whole response; I replaced it with a bounded read through
EOF and added a peer that deliberately emits bytes separately. A child-written
PID file could be missing when a short readiness deadline expired; the parent now
records the actual Popen objects at acquisition. The first reaping assertion could
itself poll and reap, concealing a missing production wait; it now checks the
recorded terminal return code before waiting.

The fixture harness now owns unconditional bounded terminate/kill/wait cleanup,
independent of the production helper. That makes a mutant omitting successful
production cleanup safe to run. The stubborn peer prints confirmation after
installing its SIGTERM ignore handler, and its test requires both that diagnostic
and terminal `-SIGKILL`. Merely observing eventual process disappearance was not
enough to prove escalation.

I also fixed one 103-character Python line after lint rejected it, and corrected
an attempted direct invocation of the non-executable Python lint script to use
the interpreter. The lead changed my fixture CMake label from the pipeline client
build target to `build-nothing`: the fixture consumes no compiled binary. I had
used a real target to avoid the dangerous unlabeled default-build fallback, but
should have checked the existing explicit no-build metadata vocabulary.

## The work product

The implementation stays in the existing interop script, with an import-safe main
guard and a small context manager; the caller audit found no existing importers.
No C++ or runtime behavior changed. Five explicit temporary paths address the
observed package failure, while the inherited listener prevents concurrent port
ownership conflicts. Single-process nginx makes teardown ownership straightforward.

The initial tests were weaker than the implementation's lifecycle claim. The
review corrections improved the evidence substantially: parent-owned process
tracking, independent cleanup, fragmentation, and an observable escalation path
are appropriate here and worth retaining. Eight mutations were killed, including
restoring the old fixed half-second readiness sleep, fixed port, missing inherited
fd, missing temporary paths, missing diagnostics, delayed exit detection, omitted
kill, and omitted successful cleanup. The final branch selection reported eight
of eight killed, with zero invalid mutants.

Actual concurrent runs used a bounded wrapper barrier before exec so that both
variants held their inherited listeners simultaneously. Both GCC variants and
both Clang variants reported all 60 nginx requests and responses and exited 0;
distinct port numbers alone without that overlap would have been weaker evidence.
The barrier remains scratch evidence, while the retained fixture tests cover
simultaneously live owned listeners deterministically.

## Scripts and tools

Repeated commands inspected nginx versions, copied the executable, reproduced the
original configuration under UID 1000, and exercised the fixed helper. A small
external-peer diagnostic command accepting image, package, UID and script could
report identity, exit status and complete logs in one bounded run. It should avoid
installing host services and keep package preparation separate from diagnosis.

The concurrency scratch runner launches the two actual registered script variants
with a pre-exec barrier, records each inherited port, checks exit status and
requires nginx evidence in stdout. If more peer lifecycle work needs this proof,
promote that mechanism into a narrowly owned test tool with explicit executable
paths and compiler presets, rather than relying on repeated parallel passes.

## Instructions

The brief's direction, "Startup failure, port ownership, readiness and concurrent
variants are hypotheses to establish, not assumed cause," was useful: it prevented
a sleep increase from becoming the supposed fix. Its request to use an owned
container also made the privilege-dependent failure reproducible without changing
host services.

The worker rule says, "A named test alone does not guarantee a narrow build."
I followed the intent but missed the explicit `build-nothing` option for the new
fixture. The instructions should name that vocabulary where they discuss script
test metadata. The independent cleanup and parent-owned PID requirements were
not made concrete until lead review; the general ownership rules alone did not
prevent my weaker initial oracle.

## Recommendations

- **Agent:** For external-peer startup failures, require an initial identity table
  covering effective UID, executable/package version and writable state paths.
- **Rule:** Document `build-nothing` alongside script-test metadata and default-target
  fallback checks.
- **Rule:** Lifecycle oracles should retain parent-acquired Popen objects, assert
  terminal state without performing the missing cleanup, and independently clean
  up broken mutants.
- **Agent:** Require an observable handshake before claiming a signal handler or
  other adverse subprocess behavior was exercised.
- **Script:** Consider a bounded peer identity/startup diagnostic tool and a reusable
  pre-exec overlap barrier only when another concrete caller needs them.

These recommendations are observations only; none was implemented in this review.

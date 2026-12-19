# Native UEFI events coverage self-review

Date: 2026-12-19. Task: M5, phase 12g's coroutine-handler coverage under
the NTP showcase item. Branch: `codex/m5-uefi-events`. Implementation:
`fa4081db`; premerge correction: `96ad233e`; lead merge: `80e5e8c0`.
There were no merge conflicts or lead code fixes. Main was merged through
`eabbb4e5` before this review, including the generated PLAN refresh
`a0fe79a1` and the lead's showcase test paragraph.

The lead reported postmerge deps passing in 96 s, x86's named build passing
in 26.5 s (4 steps) and native events test in 11.3 s, and AArch64's build
passing in 28.2 s (9 steps) and native events test in 17.0 s. The earlier
full outer passed in 508 s before this feature; current outer status still
has the separate trace-name output-cache defect. This review claims no
current full outer pass, push or milestone closure.

Checking windows were separate: initial work, 09:49:13 to 10:00:58 UTC;
premerge correction, 10:01:42 to 10:04:47 UTC. Neither is an outer-tier
timing or a quiet-machine performance measurement.

## Process

The existing caller was suitable: `events_app.cpp` already selected an
awaited plain HTTP fetch, an awaited throw, event streams, logging and
given TLS credentials without NTP. Enabling UEFI in its existing target
exercised the real native factory without adding an API or weakening the
no-fetch selector. The 16-case twin and Linux events test passed before
the first new image boot. Both native architectures then built and booted.

I should have read the host clock contract before defining Date acceptance.
I initially assumed the Linux no-NTP realtime Date contract also applied
to UEFI. `platforms/web-host/README.md` explicitly says otherwise: UEFI
and simulation have no Date source without NTP. I reported the missing
header as a possible runtime defect too early. Reading `clock_for` and
the existing contract, and the lead's confirmation, corrected the test
without changing runtime code. The native check now requires Date absent
on both incoming schemes, while the outgoing fetch's copied Date body
is checked independently against the upstream's recorded value.

## Inefficiency

The first combined instruction-file read was oversized and truncated.
Narrow reads would have kept the relevant rules visible with less noise.
The first boot also spent 51.1 s waiting for a Linux-shaped readiness
pattern that the UEFI host never prints. Reading the print site first
would have avoided that boot's wasted wait.

Repeated short polls of mutation jobs produced many empty tool results.
The mutation tool's baseline, compile and final summaries supplied the
needed evidence; longer bounded waits or completion notices would have
been sufficient. Repeating the three selected mutations after merging
main and after changing their oracle was justified. Repeating unrelated
hosted suites after the Python-only correction was unnecessary and was
explicitly avoided in the correction brief.

## Rework

The readiness mismatch was reproduced offline with the actual UEFI
`ready: serving HTTP on ...` text before another boot. It was a harness
error, not a guest networking defect. The unsupported Date assumption
was resolved by the documented host boundary before the next native run.

The substantive premerge finding was the missing same-connection proof.
The initial test called `hello.get()` for the throw and subsequent fetch;
that helper creates and closes a connection each time. It proved server
liveness but not connection recovery. Commit `96ad233e` uses a persistent
`HTTPConnection`, consumes the 500 body completely, disables `auto_open`,
and asserts socket identity after the 500 and successful fetched-Date
response. It then makes a successful request on a new connection too.
The four successful fetch log records remain the expected total.

The corrected oracle passed natively in 12.4 s on x86 and 16.6 s on
AArch64. All three selected mutations were killed again, and the restored
x86 image was rebuilt. No runtime or public API repair was needed.

## The work product

The dedicated harness stays separate from the large showcase harness.
It samples the program's native coroutine wiring through real DHCP-selected
DNS and a real HTTP upstream, exact Date copying, a logged awaited throw,
upstream refusal and NXDOMAIN producing 502, recovery, ordered finite
ticks, repeated live-log client closure and incoming credentialed TLS.
Ten live-log opens/closes exceed the program's connection budget and
exercise slot reclamation. Socket operations and console waits are bounded;
the harness closes its persistent connection and stops its guest, upstream
and DNS processes in cleanup.

These checks do not establish every event-stream backpressure or every
in-flight fetch cancellation state. Existing twin coverage remains useful;
native sampling does not replace it. Outgoing HTTPS fetch remains an
explicit open plan child. No NTP option was added to hide the clock boundary.

The older `hello_qemu_test.check_fail()` also reuses an `HTTPConnection`
object without checking its socket. Python can silently reconnect after a
`Connection: close` response, so that existing test can mask lost connection
continuity while still claiming same-connection recovery. This is a test
gap, not evidence that the current server closes incorrectly. It was not
changed in this task.

## Scripts and tools

The harness reused `hello_qemu_test` boot, request and live-log helpers,
`link_local_qemu_test` console waits, the real netns/QEMU lab, and
`events_linux_test.Upstream`. The only shared helper change records the
Date that `BaseHTTPRequestHandler` actually emits. Both Linux variants
still pass, so the helper's existing callers retain their behavior.

Three native-specific mutations remove factory DNS reporting, remove the
selected route's DNS hook, and substitute the fetched Date body. Each
compiled, each baseline passed, and each mutant was killed, including the
post-correction run. Existing survivors were inspected rather than changed
mechanically. In particular, the simulated zero-server mutant still cannot
be distinguished by a native test that always has a DNS-bearing lease;
its honest survivor explanation remains intact.

Selected-image footprint checks on both architectures require the native
fetch factory and credentialed HTTPS server and forbid the self-signed
issuer and DER writer. These are symbol-presence/absence checks, not byte
comparisons or proof of all feature costs. Runtime and shared headers did
not change, so no opt-out footprint diff or showcase remeasurement was
needed. Source checks, Python lint, release/lint gate steps and the hosted
events suites on GCC and Clang passed. No new generic tool was necessary.

## Instructions

The instruction to preserve the host's Date contract needed a concrete
contract lookup before the first assertion. The standing read-before-call
rule also applies to test helpers: knowing that `hello.get()` opens a new
connection should have prevented the lifecycle coverage overclaim.

The generated PLAN handoff worked as specified. Worker deps failed only
on stale generated `PLAN.md`; docs-check had zero problems and indexes
passed. The worker left generation to the lead, which refreshed PLAN after
merge and obtained the full postmerge deps pass. The separate output-cache
finding remains the next worker's task. No worktree cleanup or self-review was done
before the lead explicitly resumed this worker.

## Recommendations

- **test:** Strengthen the existing `hello_qemu_test.check_fail()` with
  socket identity and disabled automatic reconnect before claiming TCP
  continuity. Keep the separate new-connection liveness assertion.
- **agent:** Define connection-reuse acceptance in terms of the socket,
  not the client wrapper object; inspect helper ownership before reuse.
- **prompt:** Cite `platforms/web-host/README.md`'s no-NTP Date distinction
  when assigning clockless native coverage. No runtime change is implied
  by the difference from Linux.
- **agent:** Use the existing mutation selection and completion summaries;
  avoid repeated empty short polls. No additional polling script is needed.

# M5 host HTTPS failure investigation

Scope: ordinary functional TLS 1.3 and HTTP interoperability for the three retained
CI failures. No cryptanalytic work or changes to security guarantees.

Registered callers: hello_web_linux and hello_web_mdns_linux_conflict run hello.cpp
through linux_host::secure_server, with H2 and self-signed identity. The M1
m1_linux_sockets_https registration builds linux_sockets.cpp as web_app_linux_tls;
its listener is uring::legacy::tcp_listener and its credentials are loaded files.
Both use web_host::https_server and its accept_tls/run_tls implementation.

Ownership transitions: accept owns a stream; admission reserves the shared budget;
take_slot obtains arena memory; run_tls constructs a server and stream state inside
that slot. The server copies the signer and borrows the persistent certificate chain.
A deadline bounds handshake; successful connections serve H1 or negotiated H2.
Close then quiesce precede state/connection destruction, slot return and budget release.
Trace the selected Linux listener and TLS stream's buffer transitions next.

Initial evidence: retained GCC and Clang hello failures follow successful HTTPS
requests and report Python unexpected EOF. M1 has one failed handshake, no admission
or slot refusals, peak eight TLS connections, and zero slots at shutdown. The mDNS
failure follows successful rename and leaf verification and reports peer alert 50.
These observations do not establish a common cause. Current main includes a later
trace-lifetime correction; a warm pass does not establish causality.

- [ ] Extract bounded failing testcase artifacts with source/run provenance.
- [ ] Trace actual listener, stream, buffers and credential lifetime; compare client
  contracts and selected curl/Python/OpenSSL versions.
- [ ] Establish deterministic stream/simulation reproduction or bounded diagnostic
  instrumentation distinguishing admission, transport, framing and peer failure.
- [ ] Correct proven cause(s), preserving certificate, route, request, concurrency,
  TLS 1.3 and H2 assertions; regression must fail on unfixed behavior.
- [ ] Run named integration tests and touched-component compiler, sanitizer, mutation,
  gate and footprint checks required by the brief, recording exact outcomes and gaps.

Acceptance: explain all three failures using reproduced stage evidence and valid
oracles. No retries, sleeps, concurrency reductions, disabled checks or raised limits.
Remove this scratch plan once durable evidence is recorded. PLAN.md belongs to lead.

## Initial diagnostic delivery evidence (partial, 2026-12-19)

The initial baseline 0a9ea4e5 still fails M1 in CI run 50525998561 (retained artifact
17325461410); therefore the later trace-lifetime fix does not close this task.
Local selected curl is /usr/bin/curl 8.5.0, HTTP2 enabled, OpenSSL 3.0.13;
CMake selects /usr/bin/python3.12 (3.12.3, ssl OpenSSL 3.0.13) and g++-14.
Cloud tool versions are recorded below from that run's setup output.

Unchanged registered GCC tests passed: hello_web_linux 8.7 s, M1 HTTPS 20.6 s,
mDNS conflict 9.8 s. Five further exact M1 attempts passed in 20.5, 20.5, 20.5,
20.5 and 20.6 s. No cause is inferred from these passes.

Private-netns scratch diagnostics against the actual hello_web binary passed 1000
fresh verified TLS 1.3 GETs sequentially, 800 at concurrency eight, and 100 mixed
batches of eight HTTP plus eight TLS 1.3 curl processes. No explicit SSL sessions
were supplied; curl processes are fresh. Artifacts are local build/handshake-server.out
and build/handshake-server.err, overwritten by each scratch experiment. These are
bounded reproduction attempts, not permanent regression tests or closure evidence.

Both actual listener aliases and the stream pump are traced. The pump borrows slot
buffers through terminal writes; run_tls closes and quiesces before slot release.
No lifetime defect is established. No crypto algorithms or security checks changed.

Diagnostic-only source change records get()'s operation stage and prints remaining
bounded server stderr after an early hello failure: retained CI stdout discarded
that pipe, losing the server's handshake-failure report. All request assertions stay.
The changed scenario passes GCC 8.6 s and Clang 8.5 s. A controlled transport fixture
accepting ClientHello then closing produces the expected TLS handshake stage plus
Python UNEXPECTED_EOF error; it does not reproduce the spontaneous CI defect.
Python lint, byte-compilation, diff whitespace and docs-check pass. No runtime fix
has been proposed. A detached owned baseline at 4edce413 was configured and hello_web
built (80 steps, 2.9 s); no source edits or tests there, and no baseline causal claim.

ASan+UBSan registered scenarios pass: hello 9.1 s, M1 HTTPS 20.5 s, mDNS conflict
9.6 s (84-step named build 65.1 s). Current-main artifact 17325461410 is retained
at /tmp/vtr-m5-0a-gcc-diagnostics.zip: lead extracted M1 3.58467 s, seven completed
handshakes and three failures, peak eight and zero refusals. Cloud setup records
/usr/bin/curl 8.5.0 with OpenSSL 3.0.13 and HTTP2, and CMake Python 3.12.3 at
/usr/bin/python3.12, matching local version numbers; kernel equivalence is not claimed.
The failure counters are observations at shutdown: after the first client failure,
harness cleanup can cancel other pending handshakes, so three counted failures do not
establish three independent spontaneous defects.

Second diagnostic unit: verbose curl stderr is captured to files per concurrent client,
separately from response stdout; failed-client tail (4000 bytes) is copied into retained
CTest output. All sixteen response checks remain; all owned children are reaped in a
finally block. Five pure Python fixtures force TLS failure, oversized diagnostics and
failed stdout contracts. The new test's inspected GCC plan is zero build steps.
Seven diagnostic mutations (indices 0 through 6) were killed with --since main in
examples/web-app/tests/host_https_diagnostics_mutations.json; the final dependency
check passed 155 specs, 5457 entries. This verifies diagnostics only; no spontaneous failure or
runtime correction has been established, and all three original cases remain open.

Diagnostic unit validation: registered host_https_diagnostics passes GCC, Clang and
ASan+UBSan in 0.4 s each; M1 HTTPS with file-backed client diagnostics passes GCC
20.4 s, Clang 20.5 s and ASan+UBSan 20.5 s. Inspected plans: fixture build-nothing,
M1 only web_app_linux_tls (Clang two build steps, ASan/GCC up to date).
Existing composition mutation branch selections are empty (M1 0/43, hello 0/384);
the new diagnostic spec's closing --since main selection is 0-6, all killed.
No library or image-linked code changed; footprint, native boots, TSan, performance
measurements and full gates are not claimed for this diagnostics-only delivery.
Main 0a9ea4e5 remains an ancestor. No decision record, copied implementation or shared
registry/index changes; only the two composition READMEs and test registration changed.
The original causal investigation and its broader verification obligations remain open.

Final diagnostics-only dependency stage passes in 96 s: documentation, indexes, plan,
decision and compliance case scans; 1208 tool tests (75.371 s); check-deps 120 libraries,
zero errors. Existing tool ResourceWarnings and 21 held build-target labels remain in
build/ci-logs/deps.log. Python lint, byte compilation and whitespace checks pass.
No PLAN.md regeneration or changes were needed; no full outer/last-line run was launched.

## Resumed investigation at 2fe7630b (2026-12-19)

Merged main and read the updated worker rules, validation anchor and non-normative
session holds. Those two optional invocations remain held; no global filter changes.
Artifact 17327058086, /tmp/vtr-m5-bcb-checks-diagnostics.zip, independently confirms
the Clang M1 failure at bcb663a0: 3.91522 s, curl 12 connected and sent ClientHello
(512 bytes), then SSL_ERROR_SYSCALL without a shown incoming TLS flight. Shutdown
reports eight handshakes, two failures, peak six, zero refusals and zero held slots.
Cleanup cancellations remain a possible contributor to those counters.

One bounded registered Clang M1 run at resumed main passed 20.5 s after a one-step
build (2.3 s). Its separately inspected plan selected only web_app_linux_tls.
Local load before execution was 0.28/0.54/0.61, unlike the retained failing CI run's
4.20/2.66/1.10; this is not a matching-load reproduction or a causal pass.

Next evidence boundary: run_tls discards the caught failure code, and M1 selects
no_reports. Client pre-flight EOF cannot distinguish a transport failure, cancellation
or an internal TLS failure without server evidence before cleanup. Investigate a
compile-time-selected reason callback, preserving zero opt-out cost, that records only
the public failure code and whether shutdown had already been requested. A forced
transport/cancellation fixture must prove the report occurs before cleanup and preserves
existing failures. This would be additional instrumentation, not a runtime correction.
Do not launch further pass-count stress before resolving this observation gap.

The selected callback now records errc, stopping, alert presence/value and peer origin
before cleanup, with a compile-time noexcept requirement. Linux web_app_linux_tls is
the selected demo target (not a separate test-only variant). Its reporter uses
log-linux's nonblocking fd_out and emits at most eight reason lines; unselected report
types have no new runtime work, fields or locals.

Independent current-main footprint comparisons: x86 ordinary hello HTTPS has all sections
+0 and 2400 identical symbol names; plaintext hello_minimal +0 and 841 identical names.
AArch ordinary HTTPS +0 and 2424 identical names; plaintext +0 and 852 identical names.
Raw nm confirms 22 https_server, two run_tls and two accept_tls symbol occurrences in
each ordinary HTTPS image (oversized template names need raw, not demangled matching).
These comparisons preceded a compile-time-only static_assert refactor; final confirmation
remains due before broad validation.

Selected Linux M1 GCC: text 376028 -> 379932 (+3904), rodata 41872 -> 42064 (+192),
data 4584 unchanged, bss 952 -> 984 (+32). Clang: text 421915 -> 423851 (+1936),
rodata 39552 -> 39824 (+272), data 3288 -> 3496 (+208), bss 817 -> 865 (+48).
Costs include the bounded reporter, nonblocking fd_out and its line/drop formatting.
Many function symbol names change with Reports' type; section deltas are authoritative.
- [ ] Selected diagnostic byte regression remains open: GCC text +3904, rodata +192,
  bss +32 bytes; Clang text +1936, rodata +272, data +208, bss +48 bytes. No existing
  footprint budget was raised. Plaintext and ordinary HTTPS image opt-outs remain +0.

First deterministic GCC execution passes: seven real-host-path cases (0.1 s), retained
carrier (0.2 s) and throwing-hook refusal (1.2 s). The carrier checks EOF, I/O failure,
deadline and shutdown cancellation, peer decode_error and local unexpected_message
metadata before close; ten failed connections produce only eight reason lines.
Slots and budget return to zero. Initial fixture builds exposed missing telemetry in
its explicit dependencies and the need to give the host a legacy stream listener;
both were corrected. Both compilers build the selected M1 and initial fixture.
Final four image comparisons were repeated after the static_assert refactor and again
passed with the same sections and identical symbol counts. Selected runtime code has
not changed since those measurements.

Final reason fixtures now contain eight cases, including an I/O failure racing shutdown.
The converted transport throws at await_resume, returning its borrowed lease first.
The fixture reuses this composition's test_credentials.hpp and compiled_chain/key helpers;
a foreign TLS examples include was rejected by deps and removed. That initial deps run
failed in 99 s; the focused dependency suite then passed ten tests in 0.398 s. Full deps
rerun remains due. Limited web-host and web-app release/lint steps passed.

Named GCC/Clang validation passed respectively: eight reason cases 0.1/0.1 s, carrier
0.2/0.2 s, throwing refusal 1.1/2.1 s, prior diagnostics 0.4/0.4 s, M1 HTTPS 20.6/20.5 s,
hello Linux 8.7/8.7 s, mDNS conflict 9.6/9.7 s. Separate positive-success oracle passed
GCC 0.4 s: the actual M1 helper's eight HTTP plus eight verified HTTPS clients require
eight completed handshakes, zero handshake failures/held slots and no error report.
Its complete bounded fixture app log is retained, including on assertion failure.

Closing mutation ledger: examples/web-app/tests/host_https_reason_mutations.json,
--since main, indices 0-13, all fourteen killed; fourteen built, zero unbuilt/unchecked,
three baseline oracles with zero failures. Indices 0/1 remove throw/false reports;
2-8 change code, stopping, alert presence/value or origin; 9 changes the bound;
10/11 remove output or nonblocking selection; 12 admits a throwing hook; 13 reports
successful handshakes as errors. The first run killed thirteen but had an ambiguous
entry 0; its full call anchor was corrected before the complete successful rerun with
stable full-log oracles. Global spec check includes the staged new spec: 159 specs,
5486 entries, zero problems. Subsequent validation is recorded below; all original
causal obligations remain open.

## Completed intermediate validation (2026-12-19)

ASan+UBSan: named build eleven steps, 51.8 s; eight reason cases 0.1 s, carrier 0.2 s,
throwing refusal 2.0 s, positive success 0.4 s, prior diagnostics 0.4 s, M1 HTTPS 20.5 s,
hello Linux 8.9 s and mDNS conflict 9.5 s, all passed. TSan: named build 73 steps,
25.0 s; eight reason cases 0.1 s, carrier 0.2 s and actual M1 success 0.5 s, all passed.

Full gate web-host,web-app passed: lint/source/Python/spec checks; deps 103.9 s;
hello-web GCC 24 tests 13.9 s and Clang 24 tests 9.9 s; web-app GCC 177 tests 48.1 s,
Clang 177 tests 44.4 s and ASan 177 tests 140.8 s; web-host release 5.1 s. The longest
build was the scoped ASan web-app component build (89 steps, 225.2 s). Reported steps
total approximately fifteen minutes; no exact overall wall time was printed. The gate
explicitly skipped the portable/driver link probe; standalone builds are inapplicable
to these header-set/example compositions. No portable library source changed.

- [ ] Per-test validation duration gap: m1_sim_week functionally passed but exceeded
  the standing one-minute objective under ASan (96.63 s). Existing terminal gate logs
  show GCC 22.22 s and Clang 9.30 s for that same case. Paths are
  build/logs/linux-gcc-gate-web-app.log, build/logs/linux-clang-gate-web-app.log and
  build/logs/linux-asan-gate-web-app.log. The 140.8 s figure is the complete ASan batch,
  not this case. These are functional test durations in their existing batches, not
  isolated measurements or evidence of a regression. No workload, timeout, threshold
  or concurrency was changed; lead will assign the duration followup separately.

Actual native callers passed after host validation, each with a separately inspected
named-target plan: kvm-x86_64-1core built hello_web and web_app_uefi_test in 129 steps,
39.1 s, then hello_web_qemu 16.1 s and m1_uefi 21.9 s. Ordinary kvm-x86_64 built seven
steps in 11.5 s, then hello 17.2 s and M1 22.2 s. qemu-aarch64 built seven steps in
12.2 s, then hello 20.9 s and M1 26.9 s. All passed. The added Linux reporter is not
selected in those native callers. No MCU web-host caller exists in this composition;
unrelated MCU/library probes were not repeated.

Additional unselected ordinary HTTPS Linux GCC footprint confirmation passed: text
745241, rodata 102880, data 13584 and bss 16272 bytes, each unchanged from current main;
2829 identical symbol names, zero differences. Existing mutation selections close as
M1 composition branch 0/43, hello composition branch 0/384, prior diagnostic spec
--since main zero entries; the new reason spec --since main indices 0-13 all killed.
No library mutation source changed, no matrix or cited shared-header source changed,
and no tests were renamed or removed. No broad scanner or held invocation was run.

Reuse: the fixture uses this composition's test_credentials.hpp and credentials_check.hpp
helpers and the established log-linux output API; its fixed-clock value was adapted from
the TLS example. No certificate/key data or crypto implementation was copied into the
new source. No new decision record, registry entry or upkeep closure. Generated PLAN.md
and phase evidence remain lead-owned for the final no-jobs handoff.

## Resumed operation/connection probe (2026-12-19)

Merged main 391eb3e8 after the diagnostic review and fresh upkeep. All three causal
obligations remain open. Retained artifact /tmp/vtr-m5-02df-gcc-diagnostics.zip
(17332686752, source 02df375e, run 50544202294) adds the first public server reason:
connection reset, stopping false, no alert, while curl 14 reports ClientHello then
SSL_ERROR_SYSCALL. That category does not distinguish transport EOF, handshake
close_notify, ECONNRESET or EPIPE; the first reporter line alone does not identify
the failed curl's connection rather than cleanup of another client.

Selected path remains legacy TCP4 -> converted tcp_stream -> recv_ops/transfer_ops
or send_ops/finish_send. Their finish functions still have the raw completion result;
accept_ops retains the peer sockaddr, and fd_handle closes after canceling by operation
key. A debugger can observe these without changing a public interface or runtime code.
The existing GCC Debug binary has all four out-of-line symbols. A separately inspected
named m1_linux_sockets_https plan reported zero steps/web_app_linux_tls; relevant sources
are identical to merged aee31508. Binary SHA256 is
8ac4c67f6089bbc3c3a34066f0d22a81e1a7859591ee5ddf97271d386b957a9d.

One unchanged registered M1 invocation through a scratch GDB launcher produced 1210
bounded operation events and 746 textual TCP lines; no cap was reached. Raw recv/send,
accepted peer tuple and close ordering were recorded without reading transport buffers.
Curl strace logs independently retain getsockname tuples. The two warmup and all eight
concurrent TLS exchanges returned their verified responses: initial recv 517, first
server send 731/732, no early failure reproduced. Later intended silent-peer floods
produced EOF handshake errors. This does not explain the CI failure.

This first probe failed later because its restricted PATH omitted /usr/sbin/nft; the
actual tool exists there. It is not a passing registered test. The inferior exited
normally and all owned probe children were reaped. Original attempt artifacts remain
under build/host-causal-probe. Its textual tcpdump decoded public HTTP first lines;
subsequent capture is restricted to a 60-byte snapshot, avoiding application data.
GDB stops and curl strace perturb scheduling; starting load was 0.21/0.38/0.87.
Actual tools: /usr/bin/g++-14 14.2.0, /usr/bin/gdb 15.1, /usr/bin/strace 6.8,
/usr/bin/curl 8.5.0 with HTTP2/OpenSSL 3.0.13, /usr/bin/python3.12 3.12.3.
No kernel/CPU equivalence with CI is assumed. No source change, build, gate or mutation
was needed for this read-only observation boundary.

One corrected-PATH invocation used the unchanged registered scenario, four owned CPU
workers capped at thirty seconds, and a fifty-five-second outer watchdog. It passed in
22.67 s (retained start/terminal timestamps); load changed from 0.38/0.41/0.82 to
1.70/0.72/0.91. The load workers were terminated/reaped in finally, and the inferior
exited normally. No live probe processes remained. This is observation coverage, not
causal evidence or closure. Separate artifacts are in
build/host-causal-probe/loaded-attempt: 1951 operation events, 1479 TCP lines, curl
tuple logs and complete scenario output. Both event/capture caps were unhit.

This capture reports LINUX_SLL2, twenty bytes; IPv4 and TCP each require at least twenty
more bytes. The sixty-byte snapshot therefore retains no application payload. Output
has truncated TCP options and no HTTP/TLS decoder lines. The first public reason at
event 690 follows fd 10's zero-byte recv at event 689 and precedes its close at 691;
this occurs during the intended silent-peer flood. It validates exact-operation and
release-order observation on that known path, without explaining the spontaneous
early CI failure. No further pass-count runs are planned.

## Bounded TCP metadata delivery (source validation complete; causes open)

Commit 42d9b35a adds a Python test-harness collector and explicit --peers tcpdump
provisioning under existing decision 0008. It changes no C++ source, runtime API,
shared header, image, protocol assertion, concurrency, retry or functional timeout.
Two fixed-family collectors confirm actual SLL2 and snapshot 60/80 readiness through
stderr before diagnosed connections; file-backed output keeps application response
stdout separate. Curl write-out sends only public local/remote tuples to stderr.
Python records its tuple before TLS wrapping; pre-connect failure keeps its original
exception with tuple unknown. The actual M1 failure carrier retains primary-flow
control events separately from unrelated noise, plus readiness, cap, drop and truncation
provenance. Diagnostic startup/stop errors do not replace a primary functional failure.

Four deterministic collector fixtures pass, including graceful success, ignored SIGINT,
one-shot stop failure, raced kill with terminal reap, wrong profile/start failure and
bounded output. Eight host diagnostic cases pass, including actual m1.main primary
assertion despite failed collection, actual m1.fail carrier with an early RST followed
by three thousand unrelated controls, and actual mDNS pre-connect failure. The cold
installer fixture proves tcpdump is present only in the selected peer profile.
Local actual collector is /usr/bin/tcpdump 4.99.4, libpcap 1.10.4 with TPACKET_V3.

After separately inspected zero-step named plans, actual scenarios pass:

| preset | diagnostic fixtures | M1 HTTPS | hello Linux | mDNS conflict |
| --- | --- | --- | --- | --- |
| GCC | 0.5 s | 20.6 s | 8.7 s | 9.6 s |
| Clang | 0.5 s | 20.6 s | 8.6 s | 9.4 s |
| ASan+UBSan | 0.5 s | 20.6 s | 9.2 s | 9.5 s |

Logs are build/logs/linux-{gcc,clang,asan}-test-TEST.log for each named test. These
passes validate integration, not a causal correction. No original spontaneous failure
was reproduced. All three original obligations remain open, as do the prior selected
diagnostic costs and canonical ASan m1_sim_week duration item.

Initial check-spec at 42d9b35a passed 160 specs/5505 entries. Its --since main estimate
selected 196 entries: 127 hello composition and 17 M1 composition entries are unchanged
composition source, so the worker rule's composition-only --only branch selection is
zero of 384 and zero of 43 respectively. No library/runtime spec is selected. Required
initial closing scope was 52 entries: host diagnostics 0-12, reasons 0-13, collector 0-12,
cold prerequisites 1-4, GitHub tidy 5-6, ordinary peers 3, runner 20-24. Closing kills
initially passed all 52 selected entries. Per-spec ledgers (killed/built/unchecked,
baseline oracles with zero failures) were: diagnostics 13/13/0, one baseline;
collector 13/12/1, three; reasons 14/14/0, three; cold 4/0/4, two; tidy 2/0/2,
one; ordinary 1/0/1, one; runner 5/5/0, one. No invalid mutant or failed compile.
Unchecked entries are shell/CMake/workflow compile-pass limitations, not unchecked
oracle verdicts: each selected entry was killed. Logs are
build/logs/m5-tcp-{host-diagnostic,collector,reason,cold,tidy,ordinary,run}-mutations.log.

Before final deps, fixture-only ownership was tightened: the actual M1 driver fixture
routes its credential directory into its own TemporaryDirectory; independent child
cleanup tolerates the deliberately raced kill. Collector fixtures pass in 0.084 s.
After separately inspecting the four-step post-mutation GCC plan, rebuilding the actual
fixture and demo took 0.2 s; final reason oracles pass 0.1/0.2/1.2/0.4 s,
and diagnostic cases pass GCC 0.6 s, Clang 0.5 s, ASan+UBSan 0.5 s. Thus no GCC
mutant binary is reused for the final baseline. Diagnostic/collector mutation logs
above are historical until their final-fixture closing reruns; their actual oracles
changed only for fixture cleanup. Reason oracles and the other tool oracles are unchanged.
Final diagnostic rerun passed all thirteen kills on the owned-fixture state, with
thirteen built, zero unchecked/invalid, one baseline and zero baseline failures:
build/logs/m5-tcp-host-diagnostic-closing.log supersedes its historical mutation log.

The first deps passed in 108 s, then a missing IPv6 forced-flow oracle was corrected
in 71152ea1. The family-six fixture now emits IP6 controls, selects them through an
IPv6 socket tuple and asserts the primary early RST survives noise. The new unique
anchor mutant removes IPv6 endpoint recognition. All fourteen collector entries
0-13 are killed on the final fixture/spec state (thirteen built, one shell unchecked,
three baselines, zero baseline failures/invalid/failed compiles). Final log:
build/logs/m5-tcp-collector-final-ipv6.log; both previous thirteen-entry collector logs
are superseded. The actual production collector and all C++/reason oracles are unchanged.

The final closing scope is 53 kills: diagnostics 0-12, reasons 0-13, collector 0-13,
cold prerequisites 1-4, tidy 5-6, ordinary peers 3 and runner 20-24. Totals: 45 built,
eight compile-unchecked shell/CMake/workflow entries, zero invalid or failed compiles;
every selected oracle verdict is killed and all per-spec baselines pass. The other
per-spec closing ledgers above remain valid. No library/runtime mutation spec is selected.

Focused TSan's actual sixteen verified clients pass in 0.5 s after a separately
inspected two-step plan/build (0.2 s). Compliance passes in 2 s because existing matrices
cite m1_test.py (RFC 9110 rows 15/25, RFC 9112 row 6 and virtio 1.2 row 21). Final deps
on 71152ea1 passes in 109 s: 1217 tool tests in 86.443 s, 160 specs/5506 entries with
zero problems, 120 libraries with zero dependency errors. Logs:
build/ci-logs/deps.log and build/ci-logs/compliance.log. No C++/header/CMake file changed;
no new image/footprint gate was run for this Python-only unit. The restored GCC demo's
SHA256 still exactly matches the pre-unit value recorded above. Earlier selected byte
costs and the ASan week-duration gap remain open.

Process gap (this session, non-normative): runner mutations 20-24 automatically ran
their existing run_serve_uefi oracle before I separately read that test's plan. The
post-run inspection confirms zero steps, exact target web_app_uefi; its baseline passed
and all five mutants were killed. This late inspection does not meet the required order
and is not an exemption for future runs. No whole-tree build was launched.

All source jobs and owned probe processes are terminal. Phase evidence/generated PLAN
remain lead-owned after source merge. This closes only the metadata delivery: there is
no causal runtime correction, no reproduced spontaneous failure, and all three original
HTTPS obligations remain open. Keep this worktree, scratch record and baseline intact.

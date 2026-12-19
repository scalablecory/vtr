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

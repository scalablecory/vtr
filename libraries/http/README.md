# http

Status: not started (HTTP/1.1 server over io_uring sockets and native TCP in Phase 5, client in
Phase 7; HTTP/2 and HTTP/3 in Phase 11).

HTTP client and server, intended to stand on its own on conventional operating systems.
Incremental parsers with SIMD fast paths, a concept-based connection and request model,
zero-copy access to headers and bodies, explicit limits, and backpressure from application to
transport.

No mandatory dependency on this project's executor, TCP, TLS or QUIC; transports and runtimes
attach through adapters. Each protocol version is separately selectable, and a build that
omits one carries none of its code or state.

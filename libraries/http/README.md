# http

Status: experimental (0.1.0). HTTP/1.1 server; client in Phase 7; HTTP/2 and HTTP/3 in
Phase 11.

HTTP client and server, intended to stand on its own on conventional operating systems. The
library depends only on `core`, `coro`, `time`, `buffer`, `pools` and the `async-io`
concepts: no executor, TCP, `uring`, TLS or platform code.

- `vtr/http/parser.hpp` (`src/parser.cpp`): sans-I/O request head parser and chunked
  decoder. Linear in input under any segmentation; strict framing against smuggling (see
  the header comment); limits on head size, field count, body size, chunk extensions and
  trailers.
- `vtr/http/server.hpp`: `http::connection` and `serve_connection` generic over any
  `io::byte_stream` (the transport adapter concept: simulated streams, io_uring TCP, native
  TCP) and any `io::timer_service`; `http::serve` is the accept loop over any
  `io::stream_listener`, spawning through any `spawner` (an `exec::task_scope`, the
  executor). Keep-alive, pipelining, HEAD, `Expect: 100-continue`, absolute head and body
  deadlines (slow senders cannot extend them), idle timeout, graceful lingering close, and a
  connection cap.

## Ownership and lifetime
Each connection takes one buffer from `conn_pool` for its whole life (its capacity bounds
head plus body) and one from `resp_pool` per response. The handler sees the head and body
borrowed from the connection buffer for the duration of the call.

## Not yet
Streaming request and response bodies (bodies must fit the connection buffer), explicit
retain/detach/forward of borrowed views with retention budgets, trailers exposed to the
handler, SIMD scanning, a `Date` field (no wall clock on bare metal), the client.

## Verification
- `tests/http_test.cpp`: parser under every segmentation, a rejection table for framing
  ambiguities and malformed heads, chunked decoding, and the server over simulated streams
  (pipelining, chunked uploads in 3-byte segments, smuggling, slowloris 408, idle close,
  100-continue, 413 and 431).
- `fuzz/parser_fuzz.cpp`: libFuzzer target (`linux-fuzz` preset); the corpus replays as a
  test in other builds.
- `tests/interop_test.py` (`http_interop`): `examples/hello.cpp` on io_uring sockets
  against curl (chunked upload, connection reuse, HEAD), Python `http.client` and raw
  pipelining. The M1 web-app tests repeat this over the native stack on TAP.

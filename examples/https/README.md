# https

HTTPS: the `http` server and client, unchanged, over `tls::stream` (`tls-stream`) over
`uring::tcp_stream`, with the `tls` client and server underneath.

```sh
https --self-test
https serve --chain leaf.der --key-file leaf.raw [--connections N] [--tickets N]
https get PORT --anchor ca.der [--host server.test] [--path /]
```

`--self-test` serves on loopback in the same process with the examples' P-256 credentials
(`libraries/security/tls/examples/credentials.hpp`, at their fixed clock) and fetches
from it twice on one connection, the second request with a body, then sends close_notify
with its FIN; ctest runs it as `https_runs`. `serve` and `get` take a credential or an
anchor from files and use the wall clock; secrets come from getrandom(2). The private
key (`--key-file`: its 32 bytes, big-endian) is read unbuffered into a secret that is
wiped once the signer holds it; it is never taken on the command line, which any local
user can read in `/proc/PID/cmdline`.

The composition (`https_app.hpp`) is generic over the transport, its listener and the
timers. The server gives each accepted connection a slot of TLS memory (a fixed set: a
connection that finds none is closed), runs the handshake under a 10 s deadline, then
`http::serve_connection` over the TLS stream, and frees the slot once the stream's last
send has completed (`quiesce()`). The client runs the handshake, then `http::client`
over the stream.

`sim.cpp` (ctest `https_sim`, label `sim`) is the simulated twin: the same exchange
between two native-stack hosts in the simulator, on a clean link and over four seeds of
5% loss, 5% duplication and 300 us of jitter, with a 12,000-byte body; and with every
server slot taken, a connection closed at once and counted in `refused`.

`interop_test.py` (ctest `https_interop`; a skip without curl or OpenSSL 3): curl GETs
twice on one TLS 1.3 connection and POSTs 30,000 bytes to `https serve`; a client that
reads none of its answers holds the server after one Ctrl-C and not after a second; and
`https get` fetches openssl `s_server -www`'s page, with certificates made fresh for the
run.

Third-party suites against `https serve` (decision 0089; each a skip without its tool,
fetched by `tools/interop/fetch-tlsfuzzer.sh` and `fetch-testssl.sh`):
`tlsfuzzer_test.py` (ctests `https_tlsfuzzer_1` to `_3`, a third of the scripts each) runs tlsfuzzer's TLS 1.3 scripts through
`tlsfuzzer_run.py`, which gives their signature_algorithms lists our schemes, and fails
on any probe not listed with its reason; `--tickets N` has the server send N tickets per
handshake for its resumption scripts. `testssl_test.py` (ctests `https_testssl_1` and `_2`, half the checks each) runs
testssl.sh with the run's CA added and fails on any finding not OK, INFO or listed.

The explicit CI M5 scope substitutes `https_tlsfuzzer_1_m5` to `_3_m5` and
`https_testssl_2_m5` for their full counterparts. `validation_scope.py` preserves
partition order and ordinary invocations; the two deferred invocations are reported
as NOT RUN. Full scope retains the original tests and excludes these four variants.
See `tools/README.md` for scope selection and separate evidence storage.

HTTP/2 over TLS (RFC 9113 3.2): `https_h2` is the same program built with `HTTPS_H2`
(`https_h2.hpp`). Its server offers "h2" and "http/1.1" by ALPN (RFC 7301) and serves a
connection that chose "h2" with `http2::serve_connection`, any other with HTTP/1.1;
`https_app::serve`'s H2 parameter selects this at compile time. Its self test
(`https_h2_runs`) also fetches over HTTP/2, both requests as streams of one connection;
`https_h2_sim` is its simulated twin. A second Ctrl-C ends its connections of HTTP/2 at
once too. `h2_interop_test.py` (ctest `https_h2_interop`; a skip without curl with HTTP2,
OpenSSL or the pinned h2spec 2.6.0): curl `--http2` gets HTTP/2 (three requests on one
connection, a POST), curl `--http1.1` gets HTTP/1.1 from the same server, and h2spec `-t`
passes all 146 tests (`serve` gets `--streams 100` for it, the most requests at once:
without the option none is announced). h2spec's Go TLS client offers TLS 1.2 at most and
the server speaks only 1.3, so h2spec connects through a relay in the script (TLS 1.2 to
h2spec, TLS 1.3 with ALPN h2 to the server) that copies the bytes, gathering up to 16000
of them over 5 ms before each write (so the server's records do not follow h2spec's
writes). What the h2spec run proves (review P11T-9): h2spec's frames reach the server's
HTTP/2 through its TLS 1.3 stream, every relayed connection negotiated "h2" by ALPN at the
server, the relay saw no TLS error on the server's side, and the server, sent SIGTERM at
the end, exits 0 with no failed handshake and no TLS alert sent or received (`serve`'s
last line: `alerts_sent=0 alerts_received=0`). It is evidence for the HTTP/2 layer behind
TLS 1.3, not for TLS conformance (the relay's Python TLS is the server's only peer there).

Buffers: HTTP/1.1 and HTTP/2 take their buffers from one connection pool and one response
pool, as the web hosts' servers do (`platforms/web-host`). `https.cpp` sizes the
connection pool from its slot count, so every slot that takes a connection has its
buffer, plus spare buffers in the HTTP/2 build: an HTTP/2 connection takes one for input,
one for output while it writes, and one per request body it holds (at most http2's
`max_request_buffers`); when none is free, its connection closes or its stream is
refused at once (decision 0124). Its response pool has two buffers per slot for HTTP/1.1, and as many as
one HTTP/2 connection's streams in the HTTP/2 build. An uploading connection that holds
all the bodies it may still leaves a new one its buffers (`https_h2_sim` "a connection
holding request bodies leaves a new connection its buffers"). The mutations that prove
these tests are in `tests/mutations.json`; one, the HTTP/2 build's spare buffers set to
none, survives by design: a dry pool is a wait, not a failure, and only the twin holds
the sizing claim.

Why this is not `web_host::https_server`: this example is the libraries composed by hand
(`http`, `http2`, `tls`, `tls-stream` and `uring`, no `web` or `web-host`), and the
server the third-party suites above run against. They need what `https_server` does not
have: session tickets (`--tickets`, for tlsfuzzer's resumption scripts), a slot count of
its own (`--connections` and the HTTP/2 build's 16 slots for h2spec), no plain listener
beside the TLS one, and the TLS client (`https get`, the self test and the twin's client).

Pay-for-use: `https_footprint_plaintext` checks that the plaintext HTTP example
(`hosted_http_client`, the same HTTP library on the same transport) links nothing of
`vtr::tls`, `vtr::x509` or the DRBG, and `https_footprint_tls` that this one does;
`https_footprint_no_h2` that the HTTP/1.1 build links nothing of `vtr::http2` or HPACK.

# https

HTTPS: the `http` server and client, unchanged, over `tls::stream` (`tls-stream`) over
`uring::tcp_stream`, with the `tls` client and server underneath.

```sh
https --self-test
https serve --chain leaf.der --key-file leaf.raw [--connections N]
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
5% loss, 5% duplication and 300 us of jitter, with a 12,000-byte body.

`interop_test.py` (ctest `https_interop`; a skip without curl or OpenSSL 3): curl GETs
twice on one TLS 1.3 connection and POSTs 30,000 bytes to `https serve`, and `https get`
fetches openssl `s_server -www`'s page, with certificates made fresh for the run.

Pay-for-use: `https_footprint_plaintext` checks that the plaintext HTTP example
(`hosted_http_client`, the same HTTP library on the same transport) links nothing of
`vtr::tls`, `vtr::x509` or the DRBG, and `https_footprint_tls` that this one does.

# tls-connect

Status: experimental (0.1.0). Decision 0261 (D).

Names: target `vtr::tls-connect`, include `<vtr/tls/...>`, namespace `vtr::tls`.

A secure connection to a server by its name, for a program that speaks a protocol of its
own, or one that vtr has no library for. One call looks the name up, connects, shakes
hands and checks who answers, and gives an `io::byte_stream` that owns all its memory. It
is for clients. A server, or a program that places each buffer itself, uses `tls-stream`.

[USAGE.md](USAGE.md) shows it in use.

- `tls::connect(net, host, port)`: by name, with the authorities and the time of the
  network's system, or those that the options name.
- `tls::over(net, stream, name)`: over a connection that is open already.
- One time limit for all of it, and a token that stops it at each step.
- A text for each reason to refuse a server: expired, not yet valid, for another name,
  from nobody that is trusted, distrusted by the system. There is no option that turns the
  check off.
- For a device that made its own certificate, `exactly`: that one certificate, and no
  other, named by its bytes or by its SHA-256 fingerprint as a person reads it.
- A list that comes from a system also says whom the system distrusts, and finds an
  authority that it did not show (`x509::system_trust`; today `x509-windows`).
- AES runs on the processor's own instructions where the network says that it has them
  (`net.crypto_features()`), and in portable code, some hundred times slower, elsewhere.

API: `vtr/tls/connect.hpp` (`connect`, `over`, `connect_options`, `trust`,
`time_source`), `vtr/tls/exact_certificate.hpp` (`exact_certificate`),
`vtr/tls/connect_error.hpp` (`connect_error`), `vtr/tls/secure_stream.hpp`
(`secure_stream`).

Examples: `examples/mail_hello.cpp` (what a mail server is), `examples/lamp_app_test.cpp`
(the options, and testing a program that uses it).

Untrusted input: none of its own (records, handshake and certificates are parsed by `tls` and `x509`, fuzzed there)
Footprint gate: `tls-connect_footprint`

## Files

- `include/vtr/tls/connect.hpp`: the calls and their options.
- `include/vtr/tls/exact_certificate.hpp`: the one certificate that `exactly` names.
- `include/vtr/tls/connect_error.hpp`: why there is no secure connection.
- `include/vtr/tls/secure_stream.hpp`: the stream.
- `include/vtr/tls/detail/connect_steps.hpp`: finding, connecting, shaking hands.
- `include/vtr/tls/detail/secure_block.hpp`: what one connection consists of, and how it
  ends.
- `include/vtr/tls/testing/secure_peer.hpp`: a server's end, for tests.
- `include/vtr/tls/testing/test_credentials.hpp`: a certificate, its authority and a clock,
  for tests.

## Ownership, cancellation, allocation

A `secure_stream` owns one block of pages with the transport, the keys, the buffers and
the frames that its end needs. Moving it moves a pointer. When it goes it hangs up. A send
that the system still has ends by itself within a second, and the block goes back then,
wiped; the network has to outlive that, as `net::run` sees to. A read that the system
still has, since its task was destroyed, keeps the block too, the received bytes in it
until then and all else wiped at once.

No certificate is accepted while the clock shows a time before 2025, when vtr did not
exist: such a clock was never set, and an old certificate would be good to it.

A token that is given to `connect` or `over` stops them at every step, and they give an
empty `std::optional`. Reads and writes take one too, as `tls-stream` has them.

### Errors

`connect` throws `net::connect_error` until there is a connection and `tls::connect_error`
after it; the headers list the kinds. There is then no stream, and the connection is
closed. A read or write throws what `tls::stream` throws; a server that hangs up without a
goodbye is `connection_reset`. `close`, `abort` and the destructor throw nothing.

## Limits and frames

59,184 bytes for each connection on a 64-bit machine, which are 64 KiB of pages: a record
in, a record out, 4 KiB for small writes and 16 KiB for messages of the handshake.

## Known hazards

- **The network outlives a stream by a second.** A program that has a loop of its own, and
  not `net::run`, turns it until its timers are gone.
- **Windows is asked on the loop's thread.** For a server that no authority of the list
  vouches for, while nothing is wrong with the server's own certificate,
  that takes up to about 65 ms the first time in a program and 1 to 4 ms later, in which
  nothing else on the loop goes on. A hostile server gets one such question for each
  connection.

## Not supported

- Servers, client certificates, TLS 1.2, resuming a session.
- An authority that Windows would have to fetch. Nobody asks Microsoft.
- An authority with an RSA key of less than 2048 bits: a server under it is refused, also
  when the authority is in the list. Windows still has such roots.

## Verification

- `tls_connect_test` (30 cases), against servers on the loopback interface: a word there
  and back; ALPN; one cipher and key exchange alone; what the ciphers hear of the
  processor; until when the server's certificate
  is good; a certificate out of its dates, for another name, from nobody, a device's own,
  one that a system distrusts; `exactly`, with the right one and each wrong one, by its
  bytes and by its fingerprint; one whose authority only the system knows, or is in the
  list expired, with another key, with a date or with a key that is too small; a clock
  that was never set; each thing that a server can do wrong; what a bare network lacks; a
  stop and the time limit at each step, and whose fault that was; streams that go while
  they send, and behind a goodbye that nobody takes.
- `tls_connect_memory_test` (3 cases): no memory left; a block that is wiped; one that
  stays while the system reads into it.
- `mail_hello_runs`, against servers of Python and OpenSSL; `lamp_app_test_runs`.
- Mutations: `tests/mutations.json`.

## Benchmarks

`tls_connect_bench` on an AMD Ryzen 9 5950X under WSL2 (2026-12-26, linux-clang,
`tools/bench/collect.py --runs 3`, under the measurement lock, 1-minute load 0.66): a
connection and its goodbye, both ends in one thread, take 1.80 ms.

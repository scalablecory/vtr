# ntp

Status: experimental (0.1.0).

SNTP (RFC 4330 behaviour over the NTPv4 wire format of RFC 5905) in `vtr/ntp/ntp.hpp`,
which includes `packet.hpp` (timestamps, the header codec), `client.hpp` and
`server.hpp` (a composition may include only the one it needs):
the 48-byte header codec, a client and a server, generic over any `io::datagram_socket`,
any `io::timer_service` and a TAI clock the composition provides (`tai_now()`). Time is
`timebase`'s (decision 0032): TAI as an exact Q64.64 `timebase::instant`, converted to NTP's
UTC timestamps through a `timebase::leap_table` (an inserted second repeats 23:59:59), the
era of a received timestamp resolved by `timebase::unwrap` about the client's own clock,
offsets and delays exact durations. The formats are built here from timebase's generic
pieces (`to_binary_fixed<32>` and `<16>`), as the `ntp-math` branch arranged.

- **Client** (`ntp::client`): `query(server)` sends a request whose transmit timestamp is a
  random nonce (`client_config::seed`, no default) and accepts only a mode-4 reply from
  that server echoing it; replies are judged sans I/O by `judge_reply` (RFC 4330 5: kiss-
  o'-death codes, leap 3 or stratum 16 as unsynchronized, zero or backwards timestamps,
  root delay or dispersion of 16 s or more refused; a timestamp in the last second of a
  day that announces an inserted second, which may be 23:59:60 sent as 23:59:59, is
  dropped and asked again). Up to `attempts` tries of `timeout`, each deadline armed
  before its request is sent (when it cannot be, the query ends with `no_timer`).
  `run(server, on_sample, ctx, stop)` polls every `poll_interval`, never under 15 s (RFC
  4330 10); RATE doubles the interval up to `max_poll_interval` for good; a query with no
  reply, or another kiss, doubles it until the next reply (RFC 4330 10.2 and 8); DENY and
  RSTR end it, and so does a pause that cannot be timed (`no_timer`) rather than polling
  early. `run_named(name, ...)` does the same for a server given by name: `name.resolve()`
  (`dns::named_endpoint` over the `dns` resolver, or any source with the same shape) is
  asked again only once its answer's TTL has ended (RFC 4330 10.6, 10.7), so a changed
  address is followed; a failed first lookup backs off like a silent server, a later one
  keeps the last address. Requirement matrix: `research/protocols/compliance/rfc4330.md`. The
  client never sets a clock: it reports `sample`s (offset, delay, the server's time,
  stratum, leap indicator).
- **Server** (`ntp::server` on a socket; its sans-I/O core `ntp::responder`): answers
  mode-3 requests of versions 1 to 4 from a nonzero port, in the client's version, with
  the clock's `server_status` (unsynchronized: leap 3, stratum 16; synchronized: the
  leap indicator from the leap table, a second inserted or deleted at the end of today).
  Per-client rate limiting (GCRA: `min_interval` on average, bursts of `burst`) in a table
  of `Clients` slots direct-mapped by a keyed hash of the address (`server_config::seed`,
  no default); a client over its limit gets one RATE kiss per `kiss_interval` and is
  otherwise not answered, so the server cannot amplify.

Example: `examples/ntp_example.cpp` (one exchange without a network: a request, a server's reply, the client's offset and delay). `examples/sntp-tool` (top level) queries and serves on io_uring.

Untrusted input: NTP packets from servers and clients, fuzzed by its own target (`ntp_packet_fuzz`)
Footprint gate: `ntp_footprint`

## Not supported
Full NTP (phase 13): clock filtering, selection and discipline, symmetric and broadcast
modes, NTS and MACs (extension fields and MACs are ignored), the server's own
synchronization (its `server_status` comes from the composition), IPv6 endpoints in a
composition (the code is generic over `io::endpoint`; no IPv6 socket exists yet).

## Ownership, cancellation, allocation
Values only; no allocation. Each datagram is a lease from the caller's pool; the server
answers in the request's buffer. `query` and `run` end on their token.

## Limits and frames
- One query in flight per client object; `attempts` x `timeout` bounds a query.
- The server's rate table holds `Clients` slots (default 64, a power of two); a client whose
  slot another takes starts afresh (`server_stats::evictions`).
- Frames: `query` (with its receive), `run`, and the server's `run`, from the client's or
  server's `Frames` allocator (a template parameter, the default pool by default; the
  object a constructor argument).

## Known hazards
- **A reused client seed makes stale replies acceptable.** The transmit timestamps a
  client sends (the nonce a reply must echo) are its key's sequence, so two clients made
  with one `client_config::seed` send the same first nonce, and a late or duplicated
  reply to the first is taken by the second (sntp-tool's simulated twin, 2026-12-09:
  offset off by the 16 s between queries, delay 0). Give every client its own seed from
  the entropy source.
- **A clock 68 years off** reads every timestamp in the wrong era (`unwrap` needs a pivot
  within half a wrap).
- **A stale leap table** gives UTC a second off after an unannounced leap second, and the
  server's leap indicator misses it (timebase's hazard; the composition feeds the table).
- **Address hashing is not keyed per run unless the seed is fresh**: a fixed
  `server_config::seed` lets clients aim collisions at each other's slots.

## Verification
`tests/ntp_test.cpp` (`ntp_test`): the codec field for field; timestamp round trips within
2^-32 s, the 2036 wrap in both directions, era resolution about a pivot, the inserted second
of 2016; the short format's saturation; `judge_reply` on a reply 1.5 s ahead over 10 ms
paths, and each reason to ignore one (wrong nonce, a request, version 2, zero transmit, sent
before received, 16 s dispersion, our clock running back); kisses and unsynchronized
replies; the server's reply fields, its leap indicator on 2016-12-31, unsynchronized
replies, and the requests it does not answer (replies, broadcasts, versions 0 and 5,
short, port 0, no UTC); the rate limit (8 at once, one kiss, silence, one more after 2 s,
another kiss after 10 s); then client against server in the simulator (a 1.5 s offset over
a symmetric path exactly; with jitter, within half the delay over five seeds), no server
(three timeouts), no buffer (attempts waited out, not spun), forged replies from another
address and with a wrong nonce ignored, a RATE kiss ending a query, `run()` held to 15 s,
ended by DENY, backing off on RATE (sends at 0, 32, 96 s: each kiss lengthens the next
pause), and an unsynchronized server refused; a query canceled mid-attempt is `canceled`
with no timeout counted; the rate table survives the server's clock stepping back an hour
(the client is answered at once, then limited afresh); requests from broadcast and
multicast sources go unanswered. The nonce check and the 15 s floor were each removed and their tests
failed. From the phase 7 review (2026-12-09), each failing before its fix: with the timer
heap full, `run()` ends with `no_timer` (it had polled back to back, then hung) and a query
sends nothing (it had waited unbounded); a reply stamped in an announced leap second is
not used (it was a second off). Interoperability: `ntp_interop_chrony` (examples/sntp-tool) in a network
namespace, chronyd 4.5 as server to our client and as client (`chronyd -Q`) to our server.

## Benchmarks
`benchmarks/ntp_bench.cpp` (`ntp_bench`). 2026-12-09, Intel Core i7-4810MQ (2.8 GHz, not
pinned), clang 20 optimized (linux-clang), median of 5 per run, fastest of 3 runs, under
the machine lock at a load average of 1.0 to 1.2:

| Benchmark | ns/op |
|---|---|
| server answers a request (1024 clients, under their limits) | 516.5 |
| client judges a reply (offset and delay) | 119.0 |

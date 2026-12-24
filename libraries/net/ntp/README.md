# ntp

Status: experimental (0.1.0).

Names: target `vtr::ntp`, include `<vtr/ntp/...>`, namespace `vtr::ntp`.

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
  before its request is sent (arming cannot fail, decision 0093).
  `run(server, on_sample, ctx, stop)` polls every `poll_interval`, never under 15 s (RFC
  4330 10); RATE doubles the interval up to `max_poll_interval` for good; a query with no
  reply, or another kiss, doubles it until the next reply (RFC 4330 10.2 and 8); DENY and
  RSTR end it, and so does the stop token (`canceled`). `run_named(name, ...)` does the same for a server given by name: `name.resolve()`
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
  otherwise not answered, so the server cannot amplify. `server<..., Interleaved = true>`
  (and `responder`) also answers interleaved requests (RFC 9769, chrony's xleave): it
  keeps each client's last receive timestamp and the precise transmit time of its reply
  (`transmitted`, taken after the send) in the rate slot, and sends that transmit time
  in the next reply. Without it the slot carries no such fields.
- **Full client** (decision 0056; `full_client.hpp`, its sans-I/O core `engine.hpp`): up
  to `N` servers polled at once on one socket, replies routed by source and origin. Per
  source an RFC 5905 clock filter (`filter.hpp`: eight stages, least delay, the popcorn
  spike suppressor); over the sources the RFC 5905 intersection (Marzullo), cluster and
  combine (`select.hpp`); the clock disciplined by a two-state Kalman filter
  (`discipline.hpp`, `estimation::ud_kalman`) steering the frequency only after the first
  step (at most three steps at start, then only after 900 s of a persistent offset, never
  past 1000 s). Every survivor's sample updates the discipline, less its source's learned
  bias against the combined offset; the poll grows only while the clock model predicts the
  time error over the longer poll well under the jitter. A source's polling starts with a
  burst of `burst` (4) requests 2 s apart. While no source is the system peer, up to
  `burst_extra` (4) more make up for those lost, and an answered poll of a source that
  still lacks replies starts another burst for them, 8 requests a poll interval at most; a
  RATE kiss ends either. The adjustments go to the composition (`on_adjust`);
  `steered_clock` applies them to a raw clock through `timebase::rate_map`.
  `Interleaved = true` polls in interleaved mode (RFC 9769 2): the request's origin is the
  server's last receive timestamp, its receive and transmit fields two nonces; a reply
  echoing the receive nonce carries the precise transmit time of the previous reply, and
  the previous exchange's offset is used. Requirement matrices: `rfc5905.md` (client
  rows), `rfc9769.md`.
- **State as values** (decision 0108 amendment A2; `snapshot.hpp`): `full_client::snapshot()`
  gives the system variables (offset, jitter, frequency, stratum, root delay and
  dispersion, the system peer) and per association its reach, filter output and selection
  state (`source_state`: pending, unreachable, refused, unfit, falseticker, outlier,
  combined, selected). `run(on_adjust, on_event, ctx, stop)` also reports each state change
  and each kiss-o'-death as an `association_event`. Its `queried` event reports a request
  only after a successful socket send, never a refused buffer or failed send; it does not
  claim that the peer replied. A send completed after its slot's endpoint was replaced
  is omitted, preventing attribution to the replacement peer. The plain `run` tracks nothing.
- **Pool** (decision 0108 amendment A1, as chrony's `pool`; `pool.hpp`): `ntp::pool` keeps up
  to `pool_config::servers` (4) distinct addresses from a name as independent sources of a
  `full_client`, and replaces one that is unreachable, ended by DENY or RSTR, or unfit or
  unselected for `unselected_polls` polls, by an address not polled and not held out (a
  refused one for the pool's life, any other replaced one for `hold_out`, in a table of
  `Held` entries that a refusal may take from an older hold, and nothing else overwrites
  while live); it looks the name up again when short, at the answer's TTL, and after a failed
  lookup waits `min_retry` doubling to `max_retry` (`next_lookup()` says when). The name
  comes from any `resolve_all` (dns's `named_pool`).

Example: `examples/ntp_example.cpp` (one exchange without a network: a request, a server's reply, the client's offset and delay). `examples/sntp-tool` (top level) queries and serves on io_uring.

Untrusted input: NTP packets from servers and clients, fuzzed by its own target (`ntp_packet_fuzz`)
Footprint gate: `ntp_footprint`

## Files

Header-only. SNTP:

- `include/vtr/ntp/ntp.hpp`: includes the SNTP headers below.
- `include/vtr/ntp/packet.hpp`: timestamps and their conversions, the 48-byte `packet`
  with `encode` and `decode`, and the `tai_clock` concept.
- `include/vtr/ntp/client.hpp`: the SNTP `client` and its sans-I/O core `judge_reply`,
  which turns a reply into a `sample` or a `query_error`.
- `include/vtr/ntp/server.hpp`: the SNTP `server` and its sans-I/O core `responder`
  (rate table, kiss-o'-death).

Full NTP (decision 0056):

- `include/vtr/ntp/filter.hpp`: `clock_filter`, the eight-sample per-source filter with
  its dispersion and jitter.
- `include/vtr/ntp/select.hpp`: `select_sources`: intersection, clustering and combining.
- `include/vtr/ntp/discipline.hpp`: `clock_discipline`, the Kalman-filter clock
  discipline that turns the combined offset into a step or a frequency correction.
- `include/vtr/ntp/engine.hpp`: `engine`, the sans-I/O protocol core: associations with
  their polls, reach registers and filters, and the system process over them, declared
  with their contracts.
- `include/vtr/ntp/detail/engine_impl.hpp`: the bodies of `engine`'s member functions but
  `clock_select` (part of `engine.hpp`).
- `include/vtr/ntp/detail/engine_select.hpp`: `engine::clock_select`, the selection after
  a sample, each source's bias, the sample's variance and a step's effect on the
  associations (part of `engine.hpp`).
- `include/vtr/ntp/full_client.hpp`: `full_client`, the engine's associations over one
  datagram socket (with `snapshot`, `state_of`, `next_due` and the event form of `run`),
  and `steered_clock`.
- `include/vtr/ntp/snapshot.hpp`: `source_state`, `source_snapshot`, `system_snapshot`,
  `sync_snapshot`, `association_event`.
- `include/vtr/ntp/pool.hpp`: `pool`, `pool_config`, `pool_stats`, `replace_reason`,
  `replaced_source`, `pool_event`.

## Ownership, cancellation, allocation
Values only; no allocation. Each datagram is a lease from the caller's pool; the server
answers in the request's buffer. `query` and `run` end on their token.

## Limits and frames
- One query in flight per client object; `attempts` x `timeout` bounds a query.
- The server's rate table holds `Clients` slots (default 64, a power of two); a client whose
  slot another takes starts afresh (`server_stats::evictions`).
- Frames: `query` (with its receive), `run`, and the server's `run`, from the client's or
  server's `Frames` allocator (a template parameter, the default pool by default; the
  object a constructor argument). Under Clang 20 -O2 a coroutine awaited at once is
  elided into its caller's frame (coro's `VTR_CORO_AWAIT_ELIDABLE`): `run`'s queries
  take no frame at all.
- Each config has a `valid()` saying what it refuses, and an invalid one is refused where
  it is used: `client_config` (no timeout or attempts, a longest poll under the poll):
  `query`, `run` and `run_named` return `invalid_config` at once, sending nothing;
  `server_config` (no rate limit, a burst of 0 or one whose tolerance overflows, a
  negative kiss interval): every request is dropped; `discipline_config` (noise, sigmas,
  thresholds and bounds that are negative, zero or not finite, a panic threshold under
  the step threshold): every update is refused; `engine_config` (an invalid discipline,
  polls outside 0 to 17 or out of order, no unreach polls or sources): no association is
  added.

## Known hazards
- **A reused client seed makes stale replies acceptable.** The transmit timestamps a
  client sends (the nonce a reply must echo) are its key's sequence, so two clients made
  with one `client_config::seed` send the same first nonce, and a late or duplicated
  reply to the first is taken by the second (sntp-tool's simulated twin, 2026-12-09:
  offset off by the 16 s between queries, delay 0). Give every client its own seed from
  the entropy source.
- **A clock 68 years off** reads every timestamp in the wrong era (`unwrap` needs a pivot
  within half a wrap).
- **A pool whose hold table fills with refusals adds no address again** (`pool::refusals_full`):
  it cannot remember another refused address, so it stops rather than risk polling one
  (RFC 5905 7.4). It takes more than `Held` (8) refusing servers in one pool's life.
- **A stale leap table** gives UTC a second off after an unannounced leap second, and the
  server's leap indicator misses it (timebase's hazard; the composition feeds the table).
- **Address hashing is not keyed per run unless the seed is fresh**: a fixed
  `server_config::seed` lets clients aim collisions at each other's slots.
- **The discipline's noise model must cover the oscillator.** Too small a
  `discipline_config::noise.q2` and a temperature swing reads as spikes (held, then the
  phase variance re-opened); too large and the poll stays short. The default suits an
  uncompensated crystal.
- **A host that reads its clock late finds the server's rate slowly.** Each reply's
  arrival is the time at which the client runs, so a loaded host's scheduling is in it.
  With half the readings late by a mean of 4 ms at a poll of 2 s, the frequency is 12 ppm
  off (RMS) after 35 s; with 1 ms, 4 ppm. The discipline's own sigma says so.
- **Path asymmetry is invisible.** The combined offset keeps the survivors' weighted
  asymmetry / 2 as a bias (in the twin, -72 to -146 us with asymmetries up to 0.5 ms).
- **A network up 8 to 14 s after polling starts still costs a poll.** The burst's last
  requests then give one to three samples, too few to set the clock, and it has sent all
  that RFC 5905 allows in a poll interval (8); the next poll, 64 s later, and the requests
  that follow it 2 s apart give the rest (in the twin: up at 10, 11 and 13 s, set at 78,
  80 and 82 s). A composition avoids it by adding its servers once it has an address.
- **An interleaved server that is a rate-table slot short** loses a client's saved
  timestamps when another client takes the slot: the next reply is basic, as after a
  loss.

## Not supported
Symmetric and broadcast modes, the server's own synchronization from the full client
(a composition can feed `server_status` from `engine::status`), NTPv5, NTS and MACs
(extension fields and MACs are ignored).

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
failed. From the phase 7 review (2026-12-09): with 1000 other timers armed `run()` polls
on its interval (its pause made to end at the query's start, `[killed]`, 2026-12-13) (with the bounded heap full it had polled back to back, then hung, and a
query had waited unbounded; arming cannot fail since decision 0093); a reply stamped in
an announced leap second is not used (it was a second off, failing before its fix). Interoperability: `ntp_interop_chrony` (examples/sntp-tool) in a network
namespace, chronyd 4.5 as server to our client and as client (`chronyd -Q`) to our server.
`client_config::valid` and `server_config::valid`, each refusal tested, and an invalid
client (query, run, run_named) or server (every request dropped) tested where it is used.

Full client. `tests/ntp_full_test.cpp` (`ntp_full_test`): interleaved mode without a
network (exact to the timestamps where basic mode is 50 us off for a 100 us late transmit;
a lost reply falls back to basic and recovers; a server without it answers basic; a
replayed or stale interleaved reply is ignored); then the simulated twin
(`tests/twin.hpp`: a `clocksim` oscillator, four servers over asymmetric queueing paths,
true time known) asserting decision 0056's bounds B1 to B6 (as amended) over 12 hours,
each scenario on seeds 1 to 12: one step at 6 s (up to 12 s with 30% loss);
|time error| under 1 ms after 112 to 192 s (up to 560 s with loss); largest |time
error| after 30 minutes 180 to 246 us (298 us with loss); the 900-s frequency under 1e-6
after 17 to 19 minutes (24 with loss); RMS 24 to 42 us from 2 to 12 h (46 to 68 us with
loss) about the asymmetry's mean of -70 to -152 us; the liar never a survivor after 10
minutes; a server stepping 1 s at 4 h a falseticker, never chosen on a stepped sample, and
the clock not stepped; at poll 1 (2 s) over a loopback-like path, a 30 ppm clock 0.25 s
off steps once and holds |time error| under 96 us from 12 s and its frequency estimate
within 0.37 ppm from 40 s, and with 2 us of queueing (chrony's noise on loopback) within 1
ppm from 12 to 16 s. Unit tests of the clock filter (least delay, jitter, popcorn), the
selection, the discipline (stepout, panic, holds) and the engine (loop detection,
unsynchronized and unreachable servers, only samples the filter took reach the discipline,
the interleaved resets and move to now, a step moving the last update and the last event,
so a learned frequency error applies from the step). DENY and RSTR end an association's
polling, RATE lengthens it. `discipline_config::valid` and `engine_config::valid`, and a
discipline (every update refused) or engine (no association added) built with an invalid
config. Mutations of every `valid()` and its refusal: `tests/mutations.json`
(`tools/mutate.py --spec`). `tests/ntp_full_client_test.cpp` (`ntp_full_client_test`): the
driver in the simulator, four servers 1.5 s ahead on one socket: one step, then slews,
within 1 ms after ten minutes. Without correcting a request in flight across a step the
clock stepped three times (0.75 s back and forth). A socket whose send completions come 50
to 450 us late (a loaded host): T1 is read before the send, and the frequency holds within
0.02 ppm; read after the completion it was 2.8 ppm off. Interop (examples/sntp-tool):
`ntp_full_interop_chrony_server` (our client against chronyd and two of ours) and
`ntp_full_interop_chrony` (chronyd -x and ours tracking one server at the same time for 50
s).

A loaded host (`tests/ntp_late_test.cpp`, `ntp_late_test`, 4 cases): a sample's variance
is its own lateness's and its source's noise, without the samples that came late; half the
clock readings late by a mean of 1 and 4 ms, 1000 seeds each; and two logged runs of
`sntp_tool sync` that had ended 2.6 and 3.2 ppm off, replayed, within 0.5 ppm.

Lost requests (`tests/ntp_burst_test.cpp`, `ntp_burst_test`, 18 cases), first the engine
in its twin: any one request of the burst lost, from one server or from each of four, sets
the clock at 8 s, not at the next poll (70 s); four lost set it by 14 s; nothing is made
up once another source has set the clock, or after the burst. The requests one server
draws in an hour: 21 when silent (8 of them the burst), 6 when it answers RATE (one, then
the longer polls), 1 on DENY, 61 to 63 when it loses half, 335 when it answers exactly one
in eight; never more than 8 in 64 s. A server first heard after its burst, or with one to
three answers in it, or unsynchronized through it, is asked at the next poll for what it
lacks; one that sent RATE never is. Then the driver over the native stack: the request DAD
keeps from leaving is made up for (8 s over IPv6, 6 s over IPv4), a late server's burst
follows its first reply, and a RATE kiss stops the request already due.

Snapshot, events and pool (`ntp_full_client_test`): the snapshot's system and per-source
values; the events for state changes, a DENY kiss and a removed server; successful query
events absent on failed sends and buffer exhaustion; a server added
during a long poll polled at once; the pool polling a duplicate address once and running
short; an unreachable source and a DENY source replaced (and not taken again within
`hold_out`, the refused one never, past more replacements than the hold table holds; a
full table of refusals stopping additions); a source unfit for two polls kept; a step
of years leaving each source's dispersion its own; every source unreachable leaving the
system unsynchronized; four sources with a falseticker replaced, on three seeds with 5% loss; a
failed lookup waiting `min_retry`, doubling to `max_retry`. Rotating DNS answers and
chronyd as a real peer through hello-web's host (examples/hello-web, `hello_web_twin`,
`hello_web_linux`, `hello_web_qemu`).

## Benchmarks
`benchmarks/ntp_bench.cpp` (`ntp_bench`). 2026-12-16, Intel Core i7-4810MQ (2.8 GHz, 8
hardware threads, not pinned), clang 20 optimized (linux-clang), under the measurement
lock on a quiet machine (1-minute load 0.77 to 1.08, no other work),
`tools/bench/collect.py --runs 5 ntp_bench`, fastest median of five:

| Benchmark | ns/op |
|---|---|
| server answers a request (1024 clients, under their limits) | 616.7 |
| client judges a reply (offset and delay) | 119.3 |
| full client takes a reply (4 sources: filter, selection, discipline) | 5,001 |

The code has changed since those times, which have no newer run. In instructions per
operation (`tools/perf/insn.py`, linux-clang, 2,000 iterations): the server's answer is
2,714.2, from 4,121.2 (its transmit time was converted twice, and each conversion divided
by a power of two; 3,431.8 on 2026-12-09, before interleaved mode), and the full client's
reply 7,951.5, from 24,051.6 (the square root instruction). The client's judging is
1,437.6 as before.

The timestamp path's latency (from the packet's arrival to its stamp) has no benchmark.

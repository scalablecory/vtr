# Changelog: ntp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Fixed: a `server` no longer pauses after an answer for which the network card had no
  room, or whose client can't be reached. A request that came in the pause, 1 ms to 1 s,
  was answered with the time of its end.
  Usage guide unchanged: a program runs the server as before.
- `full_client`, `pool` and `server` have the member type `lives_on_network`, by which
  `net::run` refuses a program that returns one (decision 0261).
  Usage guide unchanged: nobody returns one in it.
- A usage guide, `USAGE.md`, with its tested examples: one query over io_uring against
  servers that answer, refuse, do not know the time and are not there
  (`examples/ntp_first.cpp`), a clock kept right from four servers of which one lies
  (`ntp_keep.cpp`), and a server that limits a client asking twice a second
  (`ntp_serve.cpp`), the last two in a simulated office (`office.hpp`). Graded an informed
  demo. Known hazards: "A config passed as a temporary is dropped.", "A long outage makes
  the next poll late." and "A full client whose clock is before 1972 sends nothing."
- Added: the full client's event form reports each reply it takes (`association_event`'s
  kind `replied`, with the association's filtered offset and delay after it), so a log
  shows a query from its send to its reply (decision 0244). The other forms are unchanged.
- On a loaded host the full client finds the server's rate sooner: one sample taken late no
  longer makes the discipline ignore the seven after it (`clock_filter::sample_variance`).
  Known hazard: "A host that reads its clock late finds the server's rate slowly."
- The server converts its transmit time once an answer, not twice: with `timebase`'s
  shifts, 2,714 instructions an answer, from 4,121.
- A RATE kiss now also stops the request that was already due when it came (RFC 5905 7.4).
- One lost request no longer leaves the full client's clock unset until the next poll (70 s
  after the start; now 8 s). `engine_config::burst_extra` (4): while there is no system
  peer, that many more requests at `burst_interval` make up for lost ones of the burst. An
  answered poll of a source with fewer than `burst` replies starts another for those it
  lacks, unless it ever sent RATE; 8 requests a poll interval at most. Known hazard: "A
  network up 8 to 14 s after polling starts still costs a poll."
- `exp2_seconds` sets the exponent field instead of looping.
- `reply_outcome::reschedule`: a driver of `engine` other than `full_client` sets the
  association's next request to `interval` from then when it is true, and `request` may
  return nullopt for a request no longer needed.
- `association_event::kind::queried` reports successful request sends through the event
  form of `full_client::run`; failed sends and skipped polls emit no query event.

- `ntp::pool::next_lookup()`: when the pool asks its name again (a failed lookup's
  backoff, an answer's expiry), for a host's Retry-After while it has no source.

- `ntp::pool` holds a DENY or RSTR address out for its life (RFC 5905 7.4), and any other
  replaced address for `hold_out` in a hold table of `Held` entries apart from the
  `replaced()` ring, none overwritten while live but by a refusal; `pool_stats::unheld`
  and `blocked`, `pool::refusals_full()`. Before, only the last `Held` replacements were
  held, and a refused address returned once `hold_out` ended.
- A step moves the filters' sample times, the last event and the last update with the
  clock (`clock_filter::move_times`): a step of years no longer ages every sample by the
  step.
- The system peer is dropped (the system unsynchronized) at the request that finds its
  reach register empty, until a selection finds another.
- A step leaves the system offset (`engine::system_offset`, the snapshot's) at what the
  step left of the combined offset, near zero, not at the stepped size until the next
  selection.
- State as values and a pool (decision 0108, amendments A1 and A2): `snapshot.hpp`
  (`full_client::snapshot`, `engine::state_of`, `source`, `system`), association events
  (`run(on_adjust, on_event, ctx, stop)`), `full_client::next_due`, `servers`, `server`;
  `pool.hpp`, chrony-style pool sources replaced when unreachable, refused or unselected.
  A server added while `run` waits is polled at once; removing the system peer clears it.

- `engine.hpp` keeps the declarations and their contracts; the member functions' bodies
  moved, unchanged, into `detail/engine_impl.hpp`, which it includes. No change in
  behaviour or API.
- A `valid()` on each config, refused where it is used: `client_config` (`query`, `run`
  and `run_named` return the new `query_error::invalid_config` at once, sending nothing),
  `server_config` (every request dropped; a burst whose tolerance overflowed int64 had
  been undefined behaviour), `discipline_config` (every update refused) and
  `engine_config` (no association added). `positive_finite` in `discipline.hpp`.
- Tests renamed `tests/ntp_full_test.cpp` and `tests/ntp_full_client_test.cpp` (the
  ctest names are unchanged); README to the `Names:` line and the fixed headings.
- `engine::clock_select`'s body moved to `detail/engine_select.hpp` (included by
  `engine.hpp`), so the header holds no more bodies than before `engine_config::valid()`.
- Decision 0093 (arming a timer cannot fail): `query_error::no_timer`,
  `full_client_end::no_timer` and the clients' and server's `timer_failures` are
  removed; `run` ends `canceled` on its stop token.
- Review P13T fixes: `full_client` reads T1 before the send (after the completion it
  was late on a loaded host, and the latest samples looked like the best); a source's
  bias is learned once the frequency is known (`engine_config::bias_frequency_sigma`)
  and the poll grows only then (`poll_frequency_sigma`); samples the clock filter held
  back or ignored no longer reach the discipline; an interleaved responder's basic
  replies never carry equal receive and transmit stamps; the interleaved client returns
  to basic mode after four unanswered polls (it was three).
- Phase 13: the full client (decision 0056): `full_client` and its sans-I/O `engine`,
  several servers at once; RFC 5905 clock filter, intersection, cluster and combine;
  a Kalman clock discipline (`clock_discipline`) and `steered_clock`; convergence
  bounds asserted by a simulated twin. Interleaved mode (RFC 9769) in the client and
  the server (`Interleaved` template parameters, default off: no fields, no code);
  `server_stats::interleaved`. New header-only dependencies: `fmath`, `linalg`,
  `estimation`.

- `client::run_named`: a server given by name, resolved through any name source
  (`dns::named_endpoint`) and again only when the answer's TTL ends (RFC 4330 10.6, 10.7);
  `client_stats::lookups`, `lookup_failures`.

## 0.1.0 (unreleased, phase 7)

- Experimental: SNTP client and server (RFC 4330 over the RFC 5905 header) on timebase's
  exact TAI time; per-client rate limiting with RATE kisses; fuzz target
  `ntp_packet_fuzz`; chrony interoperability in both directions.
- Phase 7 review fixes (2026-12-09): `query_error::no_timer`: a query arms its deadline
  before sending and `run()` ends when its pause cannot be timed (the timer heap full had
  broken the 15 s floor and the query bound); replies stamped in an announced leap second
  are dropped.
- Phase 8 (from the phase 7 review): a server clock stepped backwards no longer silences
  its known clients (a rate slot whose schedule or last kiss lies beyond reach starts
  afresh); a RATE kiss lengthens the pause right after it, not the one after that; a query
  canceled by its caller is `canceled`, not a counted timeout; requests from broadcast or
  multicast sources are dropped; the fuzz target builds its responder per input and
  replays each request up to 16 times (the burst limit and kiss reached); the chrony
  interop test reports a missing chronyd as skipped (ctest exit 77), not passed.
- Phase 8 (C-NTP5): `ntp.hpp` is split into `packet.hpp`, `client.hpp` and `server.hpp`;
  `ntp.hpp` includes all three, so existing includes still build. No code changed.
- Phase 8 (the RFC 4330 matrix, `rfc4330.md`): `run()` backs off exponentially while the
  server does not answer or sends a kiss other than RATE, DENY and RSTR, and returns to
  its interval after a reply (RFC 4330 10.2, 8; it retried at the same interval).

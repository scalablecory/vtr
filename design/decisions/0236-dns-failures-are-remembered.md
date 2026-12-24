# 0236: The DNS resolver remembers a failed lookup in its cache, longer each time

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-24)
- Date: 2026-12-24
- Phase: 12h (a gap that phase 12l's batch 5 found)
- Governs: `libraries/net/dns/`

## Context

A lookup repeated while the name servers answered SERVFAIL asked each of them again at
once: a program that looks a name up for each request it serves sent a failing server more
queries than a healthy one. RFC 9520 3.2 requires a resolver to cache a failure for at
least one second and at most five minutes, and to ask nothing meanwhile; it wants the time
to grow while the failure persists, and the memory bounded. 3.1 allows three queries for
one question to one server over one transport; `config::attempts` took any number. The RFC
names stub resolvers in no requirement and exempts none, and its reason (failing servers
under load are kept failing by retries) holds for them.

Two needs pull the other way. A host whose cable was out must resolve names once it is
back, not five minutes later. And names can come from strangers (a server that looks up
what a request names): those that fail must not push the good answers out.

## Alternatives

- **A table of failures beside the cache.** Its bound is easy to see, but each resolver
  pays for a second table (360 bytes an entry on 64-bit, a name being 256 of them), also in
  a program whose lookups never fail.
- **One failure for each server, not for each question**: a silent server is passed over
  for a while. It would cure the slow first server too, but RFC 9520 is about the
  question; a server may fail for one zone and serve all others. Left as it was.
- **Failures as their own status** (`remembered_failure`). Every caller would have to map
  it back to the failure it stands for. `from_cache` already says that no server was asked.
- **A way to ask past a remembered failure**, a flag of `resolve`. RFC 9520 3.2 forbids
  what it would do. `flush` is there for a host that knows that something changed.
- **`max_failure_ttl` of 300 s by default.** Allowed, but a service that is back after an
  outage would stay unreachable for up to five minutes more. 30 s is the least time between
  two attempts that RFC 8767 5 asks of a resolver that serves stale answers.
- **A mandatory minimum and no doubling.** Simpler by a field, but the growth is a SHOULD
  and costs one comparison and one shift where a failure is stored.

## Decision

- **1. What is remembered**: a lookup that ends `server_failure` or `timed_out`, under its
  name and type. Not NXDOMAIN and no data, which are answers with a TTL (RFC 2308); not
  `canceled`, `no_resources`, `no_servers` or `bad_name`, which no server caused; and not a
  lookup of which no query left the host (its interface is down or has no address).
- **2. How long**: `config::failure_ttl` (1 s), doubling up to `config::max_failure_ttl`
  (30 s) each time the lookup fails again within `max_failure_ttl` of the last failure's
  end. An answer starts it anew. Both are configurable from 1 s to
  `config::longest_failure_ttl` (300 s).
- **3. What a program sees**: the same `status` again, with `result::from_cache` true, and
  `result::expires`, until when. `resolver_stats::failure_hits` counts them.
- **4. Where**: in the cache's own `Slots` entries. A failure takes a free or ended entry,
  then the failure that ends first, and an answer's only when no failure is there: failing
  names push out one answer at most. With `Slots` 0 one failure is kept.
- **5. What ends it early**: `set_servers` and `flush`, also for a lookup under way. A host
  calls one of them when its link or address is back.
- **6. `config::attempts` is 1 to 3** and a server given twice is asked as one. The
  constructor throws `invalid_argument` with a `dns::config_error` for a value outside its
  range, `timeout` and the times of item 2 included: a configuration is written by the
  program, so a wrong one is no input to be tolerated.

## Consequences

- A name that starts to work is found up to `max_failure_ttl` later when its failure has
  lasted that long, 1 s later when it is young.
- A lossy link can make a lookup fail that a repeat would answer; the repeat now waits a
  second. A caller that repeats at once sees the same failure at once: it must pause, as
  before for `no_resources`.
- A resolver with `Slots` 0 grows from 232 to 600 bytes, the entry of its one failure; one
  with eight entries by 16 bytes.
- A failing name pushed out of the cache by others is asked for again before its time. The
  RFC's bound on memory (a SHOULD) has that price.
- Hosts that call `set_servers` only when the servers' addresses change must call `flush`
  when the link returns, or wait up to 30 s for a name that failed while it was away.
- Two simulated twins asked their responder four times for the sake of a lossy link; they
  ask three times now.

## Evidence

- RFC 9520 (December 2023), read whole, row by row in
  `research/protocols/compliance/rfc9520.md`.
- `libraries/net/dns/tests/dns_failures_test.cpp`: ten lookups a second for an hour of
  failures send a server 240 to 250 queries; with two queries a lookup and no memory they
  would send 72,000.

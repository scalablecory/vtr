# Phase 23: the detail of its long items

Moved word for word from [the plan](../phase-23-network-apis.md).

## tls-stream (guide)

`tls-stream` ([guide](../../libraries/security/tls-stream/USAGE.md)): a client from a
name and the system's authorities in three lines, one object whose end is one await,
and strings written as strings. Target example: examples/tls_target.cpp (new): the
first program's line and answer, with the platform's generator, clock and
authorities, and its buffers from one type.
- `struct wall_clock {` breaks 1: wanted `tls::system_clock`.
- `auto random = vtr::crypto::hmac_drbg::instantiate({.entropy = vtr::random::entropy_ref(entropy)});`
  breaks 1: wanted `tls::client_config::from_system(trust, name)`.
- `std::ifstream file(argv[4]);` breaks 1: wanted `x509::read_pem_file(path)`
  (`x509::system_anchors()` exists for the system's list).
- `struct connection_buffers {` breaks 1: wanted `tls::stream_buffers::storage<>`.
- `auto stream = tls_stream.handle();` breaks 1: a dropped handle closes, and the end
  is three steps. Wanted: one object, whose graceful end is one `co_await`.
- `vtr::exec::executor::deadline limit(loop, give_up, loop.now() + time_limit);`
  breaks 2: no wait has a limit unless given a token. Wanted: a time limit in the
  stream's configuration.
- `std::printf("connected: TLS 1.3, cipher suite 0x%04x\n", client.cipher_suite());`
  breaks 2: wanted `tls::suite_name`.
- `out.set_region(0, sizeof line - 1);` breaks 1: wanted
  `io::write_all(stream, "hello from vtr\n")` (async-io's).
- "TLS 1.2 and earlier, and client certificates" breaks 4: wanted client
  certificates; TLS 1.2 only where a decision record says so.
- `auto key = signer::from_private(example::leaf_key()); // the P-256 key's 32 bytes`
  breaks 1: wanted a PEM key reader.
- "Not independently reviewed" breaks 4: as for `crypto`.
- Holds 3: every buffer is the caller's, sized before the first connection.
- Holds 5: no example reaches inside the library or works around a defect of it;
  `tls_first` runs against OpenSSL servers with credentials made for each run.
- Held by the release check: `tests/stream_test.cpp`.

## ntp (guide): a client that asks pool.ntp.org and reads the system clock without a line of the program's, and objects that copy what they are given

`ntp` ([guide](../../libraries/net/ntp/USAGE.md)): a client that asks `pool.ntp.org` and
reads the system clock without a line of the program's, and objects that copy what
they are given. Target example: examples/ntp_target.cpp (new): today's first program
by name, in twenty lines, and a program whose clock the full client steers without a
callback written.
- `const vtr::ntp::server_config config{.seed = vtr::random::key{host, 7}};` breaks
  5: `client` and `server` keep a pointer to their config, so `{.seed = key}` in the
  call compiles and the server then drops every request (found writing the guide;
  README hazard "A config passed as a temporary is dropped"). Wanted: the config
  taken by value, as `full_client` and `pool` take theirs, or the rvalue overload
  deleted. First, because it is a silent failure.
- `struct system_clock {` breaks 1: wanted `vtr::ntp::system_clock`, the system's
  UTC through the leap table, for Linux and Windows.
- `const char* in_words(ntp::query_error why) {` breaks 2: wanted
  `ntp::describe(found.error())`, as the first shared item has it.
- `std::puts("usage: ntp_first ADDRESS");` breaks 3: a name takes a `dns::resolver`, a
  `dns::named_endpoint` and `run_named`. Wanted: a client given a resolver once, and
  `client.query("pool.ntp.org")`.
- `auto socket = vtr::uring::legacy::bind(ring, {io::ipv4_address::any(), 0});` breaks
  1: wanted the socket without `legacy`, with the conversion to decision 0096 (phase
  13j, E9).
- `vtr::exec::run(loop, ask(ring, loop, {*address, ntp::port}, secret, status), ring);`
  breaks 1: wanted `exec::run` that returns a `task<int>`'s value (the executor's).
- `clock.steer.apply(change, clock.raw.tai_now());` breaks 1: wanted a
  `ntp::disciplined_clock<Raw>` that `full_client` steers itself.
- `ntp::duration::ratio(-5, 2)` breaks 2: wanted `ntp::duration::seconds(2.5)`;
  `from_seconds` is in `filter.hpp`.
- `const ntp::query_error ended = co_await client.run({addr(2), ntp::port}, &heard, &log, stop);`
  breaks 2: `run` says nothing of a poll without a sample. Wanted: a callback with
  its `query_error`.
- "A full client whose clock is before 1972 sends nothing" breaks 2: wanted a count
  and an event.
- "A long outage makes the next poll late" breaks 4: wanted a `max_poll_interval`
  default that recovers within the hour.

## netstack (guide)

`netstack` ([guide](../../libraries/net/netstack/USAGE.md)): a time limit, received
text and a machine put together are each one line. Target example:
examples/netstack_board.cpp (new): a board that serves its page and sends its
readings, its card, frames, pools and stack one declaration, each wait with a limit
in its own call, with no cast to read text and no check before `append`.
- `const exec::executor::deadline limit(loop, late, loop.now() + vtr::time::seconds(5));`
  breaks 1: wanted `co_await guest.read(std::move(request), loop.within(5s))`.
- `const std::string_view text(reinterpret_cast<const char*>(head.data()), head.size());`
  breaks 1: wanted `request.text()` (shared with every guide that reads text from a
  lease).
- `if (reply.tailroom() < hello.size())` breaks 2: wanted `if
  (!reply.try_append(hello))`; `append` asserts, so an empty pool is a panic unless
  checked first.
- `stack({.secret = secret, .mac = mac, .ip = {address, 24, {}}}, limits, clock, frames,
  {})` breaks 2: wanted a `net::machine<card_type>` holding the card, its frames and
  the TCP pools, built from the configuration and the limits.
- `small_stack::table_bytes<small_stack::protocols>(limits)` breaks 1: wanted
  `small_stack::table_bytes(limits)`.
- `network.limits.connections = 2; // the laptop's own table: two connections at once`
  breaks 3: wanted `network.add_host(9, {.connections = 2})` in `simulation`'s
  `sim_network`.
- "is not refused at once, and an address resolution that fails is reported to
  nobody" breaks 4: a defect, open in phase 12g ("From the netstack guide").
- Holds 5: no example reaches into `detail/` or works around a defect; the 183 s
  lines of `netstack_trouble` show the defect as it is.
- Held by the release check: `vtr/net/stack_config.hpp ipv6_config`,
  `vtr/net/stack_config.hpp stack_config`.
- Held by the release check: `tests/ipv4_test_config.cpp`,
  `tests/ipv4_test_icmp.cpp`, `tests/ipv4_test_pmtu.cpp`, `tests/ipv4_test_tcp.cpp`,
  `tests/ipv4_test_udp.cpp`, `tests/ipv6_test_groups.cpp`,
  `tests/ipv6_test_icmp.cpp`, `tests/ipv6_test_mld.cpp`, `tests/ipv6_test_nd.cpp`,
  `tests/ipv6_test_slaac.cpp`, `tests/ipv6_test_tcp.cpp`, `tests/ipv6_test_udp.cpp`,
  `tests/steering_test.cpp`, `tests/tso_test.cpp`.

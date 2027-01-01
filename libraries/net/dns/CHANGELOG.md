# Changelog: dns

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: a lookup whose question finds no room on the network card (`no_buffer_space`
  from the socket's send) sends it again within the server's time, after 1 ms and then
  twice as long each time, up to 64 ms. It ended at once with `no_resources`. Meanwhile a
  lookup over shared ports goes on reading, for itself and for the others on its port. A
  card that stays full is as a silent server: the lookup ends with `timed_out`, and
  nothing is remembered, nor of a server whose question left with less than half its time.
  After `host_unreachable` the question is sent again for some 60 ms, and then the next
  server is asked. A lookup holds 48 bytes more with Clang, 144 with GCC.
- Over `netstack`'s sockets such a question is refused; until now the socket called it
  sent, and the lookup asked again after its first wait.
- Changed: the streams of `either_family` take an `io::write_mode`.
  Usage guide unchanged: no program of it names one.
- Added: `question_stream`, many questions over one stream that the caller reads and
  writes (RFC 7766), padded and with "tell nobody my network" where it is encrypted (RFC
  7858, RFC 8467, RFC 7871), and `edns.hpp`, the OPT record of a question and its answer
  (RFC 6891).
- Added: `resolver` and `machine_resolver` take a `kept_connections_source` in the place
  of sockets: name servers over connections that are kept, which `dns-over-tls` has.
- Added: `searching_resolver::known_here`, what this machine knows of a name without a
  question, for who asks other servers than the machine's.
- `machine_resolver`, so the three finished forms, asks with EDNS: an answer of up to
  1,232 bytes comes in one packet, where one over 512 took a TCP connection. A server that
  says it does not know EDNS is asked again at once without it. One that drops such a
  question costs 2 s for each name that is not in the cache. `resolver` does so with a
  source in `with_edns`, and is as it was without.
- Fix: an answer with a loop of CNAMEs, or more than eight, was ignored, so the lookup
  waited its whole time and said `timed_out`. It is a server's failure now, at once, and
  sixteen links are followed. `parse_response` gives `rcode::server_failure` for it.
- `machine_resolver`, so `net::resolver` and the `system_resolver`s of `dns-linux` and
  `dns-windows`: many lookups at once share 12 UDP ports, lookups of one name share one
  question, and of a burst 64 questions leave at once and then one each 0.5 ms. Of a
  hundred names at once on a machine with 16 sockets 14 were found, and now all are. The
  object is 80 bytes larger. `resolver` itself is as it was.
Usage guide unchanged: a lookup is written as before, and `net-config`'s guide has the
answer to "Many names?".
- `testing/dropped_readers.hpp`: a scenario for a system's own sockets.
- `testing::server_script::any_other`: an address for each name that is not in the table.
- Changed: a server is asked three times by default (`config::attempts` is 3, it was 2) and
  gets 2 s, 4 s and 4 s. So a lone dead server costs a lookup 10 s, not 6, and a network
  that loses one packet in ten fails one lookup in some 150, not one in 28. With
  `.attempts = 2` the times are as they were.
- Fix: a lone server's answer that came after it was asked again was refused, since each
  packet had a socket and an ID of its own. A server slower than `timeout`, or a first
  packet that waited for the server's hardware address, made the lookup fail though every
  question was answered. Asked again before it has replied, a server now gets the same
  packet from the same socket. A lookup's frames are 48 bytes larger (GCC's Debug build).
- Changed: servers that all reply with a failure (SERVFAIL, REFUSED) are asked once for a
  lookup, not once a round: they would say the same again at once. A program that asks ten
  times a second for an hour of failures sends a server some 125 queries.
- Fix: "no such name" was remembered, for an hour at most, though the first server had not
  said it: it had failed, as a router does that was just switched on, was silent, was not
  asked yet when it came to the list, or had just answered another lookup. Now it is
  remembered so only when the first server said it, in either order, and a server before
  the one that said it is asked first unless it failed or is known as silent. Else the no,
  and "no address of this kind", is held as a failure is: 1 s, doubling to 30 s, until the
  servers change or one before is heard. A "no" from the memory is counted in
  `negative_hits`, also one that is held so. A lookup's frames are larger by
  312 bytes (GCC's Debug build) and 144 (Clang's).
- Fix: a server that came to the list and answered with a failure ended a lookup in which
  the first had only missed one question.
- Changed: with `as_given` too a server that no query can be sent to costs no time, and a
  lookup sees that the servers changed.
- `named_pool` asks for its IPv4 addresses with the resolver's `resolve_more`, if it has
  one, when it has IPv6 ones already: `net::machine`'s does not wait for an address then.
- `testing::server_script`: `reply::refused`, and `broken`, a name that it cannot say.
- With `silent_last`, `set_servers` keeps what is known of a silent server that stays;
  `flush` forgets it, and so does a time without servers. A lookup under way asks a server
  that `set_servers` brings as its next question, also when a stand-in has said "no such
  name", and goes on with those that it has when there are none now; with
  `silent_last_renewed`, `look_before_each` names a function that is called before each.
  Usage guide unchanged: `net::resolver` alone uses it.
- Added: `connector::connect_watched(host, port, token, watch, [context])` over IPv4, which
  gives `watch` to each attempt's `streams.connect(to, token, watch)` (netstack's
  `tcp_watch`: the SYN-ACK's wait and its deadline, decision 0244 amendment A4).
  `connect` without a watch is the same code as before.
Usage guide unchanged: the guide's connect needs no watch; a host that shows its waits
uses this.
- Added: `resolver::resolve(host, type, token, watch)`. The `lookup_watch` concept is told
  each wait for a server's answer, a `lookup_wait` naming the server and the deadline
  armed for it, and each wait's end (decision 0244 amendment A4). A lookup without a watch
  compiles as before: `dns_cost` prints the same frames.
  Usage guide unchanged: the guide is the PC lead's; the call is reported to them for its
  line.
- Changed: `dns_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  in Linux's presets, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Fix: `resolver` builds for 32-bit boards again.
  Usage guide unchanged: nothing of it reads differently.
- The example `dns_banner` reads its numbers whole, and its status is 1 when no greeting
  came.
- `connect_status::local_name`: a connect to a name under `.local` that no server is asked
  for says so, where it said `name_not_found`. What goes on the wire is as it was.
  Usage guide unchanged: it shows `status::local_name` of a lookup, which is as before.
- `resolver` has the member type `lives_on_network`, by which `net::run` refuses a program
  that returns one (decision 0261).
  Usage guide unchanged: nobody returns one in it.
- `connector::connect(host, port, stop, context)`: an optional fourth argument, passed to
  each of the connect's lookups as `resolve`'s fourth when the resolver takes one (a web
  host's fetcher gives its get's operation, so the lookup's record names its parent).
  Without it the connect is the one it was: `dns_frames` holds the lookups of connects
  given none to their budgets; a lookup given a context keeps it in its frame (8 bytes on
  GCC's Debug build), which its test's instantiations alone pay.
  Usage guide unchanged: a context only a reporting resolver reads.
- Short names (decision 0248): `search_list`, `parse_search_line`, `parse_ndots` and
  `system_result`, whose `full_name()` says which name was found. `system_resolver`
  completes a name without a dot, or with fewer than the system's `ndots`; `resolver` and
  `net::resolver` still do not. The suffix `local` completes no name with a dot
  (RFC 6762 21).
- `system_resolver` asks the servers for a name under `.local` that is under a suffix of
  the machine's list, as `db.shop.svc.cluster.local` under `cluster.local`:
  `search_list::has_domain_of`. All others under `.local` still go to no server.
- `either_family_sockets` and `either_family_streams`: IPv4 sockets where a machine has no
  IPv6 ones.
- `machine_resolver` and `searching_resolver`, what `net::resolver` and the two
  `system_resolver`s share. `files_error` and `system_files_stats` came here from
  `dns-linux`.
- With `silent_last` a server that no query can be sent to costs a lookup no time. It took
  2 s of each lookup, an IPv6 server on a machine without IPv6 for one.
- `resolve(name, family, limit, stop)` (decision 0248): the name is a `std::string_view`
  copied at the call, `family` is `ipv4` or `ipv6`, and `limit` or `stop` or both may be
  left out. An empty name, one with a NUL and one that is too long are `bad_name` there.
- `describe` for `status` and `connect_status`.
- `silent_last`, a sixth template parameter of `resolver` (`Order`, `as_given` by
  default): a server that is silent twice in a row is asked last for five minutes.
- `hosts.hpp`: `find_in_hosts`, the addresses of a name in a hosts(5) text (new fuzz
  target `dns_hosts_fuzz`), and `known_here`, the names that no server is asked for:
  `localhost`, `.local`, `.invalid`, `.onion`. `names_a_server` in `resolv_conf.hpp`.
- `hosts_table.hpp`: `hosts_table`, what `find_in_hosts` says of a long text by a table
  that is made in steps. `followed_hosts.hpp`: a hosts file read anew in steps, for the
  two `system_resolver`s, and `known_here` with one. `resolver::secret_for`: a secret for
  something beside the lookups, as that table's hash.
  Usage guide unchanged: a program sees neither, only that a long file costs it less.
- `testing::server_script::negative_ttl`: how long the scripted server's "there is no such
  name" may be remembered.
- **Changed**: new values at the end of two enumerations, which a `switch` without a
  `default` has to name: `status::local_name`, which only `known_here` gives, and
  `connect_status::no_resources`, which was `resolver_failure`.
- **Changed**: a failed lookup (`server_failure`, `timed_out`) is remembered (RFC 9520,
  decision 0236): for `config::failure_ttl` (1 s), doubling to `config::max_failure_ttl`
  (30 s) while it goes on failing. Until `result::expires` the same lookup gives the same
  failure with `from_cache` true, and asks no server; `resolver_stats::failure_hits`
  counts them. `set_servers` and `flush` forget them. New hazard: "A failure is
  remembered".
- **Changed**: `config::attempts` is 1 to 3 (RFC 9520 3.1), and a server given twice is
  one server. The constructor throws `invalid_argument` (`config_error`) for a config
  outside its ranges.
- Fix: the doubled wait stops at the longest duration and does not overflow.
- A lookup that finds no socket or no buffer, at any step, ends at once with
  `no_resources` (decision 0124 item 3). It waited out every attempt, 6 s by default. A
  send or receive that ends `no_buffer_space` was taken for a server's silence.
- `dns::resolver resolver(sockets, loop, buffers, config)` finds the types with GCC 14
  too, and so does the form with a stream source.
- Fix: a name of 64 to 127 labels never resolved. `reader::read_name` bounds the pointers
  it follows, not the labels (new: `max_labels`).
- Fix: the answer to a query sent before `set_servers` or `flush` went into the emptied
  cache.
- Fix: the TCP retry of a truncated answer needed a second buffer.
- An IPv4 or IPv6 address as the host is its own answer, with no server asked (RFC 1123
  2.1), in `resolve` and what is built on it: `named_endpoint`, `named_pool` and
  `connector`.
- `USAGE.md`, with examples over kernel sockets (`dns_first`, `dns_banner`, `dns_cost`)
  and on the simulated network (`dns_both`, `dns_trouble`, `dns_app_test`). The README has
  its behaviour in sections. New hazards in it: "An answer is not proof", "Lookups of one
  name at once help a forger", "Lookups must end before their resolver", "A name is read
  when its lookup starts", "`no_resources` comes at once" and "A silent first server
  delays every lookup".
- Fix: a racing connect whose second lookup's or an attempt's frame was refused panicked,
  as it left while its other children ran. It cancels them, waits for their end and then
  throws `out_of_space`.
- The IPv4 `connector` has a `coroutine_frame_allocator()` too: the default pool, where
  its frames came from already.
- The racing connect's children carry no async frame header (decision 0107 item 1): each
  child's promise holds its group's address plus `async_end_tag`, and what its body lets
  escape goes straight into the group. A program without throw-trace's capture gets their
  frames back to their size without the header (`dns_frames`). With the capture, a throw
  in the child's own body records no chain at the child but the connect's, at its rethrow
  (`dns_connect_trace_test`).

- The dual-stack `connector` is Happy Eyeballs (RFC 8305): the AAAA and A lookups in
  flight together, a 50 ms Resolution Delay for AAAA after A, the addresses sorted by
  RFC 6724's precedence and scope then interleaved, attempts raced 250 ms apart
  (`happy_eyeballs_config`, 100 ms to 2 s), the first connection winning and every other
  attempt canceled and reclaimed; NXDOMAIN now ends it at the first such answer, A having
  been asked too. Its decisions are `dns::happy_eyeballs` (`happy_eyeballs.hpp`), its
  frames come from a new `Frames` template parameter (the default pool), and its
  constructor takes the racing settings and the frames. The IPv4 connector is unchanged.

- `connector` over a dual-stack stream source (IPv6 endpoints): AAAA, then A (not after
  NXDOMAIN), the addresses tried with the families interleaved, IPv6 first (RFC 8305 4);
  `connection` takes the endpoint type (IPv4 by default). An IPv4 connector is unchanged.
  `parse_resolv_conf` into IPv6 addresses: both families, IPv4 mapped, link-local skipped
  (decision 0108 item 33).

- The testing server answers AAAA queries: a `host_record` with `address6` set has an AAAA
  record (and no A record when its `address` is unset); a name with no record of the type
  asked is no data, not NXDOMAIN.

- `named_pool` and `located_set`: every address of a name, for an NTP pool (decision 0108
  amendment A1). The testing server holds eight entries and answers a name as a rotating
  pool (`answer_max`, `rotate`, `turn`).

- `resolver.hpp` keeps the declarations and their contracts; the bodies of
  `parse_response` and of `resolver`'s and `named_endpoint`'s member functions moved,
  unchanged, into `detail/resolver_impl.hpp`, which it includes. No change in behaviour or
  API.
- `dns::connector` (`vtr/dns/connect.hpp`): a connection by name over a resolver and a
  stream source, each attempt bounded, its failures (`connect_status`) values.
- `dns::parse_resolv_conf` (`vtr/dns/resolv_conf.hpp`): the IPv4 name servers of a
  resolv.conf text; fuzzed by `dns_resolv_conf_fuzz`.
- `vtr/dns/testing/server.hpp`: the scripted server tests and twins share (it was
  sntp-tool's twin's own).
- Decision 0093 (arming a timer cannot fail): `stats().timer_failures` is removed; a
  lookup no longer ends `no_resources` for want of a timer.
- TCP retry of a truncated answer (RFC 7766 5; review P9A-17, `rfc1035.md` row 22): a
  fifth template parameter `Streams` (a `stream_source`; `no_streams` by default, with
  none of its code or fields) and a constructor taking it. One connection per retry,
  two-byte length framing, bounded by the attempt's wait and the pool's lease;
  `resolver::tcp_stats()` (`resolver_tcp_stats`). The judging of an answer moved into
  `judge` (shared by both transports).

## 0.1.0 (2026-12-10, unreleased; phase 9)

- First version: the DNS message codec (`vtr/dns/message.hpp`, moved from `mdns`, with
  `reader::seek`) and its fuzz target `dns_message_fuzz` (now also over the response
  parser); a stub resolver with a cache (`vtr/dns/resolver.hpp`): A and AAAA, CNAME
  chains, negative caching (RFC 2308), RFC 5452's ID, port and question checks, server
  failover, doubling timeouts.
- Review P9A (2026-12-11): a query's receive deadline that cannot be armed fails the
  attempt (`no_resources`) instead of waiting with no bound; an empty NOERROR without an
  SOA from a server that does not recurse, or with NS records (a referral), moves to the
  next server (`resolver_stats::referrals`; `response::referral`,
  `response::recursion_available`); a canceled lookup ends with `status::canceled`, and
  its send takes the token; `named_endpoint` over IPv6 falls back to the A record, mapped,
  when the name has no AAAA. Query ports are random per query on the native stack
  (netstack draws a peerless port with RFC 6056 algorithm 1), and
  `uring::udp_socket_source` gives kernel sockets; both pass the socket source contract
  (`vtr/io/testing/socket_source_contract.hpp`).

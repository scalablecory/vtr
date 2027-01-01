# dns

Status: preview (0.1.0). Decision 0043 (the resolver for IPv6 and NTP by name).

Names: target `vtr::dns`, include `<vtr/dns/...>`, namespace `vtr::dns`.

A DNS stub resolver with a cache, for A and AAAA records, over any datagram socket
source and timer service, and the DNS message codec it shares with `mdns`. It is not a
recursive resolver or a server. [USAGE.md](USAGE.md) shows it in use.

- The message codec (RFC 1035): names with bounded compression, questions, records, a
  bounds-checked writer.
- A resolver asking up to three servers in turn, each question on a fresh socket on a
  random ephemeral port with a random ID (RFC 5452), with positive and negative caching,
  and a failed lookup remembered for a while (RFC 9520).
- Optional TCP retry of a truncated answer (RFC 7766) through a stream source; without
  one, none of its code or fields.
- A connect by name: over IPv4 the name's addresses tried in turn, over a dual-stack
  stream source Happy Eyeballs (RFC 8305: both lookups at once, attempts raced), each
  attempt bounded, the ways it can fail told apart as values.
- The name servers of a resolv.conf(5) text, the names of a hosts(5) text, the names that
  no server is asked for, and a scripted server for tests and twins.
- `dns-linux` and `dns-windows` (`hal/`) put these together for a program on Linux and on
  Windows, and `net-config`'s `net::resolver` for a machine on the native stack. What the
  three share is here too: the lookup, short names, and a machine without IPv6.

API:

- `vtr/dns/resolver.hpp`: `dns::resolver<Sockets, Timers, Slots, Frames, Streams, Order>`,
  `status` with `describe`, `family`,
  `named_endpoint` (a service's endpoint by name), `named_pool` (every address of a name,
  an NTP pool's), `located_set`, `dns::build_query`, `dns::parse_response`.
- `vtr/dns/server_order.hpp`: `as_given`, `silent_last` and `silent_last_renewed`,
  the resolver's `Order`.
- `vtr/dns/hosts.hpp`: `find_in_hosts`, `known_here`. `vtr/dns/hosts_table.hpp`:
  `hosts_table`, for a long text.
- `vtr/dns/search_list.hpp`: `search_list`. `vtr/dns/either_family.hpp`:
  `either_family_sockets`, `either_family_streams`.
- For who makes another finished form: `vtr/dns/machine_resolver.hpp`,
  `vtr/dns/searching_resolver.hpp` (`system_result`, `system_files_stats`),
  `vtr/dns/followed_hosts.hpp`, `vtr/dns/files_error.hpp`.
- `vtr/dns/connect.hpp`: `dns::connector<Resolver, Streams, Timers, Frames>`,
  `connect_status`, `connection`, `connect_config`.
- `vtr/dns/happy_eyeballs.hpp`: `dns::happy_eyeballs`, RFC 8305's decisions with the time
  passed in, `happy_eyeballs_config`, `destination_precedence`, `destination_scope`.
- `vtr/dns/question_stream.hpp`: `dns::question_stream`, `stream_question`, `carrier`:
  many questions over one stream that the caller reads and writes, encrypted or not.
  `vtr/dns/edns.hpp`: `build_question`, `read_edns`, `parse_edns_response`, the OPT
  record.
- `vtr/dns/message.hpp`: the codec. `vtr/dns/resolv_conf.hpp`: `parse_resolv_conf`,
  `parse_search_line`, `parse_ndots`. `vtr/dns/testing/server.hpp`: the scripted server.
- Socket sources: `net::udp_socket_source`, `net::udp6_socket_source`,
  `uring::udp_socket_source`, `uring::udp6_socket_source` (contract
  `vtr/io/testing/socket_source_contract.hpp`); stream sources: `net::tcp_stream_source`,
  `net::tcp6_stream_source`, `uring::tcp_stream_source`, `uring::tcp6_stream_source`
  (contract `vtr/io/testing/stream_source_contract.hpp`). The resolver takes each through
  its form in `net::legacy` or `uring::legacy`.

Untrusted input: DNS responses from the network, fuzzed by its own target (`dns_message_fuzz`), and what a server puts on a stream (`dns_question_stream_fuzz`); resolver configuration text, fuzzed by `dns_resolv_conf_fuzz`; hosts files, fuzzed by `dns_hosts_fuzz`
Footprint gate: `dns_footprint`
Compliance matrices (`research/protocols/compliance/`): `rfc1035.md`, `rfc6891.md`, `rfc7766.md`, `rfc7858.md`, `rfc8305.md`, `rfc9520.md`.

## Files
- `include/vtr/dns/message.hpp`: names, the header, the reader and the writer.
- `include/vtr/dns/edns.hpp`: the OPT record of a question, padded or not, and of an
  answer.
- `include/vtr/dns/question_stream.hpp`: many questions over one stream, without the I/O.
- `include/vtr/dns/resolver.hpp`: the response parser, the resolver, the socket and
  stream source concepts, `named_endpoint`, `named_pool`, declared with their contracts.
- `include/vtr/dns/detail/resolver_impl.hpp`: the bodies of `parse_response` and of
  `resolver`'s, `named_endpoint`'s and `named_pool`'s member functions.
- `include/vtr/dns/detail/in_turn_impl.hpp`: a lookup, which asks the servers in turn.
- `include/vtr/dns/detail/over_connections_impl.hpp`: a question to one server over
  connections that are kept (`dns-over-tls` has them).
- `include/vtr/dns/detail/next_question.hpp`: `step_after`, the rule that says whom a
  lookup asks next, and what a "no such name" is worth.
- `include/vtr/dns/server_order.hpp`: `silent_last`, which of its servers were silent.
- `include/vtr/dns/host_text.hpp`: `host_text`, a name copied at the call, or made of a
  short one and a suffix.
- `include/vtr/dns/hosts.hpp`: `find_in_hosts`, the addresses of a name in a hosts(5)
  text, and `known_here`, the names that are answered without a server.
- `include/vtr/dns/hosts_table.hpp`: `hosts_table`, the same answers from a long text, by
  a table made in steps.
- `include/vtr/dns/followed_hosts.hpp`: `followed_hosts`, a hosts file that is read anew
  in steps while its old names hold.
- `include/vtr/dns/search_list.hpp`: the suffixes of short names, and which names they
  complete.
- `include/vtr/dns/either_family.hpp`: sockets and connections that are IPv6 ones where
  there is IPv6, and IPv4 ones elsewhere.
- `include/vtr/dns/machine_resolver.hpp`: what the three finished forms share: a resolver
  with its sockets and buffers, the calls, and the count of lookups under way.
- `include/vtr/dns/detail/shared_ports.hpp`: many questions over few UDP ports.
- `include/vtr/dns/detail/same_question.hpp`: one question for all who ask the same.
- `include/vtr/dns/detail/pace.hpp`: how fast questions leave.
- `include/vtr/dns/searching_resolver.hpp`: what `dns-linux` and `dns-windows` share
  beyond it: the order in which a name is looked for.
- `include/vtr/dns/files_error.hpp`: what keeps one of those two from being made.
- `include/vtr/dns/connect.hpp`: `connector`, a connection by name, over IPv4 or
  dual-stack streams (a connect's optional context goes to its lookups: the operation it
  is made for); the IPv4 connect's body.
- `include/vtr/dns/detail/connect_impl.hpp`: the dual-stack connect's bodies: the driver
  of `happy_eyeballs` and its lookup and attempt children.
- `include/vtr/dns/detail/race.hpp`: the race's children, coroutines the connect starts
  and does not await, which wake it when they end.
- `include/vtr/dns/happy_eyeballs.hpp`: RFC 8305's decisions with the time passed in,
  and RFC 6724's precedence and scope of a destination.
- `include/vtr/dns/resolv_conf.hpp`: `parse_resolv_conf`, the name servers of a
  resolv.conf text, `parse_search_line`, its suffixes, and `parse_ndots`.
- `include/vtr/dns/testing/dropped_readers.hpp`: a scenario for a system's own sockets,
  the task of a lookup that reads for others destroyed as their answers come.
- `include/vtr/dns/testing/server.hpp`: a scripted server over any datagram socket, for
  tests and simulated twins, which answers A and AAAA records and can answer a name as a
  rotating pool (`answer_max`, `rotate`).

## Ownership, cancellation, allocation
The resolver borrows the socket source, timer service and buffer pool (and the stream
source, with TCP); a socket lives until its question has a reply, another server is asked
or the lookup ends, and a lookup has one at a time; a TCP connection lives for one retry.
A lease holds the query and then the answer. A canceled token ends the lookup's wait at
once (the send and the receive both take it), and the lookup returns `status::canceled`.
It allocates nothing but its coroutine frames. The connector borrows the resolver, the
stream source and the timer service. A dual-stack connect owns its lookups and attempts:
their state is in its frame, it cancels them once the race is over (or the caller's token
is), and returns only after each has ended, so a canceled attempt's socket is closed after
its terminal completion and a stream that connected after the win is closed by the
connect. It must be awaited to its end (destroying it while children run is a contract
violation, asserted).

A resolver and a connector serve any number of coroutines of one thread at once, and have
no locks for a second one.

### Many lookups at once
A `resolver` takes a socket for each question. The three finished forms, which have
`machine_resolver` below them, do more, since a machine has few sockets and a program may
want a hundred names:

- **Few ports.** Never more than 12 are open (`detail::usual_ports`; `net::resolver` takes
  the stack's `udp_sockets` less the 4 that a machine needs), so there is always a socket
  for the rest. With one server the first six questions have a port each, and further ones
  join the port with the fewest. A port takes questions for 2 s (with three servers 3.4 s)
  and closes with its last one, however slow the servers are: the other six ports are
  opened that far apart, so that one can always be. When the system gives
  fewer sockets than that, a port may take questions for 12 s; with fewer than two for
  each server there is no such bound. One lookup reads the port for all, and passes that
  on when it ends, however it ends. All of them belong to one thread, as without it.
- **A server learns only the ports of questions to itself**, unless there are too few
  sockets for that: then a lookup is answered over another server's port.
- **What a forger has to guess is the same**: an answer counts for the one question that
  it repeats, whose port and ID were both drawn at random, and no two questions on a port
  to one server have the same ID. Who has found out a port, though, needs only the ID
  for each question on it.
- **One question** for each name and type, whose answer all get who want it meanwhile. It
  belongs to none of them: it goes on when the lookup that began it ends, and ends with
  the last that wants it. So requests that come one after another, each with less patience
  than the server needs, still bring the answer about. An exception in it is thrown by
  the lookup that has waited longest, and the question is asked anew for the others.
- **One lost packet is lost for all who wait for it**, until the question leaves again
  after 2 s. With a request for one name each 100 ms, a limit of 1 s and a server that
  takes 300 ms, 14 of 600 were not answered; with a name each it was 1.
- **That a server did not answer in time**, or that there was no socket, is told to those
  that have waited for half of the question's time or longer. For the others it is asked
  once more, when the failure may be forgotten (after a second, RFC 9520 3.2). So beside
  one dead server a lookup without a limit ends after 10 s, or 16 s at the worst when it
  joined another's question; beside two after 20 s or 30.75, beside three after 30 s or
  45.75.
- **A pace.** 64 questions may leave at once, and then one each 0.5 ms (`usual_pace`),
  counting those that are asked again. A thousand in one instant overran the 256 frames of
  a network card's queue on the simulated network: 768 names were found, half of them
  after 2 s or more. With the pace all thousand are, in 0.48 s. A lookup that ends while
  it waits for its turn sends nothing and takes nobody's time. One that waits to ask again
  still listens, and does not ask when its answer comes meanwhile.

An ICMP report on a shared port ends no question, since it does not say whose datagram it
is about: each waits for its answer or its time.

**A lookup is ended with its cancel token, not by destroying its task**, when others may
share its port. Then no answer is lost. With the task destroyed, io_uring may already have
taken one datagram for it, an answer to another lookup, which then asks again after 2 s
(`dns_linux_dropped_test`: up to one for each port; on Windows none was lost).

### A lookup
`resolve(host, family)` asks for A or AAAA records. It copies the name at the call and
takes a limit, a cancel token or both; `timed_out` is the limit's end.
`resolve(host, type, token)` is the form that `connector` calls: it reads the name at the
`co_await`. `resolve(host, type, token, watch)` is the same, and `watch` (a
`lookup_watch`) is told what the lookup waits on (decision 0244 amendment A4): each
server's answer and the deadline armed for it, as a `lookup_wait`, once the query has left
over UDP, and each wait's end. A host shows them as "answer from 10.0.0.1, 2.0 s left".
Only a lookup given a watch holds one in its frames, and nothing is stored in the
resolver.

- An address as the host ("192.0.2.1", "2001:db8::1") is its own answer for its type,
  `max_ttl` long, and no data for the other (RFC 1123 2.1): no server is asked, or needed.
- A cached answer is returned while its TTL runs (names compare without case).
- Otherwise each server set by `set_servers` is asked in order, each with its own socket,
  so its own ephemeral port drawn at random by the socket source, and a random ID (RFC
  5452 9.2, 10; from a generator keyed by `config::seed`, which has no default), waiting
  `timeout` (2 s) in the first round and twice that in each later one, for `attempts` (3)
  rounds, the most that RFC 9520 3.1 allows (a server given twice counts as one). So a
  lone silent server costs 10 s, and each further one as much. Every receive has its
  deadline (arming one cannot fail, decision 0093).
- A server that has not replied and is the next to be asked, as a lone one is, gets the
  same packet again: same socket, same ID. So its answer to the first packet counts when
  it comes after the second was sent.
- An answer counts only from the address and port the query went to (the server's
  configured port, 53 when given as 0), with the ID and question repeated (RFC 5452 9.1).
- SERVFAIL, REFUSED, FORMERR or NOTIMP moves to the next server, as does an empty NOERROR
  without an SOA that is a referral (NS records in the authority section) or comes from a
  server that does not recurse (RA clear: a lame server; RFC 2308 2.2, RFC 1034 5.3.3). An
  empty NOERROR without an SOA or NS records from a recursive server is no data (RFC 2308
  2.2, type 3), not cached.
- A lookup fails when no server of the list as it is now may still say something. One that
  replied with a failure is asked again only when another was silent since: at once it
  would say the same. So servers that all replied with one end it `server_failure`.
- "No such name", or no address of the kind, is sure only when the first server of the
  list said it: a company's first server knows names that its second does not. When
  another one says it, a server before that one is asked first when it has not been, or
  once more when it was silent. When it failed, or was silent to the end, the no is given,
  and held as a failure is (below): for `failure_ttl` (1 s), doubling to `max_failure_ttl`
  (30 s) while the name is asked for again, and never longer than the no's own time. One
  that is known as silent at that moment is not asked for it, and the no is given at once
  and held so too; for `as_given` that is one that missed a question of this lookup. The
  no ends early when a server before the one that said it answers any question, and with
  `set_servers` and `flush`.

  What a program meets while the first server is dead: with `as_given` a name that does
  not exist, and the IPv6 address of a name that has none, cost 2 s when they are asked
  for, then nothing for 1, 2, 4, 8, 16 and at last 30 s, and 2 s again. A program that
  asks once a second for an hour sends 117 questions to each server. With `silent_last`
  such a question goes to the second server at once and takes no time.
- A server that no query can be sent to, for want of a way there, costs no time: the next
  one is asked at once. Only a round of which no query could leave takes its 2 or 4 s.
- A lookup sees each `set_servers` before its next question: a server that is new comes
  next, with three questions of its own; one that is gone is asked no more, and what it
  said does not count; with none it goes on with those that it has. Nine questions are the
  most.
- No socket or no buffer ends the lookup at once with `no_resources`, and no further
  server is asked (decision 0124 item 3); counted as `no_socket` and `no_buffer`. But a
  question that the socket refuses for want of room (a full network card) is sent again
  within the server's time, after 1 ms and then twice as long each time, up to 64 ms; each
  refusal counts as `no_buffer`. `host_unreachable` is tried again for some 60 ms only: a
  stack also says it while it asks for too many other neighbors.
- CNAME chains in the answer are followed (up to 16 links), and the TTL is the least of
  the chain and the addresses. An answer with a loop or a longer chain is a failure of
  that server, at once: the next one is asked. TTLs with the top bit set count as 0 (RFC
  2181 8).
- Answers are cached for at most `max_ttl` (1 day); a TTL of 0 is used once and not kept.
  NXDOMAIN and no-data answers are cached for the least of the SOA's TTL and its MINIMUM
  (RFC 2308 5), at most `max_negative_ttl` (1 hour), and not at all without an SOA. A full
  cache gives up the entry that ends first. `set_servers` and `flush` empty it, and the
  answer to a query sent before is given to its lookup and not kept.
- A lookup that ends `server_failure` or `timed_out` is remembered in the cache too, by
  name and type (RFC 9520 3.2, decision 0236): the same lookup gives that status again,
  with `from_cache` true and no server asked, until `expires`. That is `failure_ttl` (1 s)
  on, doubling to `max_failure_ttl` (30 s; both up to 300 s) while the lookup goes on
  failing; an answer, or `max_failure_ttl` without a lookup that failed, starts it anew.
  `set_servers` and `flush` end it: a host calls one when its link or address is back. Not
  remembered is a lookup of which no query left the host. A failure takes the entry of
  another failure before an answer's, so names that fail, whoever chose them, push out one
  answer at most.

With `silent_last` as its `Order` a resolver asks the servers in another order when one is
dead: after two questions in a row without a reply a server is asked last for five
minutes, then one lookup tries it in its place. When all are silent the order is the given
one. `flush` forgets which were silent; `set_servers` keeps it of those that stay.
`silent_last_renewed` has `look_before_each` too, for whoever must look for the servers.
With `as_given`, the default, none of this is in the program.

`known_here(name, family, hosts, now)` answers what no server is asked for, in this order:
`localhost` and the names under it (127.0.0.1 and ::1, RFC 6761 6.3), the names of a
hosts(5) text, `.local` (`local_name`: RFC 6762 22.1), `.invalid` and `.onion` (no such
name: RFC 6761 6.4, RFC 7686 2). It gives nothing for the rest, an address as text
included. The resolver does not call it: the finished forms do.

`find_in_hosts` reads the text through at each call. `hosts_table` owns a text and says
the same of it. One of up to 4 KiB it reads through too, and has no memory besides. For a
longer one its `step`, called until `ready`, makes a table of 16 bytes for each name. A
step reads 16 KiB, takes 256 names or makes 16 KiB of the table, whichever ends first:
some ten microseconds. The table's hash is keyed, as a blocking list is written by
strangers.

`system_resolver` completes a name without a dot: each suffix of its `search_list` in
turn, in the hosts file and at the servers, then the name as it is. Only "no such name"
leads on to the next. A name with a dot is whole (RFC 1535), unless the system's settings
want more dots than it has (`ndots`, `search_order`). `resolver` and `net::resolver` never
complete one. A name under `.local` is asked of the servers only when it is under a suffix
of the list that ends in `.local` itself, as `db.shop.svc.cluster.local` under
`cluster.local` (`search_list::has_domain_of`). The suffix's own name is not, nor any name
for the suffix `local`: a computer of the local network may be called so. RFC 6762 3 wants
all of them asked by multicast. That is left on purpose, as it would tell the local
network of a cluster's names and let anybody there answer (decision 0248 item 10).

A truncated answer (TC set) is asked again over TCP when the resolver has a stream source
(RFC 7766 5, RFC 1123 6.1.3.2), and is a failure of that server without one. The retry is
one connection to the same server and port for that one question, a fresh ID, each message
behind its two-byte length (RFC 1035 4.2.2), the connection closed once the answer is in.
The exchange, from the connect to the answer's last byte, is bounded by the attempt's wait
(2 s, then 4 s); its answer is judged as a UDP one, and cached from when the TCP query
went out. A refused, reset or early-ended connection, a length under a DNS header (12) or
past the pool's lease, an answer with TC set again or not matching the query fails the
attempt at once and the next server is asked; a deadline that runs out is a timeout
(`resolver_tcp_stats`: `queries`, `failures`, `timeouts`, `too_long`).

The finished forms, and a `resolver` whose sockets are in `with_edns`, ask with EDNS (RFC
6891): an answer of up to 1,232 bytes, or as many as the pool's buffers hold, comes in one
packet instead of over TCP. A lookup's first question to a server has the OPT record. A
server that says it does not know it (FORMERR without such a record, or NOTIMP) is asked
again at once without. One that says nothing gets the question without it when the wait is
over, by the same ID and port, and an answer to either counts. So a server that drops
questions with an OPT record costs 2 s for each name that is not in the cache: nothing is
remembered of it.

`named_endpoint` gives a service's endpoint by name: A for IPv4 endpoints; AAAA for IPv6
ones, then the A record at its mapped address when the name has no AAAA (no data).
`named_pool` gives every address of a name: A records for IPv4 endpoints; AAAA then A,
mapped, for IPv6 ones; at most the span's size, with the answers' earliest expiry
(`located_set`), or nullopt when no lookup gave an address. `parse_resolv_conf(text, out)`
gives the IPv4 `nameserver` addresses of a text, in order, or, into IPv6 addresses, those
of both families (IPv4 mapped, link-local ones skipped); the host reads the file.

### A connect by name
`connector::connect(host, port, token)` resolves the name's A records and connects to each
address in the answer's order until one takes the connection, each attempt bounded by
`connect_config::attempt_timeout` (5 s). Over a dual-stack stream source (IPv6 endpoints,
chosen at compile time) it is Happy Eyeballs (RFC 8305):

- The AAAA query and at once the A query are in flight together; a positive AAAA answer
  starts the first attempt at once, a positive A answer first waits
  `happy_eyeballs_config::resolution_delay` (50 ms) for AAAA.
- The addresses, the A records' mapped, are sorted by RFC 6724 6's rules 6 (the default
  policy table's precedence), 8 (the smaller scope) and 10 (the order received), then the
  families interleaved from the first's (a First Address Family Count of one); an answer
  that comes once attempts run joins the addresses not yet tried, the other family than
  the last attempt's next.
- Attempts start `attempt_delay` (250 ms; 100 ms to 2 s) apart while one is in flight, or
  10 ms after the last once none is, and run concurrently, each to its `attempt_timeout`.
- The first connection wins: every other attempt and a lookup still asked are canceled,
  and the connect returns once each has ended, closing an attempt that connected after the
  win.
- NXDOMAIN or a bad name with no address yet ends it at once (RFC 8020). With no address
  the status is the first failed lookup's (AAAA's before A's), or `name_not_found` when
  each said the name has none (`local_name` for one under `.local`).

Over IPv4, `connector::connect_watched(host, port, token, watch)` is `connect` with
`watch` given to each attempt's connect, for a stream source that takes one (netstack's
`tcp_stream_source`, whose `net::tcp_watch` is told the wait for the SYN-ACK and its
deadline). The dual-stack race takes no watch.

### Errors
`resolver::resolve` returns every outcome as a `status` in its `result`, and
`connector::connect` as a `connect_status`: `connected` (the stream and the peer),
`name_not_found` (NXDOMAIN, no data, an answer with no address or a name that is not
valid), `local_name` (one under `.local`, which no server is asked for: `mdns` finds it),
`resolver_timeout`, `resolver_failure`
(SERVFAIL, REFUSED, a truncated answer without TCP, no servers), `no_resources` (no socket
or buffer for the lookup), `connect_failed` (every address refused, unreachable or past
its bound) or `canceled`. They are values because a server, or whoever answers for it,
chooses how often they come. `timed_out` means that no usable answer came in time: also
where answers came and were ignored, or no query could leave (an interface that is down).
`bad_name` is also the answer for a record type other than `type_a` and `type_aaaa`.

The resolver's constructor throws `invalid_argument` with a `dns::config_error`, which
names the field, for a config outside its ranges.

Both throw `out_of_space` (`no_space`) for a refused coroutine frame, and what the socket,
timer or stream source throws beyond its `legacy` form. Over dual-stack streams the first
such exception ends the race, is kept while the other children are
canceled and end, then rethrown, and later ones are released; the refusal of a lookup's or
an attempt's frame likewise throws once the others have ended. With throw-trace's capture
linked, a child's exception from a task it awaits records the task and the child (a child
has no async frame header and ends the chain: decision 0107 item 1); one thrown in the
child's own body records no chain at the child and gets the connect's chain at its rethrow
(`dns_connect_trace_test`).

## Limits and frames
- Fixed limits: 3 servers (more are dropped), `Slots` cached answers and failures (8 by
  default; 0 keeps no answer and one failure), 3 rounds over the servers, 4 addresses per
  answer, 16 CNAME links.
- Buffers: one lease at a time for each lookup: the query's, then each datagram's, then
  the TCP retry's. A dual-stack connect's two lookups hold one each.
- Frames: from the resolver's `Frames` allocator (a template parameter, the default pool
  by default), two for a lookup that asks a server and one for a cached answer, fewer with
  an optimizing Clang; `dns_cost` counts them and their bytes, and the resolver's. A
  dual-stack connect takes from the connector's `Frames` (likewise) its own frame (unless
  awaited into its caller's under an optimizing Clang), one per lookup (2) and one per
  attempt started (at most 2 x `max_addresses`, 8), each freed when it ends;
  `dns_connect_dual_test` counts them, and `dns_frames` holds the lookup's and the
  attempt's frames to their size with no async frame header (`tests/frames.json`). The
  IPv4 connect's frame is the default pool's, and so is any frame of the stream source's
  own: `uring::tcp_stream_source` has one for each connection it makes.
- Frames of the finished forms: each question that lookups share has one, from the default
  pool, for as long as somebody wants its answer: 3,928 bytes in an image (Clang), in
  which the resolver's lookup lies. Each lookup that waits for it has 512 bytes for that.
  A refused one is `out_of_space`, thrown by the lookup that would begin the question.
- Concurrency: a dual-stack connect has at most 2 lookups and as many attempts as
  addresses in flight; its decisions (`happy_eyeballs`) hold 8 addresses.

## Known hazards
- **An answer is not proof.** Without DNSSEC, a name server, or someone who can read the
  query on its way, can answer what they like. The random ID and port make it improbable
  for those who have to guess: of 65,536 IDs times the ports the system draws from (28,232
  by Linux's default range, 32768 to 60999), a forged datagram hits one in 1.85 billion
  while a query is out. Authenticate the peer (TLS).
- **Lookups of one name at once help a forger** in `resolver` itself. Each sends a query
  of its own, and a forged answer need only match one of them: with 100 out, its chance is
  100 times as large (RFC 5452 5). Where others decide what is looked up, and how often,
  let one coroutine ask and the others wait for it. The finished forms (`net::resolver`
  and the `system_resolver`s) do so.
- **Lookups must end before their resolver.** It does not count those under way. One that
  outlives it, a task spawned and not waited for, uses freed memory; the buffer pool's
  assertion at its end (`stats_.live_bytes == 0`) usually finds it first.
- **A name is read when its lookup starts** in `resolve(host, type)`, at the `co_await`
  and not at the call: a task kept for later must not outlive the text. The forms with a
  `family` copy it at the call.
- **No TCP without a stream source.** A resolver built with the default `no_streams`
  cannot resolve a name whose answer does not fit in 512 bytes, or 1,232 with `with_edns`;
  the servers' truncated answers count as failures. With one, an answer over TCP is
  bounded by the pool's lease (2048 bytes in a typical pool; a longer one fails,
  `too_long`).
- **`no_resources` comes at once**, so a caller that repeats the lookup pauses first: a
  loop that does not would spin until a buffer or a socket is free.
- **A failure is remembered**, for up to `max_failure_ttl` (30 s) once it has lasted. A
  host whose link was away calls `flush` when it returns, or names that failed meanwhile
  go on failing that long. And a remembered failure comes at once: a loop that repeats the
  lookup pauses first.
- **A silent first server delays every lookup** that the cache does not answer: the
  servers are always asked in the order given, unless the resolver has `silent_last`.
- **The cache is flushed by `set_servers`.**

## Not supported

TCP for anything but a truncated answer's retry (no TCP-first queries, no pipelining or
connection reuse, RFC 7766 6.2.1: each retry opens its own connection; `question_stream`
has both, for who brings the stream), DNSSEC validation, record types other than A and
AAAA, the options of resolv.conf but `ndots`, short names, a hosts file or `localhost` in
`resolver` itself (`system_resolver` has them), merging concurrent identical lookups in
`resolver` itself (each asks on its own; the finished forms merge them), and more than
`max_addresses` (4) addresses per answer (the rest are counted in `response::dropped`,
which `result` does not carry). Of Happy Eyeballs (RFC 8305,
`research/protocols/compliance/rfc8305.md`): RFC 6724 6's rules that need each
destination's source address (1 to 5, 7 and 9: no stream source gives it), answers
processed after the connect for the cache (section 5's 1 s), servers ordered by family or
more than three (section 3.1), NAT64 and DNS64 (section 7), and a First Address Family
Count other than one.

## Verification
`dns_test` runs scripted servers over a simulated segment: caching, CNAME chains, negative
caching, failover, timeouts, forged answers, the TCP retry, addresses as hosts, the source
contracts, the parser's limits, `named_pool`, and a watched lookup's waits.
`dns_exhaustion_test` (16 cases) takes the buffers and sockets away at each step of a
lookup, and makes resolvers without naming their types. `dns_failures_test` (20 cases)
checks what is remembered of a failure, and of a "no" that is not sure, and for how long,
and the config's ranges. `dns_sweep_test` (9 cases) stops a lookup, or changes its
servers, at every 5 ms; destroys its task at every 10; refuses each frame; floods it with
forgeries; asks for a year; and cuts an answer that comes late. `dns_late_test` (4 cases)
has a slow server and a silent one: late answers, and the waits. `dns_order_test` (37
cases) lets servers die, come back and change under `silent_last`, `dns_rule_test` (3
cases) compares what a lookup says with a plain model over 52,871 cases of what two and
three servers do, how their list changes and who else asks. `dns_shared_ports_test` (1
case) runs crowds of lookups over shared ports and, in the same world, over a port for
each: every one ends alike and at the same nanosecond. `dns_pace_test` (4 cases) compares
when questions leave with the rule, `dns_crowd_test` (33 cases) lets one of many fail: its
port, its ID, its connection, the lookup that began a question for others. It also sends
requests with little patience after one another for one name (`dns_crowd_memory_test`, 1
case, refuses each frame while such lookups begin), and counts, over
minutes of silent servers, the open ports and how old one is that takes a question, and
runs minutes of names that many want, at random, against what their servers say.
`dns_search_test` (13 cases) checks the search line, `ndots` and completed names,
`dns_words_test` (6 cases) checks names copied at the call, limits and the texts of
outcomes, `dns_hosts_test` (11 cases) hosts files and special names,
`dns_hosts_table_test` (15 cases) long ones, against the plain search. `dns_connect_test`
(19 cases) connects by name over IPv4, a watched connect's watch told the SYN-ACK's wait,
`dns_connect_dual_test` (27 cases) over dual-stack streams, with the races over timed
lookups and simulated connections, and in each a connect's context given to its lookups;
`dns_happy_eyeballs_test` (15 cases) checks the decisions alone, `dns_connect_trace_test`
(2 cases) what a child's exception records, `dns_resolv_conf_test` the resolv.conf texts.
`dns_edns_test` (14 cases) has servers that know EDNS, refuse it, or say nothing to it.
`dns_question_stream_test` (20 cases) checks a stream's questions byte for byte and what a
server may do to it, and runs 20,000 random scripts against a slow model
(`fuzz/stream_model.hpp`), which `dns_question_stream_fuzz` uses too.
`dns_message_fuzz` fuzzes the reader and `parse_response`, `dns_resolv_conf_fuzz` the
resolv.conf parser, `dns_hosts_fuzz` the hosts reader. The examples run against kernel
sockets and on the simulated network, `examples/sntp-tool` against dnsmasq and in its twin
`sntp_sim`. Evidence: `tests/README.md`; mutations: `tests/mutations.json`.

## Benchmarks

2026-12-10, Intel Core i7-4810MQ (2.8 GHz, 8 hardware threads, not pinned), clang 20
optimized (linux-clang), fastest of 5 runs at a 1-minute load average near 1.6.
Reproduce with `tools/bench/collect.py dns_bench`. Parsing walks the answers once per
CNAME link and compares names without case, so a chained answer costs a few hundred
nanoseconds; a lookup happens once per TTL, not per packet.

| Benchmark | ns/op |
|---|---|
| build query | 4.4 |
| parse response (CNAME and two addresses) | 629.8 |

# mdns

Status: preview (0.4.0). Decisions 0021, 0022, 0044.

Names: target `vtr::mdns`, include `<vtr/mdns/...>`, namespace `vtr::mdns`.

A Multicast DNS responder (RFC 6762) for one host name, `<name>.local`, and up to 8
service instances under it (DNS-SD, RFC 6763), for a machine whose network stack is in the
program or that has a UDP socket on port 5353. And a table that follows who else offers a
service, `browse_table`, for whoever has such a socket. [USAGE.md](USAGE.md) shows the
responder in use.

- Generic over any `io::datagram_socket` bound to port 5353 and any `io::timer_service`:
  the same code runs over the native stack's UDP and over an io_uring socket.
- Over an IPv4 socket it owns the name's A record; over a dual-stack one also an AAAA
  record for each usable IPv6 address, up to 4.
- It checks the names before it uses them, renames on a conflict, announces, answers, and
  says goodbye.

API:

- `vtr/mdns/responder.hpp`:
  `mdns::responder<Socket, Timers, Observer, Frames, MaxServices>`: `set_services`,
  `message_size`, `run`, `hostname`, `instance_name`, `current`, `guest`, `awaits_holder`,
  `stats`, `address_changed`, `link_changed`; `config`, `service`, `ipv6_options`,
  `state`, `address_change`, `responder_stats`.
- `vtr/mdns/own_messages.hpp`: `own_messages`, which of the messages heard are our own.
- `vtr/mdns/browse.hpp`: `mdns::browse_table<Memory, Note>`: `heard`, `write_question`,
  `take_news`, `next_due`, `next_question`, `next_news`, `each`, `ask_anew`, `doubt`,
  `stats`, and for a driver of several tables `take_change`, `view`, `look_again`,
  `each_note`; `browse_config`, `service_types`, `service_news`, `service_change`,
  `service_view`, `browse_stats`, `no_limit`.
- `vtr/mdns/hash_tree.hpp`: `hash_tree`, `hash_node`: objects found by the hash of a name;
  `name_hash` and `same_name`, by which upper and lower case are one.
- `vtr/mdns/text_entries.hpp`: `entry_of`, `each_entry`, `each_string`, `text_entry`: what
  a service says about itself, by name.
- `vtr/mdns/shown_text.hpp`: `shown_text`, `shown_name`, `steers_display`: a stranger's
  name or text as one that is safe to show.
- `vtr/mdns/names.hpp`: `valid_hostname`, `valid_service_type`, `valid_txt`.
- `vtr/mdns/text_error.hpp`: `text_error`, what is wrong with a name or a service.
- `vtr/mdns/answer.hpp`: `addresses_in`, `address_in`, `answered_addresses`: the answer to
  a question for one host's addresses.
- `vtr/mdns/trouble.hpp`: `trouble`, why a machine has no name.
- On the native stack `net-config` makes one object of these.
- The DNS message codec it uses is `vtr/dns/message.hpp` in the `dns` library.

Untrusted input: DNS messages from the network, fuzzed by `mdns_responder_fuzz`, by `mdns_browse_fuzz`, by `mdns_text_fuzz` and by `dns_message_fuzz` of the `dns` library.
Footprint gate: `mdns_footprint`
Compliance matrices (`research/protocols/compliance/`): `rfc6762.md`, `rfc6763.md`, `rfc1035.md`.

## Files

- `include/vtr/mdns/names.hpp`: the host label, service type and TXT checks the responder
  applies to what its composition gives it.
- `include/vtr/mdns/responder.hpp`: `responder`, `config`, `service`, `ipv6_options`,
  `responder_stats`, declared with their contracts.
- `include/vtr/mdns/detail/responder_impl.hpp`: the bodies of `responder`'s setup,
  probing, announcing and record writing.
- `include/vtr/mdns/detail/split_writer.hpp`: one message as several datagrams.
- `include/vtr/mdns/detail/responder_answer.hpp`: the bodies of `responder`'s handling of
  a received message: conflicts, tie-breaks, known answers, rate limits, deferred answers.
- `include/vtr/mdns/detail/responder_guest.hpp`: the bodies of what `responder` does
  beside other programs of its computer.
- `include/vtr/mdns/own_messages.hpp`: `own_messages`, the list of what was sent.
- `include/vtr/mdns/browse.hpp`: `browse_table` and what it tells, declared with their
  contracts; the bodies: `include/vtr/mdns/detail/browse_impl.hpp` (the tables and the
  news), `include/vtr/mdns/detail/browse_heard.hpp` (the messages that come) and
  `include/vtr/mdns/detail/browse_asks.hpp` (when it asks, and what).
- `include/vtr/mdns/detail/browse_records.hpp`: how long a record is believed, the
  order of questions, and what an NSEC says.
- `include/vtr/mdns/hash_tree.hpp`: `hash_tree`, a search tree over keyed hashes, whose
  links are in the objects, and the hash and comparison of names.
- `include/vtr/mdns/shown_text.hpp`: a stranger's name as text that is safe to show.
- `include/vtr/mdns/text_entries.hpp`: the entries of a TXT record.
- `include/vtr/mdns/text_error.hpp`: the codes for a name or service that is not allowed.
- `include/vtr/mdns/answer.hpp`: `addresses_in`, and which addresses a host can have.
- `include/vtr/mdns/trouble.hpp`: `trouble` and its words.
- `include/vtr/mdns/testing/browse_messages.hpp`: messages of other hosts, for tests.

## Ownership, cancellation, allocation

The responder borrows its socket, timer service, address context and `buffer_pool`, and
keeps the pointers in `config::hostname` and in each `service`: all must outlive it.
`run(stop)` returns when `stop` is canceled, after it has sent goodbyes; every wait inside
it is canceled with it. It may be called again after it has ended, also by an exception,
and then checks and announces the name as the first time. Nothing but the coroutine frames
is allocated.

`run()` takes one lease for its receives when it starts and holds it until it ends,
reusing it after each message, so the receive loop never finds the pool dry (decision
0124). A receive failure that the socket throws gives the lease back as it unwinds; after
the failure's pause the next receive takes one again. Each send takes one lease, which the
socket operation owns until it completes. An answer that finds no buffer is not sent (mDNS
tolerates loss). A probe or announcement that does not go out is not counted and is sent
again at the next interval, so the name is never claimed without its probes having been
sent.

### The name

- It waits for an address, then a random time up to 250 ms (a generator keyed by `seed`,
  which has no default), and probes three times at 250 ms, the first asking for a unicast
  answer (QU).
- A lost simultaneous-probe tie-break waits 1 s and probes again (8.2). A response that
  defends the name while it is probed renames to `name-2`, `name-3`, ..., 1 s apart,
  within 8.1's limit. A conflicting response after probing sends the same name back to
  probing (9). Goodbyes (TTL 0) are no claims.
- Two announcements, a second apart. Goodbyes for what was announced on stop, on a rename
  and when the addresses go (10.1), to the group of each family that still has an address:
  without one nothing is sent, since 0.0.0.0 is no source. A new address is announced with
  the cache-flush bit instead (8.4).
- `link_changed(true)` probes and announces again (13).
- The address is read every `config::address_poll` (1 s). A composition that calls
  `address_changed()` whenever it may have changed sets it to zero, and an idle responder
  then takes no timer wakeups.
- An observer with `state_changed(state, hostname)` is told of every state change. One
  that also has `addresses_changed(change, hostname)` is told of each change of the
  records' addresses, before the state change that it causes: the whole set, and the
  addresses gained and lost. One with `waiting(wait)` and `waited()` is told what the
  responder waits on: the probe interval after each probe, with the deadline of the next
  step (decision 0244). What an observer lacks is not compiled.

### Answers

- Multicast answers carry cache-flush records, each at most once a second, or every 250 ms
  to a probe, which is a query whose authority section names a name it asks about (6). QU
  questions are answered by unicast, or by multicast when the record was not multicast
  within a quarter of its TTL (5.4). Queries from another port than 5353 are answered by
  unicast with the question echoed and TTL 10, each of them (6.7). A query to the group
  from off the subnet gets neither: it is answered to the group, at the group's rate (11),
  so that nobody can aim answers at a host elsewhere.
- Queries for other types of our names get an NSEC record that lists the types we have,
  and address answers carry it as additional data (6.1).
- Known answers with at least half our TTL are suppressed. A truncated query's answer
  waits 400 to 500 ms for its continuation (7.2), from the same host only while the plan
  is that one querier's; a multi-question query's waits 20 to 120 ms (6.3). Our own record
  seen with under half its TTL is announced again (6.6).
- Everything is sent with IP TTL 255 (11) when the socket has `set_ttl`, as the native
  stack's and io_uring's do.
- Ignored: a nonzero OPCODE or RCODE, responses from other ports than 5353, unicast
  responses that do not answer our QU probe of the last 2 s, and, with `config::on_link`,
  unicast messages from off the subnet. Records of another class and addresses of the
  wrong size are no conflict.

### Beside other programs of the computer

On a system, a program shares port 5353 with others, the system's own responder among
them, and hears its own messages. Its observer says so with `echo_of`, `sent` and `is_own`
(`responder.hpp`), and keeps an `own_messages`. Then:

- Another program's messages are heard, though they have our address: when one gives up
  the name that we have too, we announce it again (6.6).
- Two programs that say the same of the name both answer for it (9). When another one says
  other addresses of this computer than we do, or not all, `guest()` is true: it alone
  answers for the name, and our services point at it. Another machine's address is a
  conflict as always.
- A guest asks for the name at 80, 85, 90 and 95 % of the life of the other's records, and
  takes it when nobody answers, or a second after a goodbye.
- When the name is the computer's own (`is_computers`), the responder begins as a guest
  and says no address, for the system's responder may be starting too and take one for a
  conflict. It asks at once, after 1 and after 3 s, and takes the name after 7 s; a
  goodbye, a sleep and a link that comes back begin that anew. `awaits_holder()` is true
  until somebody has answered.
- No probe asks for a unicast answer, and a program of this computer that asks for one
  gets it by the group (15.1).
- When two links turn out to be one cable, each link's addresses are announced again
  unless they were a second ago (14).

### Following a service

`browse_table` has no socket, timer or task: it is given messages and the time, and says
what to send, what is new and when to look again. A responder's observer with
`heard(message, from)` gives it the messages, since port 5353 can be bound once.

- It follows one type, or up to four of them.
- It asks for its type after 20 to 120 ms, a second later, then after twice the pause each
  time up to an hour (5.2), with what it knows as known answers (7.1), in several messages
  when one is too small (7.2). It does not ask what another host has just asked (7.3).
- A record that lives a minute or longer is asked for again at 80, 85, 90 and 95 % of its
  life, one of ten seconds or longer once, a shorter one never; when the time jumps over
  several of these, once. A part that is missing is asked for after a second, then after
  twice the pause each time, up to an hour.
- What its owner says that it has not, in an NSEC record (6.1), is not asked for: an
  address of a kind, a place, or a text. So a service without a text is told of at once,
  not after 1.3 s, and a host without an address costs the network no questions; the
  search for a printer that sends its address with its name is no sooner for it. That is
  believed for as long as the record says, for two minutes at the most, for each of these
  by itself, and never against a record that is known and alive. Then the part is asked
  for again, a text twice: anybody in the network can send such a record. So a device
  that answers each time that it has no text is asked some 28 times a day. In the second
  after its goodbye a record counts as alive: a device that takes one back and denies it
  in one message is asked for it once more. An NSEC of another form than the one that the
  standard asks everybody to read is passed over.
- A text that nobody sends is asked for twice, and then counts as empty until one comes: a
  device that has none is not asked all day, also when an NSEC says later that it has one.
- A host is asked for once, however many services are there. One that said only an address
  which it gave itself (169.254.x.x, `fe80::`) is asked twice whether it has others.
- A service is told of once it is whole: name, host, port and an address. A goodbye counts
  after a second (10.1). Another host or port replaces the one known only with the
  cache-flush bit, and only when that is older than a second or the same neighbor says it,
  so that one which takes another host name is there all the time; addresses with that bit
  end the older ones of their family in a second, and without it join them (10.2). A port
  of 0 is no service, and ends one that was there: a printer without LPR keeps its name so
  (RFC 6763 8). Nothing about such a name is asked for.
- All addresses of a host are kept, each with its own life; one is enough. With
  `browse_config::ipv6` the IPv6 ones are among them. `take_news` gives the first of each
  kind (IPv4, IPv6, link-local), `view` all of them. With `browse_config::texts` a service
  is told of with its text, or without one a quarter of a second after the second question
  for it.
- After `doubt()` (the computer slept, the cable was out) what is known ends within the
  time given unless it is heard again, and is not sent as a known answer meanwhile, so
  that who has it answers (10.4).
- Each service takes one block of 464 bytes from `Memory`, the frame pool unless the
  program names another, and one for its text; each host one of 528, and one for each
  address; all go back with the table. Their number has no bound but the memory, unless
  the program sets `browse_config::most`; then one source address may have more than half
  of them only until another needs one. When all are taken, the one that has been
  incomplete the longest goes, but no whole one, and none whose end the program has yet to
  hear of. `stats()` counts what found no place, and the table asks for its type again
  within a second and a quarter of when one is free. A driver of several tables says with
  `keep()` which names it has shown: they take no place, and no other comes in theirs.
- What found no memory is asked for again: a service after a second, then after twice as
  long each time, an hour at most; a host, an address or a text like one that is missing.
- Questions about incomplete services and hosts go out for six of them a second at most,
  whatever comes. First questions go before repeated ones, and the senders of the services
  take turns, so a stranger's many names do not hold back a printer's.
- A message costs about log2(n) steps for each of its records among n services. The names'
  hashes are keyed by `browse_config::seed`, so nobody can choose names that make it more.
- In `name` and `host` a question mark stands for each character that would steer a
  display (controls, ends of lines, changes of the direction of writing), each that nobody
  can see (a space without width, which makes two names look the same), and each byte that
  is not UTF-8. `label()` has the name as it was sent.
- The constructor throws `invalid_argument` (`text_error::service_type`) for a type that is
  none. Nothing else throws: what comes from the network is counted or passed over.

### Both address families

Probes and announcements carry every record and go to the group of each family in which
the host has an address. A multicast answer goes to the group of the family of its query,
and an answer for one family's records carries the other's as additional data (6.2). Known
answers take out only the records that they name; A, AAAA and NSEC answers are
rate-limited separately, per family. A record of our name of a type that we own, with
other data, is a conflict; one of a type that we do not own is not. The tie-break compares
both sides' A and AAAA records sorted (8.2). When every address of a family goes, its
records get a goodbye. Link-local IPv6 sources are on the link. A composition gives the
addresses through `ipv6_options`: `net::interface_ipv6_addresses` and
`net::interface_on_link6` on the native stack.

### Services

`MaxServices`, the fifth template parameter (0 by default, at most 8), makes room for that
many instances, set with `set_services` before `run`. Zero compiles none of it.
`set_services` returns false for too many, a missing field, control characters in a title,
a malformed type (RFC 6335 5.1) or TXT data, and for a service whose own probe (its
question and the records proposed for it, the name at its longest) would not fit into
`message_room()`: one packet of `config::mtu` (1500 bytes) or one buffer of the pool, the
smaller of the two. `message_size` gives the size of the largest such probe, so that a
caller can tell this cause from the others.

What a set needs beyond one packet goes out as several messages, never as fragments (RFC
6762 17): probes name by name, announcements, answers and goodbyes record by record. An
asker on another port than 5353 gets one message, with the TC bit when answers are missing
from it (18.5). When one part cannot be sent, the whole probe or announcement is sent
again.

Each instance gets a shared PTR (TTL 4500), and unique SRV and TXT records (TTL 120 and
4500), and each type one `_services._dns-sd._udp.local` PTR. The instance names are
probed, announced, answered, suppressed, rate-limited and taken back as the host's records
are. An answer with a shared PTR waits 20 to 120 ms (RFC 6762 6). A PTR answer carries the
SRV, TXT and address records as additional data and an SRV answer the addresses (RFC 6763
12), less what the querier listed as known. A conflicting SRV or TXT renames the instance
to `Name (2)`, `Name (3)`, ... while it is probed (the host name is kept), and sends it
back to probing after.

### Errors

No message, conflict or lost address ends `run`; `responder_stats` counts them. Values:
`run()` returns at once for a hostname that `valid_hostname` refuses, and when the pool
has no buffer at its start (`no_buffer`); a message that did not go out is counted in
`send_failures`, a failed receive in `receive_errors`, and each waits out its interval, so
none becomes a loop. A refused coroutine frame leaves `run` as `out_of_space`
(`no_space`), without goodbyes. So does a socket that refuses the TTL of 255, at the
start, with what it throws, or with its code as an exception if it returns one. The
constructor and `set_services` do not throw.

## Limits and frames

- One hostname of 1 to `max_hostname` (50) letters, digits and hyphens (RFC 1123 2.1), no
  hyphen first or last, so that a rename's `-N` fits the 63-byte label: another is refused,
  never cut. Names up to 255 bytes (`dns::max_name`).
- `config::on_link` tells who is on the subnet. Without it, as over kernel sockets, every
  source counts as near, a forged one from elsewhere too.
- One A record and up to 4 AAAA records (an IPv4 responder has no storage for them);
  at most 8 services, whose four records each are a 32-bit mask.
- One planned (delayed) answer at a time, into which later plans merge.
- Buffers: at most two at once, one of them for the whole of `run`.
- Frames: from the responder's `Frames` allocator (a template parameter, the default pool
  by default; the object a constructor argument), every frame of the responder. What `run`
  awaits takes turns in one block that lasts as long as `run` (decision 0040). At most 5
  frames are live at once (`mdns_test` "the responder's coroutine frames all come from its
  Frames allocator"). The largest in `examples/mdns_cost.cpp`, which counts the bytes, is
  `handle`'s: 2368 with GCC 14 (debug), 1160 with Clang 20 (optimized).

## Known hazards

- **One planned answer.** A deferred answer (a truncated query, or a QU question answered
  late) is one slot. A second querier's plan merges into it. When the two would be
  answered at different unicast destinations, the merged answer goes by multicast.
- **No goodbye without an address.** When the address is gone before `run` is stopped,
  others keep the name for up to its TTL (120 s). Stop the responder first.
- **The MTU is the composition's word.** `config::mtu` is 1500 unless it is set. On a link
  with a smaller one a larger message still goes out in IP fragments, or not at all.
- **The group is the composition's.** The responder does not join 224.0.0.251 or ff02::fb.
  Without them it announces, and hears no query and no conflict.
- **Whoever answers is believed.** mDNS has no authentication: a host on the link can
  answer for this name, or keep this machine from having any by defending each one.

## Not supported

- A cache of any other record than those of the services that a `browse_table` follows.
- In `browse_table`: more than one host, port or text for a service, and a flush of what
  stays silent before its records run out (RFC 6762 10.5, a MAY). With `most` set, more
  than 16 addresses for a host.
- The configured name again after a rename: `name-2` stays for the responder's life.
- DNS-SD subtypes and unicast DNS domains, multiple host names or interfaces.
- More than 8 services; more than 4 IPv6 addresses (the rest are not announced).
- Name compression: an instance name is written up to four times in a message, and
  `set_services` sizes for that.
- In a rival's probe of the host name, records other than A and AAAA: the tie-break
  compares those two types only.

## Verification

- `mdns_test`: a simulated three-host segment: probing, announcing, every query kind,
  rate limits, known answers, conflicts and renames, goodbyes, a dry pool, a second run,
  askers from off the subnet; the codec's limits (`tests/mdns_codec_test.cpp`); stops
  and events at each 50 ms, floods and rivals (`tests/mdns_sweep_test.cpp`, 7 cases).
- `mdns_frames`: the coroutine frames against `tests/frames.json`.
- `mdns6_test`: a dual-stack responder on the native stack, both families' records,
  conflicts, tie-break, goodbyes, unicast sources, and what an observer is told of probes
  and of the waits between them.
- `mdns_sd_test`: DNS-SD browse, enumeration, SRV and TXT, refusals, conflicts and
  renames of instances, and records of ours that another responder ends.
- `mdns_split_test`: eight services that no packet holds, over both families, to a
  neighbor that does not reassemble.
- `mdns_browse_test`: `browse_table` with time as a number: when it asks, what it tells,
  floods, no memory, hostile names, cut messages, IPv6 addresses, texts, a time away
  (`tests/mdns_browse_all_test.cpp`); hosts, several types, whose question comes first
  (`tests/mdns_browse_hosts_test.cpp`); `addresses_in`; the entries of a text
  (`tests/mdns_text_test.cpp`); who gets a place or memory that is free again, and what
  many addresses cost (`tests/mdns_browse_places_test.cpp`); what an owner says that it
  has not (`tests/mdns_browse_none_test.cpp`) (111 cases).
- `mdns_heard_test`: a `browse_table` on a responder's socket finds another responder's
  service on the simulated network (2 cases).
- `mdns_shared_test`: several programs of one computer on one cable, and two links that
  are one: own messages, equals, guests, when a guest takes the name, the computer's own
  name, and one name on two links (40 cases).
- `mdns_first_runs`: Avahi finds the guide's first program, its service, and nobody after
  its goodbye, over a TAP device. The other examples run on the simulated network.
- The web-app twin (`m1_sim`) browses through its faults; the interop tests have Avahi
  and `dig` find the service and the name on the native stack and on io_uring sockets.
- `mdns_responder_fuzz` (`fuzz/responder_fuzz.cpp`) drives the responder's `handle()` with
  two services, IPv4 or dual stack, alone on its computer or beside other programs, over
  time, from the seeds in `fuzz/corpus/`; the codec is fuzzed in `dns`. `mdns_browse_fuzz`
  (`fuzz/browse_fuzz.cpp`, seeds in `fuzz/browse_corpus/`) holds a `browse_table` to its
  places and to readable questions, and reads each message with `addresses_in`.
  `mdns_text_fuzz` (`fuzz/text_fuzz.cpp`, seeds in `fuzz/text_corpus/`) reads a text's
  entries, and makes it fit to show.
- Per-test evidence is in `tests/README.md`; the mutation specs are in
  `tests/mutations.json`, without the DNS-SD logic's (`tests/README.md` says what was
  lost).

## Benchmarks

2026-12-25, AMD Ryzen 9 5950X (32 hardware threads, not pinned) under WSL2, clang 20
optimized (linux-clang), fastest of 5 runs under the measurement lock at a 1-minute load
average of 0.95 to 1.12. Reproduce with `tools/bench/collect.py mdns_bench`.

| Benchmark | ns/op |
|---|---|
| write an A query for vtr.local | 5.8 |
| read a query (header, question) | 10.3 |
| write and read an A answer | 13.7 |
| browser: a stranger's invented service, 32 known | 573 |

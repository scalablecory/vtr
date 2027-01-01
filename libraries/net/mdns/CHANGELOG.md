# Changelog: mdns

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: the responder's IPv6 address sort over its four-entry bound uses insertion sort
  to address GCC 14's array-bounds diagnostic.
- Added: `browse_table` reads NSEC records (RFC 6762 6.1): what its owner says is not
  there is not asked for, and a service without a text is told of at once, not after 1.3
  s. It is believed for two minutes at the most, for each record by itself. A service and
  a host take 32 bytes more.
- Fix: a service whose text went from none to an empty one, or back, was told as `moved`.
- Removed: `take_block` and `give_block`, which nobody else is to use.
Usage guide unchanged: it is the responder's.

- Added: an observer may follow what the responder waits on (optional `waiting(const
  wait&)` and `waited()`): the probe interval after each probe, with the deadline of the
  next step, ended as that step falls due. An observer without them costs nothing
  (decision 0244 amendment A4).
Usage guide unchanged: the guide's programs show no wait; the web host's display does.

- The usage guide's first program, `mdns_first`, has its card, clock and Ctrl-C from
  `desk-board`, and shows the network stack that it makes.
- Changed: `mdns_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  in the Linux development presets, `cmake/vtr.cmake`): each frame's header is 16 bytes
  larger.
- Changed: `browse_table`'s own functions take 17,755 bytes in an image on x86-64
  (`fridge_home_uefi`), not 30,868: a service is found by its label without a name built
  for it, one function takes blocks and one gives them back, and what is not done for each
  message is compiled for its size. A stranger's invented service takes 5,276
  instructions, not 5,450.
- Fixed: `browse_table` listed a service that lives for less than a second more as a known
  answer with a TTL of 0, which tells all others that it has gone. Only one announced for
  a single second could be.
- Added: `name_hash` and `same_name` (`hash_tree.hpp`), `take_block` and `give_block`, and
  a sum of `browse_stats`, for a driver of several tables.
  Usage guide unchanged: it is the responder's.
- Changed: `browse_config::most` is no bound unless a program sets one (it was 32): the
  table grows while there is memory. `write_question` needs room for 600 bytes, not 512.
- Added: `browse_table` follows IPv6 addresses (`browse_config::ipv6`) and what services
  say about themselves (`browse_config::texts`); `doubt()` for a computer that slept or
  lost its cable; `take_change`, `view`, `look_again` and `each_note` for a driver of
  several tables, and a `Note` of its own with each service; up to four types in one table
  (`service_types`). Usage guide unchanged: it is the responder's, and sends who looks for
  others to `neighbors`.
- Changed: `browse_table` keeps hosts beside services, with all their addresses, and finds
  both by a hash (`hash_tree.hpp`): an address is asked for once whoever needs it, and a
  message costs about log2(n) steps for each record, in the place of n. First questions go
  before repeated ones, and the senders take turns. With `most`, a source may have more
  than half of the places until another needs one, and who found none is asked for when
  one is free; `keep()` names what a driver has shown, which takes no place. What found no
  memory is asked for again after a second, then ever more seldom.
- Fixed: a neighbor that takes another host name within a second of its last word stays
  there, and a name counts for whoever announces it once the one before fell silent.
- Fixed: a known service that is announced with port 0 has gone; a name that is only kept
  is not asked for; a record is asked for once after a jump of time; a host with a
  link-local address alone is asked for its others.
- Fixed: `shown_text` shows characters that nobody can see, and U+061C, U+200E and U+200F,
  as question marks.
- Added: `text_entries.hpp` reads a service's text by name (RFC 6763 6.4), `addresses_in`
  (`answer.hpp`) reads IPv6 addresses too, and `shown_text.hpp` is public.
- Added: `testing/browse_messages.hpp`, messages of other hosts for the tests of who uses
  `browse_table`.
- Fixed: a service at port 0 is none (RFC 6763 8): a printer without LPR was told of
  twice.
  Usage guide unchanged: it is the responder's, and sends who looks for others to
  `neighbors`.
- Fixed: another responder's goodbye for a record of ours is answered by announcing it
  again, twice, and so is any record of ours that it gives less than half of its time (RFC
  6762 6.6, a MUST). It was so for the host's addresses alone, not for a goodbye nor for a
  service, and not within a second of our own last message, when it was dropped.
  `responder_stats::refreshed` counts the messages that caused it.
- Added: a responder beside other programs of its computer on port 5353 (RFC 6762 14, 15).
  An observer with `echo_of`, `sent` and `is_own` says so; `own_messages`
  (`own_messages.hpp`) tells our own messages from the others'. When another program, such
  as the system's responder, gives the computer's name other addresses than we do, the
  responder is its guest (`guest()`): it keeps its services and leaves the name's
  addresses to it, until nobody answers for them. An observer without these costs nothing.
  Usage guide unchanged: its programs have the port for themselves.
- Added: the responders of one program on several links keep one name on all of them. An
  observer with `agree(which, renames)` says how often the host's name or a service's has been
  changed on any link; the others give their old name up with a goodbye and probe for the new
  one. An observer without it costs nothing.
  Usage guide unchanged: its programs have one link; `net::machine_name` does it for several.
- Added: an observer with `look_for_sleep()` is asked after each wait whether the computer
  slept meanwhile; then the name is asked for again, and a question that came first gets
  no answer (RFC 6762 8). An observer without it costs nothing.
  Usage guide unchanged: its programs run on machines that do not sleep.
- Added: an observer with `is_computers(hostname)`, beside other programs of its computer,
  says whether the name is the computer's own. Then the responder begins as a guest, sends
  no address, not in a probe either, and takes the name when nobody has answered for it
  after seven seconds (`awaits_holder()`, `trouble::own_name`). An observer without it
  costs nothing.
  Usage guide unchanged: `net::machine_name` does it for a program on a system.
- Added: `responder::message_size(hostname, list)`, before there is a responder, and
  `trouble::port_taken`, `not_allowed` and `all_taken`, for a program on a system.
  Usage guide unchanged: its programs make their responder first, and have the port.
- Fixed: after a probe is answered, the next announcement waits a second from that answer
  (RFC 6762 6, a MUST NOT).
  Usage guide unchanged: a program does nothing for either.
- The usage guide's first program is found by Avahi, through a TAP device (`mdns_first`; its
  test is skipped where a program for it is missing). The simulated one is `mdns_house`.
- `responder` has the member type `lives_on_network`, by which `net::run` refuses a
  program that returns one (decision 0261).
  Usage guide unchanged: nobody returns one in it.
- Added: `browse_table` (`browse.hpp`) follows who offers a service as they come, move and
  go, without sockets of its own, and `text_error` says what is wrong with a name or a
  service (decision 0248). An observer of the responder with `heard(message, from)` is given
  other hosts' messages, so that both share port 5353.
- Added: `address_in` (`answer.hpp`) reads the answer to one question, and `trouble`
  (`trouble.hpp`) has the words for a name that is not there. `net-config` uses both.
- Added: an observer may have `probe_sent(round, rounds, hostname)`, told after each probe
  of the name is sent, so a log shows a name's claim with its probes (decision 0244). An
  observer without it costs nothing. A probe whose send fails is not told (tested in
  `mdns6_test`).
- Usage guide unchanged: its observer example shows the state changes, which stay the
  observer's main use.
- Added: a usage guide, `USAGE.md`, and its examples: a name and a service, a name tag to
  copy, two machines of one name, why nobody finds a machine, what others remember, a
  small finder over the `dns` codec, strangers, the costs, and a program's test on a
  simulated network. The README has the common shape.

- Fixed: `run`, called again on one object, checks the name, announces it and says goodbye
  as the first did. With an unchanged address it was silent.
- Fixed: `valid_hostname` refuses what no host name may hold (RFC 1123 2.1): it takes
  letters, digits and hyphens, no hyphen first or last. It checked the length alone.
- Fixed: a query to the group from off the subnet is answered to the group, at the group's
  rate, and not by unicast to a source that anybody can write (RFC 6762 11).
- Fixed: a goodbye goes only to the groups whose family still has an address. It left from
  0.0.0.0 when the address had gone first.
- Fixed: services that need more than one packet go out as several messages, and no longer
  in IP fragments (RFC 6762 17). `config::mtu` (1500) says how large a packet is.
- Added: `responder::message_size(list)`, the size of the largest message that cannot be
  divided, the probe for one name. `set_services` compares it with `message_room()`: a
  packet, or the pool's buffer if that is smaller. Sets of any size are taken now, up to 8
  services, each of which fits into one packet.
- Changed: the TTL of 255 is set when `run` starts, not in the `noexcept` constructor,
  where a socket that throws ended the program. `run` now throws for a socket that refuses
  it, also for an `io::legacy` one, whose code was dropped.
- `address_changed()` and `set_services` are safe and open again after an exception from the
  socket has ended `run`.
- `run`'s states are coroutines with frames of their own in one block that they share
  (decision 0040): Clang had put each into `run`'s frame.
- Hazards that the README now names:
  "One planned answer",
  "No goodbye without an address",
  "The MTU is the composition's word",
  "The group is the composition's" and
  "Whoever answers is believed".

- `run()` holds one receive lease for its whole run, reused after each message, so its
  receive loop never takes from the pool (decision 0124). With none to be had at start it
  returns at once, counted in the new `responder_stats::no_buffer`. Removed: the sleep
  (at most a second) and retry when the pool was empty before a receive.
- An observer with `addresses_changed(change, hostname)` is told, after each change of
  the records' addresses and before the state change it causes, the whole set they hold
  (`address_change::now`, A first, then AAAA in record order) and the addresses gained and
  lost (a new IPv4 address is both); an observer without it compiles none of it.
- A renamed host's `-N` and a renamed instance's ` (N)` are written with
  `charconv::format_integer`: `mdns` depends on `charconv`.
- `responder.hpp` keeps the declarations and their contracts; the member functions'
  bodies moved, unchanged, into `detail/responder_impl.hpp` and
  `detail/responder_answer.hpp`, which it includes. No change in behaviour or API. The
  README gains its `## Files` section.
- `config::hostname` over `max_hostname` (50) bytes, or empty, is refused: the responder
  has no name, `run()` returns at once and nothing is sent (`valid_hostname()` says which
  are taken). It was cut to 50 bytes without a word. The checks of a hostname, a service
  type and TXT data are public in the new `vtr/mdns/names.hpp` (`valid_hostname`,
  `valid_service_type`, `valid_txt`); the web app's Linux builds refuse such a
  `--hostname` at start.
- Decision 0093 (arming a timer cannot fail): `stats().timer_failures` is removed, and
  so is the known hazard of an empty pool with a full timer heap.
- Review P9A (2026-12-11): two queriers' QU answers merged into one plan go by multicast,
  and known-answer continuations edit a plan only while it is one querier's (P9A-4);
  answers to probes are rate-limited to one per 250 ms, and a probe is a query whose
  authority section names a name it asks about (P9A-5); a plan made while announcing is
  sent (P9A-9); the instance tie-break compares TXT data of any length (P9A-10); records
  of another class and addresses of the wrong size are no conflict (P9A-11); a renamed
  instance label is cut on a UTF-8 character boundary (P9A-12). New fuzz target
  `mdns_responder_fuzz` over `handle()` with a seed corpus (P9A-13).

- The DNS codec moved to the `dns` library (`vtr/dns/message.hpp`), with its fuzz target.
- Dual stack (decision 0044): over a `udp6_socket` the responder also owns AAAA records
  (`ipv6_options`, `max_ipv6_addresses`, `group6`), probes and announces on both groups,
  answers on the query's family with the other family's records as additional data (RFC
  6762 6.2), suppresses known answers and rate-limits per record type, and compares the
  sorted record sets in the tie-break. A goodbye now goes out when every record of a type
  goes (before: only when the address went). An IPv4 responder is unchanged in behaviour.
- DNS-SD (RFC 6763, decision 0044 step 2): `MaxServices` (fifth template parameter, 0 by
  default and then compiled out), `mdns::service`, `set_services`, `instance_name`,
  `service_ttl`, `responder_stats::service_renames`. Instance PTR, SRV and TXT records and
  the service-type enumeration are probed, announced and answered with RFC 6763 12's
  additional records; instance conflicts rename `Name (2)`. Known answers also take
  records out of an answer's additional data (host records included).

## 0.4.0 (2026-12-09, milestone M2)

- Preview: meets the [M2 definition](../../../plan/milestones.md#m2-definition); the M1c definition still holds. Moved to `libraries/net/` (decision 0024).
- Known hazards (README): pool empty and timer heap full at once; one planned answer.

## 0.3.0 (2026-12-08, milestone M1c)

- Preview: meets the [M1c definition](../../../plan/milestones.md#m1c-definition) (M1, hardened).

- Stat `send_failures`: messages not sent for want of a buffer or by a failed socket. With its buffer pool empty the responder no longer claims its name without having sent a probe.

- `responder::address_changed()` and `config::address_poll` (default 1 s; zero: never poll): a composition that reports address changes leaves an idle responder with no timer wakeups. `link_changed(true)` takes effect at once instead of within a second.
- An optional third template parameter, an observer told of every state change (`no_observer` by default, compiled away).

- QU questions are answered by multicast when the record was not multicast within a quarter of its TTL, by unicast otherwise (RFC 6762 5.4); they were always unicast.

- Fix: unicast replies left with the stack's default IP TTL (64). The responder now sets TTL 255 on its socket when the socket supports `set_ttl` (RFC 6762 section 11).

- `config::frames`: the responder's coroutine frames come from this resource (default: the profile's).
- Fix: a receive error (not the deadline or stop) sent the responder straight back to the next receive, spinning the core on a broken socket. It now waits out the same time as a timeout and counts the error (`receive_errors`).
- A deadline or wait that cannot be armed (timer heap full) is counted (`timer_failures`); the receive then waits for the next packet, and a failed wait yields (`io::pause_until`).

## 0.2.0 (2026-12-07, milestone M1b)

- Preview: meets the M1b release criteria ([milestones](../../../plan/milestones.md#m1b-definition)): standalone build, tests on GCC, Clang and ASan, example, benchmark, README, footprint gate, fuzz target.
- Goodbyes, NSEC, conflicts after probing, tie-break deferral; DNS message fuzz target.
- Probe delays from the entropy source; link return re-announces.
- RFC 6762 compliance matrix.

## 0.1.0 (2026-12-06, milestone M1)

- First version, on the M1 path.

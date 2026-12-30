# net-linux

Status: experimental (0.1.0). Decision 0261 (A).

Names: target `vtr::net-linux`, include `<vtr/net/system_network.hpp>`, namespace
`vtr::net`: the Linux part of `network`.

The network of a Linux system as one object, and the call that starts a program on it. It
puts together the io_uring sockets (`uring`), the executor, the system's names
(`dns-linux`), entropy, clock and trusted authorities, and has no protocol of its own.

[USAGE.md](USAGE.md) shows it in use.

- `net::system_network`: a `net::network` (`network`'s concept) over io_uring.
- `net::run(program)`: makes one, runs the program on it, and gives what it returned.
- `net::run_on_every_core(program, shared...)`: runs it once on each core that the process
  may use, with one thread that accepts and deals the connections out. What the cores
  share has to be made for that, or it does not compile.
- Says why there are no sockets: a kernel without io_uring, an old one, a rule that
  forbids it, or no memory.
- A machine without IPv6 notices nothing: connections, listeners and UDP sockets are IPv4
  ones there, with the same addresses.
- `neighborhood()`: the links on which neighbors are, and sockets for multicast DNS there,
  beside the system's own responder. With it `net::machine_name` (`neighbors`) gives a
  program a name such as `coffee.local`.
- `ctrl_c` waits for the person at the console to end the program, so that it can end in
  order (`web::serve` does); `tell` prints a line for them.

API: `vtr/net/system_network.hpp` (`system_network`, `run`, `system_time`),
`vtr/net/system_cores.hpp` (`run_on_every_core`, `core_network`, `usable_cores`),
`vtr/net/system_sockets.hpp` (`system_stream`, `system_listener`, `system_socket`,
`system_error`), `vtr/net/system_neighborhood.hpp` (`system_neighborhood`,
`system_group_socket`). In CMake `net-system` stands for it.

Examples: `examples/net_linux_first.cpp` (a door bell on a TCP port),
`examples/whos_there.cpp` (many connections at the same time),
`examples/ticket_machine.cpp` (a program on every core), `examples/net_app_test.cpp`
and `examples/thermometer_test.cpp` (testing such programs, on `network-testing`'s
network), `examples/net_linux_cost.cpp` (the objects' sizes).

Untrusted input: none (the kernel parses the network; names are `dns`'s, fuzzed there)
Footprint gate: `net-linux_footprint`

## Files

- `include/vtr/net/system_network.hpp`, `src/system_network.cpp`: the object and `run`;
  making the ring and saying why there is none; the time of day.
- `include/vtr/net/system_sockets.hpp`, `src/system_sockets.cpp`: its connections,
  listeners and UDP sockets, with IPv6 and without, and the errors.
- `include/vtr/net/system_cores.hpp`, `src/system_cores.cpp`: a program on every core: how
  many there are, the threads, their bells, and the listening sockets of the thread that
  accepts. What the cores do with it is `network`'s.
- `src/descriptors.cpp`: the process's limit of descriptors: raising it, and `why_full`.
- `include/vtr/net/system_neighborhood.hpp`: the links and their sockets, which
  `system_network::neighborhood` gives.
- `src/neighborhood.cpp`: the links and their addresses, from rtnetlink, and when they
  change; which of them are real, from `/sys/class/net`.
- `src/group_socket.cpp`: the sockets on port 5353 of one link, one of each family.
- `src/console.cpp`: Ctrl-C and `kill`, and lines for the console. A program that calls
  neither does not link it.
- `src/processor.cpp`: `crypto_features`, what the processor has for AES-GCM.
- `src/secret_file.cpp`: `read_secret`, `write_secret` and `lock_secret`, a small file
  that only its user can read, replaced whole, by one writer at a time: the calls of
  `secrets`. Linked by who calls them (`web-server`, for its key). A program that is
  killed while it writes leaves a file beside it, with the secret in it and for the same
  user alone: `house.key` with a dot, sixteen digits and `.new` behind it. A write that
  comes a minute later removes it. It does not say when others can write in the folder.

## Ownership, cancellation, allocation

The object holds the ring, its clock, the executor and the entropy source, and nothing on
the heap. It does not move, belongs to the thread that made it, and outlives the streams,
listeners, sockets and resolvers that come from it. The ring's memory is the kernel's.
`resolver()` makes a new `dns::system_resolver` each time. Cancellation is `uring`'s.

### Errors

The constructor throws, and there is then no object: `io_failure` with
`system_error::left_out`, `too_old` or `forbidden`, and `out_of_space` with `no_memory`.
`connect`, `listen` and `bind` throw as `uring`'s do. An IPv6 address on a machine without
IPv6 fails with `system_error::no_ipv6` (`network_unreachable`): `connect` throws it as a
`connection_failure`, `listen`, `bind` and a UDP socket's `send_to` as an
`invalid_argument`, since no later try can help; every address, `::`, means all of IPv4
there. `resolver()` throws when the system's files of names cannot be read,
`authorities()` when it has no list of authorities.

`neighborhood()` throws `io_failure` (`neighborhood_error::not_allowed`) when the system
does not show its links, and `out_of_space`. Its `join` and `ask` throw `state_conflict`
with `not_found` for a link that went, and with `address_in_use` when another program
keeps port 5353 to itself. Sending where there is no address of that family, or no link
any more, is a value: `network_unreachable`.

`run_on_every_core` throws what the program threw on the core where it threw first, or a
constructor of `one_each`, after all cores have ended. The stop is requested at once, and
a task that a program spawned and that does not hear it within a second ends the process
with a panic, as with `net::run`. It throws `invalid_argument` for
`at_most{0}`; `out_of_space` with `no_space` when the system refuses a thread, with the
program begun on no core. An accept that fails is told to one core, whose `accept` gives
it, and the next try comes 100 ms later.

## Limits and frames

A ring of 256 submissions and 1024 operations, `uring`'s defaults, which grows its table
of operations. `connect` waits in one frame. Nagle's algorithm is off on every stream,
connected or accepted: a program that writes a byte at a time sends as many packets.

Each connection is a descriptor, and Linux gives a program 1024 of them unless it asks for
more. The first `listen` of a process asks: it raises the soft limit (`RLIMIT_NOFILE`) to
the hard one, which is often 524,288 or more. Where that is refused the old limit stays.
`why_full` says for a person which limit is reached and what raises it. Connections that
nobody has accepted yet wait in a queue as long as the system allows
(`net.core.somaxconn`, 4096 by default).

On every core: the processors of the process's affinity, and no more than its share of
time rounded up; a thread for each, unbound, and one more that accepts. Each core has a
ring, a descriptor for its bell, and room for 1024 accepted connections at each port; when
all are full, the rest wait in the system's queue. With one core there is no thread, bell
or room. A connection that waits for a core that computes goes to a sleeping one after 1
to 2 ms; a core that the system has not let run yet keeps its connections for 16 ms more.
A core that sleeps and accepts nobody at a port, because it has enough to do, gets none
there while another accepts. At a UDP port of all cores (`bind_beside`) each has a socket
with `SO_REUSEPORT`, and the system chooses by a hash of both addresses and ports. Another
program of the same user that binds there with that option gets a part of the datagrams.

A neighborhood has two descriptors, and three for each socket. It looks at the first 64
links that work, and gives `net::max_links` of those that count. Who waits for a change
wakes each five seconds for three readings of the clock: a sleep of the computer is told
by `CLOCK_BOOTTIME`, which goes on, against `CLOCK_MONOTONIC`.

## Known hazards

- **Two networks in one program are two loops.** What is made from one cannot be awaited
  on the other.
- **What the cores share without saying so.** The compiler refuses an argument that is not
  made for several threads. It does not see a global variable, a pointer in a `const`
  object, a `mutable` member, or what a lambda captured by reference: [the
  guide](USAGE.md#use-every-core) says what to write.
- **A program that listens anew for ever grows.** On every core, the memory of a port that
  was closed (about 16 KB for each core) goes back when the run ends, since its last
  connections may live on. A server that keeps its ports is not touched.
- **A container's link does not count by itself.** It has no device, as those of a VPN
  have none: name it with `link_choice::only`, or say `virtual_links`. Where a container
  sees the `/sys` of its computer, a link is judged by the computer's of the same name.
- **A listener raises the limit of descriptors for the whole program.** `select()` cannot
  watch a descriptor over 1023, and writes past its set when it is given one; a program
  that this one starts inherits the limit, and an old one may close every possible
  descriptor one by one. vtr does neither. A program that does sets the soft limit back
  with `setrlimit`: after its first `listen` for itself, since no later one raises it
  again, or in the child between `fork` and `exec`.

## Not supported

- Link-local IPv6 addresses (`fe80::`): an endpoint does not say which link is meant, and
  a connection to one fails.

## Verification

- `net_linux_test` (8 cases): the contract suite of `network`, over `::1` and over
  127.0.0.1; that a free port is free for UDP too; that what is written goes at once; the
  time of day; 300 connects at once to a busy server; the unspecified address; the
  processor's instructions for AES-GCM.
- `net_linux_cores_test` (21 cases), with real threads: `network`'s contract suite of a
  UDP port that all cores have; connections evenly on four cores, thousands that come and
  go, that what is written goes at once, a core that computes or has enough to do, a
  program that throws, what outlives it, Ctrl-C, one core without a thread, the affinity,
  no thread to be had, descriptors that run out. `net_linux_threads_test` (1 case): when
  the last thread cannot be started no program begins. `net_linux_cores_memory_test` (2
  cases): memory refused at each step of the start, and as each core opens a port. Step by
  step in `network-testing` (`network_testing_cores_test`).
- `net_linux_start_test` (2 cases), each in a child process with a filter of system calls:
  a kernel without io_uring, an old one, a forbidden one; no descriptor left.
- `net_linux_descriptors_test` (8 cases), in child processes: the limit that the first
  listener raises, and no later one, also where that is refused; the length of the queue;
  what `why_full` says of each limit (the system's **by injection only**); how much a UDP
  socket holds, what is said where the system allows less, and that one keeps what it
  holds above that limit (**by injection only**: a stand-in for `setsockopt`).
- `net_linux_without_ipv6_test` (9 cases), in child processes: the contract suite where
  the kernel refuses IPv6 sockets (a filter stands for it) and where IPv6 is switched off;
  what an IPv6 address fails with; `ntp::ask` there.
- `net_linux_console_test` (5 cases): Ctrl-C and `kill` heard by all who wait, given back
  afterwards, and left alone where they are ignored or the program's own; a line for a pipe
  whose reader has gone.
- `net_linux_secret_file_test` (11 cases): a file that is written, read and replaced for
  its user alone, an open folder, a link, threads that write it at once, its lock between
  threads and programs, what an interrupted write leaves, and what cannot be done: a shut
  folder, what is no file, and what helps for whose file.
- `net_linux_links_netns` (`net_linux_links_test`, 15 cases), in a network namespace: the
  contract suite of a neighborhood; links, cables and addresses that come and go; a sleep,
  by a clock that the test sets on; which links and addresses count; that a link's socket
  hears that link alone, leaves to the system's responder what is sent to the computer,
  and sends with a TTL of 255; that no descriptor is left; a name, also without IPv6.
- `net_linux_beside_avahi_same-first`, `_same-later`, `_same-second` and `_other`: a
  program beside avahi on two links, by what a neighbor is told before, meanwhile and
  after; avahi started anew; both started up to 0.6 s apart.
- `net_linux_printers_avahi`: a program finds avahi in the place of a printer on two
  links, connects to it, keeps it when one link is cut, and finds it by IPv6 alone.
- `net_linux_first_runs`, with IPv4 and IPv6 callers; `whos_there_runs`, where one
  computer answers, one refuses and one says nothing; `ticket_machine_runs`, where eight
  at a time draw 100 numbers and twenty come too late; `net_app_test_runs`,
  `thermometer_test_runs`, `net_linux_cost_runs`.
- Mutations: `tests/mutations.json`.
- By hand (2026-12-29): `net_linux_cores_test` with eight cores in the place of four, ten
  starts, all of them passed.
- **Not tested**: more than eight cores with real threads; a real kernel from before Linux
  5.11, or one built without IPv6; names beside systemd-resolved; a datagram whose
  checksum is wrong; the order of addresses that RFC 8981 makes.

## Benchmarks

`net_linux_bench`: a network made and gone, once per process.

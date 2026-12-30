# net-windows

Status: experimental (0.1.0). Decision 0261 (A).

Names: target `vtr::net-windows`, include `<vtr/net/system_network.hpp>`, namespace
`vtr::net`: the Windows part of `network`.

The network of a Windows system as one object, and the call that starts a program on it.
It puts together the sockets of a completion port (`iocp`), the executor, the system's
names (`dns-windows`), entropy, clock and trusted authorities, and has no protocol of its
own. `net-linux` has the same names, so a program's source is the same on both.

- `net::system_network`: a `net::network` (`network`'s concept) over a completion port.
- `net::run(program)`: makes one, runs the program on it, and gives what it returned.
- `net::run_on_every_core(program)`: the same on every core that the process may use, with
  one listener for all (decision 0289).
- Says why there are no sockets: another program's layer in the place of Windows' own, or
  Windows gives none.
- Reaches IPv4 addresses on a machine without IPv6.
- `ctrl_c` waits for the person at the console to end the program, so that it can end in
  order (`web::serve` does); `tell` prints a line for them.
- `neighborhood()`: the links on which neighbors are, and sockets for multicast DNS there,
  beside Windows' own responder. With it `net::machine_name` (`neighbors`) gives a program
  a name such as `coffee.local`.

[net-linux's guide](../../linux/net-linux/USAGE.md) shows it in use: the source is the
same.

API: `vtr/net/system_network.hpp` (`system_network`, `run`, `system_error`,
`system_time`), `vtr/net/system_cores.hpp` (`run_on_every_core`, `core_network`,
`usable_cores`), `vtr/net/system_neighborhood.hpp` (`system_neighborhood`,
`system_group_socket`). In CMake `net-system` stands for it.

Untrusted input: none (Windows parses the network; names are `dns`'s, fuzzed there)
Footprint gate: none (hosted, on Windows alone)

## Files

- `include/vtr/net/system_network.hpp`: the object, its errors and `run`.
- `src/system_network.cpp`: making the port and saying why there is none; what a
  connection asks for; IPv4 connections where there is no IPv6; the time of day; how much
  a UDP socket holds.
- `include/vtr/net/system_cores.hpp`, `src/system_cores.cpp`: a program on every core: how
  many there are, the threads, and what the one that accepts sleeps on. What the cores do
  with it is `network`'s.
- `include/vtr/net/cores_socket.hpp`, `src/cores_socket.cpp`: a core's part of a UDP port
  that all cores have.
- `include/vtr/net/system_neighborhood.hpp`: the links and their sockets, which
  `system_network::neighborhood` gives.
- `src/neighborhood.cpp`: the links and their addresses, from the IP Helper API, which of
  them count, and how a socket joins a link's group.
- `src/console.cpp`: Ctrl-C and Ctrl-Break, and lines for the console.
- `src/processor.cpp`: `crypto_features`, what the processor has for AES-GCM.
- `src/secret_file.cpp`: `read_secret`, `write_secret` and `lock_secret`, a small file for
  its user, the system and administrators, replaced whole, by one writer at a time: the
  calls of `secrets`, with its lock, which is one for a folder: a file there, hidden and
  empty, `.vtr-secrets-lock`, which stays. A program that is killed while it writes leaves
  another there, with the secret in it and for the same people: `house.key` with a dot,
  sixteen digits and `.new` behind it. A write that comes a minute later removes it. Of a
  file that others can read or change it says so, and the two lines for the command prompt
  that help.

## Ownership, cancellation, allocation

The object holds the port, its clock, the executor and the entropy source. It does not
move, belongs to the thread that made it, and outlives the streams, listeners, sockets and
resolvers that come from it. The port owns each operation under way, with its lease, until
Windows has given it back: a stream may go with one under way. `resolver()` makes a new
`dns::system_resolver` each time. Cancellation is `iocp`'s.

### Errors

The constructor throws, and there is then no object: `io_failure` with
`system_error::replaced` or `refused`. `connect`, `listen` and `bind` throw as `iocp`'s do;
`connect` to an IPv6 address on a machine without IPv6 throws `connection_failure`
(`network_unreachable`). `resolver()` throws when the system's settings of names cannot be
read, `authorities()` when it has no list of authorities.

`run_on_every_core` throws what the program throws on the core where it throws first, and
`out_of_space` when there is no thread, handle or memory for another core; then the
program has begun on none.

`neighborhood()` throws `io_failure` when Windows does not tell of changes, and
`out_of_space`. Its `join` and `ask` throw `state_conflict` with `not_found` for a link
that went, and with `address_in_use` when another program keeps port 5353 to itself;
`io_failure` (`neighborhood_error::not_allowed`) when Windows refuses the group for
another reason. Sending where the link has no address of that family is a value:
`network_unreachable`.

## Limits and frames

The port's table of operations grows. `connect` waits in one frame. Nagle's algorithm is
off on every stream, connected or accepted: a program that writes a byte at a time sends
as many packets. Connections that nobody has accepted yet wait in a queue as long as
Windows allows. There is no limit on a program's sockets but memory.

On every core: the processors of the process's affinity or of its CPU sets, and no more
than the share of time that its job leaves it, rounded up; a thread for each, unbound, and
one more that accepts. Each core has a port, an event for its bell, and room for 1024
accepted connections at each port that is listened at; when all are full, the rest wait in
Windows' queue. With one core there is no thread, bell or room. When a connection goes to
another core is as `net-linux`'s README says. A job inside of another is asked for its own
limit of time alone. A job that allows some processor groups only is not asked for them:
the count is that of the affinity or the CPU sets. While a connection waits for a core
that computes, the thread that accepts looks each millisecond; before Windows 10 1803,
with the clock's tick, each 15.6 ms. When nothing waits it sleeps until somebody comes.
At a UDP port of all cores (`bind_beside`) there is a socket for each processor of the
computer, since Windows gives each sender to a processor (`SIO_CPU_AFFINITY`): with 4
cores and 32 processors eight for each. At each waits one receive, into 2 KiB of its own,
from which the datagram is copied; a longer one is truncated. `hold_datagrams` divides its
bytes between them, and gives each 256 KiB at least.

A neighborhood gives `net::max_links` of the links that count, and has one socket for each
`join` and `ask`. Who waits for a change wakes each five seconds for three readings of the
clock: a sleep of the computer is told by `QueryInterruptTime`, which goes on, against
`QueryUnbiasedInterruptTime`.

## Known hazards

- **Two networks in one program are two loops.** What is made from one cannot be awaited
  on the other.
- **What the cores share without saying so.** The compiler refuses an argument that is not
  made for several threads. It does not see a global variable, a pointer in a `const`
  object, a `mutable` member, or what a lambda captured by reference: [the
  guide](../../linux/net-linux/USAGE.md#use-every-core) says what to write.
- **At a UDP port of all cores the network card divides the senders.** That one stays with
  its core rests on receive scaling, which `SIO_CPU_AFFINITY` follows. Where flows move to
  other processors while they are open, their datagrams come to another core; and a card
  that does not count the ports of UDP in its hash brings all senders of one address to
  one core. An assumption: no real card has been tried, only the loopback interface.
- **A program that listens anew for ever grows.** On every core, the memory of a port that
  was closed (about 16 KB for each core) goes back when the run ends, since its last
  connections may live on. A server that keeps its ports is not touched.
- **A refusal takes two seconds**, because Windows goes on asking: also from this
  computer, where it was measured. Between two computers it is not measured. A busy
  Windows server refuses too, and is reached by asking again. Give the connection a limit.
- **A good https server can be refused**, as from nobody that is trusted, although a
  browser on the same machine opens it. `authorities()` has only the authorities that
  Windows has loaded so far. `tls::connect` asks Windows for another, but not for one that
  Windows would have to fetch from Microsoft (`x509-windows`).
- **Windows' firewall asks about a listener that others can reach.** The person at the screen
  sees a question; one on `::1` or 127.0.0.1 has none.
- **A VPN can count as a link.** One that looks like an Ethernet card and takes all packets
  to the Internet is not told from a card of the computer: the name is answered for there
  too. `link_choice::only` names one link.
- **A neighbor's direct answer can miss the program.** Windows gives what is sent to this
  computer's port 5353 to one of the programs that share it, and does not say to which. What
  goes to the group reaches all of them.

## Not supported

- A Windows that opens no IPv6 sockets: only `connect` works there. Microsoft names no such
  Windows since Vista: IPv6 that somebody
  [disables](https://learn.microsoft.com/en-us/troubleshoot/windows-server/networking/configure-ipv6-in-windows)
  goes from the links and stays within the computer, so listeners and UDP sockets, which
  are IPv6 ones for both families, are there.
- Link-local IPv6 addresses (`fe80::`) on a machine with several adapters: an endpoint does
  not say which one is meant.
- Ending the program in order when its window is closed, or the person logs off.

## Verification

- `net_windows_test` (11 cases): the contract suite of `network`, over `::1` and over
  127.0.0.1; that a free port is free for UDP too; that what is written goes at once; the
  time of day; 300 connects at once to a busy server; how much a UDP socket holds; the
  unspecified address; the processor's instructions for AES-GCM; no IPv6, no sockets and
  another program's layer (**by injection only**). Mutations: `tests/mutations.json`.
- `net_windows_cores_test` (21 cases), on four of the computer's processors: `network`'s
  contract suite of a UDP port that all cores have; who gets the
  connections, that what is written goes at once, a core that computes and how often it is
  looked for, the stop while clients come, a failure on one core, how many cores there
  are, and that nothing stays. The same calls in a made-up machine: `network-testing`.
- `net_windows_console_test` (3 cases), in a console of its own without a window: Ctrl-C
  and Ctrl-Break heard by all who wait, and on every core; the second one ends the
  program.
- `net_windows_secret_file_test` (7 cases): a file that is written, read and replaced for
  its user alone, threads that write it at once, its lock, and what cannot be done; that
  others can open it, by its own rights or its folder's, and that the lines which are told
  help, typed as they are, for a path and a user's name with spaces. Not tried: a disk
  without rights, and a file of another user.
- `net_windows_links_test` (13 cases): which links and addresses count, over tables that
  the test makes up; a sleep, by a clock that it sets on; and on the computer's own link
  the contract suite of a neighborhood, the options of the sockets, why there is none, a
  name from its first question to its end, and a printer that is found.
- `net_windows_guide_test_runs`, `net_windows_guide_hour_runs` and
  `net_windows_guide_cost_runs`: programs of `net-linux`'s guide, from the same sources;
  the last gives the sizes on Windows (`tests/guide_cost.out`). The guide's program on
  every core, `net_windows_guide_tickets`, is built and not run: it listens for everybody.
- `network`'s, `tls-connect`'s and `web-client`'s tests run on it.
- By hand, once, on a real home network (2026-12-26): a phone opened a program's web page
  by its `.local` name.
- By hand (2026-12-29): `net_windows_cores_test` on eight processors in the place of four,
  ten starts: all passed but the case of a job's share of time, whose numbers are those of
  four.
- **Not tested**: more than eight processors; a job that allows some processor groups
  only; a Windows without fine timers; Ctrl-C at the moment in which connections are dealt
  out (the stop from the program is, and Ctrl-C with no client); https while cores end or
  fail (tested with http's connections); a thread that Windows refuses (Linux's test has
  it, for the same code); a machine with a real layered service provider, or with IPv6
  disabled; a refusal from another computer; on a real link, a conflict over a name, and
  what Windows' own responder answers beside the program; two links at once; a computer
  that really sleeps, "modern standby" included, for the tests change what its clocks say.

## Benchmarks

`net_windows_bench`, 2026-12-26, AMD Ryzen 9 5950X (32 hardware threads, not pinned),
Windows 11 with WSL2 on, clang 20 optimized (windows-clang), median of 5 runs under the
measurement lock at a 1-minute load average of 1.91 in WSL (Windows' own load is not seen
there): a network made and gone, once per process, takes 2.22 ms.

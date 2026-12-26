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
- Says why there are no sockets: another program's layer in the place of Windows' own, or
  Windows gives none.
- Reaches IPv4 addresses on a machine without IPv6.
- `ctrl_c` waits for the person at the console to end the program, so that it can end in
  order (`web::serve` does); `tell` prints a line for them.

[net-linux's guide](../../linux/net-linux/USAGE.md) shows it in use: the source is the
same.

API: `vtr/net/system_network.hpp` (`system_network`, `run`, `system_error`,
`system_time`). In CMake `net-system` stands for it.

Untrusted input: none (Windows parses the network; names are `dns`'s, fuzzed there)
Footprint gate: none (hosted, on Windows alone)

## Files

- `include/vtr/net/system_network.hpp`: the object, its errors and `run`.
- `src/system_network.cpp`: making the port and saying why there is none; what a connection
  asks for; IPv4 connections where there is no IPv6; the time of day.
- `src/console.cpp`: Ctrl-C and Ctrl-Break, and lines for the console.
- `src/secret_file.cpp`: `read_secret`, `write_secret` and `lock_secret`, a small file for
  its user, the system and administrators, replaced whole, by one writer at a time. The
  lock is a file beside it, `house.key.lock`, which goes with the lock. A program that is
  killed while it writes leaves another there for good, with the secret in it and for the
  same people: `house.key` with a dot, sixteen digits and `.new` behind it. It may be
  removed. It does not look whether others can read or change a file that somebody else
  has made.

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

## Limits and frames

The port's table of operations grows. `connect` waits in one frame. Nagle's algorithm is off
on every stream, connected or accepted: a program that writes a byte at a time sends as many
packets.

## Known hazards

- **Two networks in one program are two loops.** What is made from one cannot be awaited
  on the other.
- **A refusal takes two seconds**, because Windows goes on asking: also from this
  computer, where it was measured. Between two computers it is not measured. A busy
  Windows server refuses too, and is reached by asking again. Give the connection a limit.
- **A good https server can be refused**, as from nobody that is trusted, although a
  browser on the same machine opens it. `authorities()` has only the authorities that
  Windows has loaded so far. `tls::connect` asks Windows for another, but not for one that
  Windows would have to fetch from Microsoft (`x509-windows`).
- **Windows' firewall asks about a listener that others can reach.** The person at the screen
  sees a question; one on `::1` or 127.0.0.1 has none.

## Not supported

- Listeners and UDP sockets on a machine without IPv6: `listen` and `bind` throw there.
- The endpoints of an IPv4 connection on such a machine: `peer_endpoint()` and
  `local_endpoint()` give no usable address.
- Link-local IPv6 addresses (`fe80::`) on a machine with several adapters: an endpoint does
  not say which one is meant.
- Ending the program in order when its window is closed, or the person logs off.

## Verification

- `net_windows_test` (7 cases): the contract suite of `network`, over `::1` and over
  127.0.0.1; that what is written goes at once; the time of day; 300 connects at once to a
  busy server; the unspecified address; no IPv6, no sockets and another program's layer
  (**by injection only**). Mutations: `tests/mutations.json`.
- `net_windows_console_test` (2 cases), in a console of its own without a window: Ctrl-C and
  Ctrl-Break heard by all who wait; the second one ends the program.
- `net_windows_secret_file_test` (4 cases): a file that is written, read and replaced for
  its user alone, threads that write it at once, its lock, and what cannot be done.
- `net_windows_guide_test_runs`, `net_windows_guide_hour_runs` and
  `net_windows_guide_cost_runs`: programs of `net-linux`'s guide, from the same sources;
  the last gives the sizes on Windows (`tests/guide_cost.out`).
- `network`'s, `tls-connect`'s and `web-client`'s tests run on it.
- **Not tested**: a machine with a real layered service provider, or without IPv6; a
  refusal from another computer.

## Benchmarks

`net_windows_bench`, 2026-12-26, AMD Ryzen 9 5950X (32 hardware threads, not pinned),
Windows 11 with WSL2 on, clang 20 optimized (windows-clang), median of 5 runs under the
measurement lock at a 1-minute load average of 1.91 in WSL (Windows' own load is not seen
there): a network made and gone, once per process, takes 2.22 ms.

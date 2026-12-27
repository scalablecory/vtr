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
- Says why there are no sockets: a kernel without io_uring, an old one, a rule that
  forbids it, or no memory.
- Reaches IPv4 addresses on a machine without IPv6.
- `ctrl_c` waits for the person at the console to end the program, so that it can end in
  order (`web::serve` does); `tell` prints a line for them.

API: `vtr/net/system_network.hpp` (`system_network`, `run`, `system_error`,
`system_time`). In CMake `net-system` stands for it.

Examples: `examples/net_linux_first.cpp` (a door bell on a TCP port),
`examples/whos_there.cpp` (many connections at the same time), `examples/net_app_test.cpp`
and `examples/thermometer_test.cpp` (testing such programs, on `network-testing`'s
network), `examples/net_linux_cost.cpp` (the objects' sizes).

Untrusted input: none (the kernel parses the network; names are `dns`'s, fuzzed there)
Footprint gate: `net-linux_footprint`

## Files

- `include/vtr/net/system_network.hpp`: the object, its errors and `run`.
- `src/system_network.cpp`: making the ring and saying why there is none; IPv4 connections
  where there is no IPv6.
- `src/console.cpp`: Ctrl-C and `kill`, and lines for the console. A program that calls
  neither does not link it.
- `src/secret_file.cpp`: `read_secret`, `write_secret` and `lock_secret`, a small file
  that only its user can read, replaced whole, by one writer at a time. Linked by who
  calls them (`web-server`, for its key). A program that is killed while it writes leaves
  a file beside it for good, with the secret in it and for the same user alone:
  `house.key` with a dot, sixteen digits and `.new` behind it. It may be removed.

## Ownership, cancellation, allocation

The object holds the ring, its clock, the executor and the entropy source, and nothing on
the heap. It does not move, belongs to the thread that made it, and outlives the streams,
listeners, sockets and resolvers that come from it. The ring's memory is the kernel's.
`resolver()` makes a new `dns::system_resolver` each time. Cancellation is `uring`'s.

### Errors

The constructor throws, and there is then no object: `io_failure` with
`system_error::left_out`, `too_old` or `forbidden`, and `out_of_space` with `no_memory`.
`connect`, `listen` and `bind` throw as `uring`'s do; `connect` to an IPv6 address on a
machine without IPv6 throws `connection_failure` (`network_unreachable`). `resolver()`
throws when the system's files of names cannot be read, `authorities()` when it has no
list of authorities.

## Limits and frames

A ring of 256 submissions and 1024 operations, `uring`'s defaults, which grows its table
of operations. `connect` waits in one frame. Nagle's algorithm is off on every stream,
connected or accepted: a program that writes a byte at a time sends as many packets.

## Known hazards

- **Two networks in one program are two loops.** What is made from one cannot be awaited
  on the other.

## Not supported

- Listeners and UDP sockets on a machine without IPv6: `listen` and `bind` throw there.
- The endpoints of an IPv4 connection on such a machine: `peer_endpoint()` and
  `local_endpoint()` give no usable address.

## Verification

- `net_linux_test` (5 cases): the contract suite of `network`, over `::1` and over
  127.0.0.1; that what is written goes at once; the time of day; 300 connects at once to a
  busy server; the unspecified address.
- `net_linux_start_test` (3 cases), each in a child process with a filter of system calls:
  a kernel without io_uring, an old one, a forbidden one; no descriptor left; no IPv6.
- `net_linux_console_test` (5 cases): Ctrl-C and `kill` heard by all who wait, given back
  afterwards, and left alone where they are ignored or the program's own; a line for a pipe
  whose reader has gone.
- `net_linux_secret_file_test` (6 cases): a file that is written, read and replaced for
  its user alone, threads that write it at once, its lock between threads and programs,
  what an interrupted write leaves, and what cannot be done.
- `net_linux_first_runs`, with IPv4 and IPv6 callers; `whos_there_runs`, where one
  computer answers, one refuses and one says nothing; `net_app_test_runs`,
  `thermometer_test_runs`, `net_linux_cost_runs`.
- Mutations: `tests/mutations.json`.
- **Not tested**: a real kernel from before Linux 5.11.

## Benchmarks

`net_linux_bench`: a network made and gone, once per process.

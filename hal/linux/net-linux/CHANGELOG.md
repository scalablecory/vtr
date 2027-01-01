# Changelog: net-linux

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- `system_socket` has `never_fragment()` (`io::whole_datagram_socket`).
Usage guide unchanged: a server of QUIC asks for it, and a program does not.
- `system_socket` says, as the ring's sockets do, that several sends at once cost less.
Usage guide unchanged: who awaits each send notices nothing.
- A listener at port 0 has a number that UDP has free too.
Usage guide unchanged: the call is the same.
- On every core, a UDP socket for each at the port of a listener that all have
  (`bind_beside`).
Usage guide unchanged: a server uses it, and a program does not.
- Experimental: `net::system_network`, a Linux system's network as one object, and
  `net::run`, which starts a program on it (decision 0261).
- A network that goes lets coroutines that nobody counts end first, whose stream was
  closed. When an operation is still under way after a second on a stream or socket that
  is open, it panics and says so; a coroutine that receives again and again kept it for
  good.
- `system_network::read_secret` and `write_secret`: a small file for its user alone,
  replaced whole, such as a server's key. `lock_secret` lets one writer at a time look at
  it and replace it, of all threads and programs; `read_secret` says whether others can
  read it, and whether they can change it or own it, and what helps for this file. A file
  that it cannot read is told from a folder that it cannot look into, and from what is no
  file.
Usage guide unchanged: `web::kept_in` is how a program uses them.
- These three are `secrets`' calls now. A file that a killed program left goes with a
  later write. Where the name is a link, the file that it leads to is written and the link
  stays, but the administrator writes through no link that another user may have made.
Usage guide unchanged: a program calls them as before, through `web::kept_in`.
- The guide says how its programs run on Windows.
- The guide tests its programs on a network that the test makes up (`network-testing`),
  one of them for an hour of its time.
- `system_network::ctrl_c`, which waits for Ctrl-C or `kill`, and `tell`, which prints a line
  for the person at the console. A line for a pipe whose reader has gone is lost, and does not
  end the program.
- `system_network::neighborhood`: the links on which neighbors are, and sockets for
  multicast DNS there, so that `net::machine_name` gives a program a name under `.local`
  beside the system's responder. A program without a descriptor left is told that, not
  that the link has gone.
Usage guide unchanged: how a program gets a name is shown by `neighbors`' example.
- `system_neighborhood::called`: the host name up to its first dot, by which
  `net::machine_name` knows the computer's own name.
Usage guide unchanged: `net::machine_name` reads it, and a program does not.
- A machine without IPv6 runs the same programs over IPv4: `system_stream`,
  `system_listener` and `system_socket` (`system_sockets.hpp`) are what the network's
  connections, listeners and UDP sockets are now. What needs an IPv6 address there throws
  `system_error::no_ipv6`.
- A `sync::mailbox` and `sync::workers` take the network (`doorbell_for`, decision 0283), so
  that another thread's values and answers reach a task of its loop.
Usage guide unchanged: sync's guide shows both, on this network too.
- `system_time::unix_ns`: the time of day as fine as the system tells it.
- For servers with thousands of connections: the first `listen` of a process raises its
  soft limit of descriptors to the hard one, a listener's queue is as long as the system
  allows (it was 128), and `system_network::why_full` says for a person which limit an
  accept has reached and what raises it.
- Known hazard (README): A listener raises the limit of descriptors for the whole program.
Usage guide unchanged: a program calls `listen` as before, and the server's guide has the
limits.
- `net::run_on_every_core` (`system_cores.hpp`, decision 0289): a program once on each core,
  whose listeners share one port; the guide has a program for it, and what the compiler
  does not see.
- `system_network::crypto_features`: the processor's instructions for AES-GCM, for who sets
  up TLS or QUIC. Without them these run portable code, some thirty times slower.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- `system_socket::receive_waiting`: what has already come, many datagrams at once
  (`io::waiting_datagram_socket`).
Usage guide unchanged: the driver of QUIC asks for it, and a program does not.
- `system_network::hold_datagrams`: how much a UDP socket holds while the program is busy,
  for a server with one socket for all its clients, with a line for the person when the
  system allows less.
Usage guide unchanged: a server of QUIC asks, and its programs have few datagrams.
- Known hazards (README): What the cores share without saying so. A program that listens
  anew for ever grows.
- Known hazard (README): Two networks in one program are two loops.
- Known hazard (README): A container's link does not count by itself.

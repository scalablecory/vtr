# Changelog: iocp

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: `tcp_receive_stream` and `tcp6_receive_stream` (`receive.hpp`), TCP sockets that
  receive by wait, look and consume (decision 0297), over the `receive_buffers` that they
  share: a connection that waits holds no buffer. New hazard: "A reset takes unread bytes
  with it".
Usage guide unchanged: programs read as before until the protocols above are converted.
- Added: `never_fragment()` of the UDP sockets (`io::whole_datagram_socket`).
Usage guide unchanged: a protocol that looks for larger datagrams asks for it.
- A write of no bytes that doesn't end the output completes in the call, without Windows:
  what went before it is with Windows already.
Usage guide unchanged: none of its programs writes nothing.
- A failure to open, bind or set up a socket carries Windows' own number, as `detail()` in
  the domain "Windows" (`windows_code`). `code()` and `what()` are as they were.
Usage guide unchanged: a program that asks for the number has it from the failure.
- A usage guide, `USAGE.md`, and its examples: an order desk where a browser or `curl.exe`
  orders, served on one thread, clients that say nothing, hang up or break off, work on
  another thread and Ctrl+C, what a connection takes from memory, and what the common
  failures say.
- First version (decision 0211): the completion port as an event source with
  high-resolution deadlines, and TCP streams, TCP listeners and UDP sockets over it, over
  IPv4 and IPv6.
- `packet_source`: another completion queue served by the port's loop (decision 0212), and
  `port::wake_by`, its deadline for the wait that follows.
- `registered_io` in the TCP and UDP options, and `tcp_stream::release`: sockets for
  `hal/windows/rio` (decision 0213).
- `report_unreachable` in the UDP options, off by default as on Linux.
- A bind to any port that Windows refuses is tried up to 8 times: Windows refuses one now
  and then with most ports free. Refused every time, it throws `out_of_space`.
- A port destroyed before a socket with an operation panics; it waited for good. So does
  one that is going while a coroutine starts another operation on an open socket.
- A port that is going, to which Windows gives nothing back for five seconds, panics and
  says so; it waited for good.
- A port made while Windows has no IPv6 socket to give throws `io_failure`; it took the
  machine for one without IPv6. One that has none is told by Windows' own answer.
- `doorbell`: another thread wakes the port's (decision 0214).
- `doorbell_for(port)`, by which a `sync::mailbox` or `sync::workers` finds the port's
  doorbell (decision 0283).
Usage guide unchanged: a program gives the port to the box and never calls it.
- `monotonic_clock` asks Windows for the counter's frequency once and scales by a
  multiplication. Where the frequency does not divide 2^32 * 1e9 it is behind the exact time
  by at most 1 ns, and 1 ns more for each 2^32 ticks since boot.
- A UDP socket's `handle()`, for a library that makes operations of its own over it
  (`net-windows`).
Usage guide unchanged: a program has no use for it.
- A listener's queue holds as many as `backlog` says, up to 65,535; it held 200 at most.
Usage guide unchanged: its order desk has a handful of clients, and asks for no number.
- `unattached_listener`, which belongs to no port, and `ringer`, by which a doorbell is
  rung from before its port is there: for `net::run_on_every_core` (decision 0289).
Usage guide unchanged: a program on several threads uses `net-windows`, which has both
inside.
- `processor` in the UDP options (`SIO_CPU_AFFINITY`): several sockets at one port, among
  which Windows divides the senders.
Usage guide unchanged: its UDP program is on one thread and has one socket.
- Known hazards (README): A canceled large send ends the write side;
  A refused connection takes two seconds;
  With `report_unreachable`, one peer's port unreachable ends another peer's receive;
  Many receives waiting on one UDP socket cost more than one;
  A wait without a deadline and without an operation never ends.

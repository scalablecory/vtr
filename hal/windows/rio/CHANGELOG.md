# Changelog: rio

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Faster: a `tcp_receive_stream` asks Windows what it has only once half of
  `locked_bytes` is registered (`engine::nears_limit`), so an upload by `wait` takes some
  16 % less time. Until then a peer who is silent after just filling a slot holds a buffer.
  Usage guide unchanged: no guide's program receives by this stream yet.
- Added: `tcp_receive_stream` and `tcp6_receive_stream` (`receive.hpp`), TCP sockets that
  receive by wait, look and consume (decision 0297). A connection that waits has one slot
  of 256 bytes, and a request that fits is read where it came. Each is promised its slot,
  or refused (`promised_slot`). New hazards: "A reset takes unread bytes with it", "Leases
  of `take()` can leave a `tcp_receive_stream` without memory to hear its peer".
Usage guide unchanged: programs read as before until the protocols above are converted.
- A stream's write with `io::flush` goes to Windows before the call returns, with what the
  stream wrote before it, as far as `stream_options::sends` has places (decision 0293).
- In a Debug build the registered pool overwrites a buffer that comes back with 0xdd, as
  the pools of `vtr::pools` do.
- A usage guide, `USAGE.md`, and its examples: a game server that takes its players' moves
  and answers them all in one call, bursts against the receives that are posted, a map cut
  into packets, and what a server takes from memory.
- `rio_server_bench`: the cycles of a UDP server's thread for each packet, against blocking
  calls and `iocp`'s socket. `rio_bench` has rows for blocking calls.
- First version (decision 0213): an engine of registered memory and one completion queue on
  an `iocp::port`, both growing with use under optional limits, TCP streams that keep their
  socket until the peer has closed too, and UDP sockets with posted receives, batched
  requests and segmented sends.
- `stream_options::slot_bytes`: a stream waits for data in a small registered slot, so an
  idle connection holds no buffer.
- Memory grows by at most 2 MiB at a time, not 64: the largest step held the loop for 4 ms.
- A first engine made without a free descriptor or socket memory throws `out_of_space`; it
  threw `unsupported`, as on a Windows without Registered I/O.
- A stream's sends go to Windows in batches, one a pass of the port's loop, as a UDP
  socket's do. `engine_stats::commits` counts theirs too. Sends that Windows will not start
  end their writes with its error and reset the connection.
- Known hazards (README): A closed connection holds its place until the peer closes;
  A completed write is not a delivery;
  A datagram without a posted receive is lost, and nobody counts it;
  A waiting read may hold a buffer;
  A read may end `no_buffer_space` when its data arrives;
  Registered memory is not given back.

# Changelog: rio

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- First version (decision 0213): an engine of registered memory and one completion queue on an
  `iocp::port`, both growing with use under optional limits, TCP streams that keep their socket until the peer has closed too, and UDP
  sockets with posted receives, batched requests and segmented sends.
- `stream_options::slot_bytes`: a stream waits for data in a small registered slot, so an
  idle connection holds no buffer.
- Memory grows by at most 2 MiB at a time, not 64: the largest step held the loop for 4 ms.
- A first engine made without a free descriptor or socket memory throws `out_of_space`; it
  threw `unsupported`, as on a Windows without Registered I/O.
- Known hazards (README): A closed connection holds its place until the peer closes;
  A completed write is not a delivery;
  A datagram without a posted receive is lost, and nobody counts it;
  A waiting read may hold a buffer;
  A read may end `no_buffer_space` when its data arrives;
  Registered memory is not given back.

# uring's tests

What each test shows, in more detail than the README's Verification. All of them run
rings, so they are registered only where io_uring works (`VTR_URING_RUNS`: not under
qemu-user).

- `uring_test` (66 cases): the stream, datagram, clock and socket source contracts over
  loopback; the write levels' contract, less a held `io::more`;
  abandonment, also of datagrams that the kernel has not seen yet, whose buffers stay with
  the ring; operations in flight growing the table past a chunk, and one that cannot
  get memory failing at once; deferred submissions neither reaped inside `flush` nor
  retried in a spin; cancels sent later when the submission queue is full; shutdown writes
  that need two SQEs, to a reset peer, and abandoned; zero-copy sends, abandoned and
  canceled; a reset that a write heard of first is no end for who reads; a persistent
  submission error panicking with its message.
- `uring_levels_test` (5 cases): eight connections that write in one turn share one system
  call, and with `io::flush` each has its own before the write returns, for plain, owned
  and gathered writes, with `io::end` and without; a flush takes other connections' writes
  along; one that the kernel has no room for goes with the next poll; the same on an
  exchange stream, whose flush of no bytes lets the write before it go; one of no bytes on
  a plain stream ends in the call, without a system call.
- `uring_kernel_test` (5 cases), without `ring.cpp`: what `io_uring_enter` returns when it
  submits and waits in one call, for each way in which `init` may set a ring up. The
  number of operations that it took, also when the time ran out or a signal came; no wait
  when it took fewer than it was told of; a wait ended by what completes as it is
  submitted.
- `uring_counts_test` (12 cases), with a `ring.cpp` of its own that counts: a flush, the
  loop's pass, a sleep, a full queue, a close and a pass for completions alone are told
  apart, each with the operations it gave the kernel, also where they wrap round the
  queue's end; the sums are `ring::stats()`'s. After a sleep, one pass leaves what is new
  to the next sleep and the pass after it submits; a ring that is only polled submits in
  each poll; a `wait` that finds completions or whose time is over leaves nothing for a
  second pass; a pass that enters for completions takes along what is new; a sleep that
  the kernel has no room to submit for is short; one whose call took some gives the rest
  first; a write behind two hundred ready tasks goes after one pass more; what the loop's
  last pass left goes with the stream's close.
- `uring_descriptor_test` (8 cases): a stream closed with operations in flight keeps its
  descriptor until their terminal completions, the next socket never shut down by a stale
  linked shutdown; several receives on one socket each ended by close; at once with none;
  at the ring's destruction; `descriptor_freed` firing at the deferred close, not at
  `close()`; an accept with no descriptor free returning `no_descriptors`.
- `uring_multishot_test` (12 cases): the listener contract over the plain and the
  multishot listener; several connections from one submission; connections no accept
  waits for queued in order; past the limit, and with the queue's memory refused, closed
  and counted at once; a canceled accept and a close each ending the request with its
  slot freed, queued connections closed; EMFILE ending the request and the next accept
  rearming it; a full queue's descriptors (`limit`, and one for the overflow it closes)
  keeping EMFILE from the request, and one fewer letting it end it; a second accept
  panicking.
- `uring_never_fragment_test` (1 case): over a loopback of 1,400 octets in a network of
  its own, the kernel cuts a large datagram before `never_fragment` and refuses one of an
  octet too many after it, over IPv4, IPv6 and IPv4 through a dual-stack socket. It is
  skipped where a process may not have such a network.
- `uring_ipv6_test` (25 cases): the stream, datagram, socket source and stream source
  contracts over ::1 and over IPv4 through dual-stack sockets; IPv4 peers seen mapped, the
  port taken in both families, IPv4 still through them with `net.ipv6.bindv6only` set.
- `uring_reuse_port_test` (4 cases): two UDP sockets on one port only when both have
  `reuse_port`, and each sender's datagrams at one of them, over IPv4 and dual-stack.
- `uring_tap_netns` (`tap_test.cpp`, 25 cases): the packet contract on a TAP in a
  namespace, the interface deleted under the device, a last frame that goes before its
  device is closed, the packet and segmentation contracts on the segmenting TAP.
- `uring_block_test` (`block_file_test.cpp`, 6 cases): the block contract on a file,
  buffered and with `O_DIRECT` at 4096 bytes, a skip where the file system refuses it;
  writes at the right offset; a file shrunk under it giving a short read, and
  `RLIMIT_FSIZE` half-way through a write giving a short write, both thrown `io_failure`
  with the lease back; refusals, each with its kind: a file under one block, block sizes
  that are not a power of two or under 512, a transfer limit of 0, a character device, a
  missing file, the partial last block, writes when read-only.
- `uring_exchange_test` (27 cases, with `uring_exchange_progress.cpp`): decision 0054's
  stream contract and its panics over loopback through `tcp_exchange_stream`; an idle read
  holding no buffer; readers holding more buffers than the kernel's ring has slots; close
  ending a receive in the kernel, its descriptor kept until then; the buffer ring's growth
  from its pool, what it gives back, a receive with no spare taking one, ids past one
  block; its refusals and its panic when destroyed with a lease out; bounded SEND length
  and scripted zero, negative and canceled completions on real ring and socket state.
- `uring_receive_test` (40 cases): the receive contract over loopback through
  `tcp_receive_stream`, with buffers of 2,048 and 256 bytes, with none kept ready and with
  four for both streams, and the byte stream contract through `io::read_by_lease`; one
  submission for many requests, what it brings unasked and its bound, and the ends that
  come then; what a slow reader leaves with us; how many receives an upload takes whose
  reader leaves a rest; who finds no buffer waits without a spin and has the next one,
  three in turn, two with a part each, a newcomer behind them, and one who leaves the
  line; who has nothing to receive asks for none, and hears an end or a reset without one;
  buffers that come back past the line; close, cancel, the stream's and the buffer ring's
  end with an operation in the kernel, its buffer chosen or not; an IPv6 socket; refusals;
  and 20 random runs of three readers over four buffers.
- The guide's examples, each compared with its `.out`: `uring_first_runs` (200 echo
  visitors on one thread, fewer system calls than operations), `uring_udp_runs` (a
  question answered, one unanswered within its limit, a taken port refused),
  `uring_disk_runs` (a note kept in a marked image; a file without the mark, and a missing
  one, left alone). `uring_footprint` checks that `uring_udp` links nothing outside its
  dependencies.

## Mutations

`mutations.json`: each killed but those whose `why` says why they survive (a cancel the
kernel cuts short only under load; `set_ttl`'s closed check, equivalent because the closed
handle's `EBADF` maps to `closed`; a buffer returned between an empty ring and its
`ENOBUFS` completion; a slot leaving its descriptor's list after its handler; the buffer
ring's full-ring and 16-bit id guards, which no case reaches; multishot's close of a
connection completed between an abandon and its cancel, and its error check on a CQE
flagged `F_MORE`, which the kernel never posts).

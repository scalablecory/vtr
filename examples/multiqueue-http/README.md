# multiqueue-http

Per-core stacks with flow steering over multiqueue virtio-net (phase 9; decisions 0029
and 0037). A bootable image (`mq_http_uefi`, x86-64 or AArch64) starts a core for each
queue pair. Each core runs its own `net::stack` with the device's MAC and the same
address (192.168.100.2/24), its own executor, interrupt source, MSI-X entry and pools,
and serves HTTP on port 80 ("hello from core N"). Nothing is shared between the stacks:
each owns the connections it holds, and looks them up in its own table.

## Steering

A multiqueue device decides the queue a frame arrives on. QEMU's tap puts a new flow on a
queue by its hash and then keeps it on the queue the guest last sent it from, so only
the first frames of a flow (a connection's SYN, mostly) may reach a core that does not
own it. `net::steered_receive_loop` classifies every frame with `net::steer`
(`libraries/net/netstack/include/vtr/net/steering.hpp`, which states the rules):

- a TCP or UDP flow to a service belongs to the core of a keyed hash of its addresses
  and ports (the key from entropy, the same on every core); one to an ephemeral port
  (49152 and up) to port % cores, and each stack takes ephemeral ports of its own share
  (`stack_config::flow_share`), so the replies to what a core opens come back to it;
- ICMP errors go to the owner of the datagram they quote (path MTU reaches the
  connection);
- ARP replies, gratuitous ARP and probes, Neighbor Advertisements, Router Advertisements,
  Redirects and DAD solicitations go to every core;
- fragments go by their addresses (every fragment of a datagram to one core); fragmented
  TCP is dropped and counted, since a core that does not own the connection would answer
  it with a reset;
- the rest stays where it arrived.

A frame for another core is copied into that core's inbox (a 64-frame multi-producer
ring, `mq_http.hpp`) and its doorbell is rung (an inter-processor interrupt on line 2,
only when the owner sleeps: `sync::wake_flag`). The owner copies it into a receive
buffer of its own pool and gives it to its stack. A full inbox, or an owner without a
free buffer, drops the frame and counts it: loss, which TCP repairs, never a wait.

Each core also opens a connection to the host (port 7000) and sends its index; a
datagram to port 9 stops every core, which then print their counts.

## Tests

- `mq_http_sim` (ctest, the simulated twin): the same per-core code (`mq_http.hpp`) with
  one executor per core in one thread, four stacks on one address behind one simulated
  port, and a distributor that puts every frame on a random core's queue (the worst
  case: steering that ignores flows). 40 fetches and each core's report with seeds 1 to
  3, and over a lossy, duplicating, reordering link with seeds 7 and 8: every fetch
  answered by some core, every core reported in, no reset sent, every handed frame
  given to its stack, nothing dropped for want of inbox room or buffers.
- `mq_http_uefi` (ctest, labels `netns;qemu`, in `kvm-x86_64` and `qemu-aarch64`):
  `tests/mq_http_test.py` boots four cores with a four-pair device on a multiqueue tap,
  waits for each core's report, fetches the page over 96 connections (each core must
  answer some), loads it with wrk when installed, then stops the image and checks every
  core served and reported in, and that the image sent no reset beyond one per wrk
  connection (wrk aborts its connections when its run ends; without wrk, none at all).
  The exact check that handing frames on adds no reset is the twin's: its lossy runs
  send exactly as many as a control run with every frame on its owner's queue.
  2026-12-11, x86-64 under KVM: 96 of 96 fetches (20, 25, 17 and 34 per core), wrk 16
  connections 111,000 req/s over four cores, 675 frames handed to their owner, none
  dropped. AArch64 under TCG: 96 of 96, wrk 14,000 req/s.
- `mq_http_uefi_more_pairs` (the same labels): two cores with a four-pair device; the
  image must use two pairs and answer all 96 fetches (review P9D-1, P9D-11). The host's
  32 fetches at once can put more than 16 connections on one of the two cores (the flow
  hash spreads, it does not balance); that core answers the extra ones 503 with
  Retry-After, which the test retries (counted on its "fetches:" line, and in each
  core's "rejected" count). 2026-12-12, after the fix, on a machine at load average
  about 28: 15 of 15 runs in a row passed under KVM, 10 of 10 on AArch64 under TCG
  (before it, about one in six failed on both).
- `mq_http_sim` "two cores, more fetches at once than they serve": 48 fetches at once on
  two cores (seeds 11 and 12; 13 and 15 over a reordering link): some are rejected,
  every 503 arrives whole with a clean close, the retries are all answered, and no core
  sends a reset (over the reordering link, exactly as many as the owner-queue control).
  It fails with lingering rejections off and with one response buffer per connection.
- `mq_http_sim` also checks the inbox's frame-length guard ("a frame longer than an
  inbox cell is counted, not handed on") and that a full inbox yields.

Every image core waits at a start barrier until `start_cores` has returned: before
that, `platform::interrupt_core` does not reach the started cores, and a doorbell lost
then left the owner asleep on a full inbox for good (seen on the first QEMU run: two
cores never drained their inbox). Killing the barrier fails `mq_http_uefi`.
- The classifier has its own cases and fuzz target in netstack (`netstack_steering_test`,
  `netstack_steering_fuzz`).

## Limits

- At most four pairs (`max_pairs`); a device with fewer pairs than cores gets as many
  cores as pairs, and one with more pairs than cores is asked for as many pairs as cores
  (`net_config::max_pairs`): the host spreads flows over every pair the guest enables,
  and before review P9D-1 the unstarted ones lost about half the connections of a
  two-core boot with four pairs (`mq_http_uefi_more_pairs` boots exactly that).
- Each core serves 16 HTTP connections at once (`mq_http::http_connections`); the flow
  hash does not balance, so a core may get more than its share while another idles.
  Up to 16 more at once (`lingering_rejections`) are answered 503 and closed gracefully
  (FIN, then the request drained), each holding a response buffer of its own
  (`response_buffers`), a stack slot and a timer for up to 1.1 s; past that the 503 may
  arrive as a reset (the http README's hazard). Until 2026-12-12 the image closed every
  rejected connection at once, with the request unread, so the 503 was followed by a
  reset and `mq_http_uefi_more_pairs` failed about one run in six with
  "ConnectionResetError after 90 bytes" (the 503's length); and its response pool had
  one buffer per served connection, so a burst could leave none for the 503 (a reset
  with no 503, seen in `mq_http_sim`).
- A static address: no DHCP (one client per core would be four leases), no mDNS.
- IPv4 only in the image (the stacks have no IPv6 addresses); the classifier handles
  IPv6 and its tests cover it.
- A UDP socket that only one core has (an ephemeral port) receives fragmented datagrams
  only when that core is the one their addresses hash to (see `steering.hpp`); the other
  cores drop them without a port unreachable (review P9D-4).
- Frames longer than 1514 bytes (a host MTU above 1500) are not handed on: an inbox cell
  holds 1514 (counted in `inbox_full`; review P9D-8).
- At shutdown the boot core waits 10 s for the other cores; one still running then
  leaves the device as it is (the image ends without `nic.shutdown()`, which would
  release that core's buffers under it; review P9D-5). A core waits at the start
  barrier at most 30 s (review P9R-16).

## Cost of handing a frame on

A frame is written once into its inbox cell (`mpsc_ring::try_push_with`, only its own
length) and once out of it into the owner's buffer; before review P9D-13 it was also
built on the stack and the whole 1,520-byte cell moved in, whatever the frame's length.
The wake flag and `inbox_full`, which other cores write, have their own cache line, apart
from the owner's counters. After each batch of 16 the owner's inbox loop yields to its
executor, so cores that keep its inbox full cannot starve its own receive loop, server
and timers (review P9R-7; "an inbox kept full does not starve the core's other tasks").
Not measured: a performance claim would need a quiet machine and a flood against the
image.

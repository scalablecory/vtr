# multiqueue-echo

Decision 0037's bare-metal multicore composition: a bootable UEFI image (`mq_echo_uefi`,
built for the tree's architecture, x86-64 or AArch64) that starts every core and gives
each its own receive/transmit pair of a multiqueue virtio-net device (VIRTIO_NET_F_MQ),
its own buffer pool, executor, interrupt source and MSI-X entry. Each core answers ARP
for 192.168.100.2 and echoes UDP datagrams to port 7 by turning the frame around in place
(swapped addresses and ports leave the checksums valid; checksum offload is off). Nothing
moves packets between cores: QEMU's multiqueue tap spreads new flows over the queues by
hash and keeps a flow on the queue the guest answered from.

A datagram to port 9 stops every core (each watches a shared flag every 20 ms, as a
core's cancel source is its own); the boot core then prints each core's counts and exits
with success only if every core echoed and took interrupts of its own pair.

## Test

`mq_echo_uefi` (ctest, labels `netns;qemu`, in `kvm-x86_64` and `qemu-aarch64`):
`tests/mq_echo_test.py` boots four cores with a four-pair device on a multiqueue tap in an
unprivileged namespace, sends five rounds of a datagram on each of 64 flows, requires every
echo after the first round (which also resolves ARP) intact and from port 7, checks the
image's total against the host's, and requires every core to have served.

2026-12-09: 320 of 320 echoed on both architectures, each core between 60 and 100.
Mutations killed: pair i's MSI-X entry aimed at one core for all pairs (cores then serve
only on their 20 ms stop check, with no interrupts of their own), the other pairs never
started.

`mq_echo_test` (hosted, every preset): the per-core loop (`echo.hpp`, which the image
runs) on the executor. With its pool empty it asks once a millisecond, 99 to 102 times in
100 virtual ms with 300 other timers armed, and never twice at one instant (the
pool-empty wait once returned at once when the executor's bounded timer heap was full;
arming cannot fail since decision 0093); an echo datagram is turned around in place and
a stop datagram reported. Mutation (2026-12-13): the 1 ms wait made 0 ms, `[killed]`.

## Limits

- Four pairs (`max_pairs`), 384 receive buffers of 2 KiB per core (256 posted, one per
  descriptor with mergeable receive buffers).
- IPv4 without options handling beyond the header length; fragments are dropped.
- Not a network stack: no ICMP, no TCP. The per-core netstack composition (one
  `net::stack` per core over its pair) is the same wiring with the stack in place of
  `turn_around`.

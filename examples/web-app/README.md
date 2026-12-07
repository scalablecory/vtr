# web-app

The M1 application ([M1 definition](../../plan/milestones.md#m1-definition)): it configures its address with DHCPv4 where
the composition owns addressing, answers mDNS for `vtr.local`, and serves HTTP/1.1 with a
greeting and its uptime. Decision 0020.

- `app.hpp`: the application, written once against an environment type's capabilities.
- `linux_sockets.cpp` (`web_app_linux`): io_uring kernel sockets; no DHCP, no native stack.
- `linux_tap.cpp` (`web_app_tap`): native stack, DHCP client and the app over a TAP device
  driven by io_uring.
- `uefi.cpp` (`web_app_uefi`, `kvm-x86_64` preset): bootable image with virtio-net.
- `sim.cpp` (`m1_sim`, `m1_sim_week`): the simulated twin. The same app, native stack,
  DHCP client and mDNS responder on the virtio-net driver over the simulated device model
  (event indexes and checksum offload negotiated), bridged onto a simulated Ethernet
  segment with a DHCP server, an mDNS resolver and 1,000 HTTP clients on ten hosts, all in
  virtual time with fixed seeds.

Run by hand inside a namespace, for example:

```sh
unshare -Urn sh -c 'ip link add eth0 type dummy && ip addr add 192.168.100.1/24 dev eth0 &&
  ip link set eth0 up multicast on && ip route add 224.0.0.0/4 dev eth0 &&
  build/linux-gcc/vtr/web-app/web_app_linux --interface eth0'
```

## Tests
- `tests/m1_test.py <linux-sockets|linux-tap|uefi> <binary or image>`: the M1 acceptance
  test (`m1_linux_sockets`, `m1_linux_tap`, `m1_uefi`). In an unprivileged network
  namespace it starts the composition (with dnsmasq on a TAP for the native ones), resolves
  `vtr.local` over mDNS (an independent querier cross-checked with `dig`), makes two curl
  requests and checks the uptime advanced, then uses Python's `http.client` on a kept-alive
  connection and pings the address.
  For uefi it then takes the virtio link down and up through the QEMU monitor and requires
  the image to report both, confirm its lease (a second DHCPACK) and serve again. `Date` is
  checked: present and current on Linux, absent from the clockless image.
- `m1_sim` (every preset): the link fault matrix, one virtual hour per row with five-minute leases: clean, 2%
  loss, 2% duplication, 1% corruption, 1% corruption that the device vouches for (garbage
  headers with valid checksums, as a hostile peer sends them), 3 ms jitter (reordering),
  and all of them together, each with a 30 s link flap. Every row: the lease renewed and
  kept across the flap (INIT-REBOOT), mDNS answers always the leased address, all 1,000
  clients served, no client gives up after five tries.
- `m1_sim_week` (label `long`, run by the linux-clang CI stage): seven and a half virtual
  days with one-hour leases (360 renewals), 0.2% loss and 200 us jitter, a link flap every
  12 hours, all clients starting within one second, about 89,000 sessions. Pool, slot,
  timer and task counts sampled at quiet points on day 1 and day 7 must be equal; one
  DISCOVER in the whole run. About 12 s optimized.
- `m1_footprint_linux`, `m1_footprint_tap`, `m1_footprint_uefi`: the cross-linkage gates
  (no native stack, driver, DHCP or platform code in the sockets build; no io_uring code in
  the image; no streaming HTTP or date code in the image).

The simulated twin found two bugs the TAP and QEMU tests had not: a peer advertising a
tiny MSS made the server send one byte per segment and hold connection slots for minutes
(now `tcp::config::min_mss`, 64), and a connection reset while waiting in the accept
backlog made `accept` report `canceled`, which ended the HTTP accept loop for good (now
`connection_aborted`).

Boot-to-ready on QEMU/KVM (2026-12-06): firmware about 5.5 s, platform 50 ms, DHCP bound at
about 9.5 s after power-on (dnsmasq checks the offered address before offering), mDNS
serving about 3 s later. The image prints these milestones on the serial console and
counters every 30 s.

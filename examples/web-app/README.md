# web-app

The M1 application ([M1 definition](../../plan/milestones.md#m1-definition)): it configures its address with DHCPv4 where
the composition owns addressing, answers mDNS for `vtr.local`, and serves HTTP/1.1 with a
greeting and its uptime. Decision 0020.

- `app.hpp`: the application, written once against an environment type's capabilities.
- `linux_sockets.cpp` (`web_app_linux`): io_uring kernel sockets; no DHCP, no native stack.
- `linux_tap.cpp` (`web_app_tap`): native stack, DHCP client and the app over a TAP device
  driven by io_uring.
- `uefi.cpp` (`web_app_uefi`, `kvm-x86_64` preset): bootable image with virtio-net.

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
- `m1_footprint_linux`, `m1_footprint_tap`, `m1_footprint_uefi`: the cross-linkage gates
  (no native stack, driver, DHCP or platform code in the sockets build; no io_uring code in
  the image).

Boot-to-ready on QEMU/KVM (2026-12-06): firmware about 5.5 s, platform 50 ms, DHCP bound at
about 9.5 s after power-on (dnsmasq checks the offered address before offering), mDNS
serving about 3 s later. The image prints these milestones on the serial console and
counters every 30 s.

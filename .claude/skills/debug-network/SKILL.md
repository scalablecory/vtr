---
name: debug-network
description: How to debug vtr networking (native stack, DHCP, mDNS, HTTP, virtio-net) on a dev machine; the deterministic simulator first, then the m1_lab namespace lab with QEMU or TAP, packet captures, serial logs and the known traps. Use when a network test fails or a composition misbehaves on TAP or QEMU.
---

# Debugging vtr networking

Work from the most deterministic setup to the least. Each step down costs more time per
iteration and loses reproducibility.

What fails on one host alone starts with a table of what differs from the host where it
works (memory, card, clock, settings), the last changed setting on top, and with the last
good run, found by its file.

## 1. Reproduce in the simulator first
The simulator is deterministic: a seed reproduces a failure exactly, and virtual time
makes hour-long timers instant.
- Stack, DHCP, mDNS: `libraries/io/simulation/include/vtr/net/testing/sim_network.hpp`
  (`sim_network`, `add_host`, `run_until`). Link faults go through `sim::link_config`
  (`loss`, `duplicate`, `corrupt`, and `jitter` for reordering).
- HTTP: the simulated streams in `libraries/net/http/tests/http_test.cpp`.
- virtio: `hal/virtio/tests/sim_device.hpp` (a device model with hostile modes).
- Run one case: `tools/check.py test netstack_test "zero window"`. Failed checks print
  with their values; the full output is in `build/logs/`.
- Sanitizers: `tools/check.py test -p linux-asan <test>`.
If the bug only appears on TAP or QEMU, write the simulator test that shows it once you
understand it, so it stays fixed.

## 2. The lab: a real composition in a namespace
```sh
tools/check.py build web_app_tap,web_app_tap_test,web_app_linux
tools/check.py build -p kvm-x86_64 web_app_uefi,web_app_uefi_test
# The shipped builds have no discard, chargen or /stats: use web_app_tap_test or
# web_app_uefi_test.img when you need them.
tools/netns/m1_lab.py --tap-binary build/linux-gcc/vtr/web-app/web_app_tap --capture \
    --run 'curl -sS http://{addr}/' --run 'ping -c1 -W2 {addr}'
tools/netns/m1_lab.py --image build/kvm-x86_64/vtr/web-app/web_app_uefi.img --capture \
    --run 'curl -sv http://{addr}/nope' --hold 130 --lease 2m   # watch a DHCP renewal
```
It prints one line per step and keeps artifacts in `build/lab/<time>/`:
`target.log` (serial or process output, timestamped from lab start), `dnsmasq.log`,
`capture.pcap` and `capture.txt` (`tcpdump -n -tt`). Read only what you need:
`grep` the capture for the protocol in question (`grep -E 'BOOTP|ARP'`,
`grep 5353`, `grep 'Flags \[R'`) rather than reading the whole file.
- `--no-resolve` when the problem is that the name never resolves (commands run after
  `--hold-before` seconds); check `target.log` for the DHCP address line first.
- The TAP composition is the fast path for everything except the driver: it runs the
  same stack and app over io_uring, starts in about a second, and works under gdb
  (`lldb-20`, `gdb`).
- QEMU boot is about 5.5 s of firmware before vtr runs. The image prints boot timing and
  milestones (`address`, `ready`) on serial.

## 3. Traps already paid for
- An interop-runner finding where the peer's log shows the right answer: run the case
  between two peers first (the peer's client against its own or another server). If it
  fails there too, the runner (its tshark) is the cause, not vtr.
- A failure only CI sees: compare the runner's kernel (`uname -r` in its log) with this
  machine's before writing probes. io_uring timing differs by kernel (6.14 resolves a
  linked operation's descriptor late, 7.0 early). Reproduce on the runner's kernel with
  `tools/kernel_vm.py --ci-kernel -- build/linux-clang/vtr/uring/uring_descriptor_test`
  (`--kernel /boot/vmlinuz-<release>` for another): it boots in about a second with the
  host root read-only under a tmpfs overlay and runs the command as you, since root over
  9p gets EACCES; its exit status is the command's.
- `dig @224.0.0.251 -p 5353 name.local` never works: dig connects its socket to the group,
  so the kernel drops the responder's unicast reply. Use `netns.mdns_query` (unconnected
  socket, as the lab and `m1_test.py` do) or `dig -p 5353 @<responder address>`.
- The host runs avahi on 5353; mDNS experiments belong in a namespace.
- A TAP device has no carrier until its owner (QEMU or the binary) attaches; the kernel
  drops traffic to it until then.
- Multicast needs `ip route add 224.0.0.0/4 dev tap0` in the namespace (the lab does it).
- dnsmasq in the namespace needs the `nosetgroups` preload shim and `--user=root`; the
  minimum lease is 2 minutes.
- tcpdump inside the namespace needs `-Z root`, for writing and for reading captures.
  Its AppArmor profile also refuses to write under hidden directories (such as a job's
  `~/.claude/...` scratch directory): "Permission denied". Write to stdout (`-U -w -`)
  and redirect, or capture somewhere visible.
- Avahi (the second mDNS resolver) runs in the namespace only with a mount namespace
  (`netns.reexec_in_netns(mount=True)`, a tmpfs over `/run`), a private system D-Bus and
  the `avahi_shim.c` preload (the `avahi` user's uid is not mapped). `netns.Avahi` does
  all of it; see `examples/web-app/tests/interop_test.py`.
- `tc netem` on the TAP shapes only what the host sends; `netns.netem` also redirects
  ingress through an ifb device so both directions are impaired.
- Our own multicast loops back: the mDNS responder ignores packets from its own address
  only when the source port is 5353 (legacy unicast queriers use other ports).
- QEMU option ROM: `romfile=` on the virtio-net device saves about 3 s of boot
  (`tools/test-runner/qemu_run.py` sets it).
- Lab, soak and QEMU runs are long: start them in the background and act on the
  completion notice; grep captures and serial logs, or Read a range.
  `tools/wait.py --file target.log --until '^ready'` blocks on a target started
  elsewhere; `tools/soak/summary.py` reduces a soak's counter dumps.

## 4. When it is fixed
Add the regression test at the lowest level that shows it (simulator before lab), run
`tools/check.py test` for the touched libraries plus the M1 tests
(`m1_linux_tap`, `m1_linux_sockets`, `-p kvm-x86_64 m1_uefi`), and record a new trap in
section 3 of this skill if it cost time to find.

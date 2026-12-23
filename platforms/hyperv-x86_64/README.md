# hyperv-x86_64

Status: experimental (0.1.0). Decision 0207.

Names: images `web_app_hyperv`, `web_app_hyperv_test`, `hyperv_guest_bench`.

The M1 web application (DHCPv4, mDNS, HTTP/1.1 with a greeting and uptime) as an image for a
Generation 2 virtual machine on Hyper-V: the x86_64-uefi platform with `hal/hyperv`'s clock,
timer, interrupts, VMBus, network adapter (NetVSC) and disk controller (StorVSC). It needs
nothing that Hyper-V does not promise a guest, the x2APIC among it.

- One network device, taken at boot: the first adapter on the VMBus, or virtio-net on PCI
  where the host has no VMBus or offers no adapter, as QEMU does. The console says which,
  and why. With neither, or not on Hyper-V, the image says what it lacks and finishes with
  a failure status.
- An adapter that ends (removed, halted, or its host silent) is started again, for as long
  as it takes; the lease is confirmed and the name announced when it is back.
- The boot disk's first 4 KiB are read and reported (`disk` in the counters), and again when
  the host says that the disks changed. It is never written. Without a disk the image serves
  all the same.
- Where the image cannot go on (the host keeps the adapter's channel, or another adapter is
  there afterwards) it says so, waits a minute and resets the machine; the test image
  finishes with a failure status.

`web_app_hyperv` is the shipped image, `web_app_hyperv_test` the one with the test services
(TCP discard, chargen, `/stats`). The application's part is `examples/web-app/hyperv.cpp`.

Build and run with the `kvm-x86_64` preset (`tools/check.py test -p kvm-x86_64 m1_hyperv`).
For Hyper-V, `tools/image-builder/mkvhdx.py web_app_hyperv.img web_app_hyperv.vhdx` makes the
disk: a Generation 2 VM with Secure Boot off boots it (decision 0204). `tools/hyperv` does
that from WSL.

Untrusted input: none of its own (the network input is parsed by netstack, dhcp, mdns and http, the host's messages by hyperv and virtio, each fuzzed by its own targets)
Footprint gate: `hyperv_x86_64_footprint`, `hyperv_x86_64_footprint_test`

## Ownership, interrupts, allocation

- Pages come from the platform's page heap. NetVSC takes 384 of them for its rings and its
  receive buffer, and a few for its work area; StorVSC 128 for its rings. A device that is
  stopped gives them back; those of a channel that the host keeps are lost.
- The pools take pages as their load asks (`paged_buffer_pool`), as on the other boards.
- The VMBus has one line of the local APIC, virtio-net two others. The single core polls
  the bus and its devices after each interrupt, or when the hypervisor's timer is due.

## Known hazards

- **A lasting fault makes a loop of resets.** Nothing outlives a reset, so the image cannot
  know that it has tried before. A host that keeps the channel every time makes it reset
  once a minute, for ever; the wait is what keeps the loop slow. Hyper-V's log has a line
  for each (event 18514).
- **An adapter replaced by another costs a minute.** The stack keeps the address it was
  built with. Hyper-V gives an adapter that is added a new one, unless its address is set by
  hand, so "remove the adapter, add an adapter" always ends in the wait and the reset, and
  usually in another DHCP lease. An adapter that is only disconnected and connected again
  keeps its address, and its connections.
- **The network device is chosen once.** While virtio-net serves, an adapter that the host
  offers later is not taken.
- **A console that nobody empties loses text.** The console, COM1, is the image's one channel
  beside the network: the boot's lines, the counters every 30 s, a panic. It is one-way, and
  a Generation 2 VM has it only if `Set-VMComPort` gives it a pipe. When the port takes
  nothing the image waits once, 50 to 300 ms, and then drops text until it takes some again;
  a line says how much was lost. On Hyper-V that is a pipe whose reader is connected and does
  not read; one that nobody has connected to takes everything, and discards it. A reader that
  takes a little within each such wait is waited for every time, so a dump of the counters
  can hold the single core for many seconds.
- **A TCP segment that finds the send slots full is dropped**, and sent again by TCP, as on
  the other devices (`netvsc.send_full`).

## Not supported

More than one core or network queue, more than one adapter or disk, writes to the disk or a
file system on it, checksum and segmentation offloads on NetVSC, Hyper-V's integration
services (shutdown, time, heartbeat), saving and restoring the VM, Secure Boot, TLS, IPv6.

## Verification

- On a real Hyper-V (`tests/README.md` has the runs and their numbers): the boot, requests,
  bulk transfers both ways (what the image sent compared byte for byte, what it received
  counted), a disconnected switch, a suspended VM and an adapter that comes back under load,
  an adapter replaced, up to serving after the reset, two cores, and a console that stalls.
- On QEMU/KVM with the `hv-*` enlightenments: `m1_hyperv`, `m1_hyperv_shipped` (from a
  VHDX) and `m1_hyperv_no_bus`, the whole M1 test over virtio-net; four boots that are
  refused by name, `web_app_hyperv_absent_qemu`, `web_app_hyperv_without_synic_qemu`,
  `web_app_hyperv_no_bus_qemu`, `web_app_hyperv_no_adapter_qemu`.
- The simulated twin `m1_sim_hyperv` (`examples/web-app/sim/`): the link fault matrix,
  shortages, a long run, and in `m1_sim_hyperv_host` what a host does to the devices.
- The twin goes as far as the reset, which it only counts. That `hyperv.cpp`'s is
  `platform::reset()` has been seen on the real host only, for the adapter with another
  address.
- The mutations are in `tests/mutations.json`; those of `hyperv.cpp` run on `kvm-x86_64`.

## Benchmarks

`hyperv_guest_bench` times, in the guest, what the hypervisor costs the image: a read of its
clock beside one of the CPU's, a hypercall that does nothing, and how late a sleeper resumes.
`hyperv_guest_bench_qemu` runs it. Its numbers have not been taken in a quiet window yet. The
rates in `tests/README.md` are what a check on a shared PC happened to show.

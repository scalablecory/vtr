# hyperv-x86_64

Status: experimental (0.1.0). Decisions 0207 to 0209. How far each function has come:
[its support page](../support/hyperv-x86_64.md).

Names: images `web_app_hyperv`, `web_app_hyperv_test`, `hello_web_hyperv`,
`hyperv_guest_bench`.

Images for a Generation 2 virtual machine on Hyper-V: the x86_64-uefi platform with
`hal/hyperv`'s clock, timer, interrupts, VMBus and network adapter (NetVSC). They need
nothing that Hyper-V does not promise a guest, the x2APIC among it. `web_app_hyperv` is
the M1 web application (DHCPv4, mDNS, HTTP/1.1 with a greeting and uptime), with the disk
controller (StorVSC). `hello_web_hyperv` is hello-web, `examples/hello-web/hello.cpp` as
it is, with all that it has on KVM: HTTPS, HTTP/2 and HTTP/3, IPv6, NTP, the error page
and the event log on the console and the screen.

Both images:

- One network device, taken at boot: the first adapter on the VMBus, or virtio-net on PCI
  where the host has no VMBus or offers no adapter, as QEMU does. The console says which,
  and why. With neither the image says what it lacks and finishes with a failure status.
- An adapter that ends (removed, halted, or its host silent) is started again, for as long
  as it takes; the lease is confirmed and the name announced when it is back. Another
  adapter in its place is taken as well: it gets a lease of its own.
- Where the image cannot go on (the host keeps the adapter's channel) it says so, waits a
  minute and resets the machine; the web app's test image finishes with a failure status.

Where they differ:

- `hello_web_hyperv` runs on KVM too. It takes its clock, timer and interrupts at boot,
  from Hyper-V if all the parts it needs are offered, else from the CPU, and says which.
  `web_app_hyperv` runs on Hyper-V alone, and says what is missing and finishes elsewhere.
- `hello_web_hyperv` starts its clock on Hyper-V from what the Windows host says the time
  is (its time service, read once), not from the RTC, whose zone is not known; without the
  service it has no time until NTP's. `/now` calls either what an RTC's is, `rtc`.
- `web_app_hyperv` reads and reports the boot disk's first 4 KiB (`disk` in the counters),
  and again when the host says that the disks changed. It never writes. Without a disk it
  serves all the same. `hello_web_hyperv` does not touch a disk.

`web_app_hyperv` is the shipped image, `web_app_hyperv_test` the one with the test
services (TCP discard, chargen, echo, `/stats`). The application's part is
`examples/web-app/hyperv.cpp`. Each image carries its function-name table (decision 0107
item 10, as `x86_64-uefi` says), so a panic names its frames: 35,514 bytes in
`web_app_hyperv`, 88,319 in `hello_web_hyperv` (its source lines included).

Build and run with the `kvm-x86_64` preset
(`tools/check.py test -p kvm-x86_64 m1_hyperv`). For Hyper-V,
`tools/image-builder/mkvhdx.py web_app_hyperv.img web_app_hyperv.vhdx` makes the disk: a
Generation 2 VM with Secure Boot off boots it (decision 0204). `tools/hyperv` does that
from WSL.

Untrusted input: none of its own (the network input is parsed by netstack, dhcp, mdns and http, the host's messages by hyperv and virtio, each fuzzed by its own targets)
Footprint gate: `hyperv_x86_64_footprint`, `hyperv_x86_64_footprint_test`, `hello_web_hyperv_footprint`

## Ownership, interrupts, allocation

- Pages come from the platform's page heap. NetVSC takes 384 of them for its rings and its
  receive buffer, and 80 for its headers and records, unless `adapter_config` has other
  sizes; StorVSC 128 for its rings. A device that is stopped gives them back; those of a
  channel that the host keeps are lost.
- The pools take pages as their load asks (`paged_buffer_pool`), as on the other boards.
- The VMBus has one line of the local APIC, virtio-net two others. The single core polls
  the bus and its devices after each interrupt, or when the hypervisor's timer is due.

## Known hazards

- **A lasting fault makes a loop of resets.** Nothing outlives a reset, so the image
  cannot know that it has tried before. A host that keeps the channel every time makes it
  reset once a minute, for ever; the wait is what keeps the loop slow. Hyper-V's log has a
  line for each (event 18514).
- **An adapter replaced by another costs the IPv4 connections.** Hyper-V gives an adapter
  that is added a new hardware address, unless it is set by hand, and the DHCP server
  knows the machine by that. So "remove the adapter, add an adapter" ends in another
  lease, usually with another address, about 5 s later, and the IPv4 connections end. IPv6
  addresses stay, with their connections. An adapter that is only disconnected and
  connected again keeps everything.
- **The network device is chosen once.** While virtio-net serves, an adapter that the host
  offers later is not taken.
- **A console that nobody empties loses text.** The console, COM1, is the image's one
  channel beside the network: the boot's lines, the counters every 30 s, a panic. It is
  one-way, and a Generation 2 VM has it only if `Set-VMComPort` gives it a pipe. When the
  port takes nothing the image waits once, 50 to 300 ms, and then drops text until it
  takes some again; a line says how much was lost. On Hyper-V that is a pipe whose reader
  is connected and does not read; one that nobody has connected to takes everything, and
  discards it. A reader that takes a little now and then holds the single core for that
  wait at each text, and a 64th of it more for each character that it takes.
- **A TCP segment that finds the send slots full is dropped**, and sent again by TCP, as
  on the other devices (`netvsc.send_full`).

## Not supported

More than one core or network queue, more than one adapter or disk, writes to the disk or
a file system on it, checksum and segmentation offloads on NetVSC, Hyper-V's integration
services other than the time's first reading (shutdown, heartbeat), saving and restoring
the VM, Secure Boot. The web app has neither TLS nor IPv6 here. Machines that offer only
some of Hyper-V's parts run `hello_web_hyperv` on the CPU's clock and timer, never on a
mixture.

## Verification

- On a real Hyper-V (`tests/README.md` has the runs and their numbers): the boot,
  requests, bulk transfers both ways (what the image sent compared byte for byte, what it
  received counted), a disconnected switch, a suspended VM and an adapter that comes back
  under load, an adapter replaced, up to serving on the next lease, two cores, and a
  console that stalls.
- On QEMU/KVM with the `hv-*` enlightenments: `m1_hyperv`, `m1_hyperv_shipped` (from a
  VHDX) and `m1_hyperv_no_bus`, the whole M1 test over virtio-net; four boots that are
  refused by name, `web_app_hyperv_absent_qemu`, `web_app_hyperv_without_synic_qemu`,
  `web_app_hyperv_no_bus_qemu`, `web_app_hyperv_no_adapter_qemu`.
- The simulated twin `m1_sim_hyperv` (`examples/web-app/sim/`): the link fault matrix, a
  full transmit path, a long run, and in `m1_sim_hyperv_host` what a host does to the
  devices.
- hello-web's UEFI tests, on `hello_web_hyperv` with Hyper-V's parts and on plain KVM
  (`hello_web_hyperv*_qemu`, `hello_web_hyperv_on_kvm*_qemu`), and its twin over NetVSC
  (`hello_web_twin_hyperv`).
- The same checks of `hello_web_hyperv` on the real host, HTTP/2, HTTP/3 and mDNS among
  them, and under an adapter that comes back, is replaced, or a console that stalls
  (`tools/hyperv/hv_hello.py`; `tests/README.md` has what was seen, and what was not).
- The twins only count the reset. `platform::reset()` itself, and hello-web's run loop on
  NetVSC, run on a real host alone.
- The mutations are in `tests/mutations.json`; those of the images run on `kvm-x86_64`.

## Benchmarks

`hyperv_guest_bench` times, in the guest, what the hypervisor costs the image: a read of
its clock beside one of the CPU's, a hypercall that does nothing, and how late a sleeper
resumes. `hyperv_guest_bench_qemu` runs it.

2026-12-22, AMD Ryzen 9 5950X, clang 20.1.2, one image on both, five runs each, with a
1-minute load average of 0.38 to 0.50 in WSL and Windows' processors 1.4 to 2.8% busy:

| | Hyper-V, Windows build 26300 | QEMU 11.1.4 in WSL |
|---|---|---|
| the clock, Hyper-V's | 7.6 ns | 7.6 ns |
| the clock, the CPU's | 7.6 ns | 7.6 ns |
| a hypercall that the host refuses | 510.5 ns | 3,177.5 ns |
| a sleep of 200 us ends late by, median of the runs' means | 11.5 us | 24.5 us |
| the same, the best and the worst of all sleeps | 7.0 and 160.1 us | 16.6 and 211.2 us |

The clocks and the hypercall are the fastest of the five runs, each of five rounds. The
columns do not compare KVM with Hyper-V: WSL is a VM on the same Hyper-V, so QEMU's guest
is nested, and each of its exits passes through both.

The rates in `tests/README.md` are what a check on a shared PC happened to show.

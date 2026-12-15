# Phase 13g: Virtual-machine targets on QEMU

Split from phase 13b (the owner, 2026-12-13). These items are about virtual machines,
not boards: they are not in M5's definition, and they prepare phase 14, whose hosts are
virtual machines. Everything here runs on QEMU on the development machine.

- [ ] Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of phase 14
      need the first two):
      - GICv3 with the ITS on `virt` (`gic-version=3`), beside GICv2 and v2m;
      - ACPI on Arm (`virt` with `acpi=on`: MADT, GTDT, MCFG, SPCR) through `acpi`;
      - an entropy fallback for cores without FEAT_RNG (virtio-rng, or EFI_RNG_PROTOCOL
        before ExitBootServices);
      - [x] `pl011` and `gicv2` moved... (done: plan/done/phase-13g-virtual-machines.md)
      - The entropy fallback is also needed on `xlnx-zcu102` (A53, no FEAT_RNG, no
        BCM2835 RNG). Done there (decision 0066, proposed): `board_entropy` falls back to
        `/chosen/rng-seed`, which QEMU fills with random bytes when it loads the tree
        (`qemu_fdt_randomize_seeds`, at every reset; P13BG-2: the harness writes nothing)
        (`kernel_validate_zcu102_qemu` expects `entropy: rng-seed, 32 bytes`, which also
        shows QEMU replaced the placeholder; `aarch64_kernel_board_test` refuses a short
        seed, the placeholder, one byte repeated and a tree without one, and checks the
        wipe).
- [ ] virtio-console: an out-of-band channel on VMs that is not the UART, because
      debugging the network must not need the network (GAP-18).
- [ ] MicroVM targets on QEMU's `microvm` machine: the virtio-mmio transport, direct
      kernel boot (PVH on x86-64; the arm64 Image path already exists), and vsock as the
      channel to the host. Together these are what a Firecracker or Cloud Hypervisor
      guest needs (GAP-20).
      - [ ] Measure the x86-64 image's boot to its first HTTP response with PVH direct
            boot against OVMF. OVMF took 4 to 6 s of the 10 to 12 s measured at load 15
            to 18 (`research/web-minimal-api.md`, section 2). If PVH wins, it becomes
            the default for 12d's run command and the hello-world image.
- [ ] A minimal DHCPv4 server in `dhcp` (one pool, no relay, its own target), together
      with the optional gadget mode of 13b's DWC2 item, since a USB Ethernet gadget has
      to give the host an address (GAP-15). It would also let the lab stop borrowing
      dnsmasq.

## Hyper-V, ahead of the real host (moved from phase 15, 2026-12-13)

Everything about Hyper-V that a development machine can build and test is here, in
M5, so phase 15 only verifies it on the owner's Windows machine. The pinned QEMU
(11.1.4, decision 0049; 13h's Q1 makes it the one every test uses) with KVM provides:
- Hyper-V's enlightenments, through the `hv-*` CPU properties: the hypercall page, VP
  index, the reference TSC page, SynIC and synthetic timers;
- a VMBus (`vmbus-bridge`) whose one device is `hv-balloon`.

QEMU has no NetVSC or StorVSC, so those are tested against a simulated VMBus host, the
way the Raspberry Pi devices QEMU lacks are tested against register models.

- [ ] Decision record: the shape (a new hal/hyperv, x86-64 first, Arm64 Hyper-V a known
      limit until a host exists) and the sources. Microsoft's Hypervisor Top-Level
      Functional Specification is public. The record says which of VMBus, NetVSC, RNDIS
      and StorVSC have a public specification, and how the rest is established. Other
      projects' drivers are research references, never copied.
- [ ] Enlightenments on QEMU/KVM:
  - CPUID detection that refuses to run without the needed features;
  - the hypercall page;
  - the reference TSC page as a `time::clock`;
  - SynIC (message and event pages, SINT interrupts);
  - synthetic timers as the executor's timer source on Hyper-V.

  Each is tested under `-cpu host,hv-...` and without the property, where it must fail
  loudly. SynIC's tests use QEMU's `hyperv-testdev`. From `research/vm-and-cloud-13g.md`:
  - [ ] Hypervisor leaf discovery: `hal/x86_64` reads KVM's leaves only at 0x40000000.
        Once any `hv-*` property is on, QEMU moves them to 0x40000100, so
        `kvmclock_tsc_hz` and the MSI extended-destination check silently fall back.
        Scan the hypervisor leaf range. On Hyper-V, take the TSC frequency from MSR
        0x40000022 (privilege bit 11). A test runs under `hv-*` properties.
  - [ ] `setup_local_apic` panics without x2APIC or the TSC-deadline timer, and whether
        Hyper-V exposes either is unconfirmed. The timer source falls back to the
        synthetic timers rather than panicking, and a test runs with both features
        hidden.
- [ ] VMBus: version negotiation, channel offers, GPADLs, ring buffers and channel
      interrupts. Tested against QEMU's `vmbus-bridge` with `hv-balloon` as the channel
      (QEMU accepts protocol versions only up to 4.0, and only under KVM), and against
      the simulated host for what QEMU does not exercise, protocol 5.x and 6.0 included
      (Azure uses 5.x). The host's messages are untrusted input: a fuzz target and
      seeds.
- [ ] NetVSC with RNDIS, as a packet device, passing the packet-device contract suite
      against the simulated host (link faults included). The host's packets are fuzzed.
- [ ] StorVSC as a `block_device`, passing the block contract suite against the
      simulated host. Fuzzed likewise.
- [ ] The image: a Generation 2 (UEFI) VM boots the existing x86-64 UEFI image, with
      the ESP wrapped in a GPT, from a VHDX disk. A VHDX writer goes in the image
      tooling, checked by `qemu-img check` and by booting the converted image on QEMU.
      Secure Boot (the Gen2 default) would likely refuse the unsigned image. The bring-up
      procedure turns it off, and a decision on signing is recorded.
- [ ] A `hyperv-x86_64` composition of the M1 application:
  - on QEMU/KVM with the enlightenments and VMBus, as far as QEMU models them (its
    network on virtio-net until a real host exists);
  - its simulated twin, with NetVSC over the simulated host, in ctest with fixed seeds
    and link faults;
  - its footprint gate.

## Clouds, ahead of the real instances (moved from phase 14, 2026-12-13)

Phase 14 (M7) only runs on real instances. Its code is written here, against models and
simulated services, under 13k's method for parts without a public specification
(models from the best references, the uncertain points in the README under "To verify
on hardware").

- [ ] ENA (AWS): the admin and I/O queues and LLQ, against a model built from AWS's
      published ENA documentation. It passes the packet-device contract suite, and the
      device's completions are fuzzed.
- [ ] Hyper-V vPCI (`hv_pci`): Azure's accelerated-networking VF arrives over VMBus vPCI,
      not native PCI. It is undocumented, so it is built under 13k's method, against a
      simulated vPCI host. A prerequisite of MANA.
- [ ] MANA (Azure accelerated networking), against a model, on vPCI.
      - Whether the Mellanox ConnectX VFs some Azure sizes still present are in scope is
        decided in the record.
      - NetVSC is the fallback whenever the VF is absent or withdrawn. The switch uses
        NVSP's SET_DATAPATH and VF association, and is tested.
      - SYN, broadcast and multicast still arrive on the synthetic path while the VF is
        active, and a test shows it.
- [ ] Images:
      - the formats each provider imports: raw for AWS, through `import-snapshot` and
        then `register-image --boot-mode uefi`, because VM Import checks the OS and
        refuses ARM64; fixed-size VHD for Azure;
      - writers in the image tooling, checked by booting the image on QEMU, by
        `qemu-img check` for VHDX, and for VHD by `qemu-img info -f vpc` and
        `compare -f raw -F vpc` (`check` does not support VHD).
- [ ] Metadata and network configuration: an AWS IMDSv2 client (session token) and an
      Azure IMDS client, on the HTTP client, with the network configuration they return
      applied. The Azure client reads leaves with `format=text`, so no JSON reader is
      needed. Tested against simulated metadata servers in ctest. The responses are
      untrusted input and get a fuzz target.
- [ ] Azure's WireServer report-ready. An image with no agent must GET the goal state
      from 168.63.129.16 and POST its health, or Azure reboots it. This needs a bounded
      XML extractor, which is fuzzed. Tested against a simulated WireServer.
- [ ] `uring` busy polling (`IORING_REGISTER_NAPI`), receive hints, zero-copy sends
      (`set_zero_copy`) and registered buffers. Implemented and tested for correctness
      on this machine (loopback and veth). Phase 14 measures them on real NICs. The
      constants are defined in-tree with a run-time probe, because the 6.8 libc headers
      `uring` includes lack `IORING_REGISTER_NAPI` (6.9).
- [ ] Graviton prerequisites, with decision 0036's items:
      - GICv3 with the ITS, and ACPI;
      - an entropy source where FEAT_RNG and virtio-rng are absent (EFI_RNG_PROTOCOL,
        if the firmware has it);
      - the SPCR console, which may be an SBSA Generic UART. `hal/arm`'s PL011 writes
        IBRD, FBRD and LCR_H, which that subset does not define, so the SBSA subset
        becomes a mode of the driver.
- From phase 12, `nvme` (moved at its close, 2026-12-14):
  - [ ] Interrupts, more than one I/O queue pair, and Abort (README "Not
        supported").

## Carried over from phase 10

Moved word for word at phase 10's close (the owner, 2026-12-14;
`plan/reviews/2026-12-14-phase-closures.md`).

- From phase 10, "M4 itself":
  - [ ] The AArch64 TLS image tested (no test runs it).

Exit criteria:
- the application runs on `virt` with GICv3 and ACPI, and on `microvm`, in ctest, with
  an out-of-band channel on each;
- the `hyperv-x86_64` composition runs on QEMU/KVM with the enlightenments, and its twin
  passes over NetVSC;
- ENA and MANA pass their contract suites against their models;
- the cloud images boot on QEMU.

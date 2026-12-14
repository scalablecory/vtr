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
      - [x] `pl011` and `gicv2` moved to their own components (`hal/arm/<block>`) when the
        `raspi3b` platform becomes their second consumer. Done (decision 0059): one
        component, `hal/arm` (`vtr::arm`, target `arm`), holding both.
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
- [ ] A minimal DHCPv4 server in `dhcp` (one pool, no relay, its own target), together
      with the optional gadget mode of 13b's DWC2 item, since a USB Ethernet gadget has
      to give the host an address (GAP-15). It would also let the lab stop borrowing
      dnsmasq.

## Hyper-V, ahead of the real host (moved from phase 15, 2026-12-13)

Everything about Hyper-V that a development machine can build and test is here, in
M5b, so phase 15 only verifies it on the owner's Windows machine. The pinned QEMU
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
  loudly.
- [ ] VMBus: version negotiation, channel offers, GPADLs, ring buffers and channel
      interrupts. Tested against QEMU's `vmbus-bridge` with `hv-balloon` as the channel,
      and against the simulated host for what QEMU does not exercise. The host's
      messages are untrusted input: a fuzz target and seeds.
- [ ] NetVSC with RNDIS, as a packet device, passing the packet-device contract suite
      against the simulated host (link faults included). The host's packets are fuzzed.
- [ ] StorVSC as a `block_device`, passing the block contract suite against the
      simulated host. Fuzzed likewise.
- [ ] The image: a Generation 2 (UEFI) VM boots the existing x86-64 UEFI image from a
      VHDX disk. A VHDX writer goes in the image tooling, checked by `qemu-img check`
      and by booting the converted image on QEMU. Fixed-size VHD is added if Azure's
      item in phase 14 needs it.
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
- [ ] MANA (Azure accelerated networking), against a model. NetVSC is the fallback
      path whenever MANA is absent or withdrawn, and the switch between the two is
      tested.
- [ ] Images:
      - the formats each provider imports (raw for AWS; fixed-size VHD for Azure);
      - writers in the image tooling, checked by `qemu-img` and by booting the image on
        QEMU.
- [ ] Metadata and network configuration: an AWS IMDSv2 client (session token) and an
      Azure IMDS client, on the HTTP client, with the network configuration they
      return applied. Tested against simulated metadata servers in ctest. The responses
      are untrusted input and get a fuzz target.
- [ ] `uring` busy polling (`IORING_REGISTER_NAPI`), receive hints, zero-copy sends
      (`set_zero_copy`) and registered buffers. Implemented and tested for correctness
      on this machine (loopback and veth). Phase 14 measures them on real NICs.

Exit criteria:
- the application runs on `virt` with GICv3 and ACPI, and on `microvm`, in ctest, with
  an out-of-band channel on each;
- the `hyperv-x86_64` composition runs on QEMU/KVM with the enlightenments, and its twin
  passes over NetVSC;
- ENA and MANA pass their contract suites against their models;
- the cloud images boot on QEMU.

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

Exit criteria: the application runs on `virt` with GICv3 and ACPI and on `microvm` in
ctest, with an out-of-band channel on each.

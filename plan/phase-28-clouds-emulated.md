# Phase 28: Clouds, on QEMU

What an image needs to run on AWS and Azure, against models and simulated services: network
cards, image formats, metadata. No account is needed. The instances are
[phase 14](phase-14-clouds.md).

**Reached when** each item below passes on QEMU or against its model, with what only an
instance can answer under "To verify on hardware".

## Items

### On QEMU, ahead of the real instances (from phase 14)

Everything here runs on QEMU on the development machine, against models and simulated
services, under 13k's method for parts without a public specification (models from the
best references, the uncertain points in the README under "To verify on hardware").

- From phase 13g (2026-12-17):
  - [ ] Open items of decision 0036, carried from phase 8 (the Arm cloud hosts of phase 14
        need the first two):
        - GICv3 with the ITS on `virt` (`gic-version=3`), beside GICv2 and v2m;
        - ACPI on Arm (`virt` with `acpi=on`: MADT, GTDT, MCFG, SPCR) through `acpi`;
        - an entropy fallback for cores without FEAT_RNG (virtio-rng, or EFI_RNG_PROTOCOL
          before ExitBootServices);
        - [x] `pl011` and `gicv2` moved... (done: plan/done/phase-13g-virtual-machines.md)
        - The entropy fallback is also needed on `xlnx-zcu102` (A53, no FEAT_RNG, no
          BCM2835 RNG). Done there (decision 0066, proposed): `board_entropy` falls back
          to `/chosen/rng-seed`, which QEMU fills with random bytes when it loads the tree
          (`qemu_fdt_randomize_seeds`, at every reset; P13BG-2: the harness writes
          nothing) (`kernel_validate_zcu102_qemu` expects `entropy: rng-seed, 32 bytes`,
          which also shows QEMU replaced the placeholder; `aarch64_kernel_board_test`
          refuses a short seed, the placeholder, one byte repeated and a tree without one,
          and checks the wipe).
- From phase 13g's clouds section (written there since 2026-12-13, moved back 2026-12-17):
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
- From phase 13g, which had it from phase 12's `nvme` (moved at its close, 2026-12-14):
  - [ ] Interrupts, more than one I/O queue pair, and Abort (README "Not
        supported").
- [ ] NetVSC is still a bring-up driver (WR-H8, M; from the whole-repository review,
      placed by the lead 2026-12-23; its README says so). Segmentation was measured in
      13g and recommended against there; the send buffer for small frames is open: copy
      small frames into the host's send buffer instead of a page list each, measured on
      the simulated host, then on Azure.

# Phase 14: Cloud VM service images (M19)

M19 (the owner, 2026-12-17; `plan/milestones.md`, "The milestones after M4"): 13g's
clouds section on QEMU, then AWS and Azure with the owner's accounts: the images, their
metadata and network configuration, the two-NIC instance, and the measurements that need
a cloud host's NIC. On 2026-12-17, when the phases were aligned with the milestones,
13g's clouds section and the VM targets the cloud images need (decision 0036's Arm items,
virtio-console, microvm) moved here word for word, so this phase holds all of M19 in two
parts: the code on QEMU, then the instances.

It is the last milestone. Hyper-V's VMBus and NetVSC, which Azure needs, are M9's (13g).

## On QEMU, ahead of the real instances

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

## On instances

Bring-up on the cloud providers, with the owner's cloud accounts. It follows the
bring-up rule of the hardware phases (the owner, 2026-12-13): the code is done in the
part above before this part starts, and this part turns it on and tests it on real
instances, writing no new drivers or features. Fixes for what the instances show come
with a test that fails without them. Items are independent and are done as access
allows.

Secure Boot (Azure's Trusted Launch) and x86 instance types' legacy-BIOS default are
set per instance: Standard security and UEFI boot mode. The procedures and the evidence
are in `research/vm-and-cloud-13g.md`.

- [ ] AWS: the image (above) boots on an instance with ENA and NVMe, x86-64 and
      Graviton; the metadata and network configuration work against the real IMDSv2.
      Correct the ENA model where it was wrong.
- [ ] Azure: the image (above) boots with VMBus, NetVSC and MANA (accelerated networking);
      the metadata and network configuration work against the real IMDS. Correct the
      models where they were wrong.
- [ ] Verify the multiple-interface support (phase 12c) on an instance with two NICs.
- [ ] Measure `uring` busy polling (`IORING_REGISTER_NAPI`) and receive hints on a real
      NIC (GAP-27 item 9). The part above implements and tests them.
- [ ] Measure `uring` zero-copy sends (`set_zero_copy`) and registered buffers over a
      cloud host's real NIC (loopback says nothing about either). The part above
      implements them;
      here they are adopted where they pay (phase 8's item, Claude, under the 2026-12-09
      delegation).
- [ ] Profile `multicore-http` with `perf` on a host that allows it (phase 9's item,
      Claude, under the delegation, 2026-12-11):
      - the 3 µs per request above epoll at low concurrency (4 executors, 8
        connections);
      - the 18 to 20% lost when 8 executors share the threads with wrk
        (`research/benchmarks/m2.md`, "Phase 9 follow-up").

      Fix what is in vtr and rerun.

Exit criteria:
- the application runs on `virt` with GICv3 and ACPI, and on `microvm`, in ctest, with
  an out-of-band channel on each;
- ENA and MANA pass their contract suites against their models;
- the cloud images boot on QEMU;
- every item on instances is checked.

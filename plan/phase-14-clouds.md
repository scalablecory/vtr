# Phase 14: Cloud VM service images

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

M19 (the owner, 2026-12-17; `plan/milestones.md`, "The milestones after M4"): 13g's
clouds section on QEMU, then AWS and Azure with the owner's accounts: the images, their
metadata and network configuration, the two-NIC instance, and the measurements that need
a cloud host's NIC. On 2026-12-17, when the phases were aligned with the milestones,
13g's clouds section and the VM targets the cloud images need (decision 0036's Arm items,
virtio-console, microvm) moved here word for word, so this phase holds all of M19 in two
parts: the code on QEMU, then the instances.

It is the last milestone. Hyper-V's VMBus and NetVSC, which Azure needs, are M9's (13g).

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

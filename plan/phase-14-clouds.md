# Phase 14: Clouds (M7)

Bring-up on the cloud providers, with the owner's cloud accounts. It follows M6's rule
(the owner, 2026-12-13): the code is done before this phase starts, so this phase turns
it on and tests it on real instances.
- Everything that can be written and tested without an account is in phase 13g: ENA,
  MANA, the image formats, the metadata clients, and the `uring` features below.
- Azure's VMBus and NetVSC are 13g's Hyper-V work.
- Fixes for what the instances show come with a test that fails without them.

Starts after M5b, independently of M6. Items are independent and are done as access
allows.

Secure Boot (Azure's Trusted Launch) and x86 instance types' legacy-BIOS default are
set per instance: Standard security and UEFI boot mode. The procedures and the evidence
are in `research/vm-and-cloud-13g.md`.

- [ ] AWS: the image (13g) boots on an instance with ENA and NVMe, x86-64 and Graviton; the metadata and
      network configuration work against the real IMDSv2. Correct the ENA model where
      it was wrong.
- [ ] Azure: the image (13g) boots with VMBus, NetVSC and MANA (accelerated networking);
      the metadata and network configuration work against the real IMDS. Correct the
      models where they were wrong.
- [ ] Verify the multiple-interface support (phase 12c) on an instance with two NICs.
- [ ] Measure `uring` busy polling (`IORING_REGISTER_NAPI`) and receive hints on a real
      NIC (GAP-27 item 9). 13g implements and tests them.
- [ ] Measure `uring` zero-copy sends (`set_zero_copy`) and registered buffers over a
      cloud host's real NIC (loopback says nothing about either). 13g implements them;
      here they are adopted where they pay (phase 8's item, Claude, under the 2026-12-09
      delegation).
- [ ] Profile `multicore-http` with `perf` on a host that allows it (phase 9's item,
      Claude, under the delegation, 2026-12-11):
      - the 3 µs per request above epoll at low concurrency (4 executors, 8
        connections);
      - the 18 to 20% lost when 8 executors share the threads with wrk
        (`research/benchmarks/m2.md`, "Phase 9 follow-up").

      Fix what is in vtr and rerun.

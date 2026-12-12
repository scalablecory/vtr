# Phase 12: Storage, operability, hardening

Storage is developed against QEMU's emulated devices.

- [ ] `block`, virtio-blk, `nvme` (QEMU's emulated controller), `partition`, `fat`, `exfat`.
      Decision 0051 (proposed) sets the model: `io::block_device`, durability by flush
      and FUA, the `storage` area.
  - [x] `io::block_device` and its contract suite (`io/testing/block_contract.hpp`);
        `block`: `memory_device` and `slice`, passing the contract.
  - [x] Linux: `uring::block_file` over io_uring (O_DIRECT when it can), passing the
        contract.
  - [x] virtio-blk (`hal/virtio/blk.hpp`): the contract against a simulated device,
        `virtio_blk_fuzz`; on QEMU through `storage_demo_uefi`.
  - [x] `partition`: MBR (with logical partitions) and GPT (both headers, CRCs), checked
        against sfdisk and sgdisk images; `partition_fuzz`.
  - [x] `fat`: FAT12/16/32 with long names, read and write, mkfs, a checker; interop with
        mkfs.fat, fsck.fat and mtools; `fat_fuzz`.
  - [x] `nvme` (QEMU's emulated controller, `hal/nvme`): one namespace over a polled I/O
        queue pair, Read, Write with FUA, Flush, PRP lists; the contract against a
        simulated controller with hostile completions, identify data and stuck or failed
        controllers (`nvme_test`), `nvme_fuzz`; on QEMU through `storage_demo_uefi` on
        x86-64 and AArch64. Decision 0051's amendment. partial: adversarial review not
        run; no interrupts, one queue pair, no Abort (README "Not supported").
  - [ ] `exfat`: not started.
  - [ ] The adversarial review of block, virtio-blk, partition and fat (and now nvme).
  - [x] Footprint: the M1 gates forbid NVMe and exFAT code (`m1_footprint_uefi`,
        `m1_footprint_linux`, `m1_footprint_tap`; the Linux ones also FAT and
        `block_file`).
- [ ] Power-loss and corruption fault injection for storage.
  - [x] `block::memory_device` injects power loss (unflushed writes lost, torn or
        reordered at the cut), bit corruption, failing ranges and requests, stalls and
        shuffled completions; the contract and the fat crash sweeps use it.
  - [x] FAT crash consistency documented (`libraries/storage/fat/README.md`) and tested:
        a power cut at every write of a workload, the outcomes those the README allows.
  - [ ] The same for exfat, once it exists; the adversarial review.
- [ ] Production operability: crash dumps, watchdogs, graceful drain, image update and
      rollback, configuration and secret provisioning.
- [ ] Slow-sender and connection-exhaustion defence (scheduled by the owner, 2026-12-07;
      decision 0022 left it unscheduled): per-peer connection caps, head and body
      timeouts that tighten as slots fill, eviction of the slowest connection under
      pressure, counters for each. The simulated twin's `m1_sim_exhaustion` case becomes
      the acceptance test: service continues for other peers while slow ones hold on.
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle).
- [ ] Soak, overload-recovery and leak tests across the integrated platform, including
      the 24-hour soak of the M1 composition deferred from M1b (owner, 2026-12-07);
      `tools/soak/summary.py` reads the result.

Decisions to close: storage model; deployment and operations.

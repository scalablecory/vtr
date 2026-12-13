# Phase 12: Storage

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
        x86-64 and AArch64. Decision 0051's amendment. Reviewed in the storage review
        below.
        - [ ] Interrupts, more than one I/O queue pair, and Abort (README "Not
              supported").
  - [x] `exfat`: read and write, the allocation bitmap, the up-case table, boot, set and
        name-hash checksums, NoFatChain files and chains, valid data length, rename,
        mkfs, a checker; interop with mkfs.exfat and fsck.exfat; `exfat_fuzz`.
        Gated; 17 of 17 mutations killed. Reviewed in the storage review below.
        - [ ] Linked into a bootable image and run on QEMU (storage-demo uses fat; a
              freestanding instantiation compiles and needs only memcpy, memset, memcmp,
              memmove, strlen).
        - [ ] The benchmark's first numbers (not measured: the machine was loaded).
  - [x] The adversarial review of block, virtio-blk, nvme, partition, fat and exfat:
        `plan/reviews/2026-12-11-p12-storage.md` (2026-12-11). It found 9 confirmed
        bugs, 6 plausible bugs, 8 hazards and test gaps, and 1 performance finding.
        Its fixes are the item below; `exfat` waits on its P12S-36. The block-device half (the contract and `block`: P12S-7, -8, -33; `block_file`:
        P12S-34; virtio-blk: P12S-25; `nvme`: P12S-23, -24) and the filesystem half
        (`fat`, `exfat`, `partition`) are fixed.
  - [ ] Fix the storage review's findings, each with a test that fails first:
    - [x] P12S-1: FAT's FSInfo free count is a hint. A count of 0 must not refuse
      allocation. (`fat: a stale FSInfo free count does not refuse allocations`.)
    - [x] P12S-2: after a cut mid-rename, exFAT must not free clusters still in use under
      the other name. Detected and repaired: a volume found dirty refuses writes
      (`needs_repair`) until `exfat::repair()` (and `fat::repair()`) has run; repair
      deletes the second set naming a chain. Guarantee in the exFAT README, point 7.
      (`exfat: a rename cut by power loss leaves one name or both, never neither`,
      `fat: a chain into a free cluster is repaired before the cluster can be reused`.)
    - [x] P12S-3: the exFAT checker must report shared first clusters as cross-links.
    - [x] P12S-4: `partition` must recognise volume boot records (unpartitioned FAT and
      exFAT media, and our own `exfat::format`).
    - [x] P12S-5: overflow of offset plus length in FAT `write`.
    - [x] P12S-6: `fat::format` must refuse cluster sizes that aren't a power of two.
    - [x] P12S-7, -8: the contract tests durability after flush (`flush_durable`, on
      fixtures that can cut the power), and writes from a lease offset that isn't zero
      (`write_offset`). P12S-9: `memory_device`'s failing ranges no longer wrap.
    - [x] P12S-20 to P12S-25: the plausible bugs, the NVMe doorbell stride, NVMe's
      maximum transfer, and virtio-blk's `size_max` and `seg_max`. P12S-20, -21, -22
      (fat, exfat): system clusters the allocation state calls free make a writable
      mount need repair; truncate of a looping FAT chain is `corrupt`; exFAT cluster
      indexes past 2^32 saturate. P12S-23 (init refuses a stride past
      `registers::mapped()`), P12S-24 (an MDTS below a block refused), P12S-25
      (`size_max` below a block or `seg_max` 0 refused at init).
    - P12S-30 to P12S-36: the hazards and the surviving mutations.
      - [x] P12S-30, -31, -32 (fat, exfat, partition): sweeps rebuilt (below); EBR and
        GPT ranges checked against the table's own blocks; FAT32 sweep with FSInfo,
        `fsinfo_stale` tallied and read from the disk.
      - [x] P12S-33 (`memory_device` tears in any arrangement and can lose or tear
        writes larger than the log; the old shape is `tear_shape::new_prefix`), P12S-34
        (a short write tested through `RLIMIT_FSIZE`), P12S-35 (recorded in the virtio
        README), and the three surviving block-device mutations now killed.
      - P12S-36: the FAT chain-walk bound has a test that reaches it alone (reads and
        writes). partial: exFAT's `sector()` refusal of an LBA past the volume is not
        reachable from any layout `parse_boot_sector` accepts (every LBA comes from a
        checked cluster or the boot region), so it stays a defence without a test.
        The review's two invalid FAT mutants were rewritten to build and are killed.
    - [x] P12S-40: FAT appends without walking the whole chain (`fat: an append costs
      the same number of reads at any file length`). Benchmark added.
      - [ ] The benchmark's numbers (not recorded: the machine was loaded).
    - The seven places where the documentation disagrees with the code.
      - [x] The four in fat, exfat and partition (FSInfo in the crash list, exFAT's
        "never a cross-link", the partition header, appends in FAT's limits).
      - [x] The nvme README on MDTS, the `blk.hpp` comment on `seg_max`, decision 0051
        on the simulated device's model (amended).
  - [x] Footprint: the M1 gates forbid NVMe and exFAT code (`m1_footprint_uefi`,
        `m1_footprint_linux`, `m1_footprint_tap`; the Linux ones also FAT and
        `block_file`).
- [ ] Power-loss and corruption fault injection for storage.
  - [x] `block::memory_device` injects power loss (unflushed writes lost, torn or
        reordered at the cut), bit corruption, failing ranges and requests, stalls and
        shuffled completions; the contract and the fat crash sweeps use it.
  - [x] FAT crash consistency documented (`libraries/storage/fat/README.md`) and tested:
        a power cut at every write of a workload, the outcomes those the README allows.
  - [x] exFAT crash consistency documented (`libraries/storage/exfat/README.md`) and
        tested: a power cut at every write of a workload and of a rename, the outcomes
        those the README allows; a growing directory's entry set copied, not updated in
        place (the sweep found the in-place update lost a directory on a torn sector).
  - [x] The adversarial review of the storage crash guarantees (fat and exfat): the same
        report. The sweeps now take several seeded draws a cut (`VTR_CRASH_DRAWS`
        multiplies them for a soak), run with a four-sector cache (which syncs in the
        middle of operations) as well as sixteen, repair after each cut, write after the
        repair (removes, then a file reusing what they freed), and check every file
        against its versions (P12S-30), on a simulated device whose fault shapes are as
        harsh as 0051 allows (P12S-33). They sample seeded draws; they do not enumerate
        every tear.
- [ ] Raw flash and a power-loss-safe filesystem for it, compatible with littlefs. These
      are the storage for M3's constrained targets, which have flash and no block
      device. The flash contract has three implementations: memory with power cuts, 13f's
      SPI NOR on QEMU, and RP2350 QSPI against its model. A decision record comes first
      (gap review GAP-7).

Decisions to close: storage model.

Exit criteria: the storage libraries above are done on QEMU's devices and against the
memory device's fault injection, and raw flash has its three implementations.

Split on 2026-12-13 (the owner). What this file held besides storage is now in:
- [phase 12b](phase-12b-operability.md): operability, the overload defence, the soak;
- [phase 12c](phase-12c-local-network.md): the local link, interfaces, AF_XDP and the
  network libraries' external test evidence;
- [phase 12d](phase-12d-application-libraries.md): `compress`, `json` and `web`;
- [upkeep.md](upkeep.md): the navigability review's items, which belong to no phase.

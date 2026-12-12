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
  - [x] `exfat`: read and write, the allocation bitmap, the up-case table, boot, set and
        name-hash checksums, NoFatChain files and chains, valid data length, rename,
        mkfs, a checker; interop with mkfs.exfat and fsck.exfat; `exfat_fuzz`.
        Gated; 17 of 17 mutations killed. partial: adversarial review not run; not yet
        linked into a bootable image or run on QEMU (storage-demo uses fat; a freestanding
        instantiation compiles and needs only memcpy, memset, memcmp, memmove, strlen);
        benchmark not yet measured (the machine was loaded).
  - [x] The adversarial review of block, virtio-blk, nvme, partition, fat and exfat:
        `plan/reviews/2026-12-11-p12-storage.md` (2026-12-11). It found 9 confirmed
        bugs, 6 plausible bugs, 8 hazards and test gaps, and 1 performance finding.
        Until the item below is done, the items above are partial:
        - `fat`: P12S-1, -5, -6, -40;
        - `exfat`: P12S-2, -3;
        - `partition`: P12S-4.
        The block-device half (the contract and `block`: P12S-7, -8, -33; `block_file`:
        P12S-34; virtio-blk: P12S-25; `nvme`: P12S-23, -24) is fixed.
  - [ ] Fix the storage review's findings, each with a test that fails first:
    - P12S-1: FAT's FSInfo free count is a hint. A count of 0 must not refuse allocation.
    - P12S-2: after a cut mid-rename, exFAT must not free clusters still in use under the
      other name. The double name has to be detected and repaired, or prevented.
    - P12S-3: the exFAT checker must report shared first clusters as cross-links.
    - P12S-4: `partition` must recognise volume boot records (unpartitioned FAT and
      exFAT media, and our own `exfat::format`).
    - P12S-5: overflow of offset plus length in FAT `write`.
    - P12S-6: `fat::format` must refuse cluster sizes that aren't a power of two.
    - [x] P12S-7, -8: the contract tests durability after flush (`flush_durable`, on
      fixtures that can cut the power), and writes from a lease offset that isn't zero
      (`write_offset`). P12S-9: `memory_device`'s failing ranges no longer wrap.
    - P12S-20 to P12S-25: the plausible bugs, the NVMe doorbell stride, NVMe's maximum
      transfer, and virtio-blk's `size_max` and `seg_max`. Done: P12S-23 (init refuses
      a stride past `registers::mapped()`), P12S-24 (an MDTS below a block refused),
      P12S-25 (`size_max` below a block or `seg_max` 0 refused at init).
    - P12S-30 to P12S-36: the hazards and the surviving mutations. Done: P12S-33
      (`memory_device` tears in any arrangement and can lose or tear writes larger than
      the log; the old shape is `tear_shape::new_prefix`), P12S-34 (a short write
      tested through `RLIMIT_FSIZE`), P12S-35 (recorded in the virtio README), and the
      three surviving block-device mutations now killed.
    - P12S-40: FAT appends without walking the whole chain.
    - The seven places where the documentation disagrees with the code. Done: the nvme
      README on MDTS, the `blk.hpp` comment on `seg_max`, decision 0051 on the
      simulated device's model (amended).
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
        report. partial: the sweeps sample rather than prove. Each cut is one random
        draw, with one workload and one cache size, and nothing is written after the
        cut (P12S-30). Fix item: sweeps that are exhaustive or seeded over many draws, a
        small cache, and writes after the cut. The simulated device's fault shapes are
        now as harsh as 0051 allows (P12S-33).
- [ ] Raw flash and a power-loss-safe filesystem for it, compatible with littlefs. These
      are the storage for M3's constrained targets, which have flash and no block
      device. The flash contract has three implementations: memory with power cuts, 13b's
      SPI NOR on QEMU, and RP2350 QSPI against its model. A decision record comes first
      (gap review GAP-7).
- [ ] Production operability: crash dumps, watchdogs, graceful drain, image update and
      rollback, configuration and secret provisioning. The mechanisms behind these
      outcomes (GAP-18, GAP-19):
  - [ ] Diagnostics out:
    - a pcapng writer fed by the stack's frame path;
    - remote logging (RFC 5424 syslog over UDP and over TLS);
    - metrics in OpenMetrics text over the HTTP server;
    - a GDB remote serial protocol stub, for the boards in phase 15, where QEMU's
      gdbstub is gone. It is tested on QEMU over a serial port.
  - [ ] `telemetry` histograms and tracing (architecture sections 5 and 12; GAP-7).
        Latency distributions can't be built from counters alone, and the soak and
        overload items below want them.
  - [ ] Images in:
    - a signed image format with verification (decision record first);
    - an update pulled over HTTP(S) into an A/B slot, with rollback;
    - TFTP (RFC 1350), UEFI HTTP boot and PXE tooling for network boot.
  - [ ] Configuration and certificates in:
    - a persistent configuration store on `fat` and on raw flash;
    - an ACME client (RFC 8555; needs `json`, JWS and the HTTPS client), so a device
      can provision its own certificate.
- [ ] Zero configuration on the local link (GAP-11, GAP-12, GAP-14). M1's premise is a
      device that appears on a network with no configuration. For that:
  - [ ] An mDNS querier with a bounded cache, continuous queries, known-answer
        suppression and DNS-SD browsing. `dns::named_endpoint` routes `.local` names to
        it (RFC 6762 3).
  - [ ] IPv4 link-local addresses (RFC 3927): taken when DHCP fails, given up when a
        lease arrives.
  - [ ] IGMPv3 on the host side (RFC 3376), mirroring the MLDv2 code.
- [ ] More than one interface (GAP-13): a decision record that chooses between stacks
      composed side by side and one stack with an interface table. Either way, a
      single-interface build must not grow. The implementation is in phase 14.
- [ ] AF_XDP as a packet device in `hal/linux` (GAP-7). It runs the native stack on a
      real Linux NIC, and on veth in the namespace lab, with zero-copy semantics close to
      the drivers'. It is the packet-device contract's fourth implementation, and it
      gives the TAP path's per-frame cost (GAP-27 item 7) its real answer.
- [ ] Slow-sender and connection-exhaustion defence (scheduled by the owner, 2026-12-07;
      decision 0022 left it unscheduled): per-peer connection caps, head and body
      timeouts that tighten as slots fill, eviction of the slowest connection under
      pressure, counters for each. The simulated twin's `m1_sim_exhaustion` case becomes
      the acceptance test: service continues for other peers while slow ones hold on.
- [ ] `compress`: inflate first (a client must accept what servers send), deflate
      after, Zstandard later. It is streaming, bounded and freestanding, fuzzed, and
      benchmarked against zlib-ng and libdeflate. HTTP content coding and WebSocket
      permessage-deflate are separate adapter targets. The area needs a decision record
      (GAP-9).
- [ ] `json`: a streaming reader and writer that don't allocate (RFC 8259), useful
      without HTTP, benchmarked (GAP-10).
- [ ] `web`: the high-level framework (routing, middleware, service lifecycle). Each of
      these is a separate target (GAP-10):
  - static files on `fat`, with conditional (RFC 9110 13) and range (RFC 9110 14)
    requests. These come first: they are the first application that uses storage;
  - URI parsing and normalization as a public API (RFC 3986);
  - server-sent events;
  - multipart form data (RFC 7578);
  - in the client, redirects and cookies (RFC 6265);
  - HTTP caching (RFC 9111), last.
- [ ] External test evidence (`plan/rules.md`, GAP-35 to GAP-37), as catch-up for the
      libraries declared since M1:
  - [ ] The baseline: a table of what is tested against which peer today
        (`research/protocols/peers.md`), filled in from the tests. It is a reading task,
        and it comes first.
  - [ ] packetdrill against `tcp` through TAP in the namespace lab.
  - [ ] Surveys and behaviour checklists:
    - TCP/IP: Linux selftests and packetdrill scripts, FreeBSD, lwIP, smoltcp, gVisor;
    - DHCP and DNS: dnsmasq, Kea, systemd-networkd and resolved, Avahi, Unbound;
    - HTTP/1.1: curl, nginx, hyper, Go's `net/http`;
    - filesystems: the FAT tests of Linux, FreeBSD and FatFs.
  - [ ] An HTTP/1.1 probing suite for smuggling and malformed input, and `wrk` and `ab`
        as load peers.
  - [ ] JSONTestSuite for `json`; the Canterbury and Silesia corpora for `compress`; a
        headless-browser harness, which GAP-4's discovery and the Bluetooth page need.
  - [ ] The TAHI IPv6 conformance suite; Apple's Bonjour conformance test.
- [ ] Soak, overload-recovery and leak tests across the integrated platform, including
      the 24-hour soak of the M1 composition deferred from M1b (owner, 2026-12-07);
      `tools/soak/summary.py` reads the result.

Decisions to close: storage model; deployment and operations.

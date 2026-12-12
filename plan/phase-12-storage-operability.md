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
        - `exfat`: P12S-36 (below).
        The block-device half (the contract and `block`: P12S-7, -8, -33; `block_file`:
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
      the same number of reads at any file length`). Benchmark added; numbers not
      recorded (the machine was loaded).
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

## Navigability (review 2026-12-11)

From `plan/reviews/2026-12-11-navigability.md` (ad-hoc branch `nav-review`, merged
7b194d2b). These are the eight recommendations, in the review's order of value for effort.
Placed by Claude under the delegation, 2026-12-11.

- [x] A `.ignore` that excludes `**/fuzz/*corpus*/` and `build/`, so that corpus entries
      (9,590 of about 11,100 tracked files) leave searches and globs (finding 2). Done
      2026-12-11: `rg -l Content-Length` finds 44 files instead of 97, and `rg --files`
      lists 1,496. Git and the fuzz tools don't read `.ignore`.
- [x] `tools/check.py list` without a configure. Print components, headers and test
      cases from the source tree at once, and take test names from the `CMakeLists.txt`
      files or a cached list. Configure only to build or run. In a fresh worktree, `list
      tcp` took 180.6 s, all of it configure (finding 3). Also measure `git cow add`'s two
      minutes and shorten them if the cause is ours. Done 2026-12-11: `list` never
      configures; without a tree configured here it reads the names from the CMake files
      (`tools/cmake_tests.py`, which runs `cmake/vtr.cmake`'s own functions with the
      preset's variables). The names and their order equal ctest's in all nine presets
      configured (`--self-test`, in `ci.sh deps`), and `list` printed the same lines as
      before for tcp, "zero window", http, uring, retransmit, sack and everything. In a
      fresh worktree `list tcp` took 7.3 s at load 65, against 109.8 s (107.5 s of
      configure) at load 50. `git cow add` (the external `~/.cargo/bin/git-cow`, not in
      this repository) took 45 to 90 s here: its time goes to reflink-copying files one
      by one, the 9,589 fuzz corpus files (9 to 22 s) and the extra checkout's `build/`
      (90,000 files, 11 GB apparent: 39 s, of which `build/standalone` 12 s and
      `build/fuzz-campaigns` 9 s), and to `git update-index --refresh` re-hashing every
      copied file (5 to 15 s; 0.2 s with `core.checkStat=minimal`). Nothing tracked
      causes it, so nothing was changed; pruning stale build output in the main checkout
      and `git config core.checkStat minimal` are the owner's to choose.
- [ ] Split the outliers along the seams they already mark (finding 1):
  - `tcp_test.cpp` (5,101 lines), `ipv6_test.cpp` (4,985) and `ipv4_test.cpp` (3,571),
    by their section comments, as one target built from several sources (`tcp_test`
    builds in six feature variants, which must not multiply);
  - `tcp.cpp` into input and ACK processing, output, timers and recovery, with
    `connection::next_output` (about 357 lines) and `process_ack` (about 217) cut into
    named steps;
  - `class stack` in `net/stack.hpp` (lines 650 to 1,520) into per-protocol parts, as its
    `.cpp` files already are;
  - `stack_ipv6.cpp` and `http2/src/connection.cpp`;
  - `exfat.hpp` and `fat.hpp` into directory, allocation and file parts, beside
    `check.hpp`, `format.hpp` and `name.hpp`. These wait until the storage review's fix
    branches have merged, because they edit the same files;
  - `mdns/responder.hpp`, `http/pipeline.hpp` and `virtio/net.hpp`, where a seam exists.

  Each split is a pure move: no behaviour change, the same tests passing, in a commit of
  its own.
- [ ] A `## Files` section in the README template, one line per file saying what lives
      there. It is required by the release check (`check_release.py`) for components with
      more than three source files (about 30 today), and added to each of them (finding
      4). Partial, 2026-12-11: the template (`new-library` skill) and the check are in
      (headers plus `src/` files over three; each file named by its path); the section is
      written for allocators, color, core, coro, cortex_m, executor, ip, random, riscv,
      robust, simulation, timebase, uefi and x86_64. Open: the components other branches
      were editing, on the check's `FILES_PENDING` list: aarch64, aarch64-kernel,
      aarch64-uefi, arm, async-io, bcm2835, block, cadence, crypto, devicetree, e1000,
      exfat, fat, gpsdo, http, http2, mdns, mps2-an505, netstack, ntp, nvme, oscillator,
      partition, quic, riscv32-virt, stability, tcp, tls, uefi-common, uring, virtio, x509
      and x86_64-uefi (those at or under the threshold today are listed so that files
      added on those branches do not fail CI). Write each one's section and take it off
      the list.
- [x] A size rule in `plan/rules.md`: lint warns on a source file over 1,000 lines, a test
      file over 1,500, and a function over 150. Exceptions are recorded in a list, so the
      outliers stop growing (finding 1). Done 2026-12-11: `tools/size/size_check.py`
      (a brace-matching scan, no compile database, about 2 s of CPU for the tree), run by
      `lint` on the files it lints as `[warn]` lines, never a failure;
      `tools/size/exceptions.json` holds 29 outliers (18 files, 11 functions), so lint is
      quiet today.
- [ ] Each component README opens with a short summary and a feature list instead of one
      long sentence (`tcp/README.md`'s is about 130 words). Update the `new-library`
      template to match (finding 5). Partial, 2026-12-11: the template, and the fourteen
      READMEs that got a `## Files` section (above). Open: the rest, the pending list's
      components first (`tcp` among them).
- [x] Shorter always-loaded documents (finding 7):
  - move per-target toolchain detail (Cortex-M, RV32, the arm64 kernel boards, the
    namespace lab) out of `CLAUDE.md` into a `toolchains` skill or
    `design/toolchains.md`, leaving a pointer;
  - cut `PLAN.md` status rows back to one short sentence, with the detail in
    `plan/history.md`;
  - add an index to `plan/reviews/` with each report's open-finding count.

  Done 2026-12-11: `design/toolchains.md` holds AArch64 UEFI, the kernel boards and
  QEMU 11, Cortex-M, RV32 and the namespace lab by hand; `CLAUDE.md` keeps the host
  compilers, the x86-64 UEFI build and a pointer per block (22,633 bytes to 20,142).
  The status rows are one sentence, their detail in `plan/history.md` ("Status-row
  details"). `plan/reviews/README.md` indexes the reports with open counts and how they
  were counted.
- [x] The four directories whose include path differs (`async-io` to `vtr/io/`,
      `executor` to `vtr/exec/`, `simulation` to `vtr/sim/`, `netstack` to `vtr/net/`),
      and the namespaces that differ (finding 6). Write a decision record: rename, or keep
      the names and list the mapping in `libraries/README.md`. Renaming touches published
      target names and every include, so keeping them is the likely outcome. Done
      2026-12-11: decision 0062 (proposed, decided by Claude under the delegation) keeps
      them; `libraries/README.md`'s "Names that differ" maps directory, target, include
      path and namespace for the sixteen components that differ.

Decisions to close: storage model; deployment and operations.

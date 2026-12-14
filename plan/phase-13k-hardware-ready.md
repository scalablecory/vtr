# Phase 13k: hardware-ready, everything phase 15 needs that needs no hardware

The owner's direction for M6 (2026-12-13): hardware bring-up starts when "the code is as
done as it can possibly be"; then the subsystems are turned on one by one on real
hardware until all are tested. This phase holds the code that phase 15 used to write. It
is part of M5b, not M5, and runs after 13j's runtime, so it is written exception-first.

How a part with no emulation and no public register specification is written here:
- Build a register or protocol model from the best references available: device-tree
  bindings, vendor application notes, and other operating systems' drivers, read as
  research references and never copied.
- Write the driver against that model, with the contract suite, a fuzz target for what
  the device sends, and a twin where a composition uses it.
- List every assumption the model makes that only the part can confirm in the
  component's README, under "To verify on hardware".

Phase 15 then walks those lists. Item 1 records this as a decision.

## Method

- [ ] 1. Decision record: drivers for parts without a public specification. It covers the
      sources allowed, how a model's provenance is recorded, the "To verify on hardware"
      section (a check in `check_release.py` once the first README has one), and what
      phase 15 does when a model proves wrong (fix the model first, then the driver).
- [ ] 2. A bring-up image per board, built from the 13b validation image. It turns
      subsystems on one at a time in dependency order: UART, timer, interrupts, caches
      and MMU, DMA, each bus, storage, network, then the composition. It prints one
      pass or fail line per step on the UART and stops at the first failure, unless
      told to continue. It runs on QEMU for every board QEMU models, and against the
      models in the twin.
- [ ] 3. The real-hardware tests written and passing where they can run: DMA,
      cache-coherency, interrupt and reset tests as suites, on QEMU and the models. On
      the board they become the third backend, with nothing left to write.

## Measurements that need no board

- [ ] 4. Per release and per board composition, measured and gated now:
      - section sizes;
      - coroutine frame sizes;
      - the binary delta when an unused capability is enabled.

      The cycle and latency measurements stay in phase 15. Their harness (PMU access,
      the report format) is written here and runs on QEMU, where the counts mean
      nothing but the path is tested.

## Every board

- [ ] 5. PL011 DMA through the BCM DMA engine, against a register model of the engine
      (moved from 13b's hardware list).
- [ ] 6. Precision-time hardware drivers behind the timestamp-source HAL, against register
      models:
      - GPIO PPS capture on each board;
      - the GEM's PTP timestamps (ZynqMP, and RP1's GEM on the Pi 5).

      Moved from phase 13's "hardware timestamps come in phase 15".

## x86-64

- [ ] 7. NUMA: topology from ACPI SRAT and SLIT, per-node memory, and executors placed by
      node. Tested on QEMU with `-numa` topologies. Tuning on a large server stays in
      phase 15.

## Raspberry Pi

- [ ] 8. Device firmware decision record:
      - what is kept: the boot firmware up to the AArch64 entry, Wi-Fi firmware and
        NVRAM, Bluetooth patches, VL805 firmware, and RP1's Cortex-M3 firmware;
      - where each comes from, its license, and how a composition supplies it without
        the repository holding it.

      For Wi-Fi and Bluetooth alone that covers two vendors' Wi-Fi images (Cypress and
      Synaptics; the Pi 3B takes Synaptics' 43436s image but Cypress's CLM blob), the
      CLM blobs, the NVRAM text files (GPL-2) and six Bluetooth HCD patch files
      (`research/hardware-ready-13k-wireless.md`).

      `design/architecture.md` 10.5 already allows device firmware.
- [ ] 9. Entry from the firmware: the build generates `config.txt` and the named 64-bit
      image. Every exception level the firmware may hand over (EL3, EL2, EL1) is
      handled and tested on QEMU by entering at each. The Pi 5's PSCI secondary start
      is tested from a device tree that says so.
- [ ] 10. Cortex-A72 and A76: cache geometry and the errata that matter without an OS,
      from the TRMs. Tested on QEMU's `cortex-a72` and `cortex-a76`. The A76's Armv8.2
      features go behind phase 8's feature detection.
- [ ] 11. **4B, BCM2711:**
      - interrupt wiring on GIC-400;
      - the 40-bit DMA4 channels;
      - EMMC2;
      - clocks and resets;
      - the RNG200 and the thermal sensor;
      - the GPIO pull registers.

      Each is tested on the pinned QEMU's `raspi4b` (11.1.4, decision 0049) where it
      models the block, and on a register model otherwise.
- [ ] 12. **4B, PCIe:** the Broadcom STB root complex (link, windows, configuration
      access through `libraries/platform/pci`, its MSI controller) against a model. Then
      the firmware call that reloads VL805's firmware after a PCIe reset, against the
      13f mailbox model. Then 13f's xHCI driver behind it.
- [ ] 13. **4B, Ethernet:** GENET v5 and the BCM54213PE PHY's vendor registers, against a
      model built from references (see Method). The packet-device contract suite, and a
      fuzz target.
- [ ] 14. **4B composition:** `rpi-4b` (GIC-400, GENET with its PHY, xHCI), with its
      twin and footprint gate. It runs on QEMU `raspi4b` as far as QEMU models the
      board.
- [ ] 15. **5, BCM2712:** interrupts, clocks, resets, RNG, thermal and the SD host, with
      the device tree as the reference. The STB root complex to RP1 and to the external
      connector, and NVMe on that connector (phase 12's `nvme`), all against models.
- [ ] 16. **5, RP1:**
      - the GEM behind RP1, with PTP timestamps (item 6);
      - RP1's two xHCI controllers;
      - PIO as a service of RP1's Cortex-M3 firmware: configuration through its mailbox
        and the state-machine FIFOs through DMA, against a model of the mailbox
        protocol.

      These sit on 13f's RP1 endpoint layer.
- [ ] 17. **5, power:** the PMIC and RTC through the firmware's interface, against the
      mailbox model. Direct DA9091 programming is not publicly documented and stays
      out.
- [ ] 18. **5 composition:** `rpi-5` (PCIe to RP1, GEM with its PHY, RP1 GPIO and UART,
      xHCI), with its twin and footprint gate.
- [ ] 19. **Wi-Fi (all four boards), CYW43xx** (`research/hardware-ready-13k-wireless.md`):
      - the SDIO backplane transport, on 13f's SDIO bus and its in-band card interrupt,
        against a model. On the Pi 5 the chip is on the BCM2712's own SDHCI (`sdio2`,
        DDR50), not the Arasan, so that host variant comes first;
      - WL_ON switched through the firmware's GPIO expander on the 3B and 4B, which needs
        a new call in `hal/bcm2835`'s firmware interface;
      - chip and revision probed at run time. Chip ID 43430 is the 43436s family at
        revision 1 and the 43436 from revision 2. Features are read from the firmware's
        `cap` iovar, since the 43436's version string lists none;
      - firmware, CLM and NVRAM loading, under item 8's record;
      - the FullMAC command and event protocol, as a packet device, against a
        simulated firmware, with its events fuzzed;
      - WPA2 and WPA3 personal with a host supplicant: the 4-way handshake, then SAE
        (hunting-and-pecking, then hash-to-element), with PMF. No firmware image
        Raspberry Pi ships does SAE itself, and Raspberry Pi OS turns the firmware's
        supplicant off, so the host does both. WPA3 is refused on firmware without
        `mfp` and `extsae` (Cypress's 43430 image, the 43455 "minimal" image). Tested
        against IEEE 802.11-2020 Annex J's vectors, and on Linux against hostapd over
        `mac80211_hwsim` as an external peer.
  - [ ] Crypto prerequisites first. Phase 10's crypto cannot do WPA yet, and these
        missing pieces are added:
        - SHA-1, HMAC-SHA1 and PBKDF2, which need an amendment to decision 0045 (it
          excludes SHA-1, and WPA2 requires it);
        - the 802.11 PRF and KDF;
        - AES-CMAC (shared with 13c);
        - AES key unwrap, which needs AES decryption;
        - the SSWU hash-to-curve map;
        - P-256 group arithmetic moved out of `detail/`.
  - [ ] For the hostapd peer test, the owner loads `mac80211_hwsim radios=0` once (root).
        After that an unprivileged test creates its radios in its own namespace. hostapd
        is built from source under `~/.local/opt`, after asking the owner for the libnl
        and OpenSSL development headers it needs. The test's hostapd config sets no
        country code, because the regulatory commands need root.
- [ ] 20. **Bluetooth (all four boards):** H4 over the UART, vendor patch download, HCI
      reset and version, against vtr's own simulated controller (BlueZ's `btvirt`
      rejects Broadcom's vendor commands). Then `btvirt -s` over a Unix socket, with no
      root, as an external peer for the standard bring-up. L2CAP, ATT and GATT come when
      a use needs them.
  - [ ] Prerequisites:
        - RTS/CTS flow control in `hal/arm`'s PL011 stream, which the 4B and Zero 2 W
          need at 3 Mbaud (the 3B has no flow-control pins and runs at 921,600);
        - BT_ON through the firmware GPIO call (item 19);
        - an 8250-family UART for the Pi 5's `brcm,bcm7271-uart`, made by moving
          `hal/riscv`'s NS16550 somewhere shared rather than copying it.
- [ ] 21. **Multimedia (optional, last):**
      - a decision record for each of HVS with HDMI and DSI, CSI with the ISP, and the
        codecs;
      - each driver written against a model where the references allow.

      The color library (`media`) is the first consumer.

- [ ] 23. The BCM2837's raw OTP registers: a read-only probe written from the best
      references, behind a configuration flag. It is never on the detection path, which
      goes through the mailbox. Its guesses are listed under "To verify on hardware".
      13f moved it to phase 15 because a model would only restate a guess. The probe is
      still code, so it is written here, and phase 15 only runs it.

## Microcontrollers

- [ ] 22. ESP32: a decision record that evaluates Espressif's QEMU fork as a development
      tool (a third-party tool, so it needs one). The fork is GPL-2.0-or-later, based on
      QEMU 9.2.2, not upstream, and unsupported by Espressif. It publishes release
      tarballs with SHA-256 checksums.

      Then the port, starting with the ESP32-C3. It is RV32IMC, covered by decision
      0041's xPack GCC. Clang-20's Xtensa target cannot build for the ESP32 or S3, which
      would need Espressif's toolchain fork. The C3 needs:
      - a constrained profile with no atomics (no A extension), which decision 0041's
        assumption does not cover;
      - SYSTIMER for time, since it has no CLINT;
      - its interrupt matrix, since it has no PLIC.

      The console and the profile run on the emulator. GPIO is tested against a register
      model, because the fork models no GPIO matrix, IOMUX or GPIO beyond the strap
      register (`research/hardware-ready-13k-wireless.md`).

Exit criteria:
- every Raspberry Pi board, ESP32 and x86-64 item above runs on QEMU or against its
  model, with its contract suite;
- every model's uncertain points are listed in its component's README;
- each board's bring-up image runs to its last step on QEMU or in its twin.

Phase 15 has nothing left to write except fixes for what the hardware shows.

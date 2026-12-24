# Phase 13k: hardware-ready, everything phase 15 needs that needs no hardware

The owner's direction for M6 (2026-12-13): hardware bring-up starts when "the code is as
done as it can possibly be"; then the subsystems are turned on one by one on real
hardware until all are tested. This phase holds the code that phase 15 used to write. It
is part of M8, with 13f, and runs after 13j's rest and 13i, so it is written
exception-first (`plan/milestones.md`, "The milestones after M4"). On 2026-12-17, when
the phases were aligned with the milestones, its x86-64 item (7, NUMA) moved to phase 15
(M10, x86-64 bare metal), and its open quiet-machine benchmark items on hello-web's path
(`tcp_bench`, `sync_bench`, the HTTP round trips) to 12h (M6). Each board's bring-up is
its own phase now (15 to 15h); "phase 15" below means them.

How a part with no emulation and no public register specification is written here:
- Build a register or protocol model from the best references available: device-tree
  bindings, vendor application notes, and other operating systems' drivers, read as
  research references and never copied.
- Write the driver against that model, with the contract suite, a fuzz target for what
  the device sends, and a twin where a composition uses it.
- List every assumption the model makes that only the part can confirm in the
  component's README, under "To verify on hardware".

Phase 15 then walks those lists. Item 1 records this as a decision.

The references, what QEMU 11.1.4 models, and draft "To verify on hardware" lists for
each item are in `research/hardware-ready-13k-pi.md` (items 1 and 8 to 18, 23) and
`research/hardware-ready-13k-wireless.md` (items 19, 20 and 22).

The order:
1. Item 1 alone, then item 8.
2. Two lanes:
   - **Pi 4:** 9, then 10 (A72), 11, 12, 13 and 14.
   - **Pi 5:** 10 (A76), then 15 (its root complex after item 12 lands), 16 (after
     13f's RP1 endpoint layer), 17 and 18.
3. Item 23 anywhere.

The shared STB root complex (items 12 and 15) is the critical path. The riskiest items
are the root complex, then GENET with its PHY, then RP1's PIO.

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
      nothing but the path is tested. It comes after 13f's PMU counter concept
      ("PMU cycle and event counting for measurement"), which it uses.

Benchmark numbers on a quiet machine, one item per library, moved word for word from
the phases that wrote the benchmarks (the owner, 2026-12-14;
`plan/reviews/2026-12-14-phase-closures.md`, question 3). They need a quiet machine and
the `measure` skill, not their phase's code.

- From phase 10, the review of crypto and x509:
  - [x] P10C-12: benchmark numbers, on a quiet machine: `crypto_bench`, `x509_bench`,
        `x509_crypto_bench` and `tls_bench` under the lock at load 0.77 to 1.08
        (2026-12-16), in the crypto, x509 and tls READMEs;
- From phase 10, "Carried from phase 9's review":
  - [x] Benchmark numbers for the phase 9 paths (steering, segmentation, SYN cookies, TCP
        bursts and SACK/RACK repair), on a quiet machine (P9R-14, P9D-13): `tcp_bench`
        and `netstack_bench` under the lock at load 0.99 to 1.65 (2026-12-16), in their
        READMEs.
- From phase 12, `exfat`:
  - [x] The benchmark's first numbers: under the lock at load 0.77 to 1.08 (2026-12-16),
        in the README.
- From phase 12, the storage review's FAT append fix:
  - [x] The benchmark's numbers: a 512-byte append 0.78 µs, under the lock at load 0.77
        to 1.08 (2026-12-16), in the README.

Moved on 2026-12-14 from the open phases (the owner;
`plan/reviews/2026-12-14-plan-reorganization.md`, change 6), each under a line naming
its old parent:

- From phase 11, `http2`'s "Server and client adapters, cleartext prior knowledge":
  - [x] The benchmark's first numbers: under the lock at load 0.98 to 1.06 (2026-12-16),
        beside the build before `connection::consume`'s split, in the README.
- From phase 11, "**Benchmark.** `http_pipeline_bench`":
  - [x] numbers: under the lock at load 0.77 to 1.08 (2026-12-16), in the http README;
- From phase 13h, "The header collection comes from an arena" (`http`):
  - [x] The parse cost before and after: `http_bench` at 6b11b45b and its parent,
        `collect.py --ab` under the lock at load 0.95 to 1.14 (2026-12-16): the browser
        head 641.9 to 644.8 ns, the 4 KiB head 2,342 to 2,614 (+11.6%), in the http
        README's Benchmarks.
- From phase 13h, "Caller-specified arenas, the owner's direction" (`http`):
  - [x] Parse cost before and after: `http_bench` at d5389ca0 and its parent, same way
        (load 0.92 to 1.07): the browser head 645.3 to 895.1 ns (+39%), the 4 KiB head
        2,615 to 5,285 (+102%), round trips +3 to +27%, in the http README.
    - [x] The parse regression recovered: main (d6462da4) against the build before both
          arenas parsed the browser head in 871 ns against 642 (+36%) and the 4 KiB head
          in 5,163 against 2,343 (+120%), and every round trip was 13 to 32% slower. Found
          (2026-12-16, `insn.py --by-function`, linux-clang, today's harness on each
          build): instructions per parse, browser head and 4 KiB head, are 5,573 and
          23,328 before 6b11b45b, 6,232 and 27,243 before d5389ca0, and 7,628 and 44,087
          on main. All of the growth is in `head_parser::parse_head`: d5389ca0's
          `field_lines`, the byte loop counting a head's LFs to size its one entry run,
          costs 19,234 of the 4 KiB head's (a byte-at-a-time loop Clang left scalar, 4.8
          instructions a byte); and since 6b11b45b Clang inlines the value scan
          (`invalid_value_char_sse2`'s two-argument form) into the field loop, where its
          bounds checks take 40% more instructions than out of line (+2,350 on the 4 KiB
          head). The arena itself costs 27 instructions a parse (one `arena_ref` call for
          the run). Recovered: the count is a SIMD scan (`detail::count_lf`) and the value
          scan stays out of line; the parses take 5,689 and 23,973 instructions (+2.1% and
          +2.8% over the build before both), 622.6 and 2,407 ns under the lock at load
          1.12 to 1.98, in the http README with the method. hello_web +380 bytes on
          kvm-x86_64, +124 on qemu-aarch64.
- From phase 12d, `uri` ("URI parsing and normalization as a public API"):
  - [x] The benchmark's numbers on a quiet machine: under the lock at load 0.77 to 1.08
        (2026-12-16), in the README.
- From phase 12d, `web`'s routing core:
  - [x] The benchmark on a quiet machine: Clang's wall time for today's 14 routes under
    the lock at load 0.97 to 1.00 (2026-12-16), in the README; its provisional
    12-route tables stay, labelled as predating the fair twin.
- From phase 13f, `sd`, `sdhci` and `lan95xx`:
  - [x] Benchmark numbers for `sd`, `sdhci` and `lan95xx` on a quiet machine: under the
    lock at load 0.99 to 1.14 (2026-12-16), in their READMEs.
- From phase 13f, "RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus":
  - [x] Benchmark numbers on a quiet machine: `rp1_bench`'s acknowledge and claim cases,
    under the lock at load 0.99 to 1.14 (2026-12-16), in the README.
- From phase 13f, "RP1 GPIO, pin mux and pads.":
  - [x] Benchmark numbers on a quiet machine: `rp1_bench`'s GPIO cases, same run, in the
    rp1 README.
- From phase 13f, "RP1 DesignWare SSI (SPI) and DesignWare I²C.":
  - [x] Benchmark numbers on a quiet machine: `designware_bench`, same run, in the
    README.
- From phase 13f, "RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor.":
  - [x] Benchmark numbers on a quiet machine (rp1, adc, designware): `rp1_bench`,
    `adc_bench` and `designware_bench`, same run, in their READMEs.
    - [ ] PWM, I²S and the clock outputs have no benchmark case of their own.
- From phase 13f, "RP1 DMA controller.":
  - [ ] Benchmark numbers (a copy and an SPI transfer over DMA) on a quiet machine: not
    taken, `rp1_bench` has no DMA case (2026-12-16); write the two cases first.
- [ ] Text is drawn on the framebuffer pixel by pixel (WR-A6, S; from the
  whole-repository review, placed by the lead 2026-12-23): four nested loops, one store a
  pixel (`libraries/media/text-grid/src/paint.cpp`). It matters on a VM's slow
  framebuffer when the on-screen log scrolls. First measure one full screen's redraw on
  QEMU; change the drawing (a row of a glyph at a time) only if that number asks for it.

## Every board

- Items 5 (PL011 DMA) and 6 (precision-time hardware drivers) moved to 13f on
  2026-12-14 (public registers; the boundary in `plan/rules.md`).

## x86-64

- Item 7 (NUMA) moved to phase 15 on 2026-12-17: M10, x86-64 bare metal, takes its
  target's 13k preparation.

## Raspberry Pi

- [ ] 8. Device firmware decision record:
      - what is kept: the boot firmware up to the AArch64 entry, Wi-Fi firmware and
        NVRAM, Bluetooth patches, VL805 firmware, and RP1's Cortex-M3 firmware;
      - where each comes from, its license, and how a composition supplies it without
        the repository holding it.

      The proposal to decide on: a per-composition manifest (repository, commit and
      SHA-256 for each blob), and a fetch tool that puts the blobs into the build tree,
      never the source tree. The licences are restrictive: Broadcom's for `start4.elf`
      (no modification, Raspberry Pi devices only) and "custom" for the bootloaders. On
      the Pi 5 the VideoCore firmware and, probably, RP1's firmware live in the EEPROM
      (`research/hardware-ready-13k-pi.md`, item 8).

      For Wi-Fi and Bluetooth alone that covers two vendors' Wi-Fi images (Cypress and
      Synaptics; the Pi 3B takes Synaptics' 43436s image but Cypress's CLM blob), the
      CLM blobs, the NVRAM text files (GPL-2) and six Bluetooth HCD patch files
      (`research/hardware-ready-13k-wireless.md`).

      `design/architecture.md` 10.5 already allows device firmware.
- [ ] 9. Entry from the firmware: the build generates `config.txt` (with
      `pciex4_reset=0` on the Pi 5 until a board shows otherwise) and the named 64-bit
      image. Every exception level is handled. `research/hardware-ready-13k-pi.md` gives
      the QEMU loading option that reaches each:
      - **Pi 4, EL2:** the firmware's default armstub.
      - **Pi 4, EL3:** with `armstub=`, vtr is the stub. It takes the tree from the stub
        words (magic 0x5afe570b at 0xf0, then `dtb_ptr32`), not x0, and does the stub's
        work itself: CNTFRQ 54 MHz, SCR and ACTLR_EL3, SMPEN, and GIC interrupts into
        group 1. QEMU's `raspi4b` GIC has no security extensions, so a missed group step
        shows only on the board; a model checks the sequence.
      - **EL1:** tested.
      - **Pi 5:** entered at EL2 from bl31, with secondaries started by PSCI over SMC, at
        MPIDRs 0x000, 0x100, 0x200 and 0x300. QEMU's `virt` cannot reproduce that
        layout, so the start is tested against a PSCI model with those MPIDRs.
- [ ] A check sheet for a Pi 3B: what the drivers show only on a model or on QEMU, and how
      to see it on the board. Nobody has followed it yet, and no image has booted on a
      board; item 9 and phase 15d are that work. The files and settings of the first list
      are from memory of Raspberry Pi's documentation, not tried.

      **Prepare once.**
      1. Build: `tools/check.py build -p qemu-aarch64-kernel
         kernel_bcm_demo,kernel_mini_uart_demo,kernel_bus_demo,kernel_bus_irq_demo,kernel_usb_kbd_demo,kernel_usb_hotplug_demo,kernel_usb_storage_demo,rpi_3b_sd,rpi_3b_sdhost`.
         The images are `build/qemu-aarch64-kernel/vtr/aarch64-kernel/<name>.img`, the last
         two in `vtr/rpi-3b/` beside it.
      2. A card of 4 GB or more, its first partition FAT32, holding `bootcode.bin`,
         `start.elf` and `fixup.dat` from Raspberry Pi's firmware repository.
      3. Beside them `raspi3b_mini_uart.dtb`, from the images' directory. It has to be this
         tree: the images take clock rates from fixed clocks, which Raspberry Pi's own
         tree does not have.
      4. `config.txt`: `arm_64bit=1`, `kernel=kernel8.img`, `enable_uart=1`,
         `core_freq=250`, `core_freq_min=250`, `device_tree=raspi3b_mini_uart.dtb`, one a line.
      5. A 3.3 V serial adapter: its ground to pin 6 of the header, its RX to pin 8, its TX
         to pin 10; 115200 baud, 8N1.

      **For each row** copy the image to the card as `kernel8.img`, plug in what the row
      says, power the board on and read the serial log. It starts with "vtr: AArch64
      kernel-image platform (entered at EL2, running at EL1)" and ends with "vtr: finished
      with status 0"; any other status is a failure, and the line before says of what. After
      it the board is off until its power is cut. No log at all is item 9's problem, or the
      serial wiring, not the row's. Keep each log and record it (`tools/boards.py record
      rpi-3b IMAGE LOG`). It takes only a log with the line "vtr: counter 19200 kHz": the
      board's counter runs from its 19.2 MHz crystal, and QEMU's at 62500 kHz. If the
      board prints another number, that line in `platforms/support/rpi-3b.json` is wrong.

      | Shows | Image | Plug in | The log should say | If not |
      |---|---|---|---|---|
      | The platform, first of all | `kernel_bcm_demo` | nothing | "vtr: counter 19200 kHz", "system timer: 5 of 5 matches by interrupt", "generic timer: woke", "entropy: bcm2835-rng, 64 bytes", "bcm demo ok" | Do no other row. |
      | The mini UART as the console | `kernel_mini_uart_demo` | nothing | "mini uart: hello from the AUX UART", "bcm demo ok" | The demo fails when the console is another UART. |
      | High speed SD, on the Arasan controller | `rpi_3b_sd` | the boot card | "4-bit bus at 41666666 Hz", "no test pattern: 1024 blocks read twice, the same; nothing written", "sd demo ok" | About 20.8 MHz: high speed was refused or failed, and the driver went back (`hal/sdhci/README.md`, High Speed Enable). |
      | The other SD controller, SDHOST | `rpi_3b_sdhost` | the boot card | "sd: SDHOST at", "4-bit bus at", the same line on 1024 blocks, "sd demo ok" | `hal/bcm2835/README.md`, "To verify on hardware". |
      | DMA, and I2C | `kernel_bus_demo` | A 24C02 EEPROM (address 0x50, 3.3 V) on pins 3 (SDA) and 5 (SCL) | "8 bytes written at 0x10 and read back", "0 repeated STARTs became STOP and START", "256 bytes copied in one control block", "3072 bytes copied in a chain of 3 control blocks", "bus demo ok" | Without the EEPROM only the two "dma:" lines count, and the status is 1. |
      | Their interrupts, and SPI's | `kernel_bus_irq_demo` | The same, and an SPI flash on SPI0 (pins 19, 21, 23, 24) | "an EEPROM page written and read back, and the line fired", "spi: flash identity" with the chip's three bytes, "3072 bytes copied in 3 control blocks, and the line fired", "bus irq demo ok" | A log that stops: that line's interrupt did not come. |
      | Split transactions | `kernel_usb_kbd_demo` | A USB keyboard in any socket. Type vtr within 20 s of "keyboard ready for keys" | "usb: power domain on"; a device at address 1, high speed (the hub); 0424:ec00 at address 2, high speed; the keyboard, low or full speed; "typed 'vtr'"; more than 0 "packets by split transactions", with 0 late, 0 abandoned and 0 uncleared; "usb demo ok" | Late packets: the interrupt came more than 250 us late. Send the whole line back with the log. |
      | A hub's hot-plug | `kernel_usb_hotplug_demo` | Nothing at first. At "hub watched, 1 devices" plug a keyboard in, wait for its "connected", pull it out; all within a minute | "connected" and "disconnected" with the same port, "hot-plug: 1 came, 1 went, 0 read errors, from the status-change endpoint", "usb demo ok" | "polling": the hub's status-change endpoint failed, and the watcher asked at intervals. |
      | A USB stick | `kernel_usb_storage_demo` | A stick in any socket. **It is written only if you marked it**: see below | "usb: stick" with its maker, name and size; "64 KiB read in"; on a marked stick also "written and read back", "the check clean" for FAT and exFAT, and "marked again"; "0 recoveries"; "usb demo ok" | More than 0 recoveries: the stick broke off a command. "the stick failed" names the error. Send the whole log. |

      The stick's row. Any stick as it is, an empty one too, is only read ("the stick does not
      carry the mark"), and "usb demo ok" still counts. The demo writes only to a stick whose
      first 64 KiB are the text `vtr: overwrite this disk` and then zeros. To mark one on
      Linux:
      `printf 'vtr: overwrite this disk' | sudo dd of=/dev/sdX bs=64K conv=sync,fsync`.
      **This command and the demo destroy what is on the stick**: the command its partition
      table or file system, the demo its middle, its last block and its first 32 MiB. Take a
      stick whose contents do not matter, unmount it, and check its name with
      `lsblk -o NAME,SIZE,MODEL` first: the whole stick (`sdX`), not a partition (`sdX1`).
      At its end the demo marks the stick again, so a second run works, and it stays
      overwritable: anything written at its start (a partition table, a file system) ends
      that. A run that broke off may leave it without the mark; then mark it again.

      Wiring of the two bus rows, with the board off. Both parts take 3.3 V from the
      header, never 5 V (pins 2 and 4): the Pi's pins are not 5 V tolerant.
      - **EEPROM, a 24C02** (or another part of one address byte, up to a 24C16): supply to
        pin 1, ground to pin 9, SDA to pin 3, SCL to pin 5, and its A0 to A2 and WP to
        ground. The board has the pull-ups. **The demos overwrite it**: `kernel_bus_demo`
        bytes 0x10 to 0x17, `kernel_bus_irq_demo` bytes 0x20 to 0x27. Take a part whose
        contents do not matter, and take off any HAT with an EEPROM of its own on these
        pins. The one that identifies a HAT is on other pins (27 and 28) and is not
        touched.
      - **SPI flash, a 3.3 V part** (a W25Q80 or its like; not a 1.8 V one, whose name often
        has a W at the end, as W25Q80EW): supply to pin 17, ground to pin 25, DI to pin 19,
        DO to pin 21, CLK to pin 23, CS to pin 24, and WP and HOLD to its supply. It is
        only read: one command, for its identity (9Fh).

      What no image can show yet:
      - [ ] An SD write. The demo writes only to a card of its test pattern
            (`sd_pattern_image` in `tools/test-runner/qemu_run.py`), which cannot boot the
            board, and there is one slot. It needs an image that waits for a key before it
            looks for the card, so that the cards can be exchanged.
      - [ ] A full-speed device with bulk traffic behind the hub (a USB 1.1 network
            adapter): the images with a CDC-ECM driver have no split transactions.
      - [ ] A low-speed device behind a full-speed hub (PRE): the Pi 3B's own hub is high
            speed and always first, so this is for a Zero 2 W.
      - [ ] SDIO: no image selects the bus. Item 19's Wi-Fi driver is its first user. What
            to look at is in decision 0219 and `libraries/storage/sdio/README.md`, "To
            verify on hardware".
      - [ ] The PL011 by DMA (decision 0215): no image selects it.
- [ ] The reset tests cannot tell a reset from a power-off (12n's second reader,
      2026-12-23): `reset_qemu`, `hyperv_reset_qemu` and `kernel_reset_raspi3b_qemu` run
      QEMU with `-no-reboot`, which ends it with status 0 for either. A cheap way: without
      that option, wait for the demo's first line to come twice, then end QEMU. On a real
      Hyper-V the recorded run tells them apart already.
- [ ] 10. Cortex-A72 and A76: cache geometry and the errata that matter without an OS.
      Geometry and features are read at run time, never assumed, and tested against unit
      models of the ID registers. QEMU's CPUs differ from the SoCs: its A72 reports a
      4-way L1D where the BCM2711 has 2 ways, and advertises AES and SHA, which the
      BCM2711 lacks; its A76 reports no L3, where the BCM2712 has 2 MiB.

      The errata: A72 859971 on r0p3 (only an EL3 entry can apply it), and A76 4193800
      (CVE-2025-10263) once mappings change while several cores run. Arm's TRMs and
      SDENs are read for the record; the research had them only through TF-A and Linux.
      The A76's Armv8.2 features go behind phase 8's feature detection.
- [ ] 11. **4B, BCM2711:**
      - interrupt wiring on GIC-400;
      - the 40-bit DMA4 channels;
      - EMMC2;
      - clocks and resets;
      - the RNG200 and the thermal sensor;
      - the GPIO pull registers.

      The GPIO pulls and EMMC2 run on the pinned QEMU's `raspi4b` (11.1.4, decision
      0049). The others are tested against register models only, because QEMU lacks
      them:
      - it has no RNG200 and no thermal sensor;
      - it models DMA channels 11 to 14 as legacy channels, not DMA4, wired to no GIC
        line;
      - it deletes the PCIe, RNG200, thermal and GENET nodes from any tree it loads.

      EMMC2's model enforces 32-bit-only access, which QEMU does not.
- [ ] 12. **4B, PCIe:** the Broadcom STB root complex (link, windows, configuration
      access through `pci`'s `config_access` concept, its MSI controller) against a
      model. It is the critical path, because item 15 reuses it. Its details:
      - configuration access while the link is down is a CPU abort, so the driver checks
        the link first and has an SError policy;
      - inbound DMA reaches only 3 GiB on the BCM2711;
      - MSI has 32 or 8 vectors, by MISC_REVISION.

      Then the VL805 reload: tag 0x00030058 with 0x00100000, sent after the BARs are
      assigned and before the first xHCI access, against the 13f mailbox model. QEMU
      answers unknown tags as if they succeeded, so only the model can show a refusal.
      Then 13f's xHCI driver behind it, with the legacy handoff skipped.
- [ ] 13. **4B, Ethernet:** GENET v5 and the BCM54213PE PHY's vendor registers, against a
      model built from references (see Method). The packet-device contract suite, and a
      fuzz target. The RGMII delays are inverted between Linux's MAC and PHY drivers, so
      the model makes a wrong delay pair visible. The PHY's vendor registers go in a new
      hal/broadcom component; `libraries/net/phy` stays generic, Clause 22 and 45 only.
- [ ] 14. **4B composition:** `rpi-4b` (GIC-400, GENET with its PHY, xHCI), with its
      twin and footprint gate. It runs on QEMU `raspi4b` as far as QEMU models the
      board.
- [ ] 15. **5, BCM2712:** with the device tree as the reference, and the C1 and D0
      steppings' different trees both handled:
      - interrupts;
      - clocks, all through the firmware;
      - resets: brcmstb SW_INIT (ids 42, 43, 44) and rescal;
      - RNG and thermal, reusing item 11's drivers;
      - the SD host, with the AON GPIO and pin control its lines need.

      The STB root complex (item 12's driver) to RP1 and to the external connector, with
      its three MSI schemes (its own, MIP1 with 8 vectors, MIP0 with 64), and NVMe on the
      connector (phase 12's `nvme`), all against models.
- [ ] 16. **5, RP1:** (the GEM with PTP and the DWC3 USB controllers moved to 13f's RP1
      section on 2026-12-14)
      - PIO as a service of RP1's Cortex-M3 firmware: a 256-byte buffer in shared SRAM
        at 0x4040ff00, a doorbell in SYSCFG, and GET_FEATURE("PIO ") returning the base
        operation number at run time; the state-machine FIFOs through DMA. Tested against
        a model of that protocol.

      These sit on 13f's RP1 endpoint layer.
- [ ] 17. **5, power:** the RTC through the firmware's GET_RTC_REG and SET_RTC_REG (8
      registers), and the throttled, temperature and voltage tags, against the mailbox
      model. Power-off is PSCI. No tag reads the PMIC's ADCs, and direct DA9091
      programming is not publicly documented, so both stay out.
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
  - [ ] The hostapd peer test: an unprivileged test creates its radios in its own
        namespace and skips, not fails, while `mac80211_hwsim` is not loaded. Loading it
        needs root, so that part is the owner's and is in phase 15d's "The owner's
        part" (M13). The test's
        hostapd config sets no country code, because the regulatory commands need root.
        hostapd is built (2026-12-13, Claude, without root):
        - hostapd 2.11 from w1.fi, its signature checked against the release key
          (fingerprint EC4A A0A9 91A5 F246 4582 D52D 2B6E F432 EFC8 95FA); tarball
          sha256 `2b3facb632fd4f65e32f4bf82a76b4b72c501f995a4f62e330219fe7aed1747a`;
        - built with the nl80211 driver, SAE, 802.11n/ac/ax and OpenSSL, into
          `~/.local/opt/hostapd-2.11/bin` (source and `.config` in
          `~/.local/src/hostapd-2.11`);
        - against libnl-3, libnl-genl-3 and libssl headers from noble's -dev packages
          (`apt-get download`, whose hashes apt checks against the signed archive),
          unpacked into `~/.local/opt/hostapd-deps`, with no system install. They link
          to the installed runtime libraries, whose versions match.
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
      still code, so it is written here, and phase 15 only runs it. The only register
      sequence is in GPL VideoCore firmware, and the same file programs fuses. So the
      probe is read-only by construction, never runs while the VideoCore uses the block,
      and is checked against the firmware's own rows rather than trusted.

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

- From phase 10, the M4 review's `abort()` for the other freestanding platforms' TLS
  builds:
  - [ ] `abort()` on those platforms exercised: no TLS build on them yet.

Exit criteria:
- every Raspberry Pi board and ESP32 item above runs on QEMU or against its model, with
  its contract suite;
- every model's uncertain points are listed in its component's README;
- each board's bring-up image runs to its last step on QEMU or in its twin.

Phase 15 has nothing left to write except fixes for what the hardware shows.

- From phase 11, One tls::server instance for TCP and QUIC (decision 0217):
  - [ ] No 32-bit preset instantiates `tls::server` (any provider) or quic's
        `tls_server_session`: `vtr_freestanding_probe` has no tls file. Claude's
        reading: a `tests/freestanding/` probe of the client and server over
        `default_provider`, the server over `with_quic_option`, and the session.
- From phase 12g, the error page's strict pay-for-use (from 12d):
  - [ ] no Cortex-M or RV32 image links the capture: the wrap under their GCC
    toolchains' linkers, and the walk through `__wrap___cxa_throw` on the EHABI, are
    untried (the UEFI images on x86-64 and AArch64 run it in `hello_web_qemu`).

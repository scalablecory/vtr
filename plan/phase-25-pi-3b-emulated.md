# Phase 25: The Raspberry Pi 3B on QEMU and models

hello-web and every part of a Raspberry Pi 3B, on QEMU's `raspi3b` and register models. The
owner, 2026-12-28: "the real board will need to wait; I need to make sure you don't block the
project on M7 not being complete. real hardware should be moved to a later milestone."
Claude's reading: this phase needs no board, and what only a board can show is
[phase 15d](phase-15d-rpi-3b.md), which holds up nothing. From phases 12h, 12m, 13f and 13k.

**Reached when** each part of the board has a driver that runs on QEMU or on a model, or is
named as not supported; hello-web's image for the board passes its tests on `raspi3b`; and
the list of what only a board can answer is complete, in each README's "To verify on
hardware" and in 15d.

## What holds for every item

A part with no emulation and no public register specification (from 13k):
- Build a register or protocol model from the best references available: device-tree
  bindings, vendor application notes, and other operating systems' drivers, read as research
  references and never copied.
- Write the driver against that model, with the contract suite, a fuzz target for what the
  device sends, and a twin where a composition uses it.
- List every assumption that only the part can confirm under "To verify on hardware".

What QEMU 11.1.4 models and draft lists for each item are in
`research/hardware-ready-13k-pi.md`, `research/hardware-ready-13k-wireless.md` and
`research/drivers-13f.md`. "Item N" below is 13k's numbering. Items 1 and 8 come first.

## Items

### BCM2837 on QEMU `raspi3b` (from phase 13f)

QEMU models the blocks of the first six items; the last has register models.

- [ ] GPIO, pin mux and pads:
      - digital input, output and toggle as separate concepts;
      - `take_gpio<17>()` folds to constant-offset MMIO, while `take_gpio(n)` pays for
        its index;
      - edge interrupts.

      There is a portable GPIO concept library with contract tests that check behavior.
      - [x] The portable GPIO concept library, `libraries/platform/gpio` (decision 0088... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [ ] The adversarial review.
      - [x] The BCM2837 bank, `hal/bcm2835` `gpio.hpp` (decision 0092, proposed... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] The adversarial review. BDG-04: a detector that firmware left on is
                  turned off. BDG-06: a pin given back during a level wait can be waited
                  for at once (in the gpio library; RP1's bank too).
- [ ] Clocks (CPRMAN, or the mailbox where the firmware owns a clock); power domains
      through the firmware.
      - [x] `cprman.hpp` (decision 0092): PLL and channel rates are read; the ARM's... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] The adversarial review: no fault in the clock manager. In the firmware's
                  calls BSF-07: a property buffer that shares a cache line is refused.
                  BSF-11: one `firmware` object owns the mailbox (a written contract, not
                  checked). In the small blocks BSF-06: the watchdog counts 65536 ticks a
                  second, from Linux's driver; BSF-09: a stopped one has 0 ms left;
                  BSF-10: a refused rate turns the mini UART off.
            - [x] A mailbox message that answers no call of this `firmware` object, as one
                  that a boot loader left, is dropped and counted, within the call's bound.
                  Linux reads them all and compares none with its buffer.
            - [x] The mini UART counts its receive overruns (`aux_uart::overruns()`),
                  whichever function's look at LSR finds and clears the bit.
- [ ] Thermal sensor, and the firmware's throttling state.
      - [x] `thermal.hpp`, plus `temperature`, `max_temperature` and... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] The adversarial review. BSF-03: a BCM2837 read 5 °C low; the coefficients
                  have no default now, and `thermal_bcm2837` has Linux's 412000.
- [ ] OTP and the board revision code: board and SoC detection, checked against the
      composition.
      - [x] `revision.hpp` (decision 0092): new- and old-style codes, the... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [ ] The adversarial review. The one of 2026-12-23 read `revision.hpp` but
                  compared its tables with no document.
- [ ] BCM DMA engine (the legacy channels), with DMA tests against cache maintenance
      through the DMA domains.
      - [x] `dma.hpp` (decision 0094): `dma_channel`, copies and DREQ-paced peripheral... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] Interrupt completion, off by default (decision 0215): `dma_channel`'s last
                  template argument; the bound stays. A stopped channel whose writes have
                  not landed keeps its leases until they have. `bcm2835_dma_test` (26
                  cases); `kernel_bus_irq_raspi3b_qemu` shows the line firing and going
                  low (QEMU ends a chain at the write that starts it).
            - [x] The adversarial review. BDG-01: a chain is done only with no write
                  outstanding. BDG-02: a destination that shares a cache line is refused
                  (`machine::owns_dma_lines`), also by designware's DMA queue; its SPI
                  path and sdhci's ADMA2 move such a read without DMA. BDG-08: errors
                  left in DEBUG are cleared at the start. The three surviving mutants
                  are killed.
            - [x] DWC2 reads into shared cache lines through its bounce buffer, a bulk or
                  interrupt IN in parts of at most 2048 bytes; a longer control data stage
                  is refused (`dwc2_storage_test`, over a domain that loses shared lines).
                  `hal/xhci` takes a coherent domain only, which does not have the fault.
- [ ] Framebuffer through the mailbox, with the property channel's framebuffer tags
      (moved from 13b's mailbox item on 2026-12-13: `hal/bcm2835/firmware.hpp` has every
      other tag).
      - [x] `framebuffer.hpp` (decision 0092): the framebuffer is allocated in one... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] The adversarial review. BSF-08: a framebuffer whose message has another tag
                  unanswered is given back. One not aligned as asked is refused, and the
                  mailbox is waited for as long as Linux waits (1 s).
              - [x] A request waits at most 1 s in all, by the caller's clock, for an earlier
                    late answer, room to send and its own answer; each had a bound of its
                    own. (The PC's pi batch, 2026-12-23.)
              - [ ] A firmware call beside live work: `firmware`'s calls spin the core for up
                    to that 1 s. (The lead asked for a deadline polled from the executor,
                    from the merge's intent review, 2026-12-23; the lead accepted building
                    it with its first live caller, for the reason below.) All five callers run before their executor exists or have
                    none (`rpi.cpp` and `usb_demo.cpp` power the USB block, `soc_demo.cpp`,
                    `validate.cpp`, `runtime_bench.cpp`), so the form is not built. Its first
                    caller is likely the temperature and throttling state on a dashboard.
                    What it has to keep:
                    - One protocol: the steps of `mailbox` (take the late answer, drop what
                      is old, wait for room, send, look) behind a `poll()` with a deadline,
                      an `io::event_source` as the bus drivers are; the blocking call is a
                      loop over the same steps. A start-up program links none of the rest.
                    - The buffer belongs to the `firmware` object and, from the send to the
                      answer, to the VideoCore; never to the waiter. The value is copied out
                      when the answer is taken, since the next request rewrites the buffer
                      before the waiter runs.
                    - Canceled or destroyed before the send: nothing is outstanding, the next
                      request may go. After it: the waiter gets `canceled` at once, the
                      message stays outstanding (`abandoned`, P13B-9), and `poll()` goes on
                      looking for its answer, without a bound, before anything else is sent.
                    - A second request while one waits, of either form, is refused at once
                      and sends nothing; it does not queue and does not touch the buffer.
                    - The object outlives its waiters and is not destroyed with a message
                      outstanding (it panics), since nobody else knows that the buffer is
                      still written.
                    - The 1 s ends as `no_answer` and leaves the message outstanding. The
                      timer is on the object's own executor's core.
                    - The answer's interrupt is the better wake-up than a timer that polls
                      (mailbox 0's configuration register, bit 0; line `<0 1>` of the Pi 3's
                      tree; QEMU models both): it costs a bound line and a handler that only
                      wakes the executor, and the deadline's timer is needed with it too.
                    - Tests: the answer at once, late, never and for another buffer; a cancel
                      at each step; how often another task runs while one waits.
            - [x] `parse_framebuffer` refuses a framebuffer that reaches the peripherals
                  (`overlaps_registers`): the caller passes where they begin (`fb_window`),
                  which `soc_demo.cpp` takes from `/soc`'s `ranges`.
- [ ] BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK. QEMU 9 and later model SPI0
      (`hw/ssi/bcm2835_spi.c`) and the I²C controller, so `spi0.hpp` gets a raspi3b
      run (research/drivers-13f.md); the rest get a register model from the
      BCM2835 peripherals manual (with its errata). These need portable SPI, I²C, I²S
      and PWM concept libraries.
      - [x] The portable concept libraries landed (decision 0088, proposed, 2026-12-13)... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [ ] The adversarial review. (Each concept has no-OS implementations now: this
                  item's, and `hal/rp1`'s and `hal/designware`'s.)
      - [x] BSC I²C, SPI0 and AUX SPI (decision 0094, `hal/bcm2835`): `bsc.hpp`... (done: plan/done/phase-13f-peripheral-drivers.md)
            - [x] Interrupt wake-up, off by default (decision 0215): each driver's last
                  template argument. The contract suites pass by interrupt over the
                  models. `kernel_bus_irq_raspi3b_qemu` shows the BSC's line firing and
                  going low, and SPI0's first raspi3b run (a flash's identity).
            - [x] The adversarial review. BDG-03: `next_due()` is due after a queued
                  transfer's cancel, here and in designware's SSI, I²C and DMA queue,
                  sifive's SPI, RP1's ADC and the simulated ADC, which had the same
                  fault. BDG-05: a canceled idle wait holds up no other device. BDG-07:
                  the BSC's clock-stretching defect is in the README's "Known hazards",
                  from a Broadcom engineer's note of 2013.
      - [x] PCM/I²S (decision 0216): `pcm.hpp`, one port of one or two channels in all
            five formats, controller or target, its FIFOs served by `poll()`; the `i2s`
            contract suite and 22 more cases over a register model
            (`bcm2835_pcm_test`). QEMU has no PCM block.
            - [ ] DMA streaming, for a composition that cannot promise the FIFO's service
                  deadline (`service_slack()` after `next_due()`): 979, 489 and 244 us
                  for 16-bit stereo at 48, 96 and 192 kHz, and 479, 239 and 119 us for
                  wider stereo. It needs a cyclic chain and its own accounting of gaps;
                  `dma_channel` has the DREQ pacing. The block's own interrupt is not the
                  way (decision 0216, "Alternatives").
            - [x] The adversarial review. BSF-02: a read that a closed port ended is counted
                  in its own stream's format.
      - [x] PWM (decision 0216): `pwm.hpp`, both channels in mark and space mode; the
            `pwm` contract suite under both readings of when a write takes effect, and 13
            more cases (`bcm2835_pwm_test`). QEMU has no PWM block.
            - [x] The adversarial review. BSF-04: the cancel of an apply that waits behind
                  another is due at once (`pwm::update_slot::due()`), in RP1's driver and
                  the simulated one too.
            - [x] BSF-05: from its first register write an apply completes with its
                  waveform, here and in `hal/rp1`, and nothing is written back after it
                  (decision 0088's amendment, `pwm::update_slot::commit()`; two contract
                  cases that the simulated controller passes too).
      - [x] GPCLK (decision 0216): `gpclk.hpp`, a generator and one of its pins owned
            together (`bcm2835_gpclk_test`, 7 cases).
            - [x] The adversarial review: no fault.
- [x] 5. PL011 DMA through the BCM DMA engine (decision 0215): `pl011_dma.hpp`, a device
      under `arm::pl011::port`, against register models of the engine and the UART; the
      byte stream contract over two ports, and writes that do not land
      (`bcm2835_pl011_dma_test`, 20 cases). QEMU wires no DMA to its PL011.
      - [x] The adversarial review (BDG, the review of 2026-12-23): no fault in its lap,
            sleep and settle logic.

### Method (from phase 13k)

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

### Measurements that need no board (from phase 13k)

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
- From phase 13f, "RP1 DMA controller.":
  - [ ] Benchmark numbers (a copy and an SPI transfer over DMA) on a quiet machine: not
    taken, `rp1_bench` has no DMA case (2026-12-16); write the two cases first.

### Raspberry Pi (from phase 13k)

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
- [ ] The reset tests cannot tell a reset from a power-off (12n's second reader,
      2026-12-23): `reset_qemu`, `hyperv_reset_qemu` and `kernel_reset_raspi3b_qemu` run
      QEMU with `-no-reboot`, which ends it with status 0 for either. A cheap way: without
      that option, wait for the demo's first line to come twice, then end QEMU. On a real
      Hyper-V the recorded run tells them apart already.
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

- [ ] 23. The BCM2837's raw OTP registers: a read-only probe written from the best
      references, behind a configuration flag. It is never on the detection path, which
      goes through the mailbox. Its guesses are listed under "To verify on hardware".
      13f moved it to phase 15 because a model would only restate a guess. The probe is
      still code, so it is written here, and phase 15 only runs it. The only register
      sequence is in GPL VideoCore firmware, and the same file programs fuses. So the
      probe is read-only by construction, never runs while the VideoCore uses the block,
      and is checked against the firmware's own rows rather than trusted.
- From phase 21, Batch 10, platform, the buses (from phase 12m):
  - [ ] `usb` ([guide](../libraries/platform/usb/USAGE.md)): from a port to a keyboard in one
        call. Target example: examples/usb_target.cpp (new): what is typed on a keyboard that
        comes and goes, directly in the port or behind a hub, in one loop over keys.
        - `const auto speed = co_await vtr::usb::reset_root_port(host, time, stop);` breaks 1:
          wanted `const auto device = co_await usb::meet(host, time, stop);`.
        - [x] `co_await keys.pressed(stop)` gives the next key of every keyboard, which may
              come and go meanwhile (`usb::keyboards`, decision 0246, item 13;
              `usb_keyboards_test`).
        - [x] A program with keyboards or scanners alone needs one object:
              `usb::any_keyboard` and `usb::any_scanner`, whose `read_line()` gives whole
              lines and says when one was lost (decision 0273; `usb_any_keyboard_test`,
              `usb_any_scanner_test`, `usb_scanner_runs`). `usb::sockets` runs a taker that
              has work of its own (`runs_in_sockets`).
          - [ ] A keyboard beside a stick still runs two objects, and ends both in the right
                order: `beside.spawn(usb.run(end.token()));`. To put the sockets into
                `usb::keyboards` made `close()` 352 bytes larger there (a prototype).
        - [x] A request that outlives the library's own limit says `timed_out`, not
          `canceled`, and the guides' programs no longer tell the two apart themselves.
        - `alignas(64) std::array<std::byte, 4096> memory{};` breaks 4: wanted a device that
          brings its own.
        - `const char* say(vtr::io::error why) {` breaks 2: wanted an error for an empty port
          and another for a reader without a card.
        - Held by the release check: `tests/hid_test.cpp`, `tests/recovery_test.cpp`.
        - Holds 3: the same task runs on a board's controller and a simulated one.
        - Holds 5: a device pulled out at a random moment ended every wait, in 60 runs.
        - [x] A device in any socket, directly or behind hubs, comes to the program by itself
              (`usb::sockets`), and a stick in any of them is one block device (`usb::stick`),
              over `xhci` and `dwc2` alike (`usb_sockets_test`, `xhci_sockets_test`,
              `dwc2_sockets_test`).
        - [x] A file on whichever stick is plugged in: `fat::drive` on `usb::stick`
              (`libraries/platform/usb/examples/usb_note.hpp`, `kernel_guides_note_qemu`).
          - [ ] Over DWC2 the contract breaks a hub at every third of its requests only, to
                stay under a minute with AddressSanitizer.
    - [x] `hid::keyboard::start()` releases the keys that were down when the keyboard was
          pulled out (`libraries/platform/usb/include/vtr/usb/hid_keyboard.hpp`). It kept
          them, and the first press of such a key was lost.
    - [x] On a Raspberry Pi 1 to 3 the DWC2 waits for its writes to memory before a transfer
          counts as done. The BCM2835 ARM Peripherals manual (15.2, USB_GAHBCFG) gives bit 4 as
          "Wait for all outstanding AXI writes to complete before signalling (internally)
          that DMA is done", and bits 2:1 as an inverted burst length; the driver wrote
          Synopsys's burst type there, which left the wait off and made bursts of 1.
- From phase 21, Batch 14, CPUs and SoCs (from phase 12m):
  - [ ] `bcm2835` ([guide](../hal/bcm2835/USAGE.md)): a Raspberry Pi 3 as one object that
        hands out its parts, and a firmware that can be asked at any time.
        Target example: examples/bcm2835_target.cpp (new): the Pi on the mast, whose program
        asks for its heat and its power supply while it works, without an address in it.
        - `registers(0x3f00'b880), words, 0xc000'0000, // where that processor finds address 0`
          breaks 1: wanted a `pi3` that reads the addresses, the DMA offset and the clock
          from the device tree, for `firmware`, `pm` and `thermal` as for the buses.
        - [x] `watchdog_start` refuses a time above `watchdog_max_ms` and starts nothing; it
          shortened it without a word.
        - [x] After a lost answer one question waits for it, and the next ones are refused at
          once; a second `firmware` object with a buffer of its own can ask meanwhile.
        - [x] `watchdog_start` takes a duration, never fires before it, and `pi::watchdog`
              has it without an address (decision 0273, `raspberry_pi_watchdog_test`).
        - `mast::work_guarded(power, work);` breaks 4: after a crash `finish(1)` calls
          `pm::power_off()`, which replaces the running watchdog's count and boots the halt
          partition. Wanted: the restart designed under `aarch64`, above; here `reset()`
          goes through `pm::reset()`.
        - [x] The models are in `vtr/bcm2835/testing/`, for a program's own tests.
        - [x] A question to the firmware is awaited, and ended by the mailbox's interrupt:
              `co_await computer.temperature()` and `power_supply()` of a `pi::computer`
              (decision 0273, item 3; `raspberry_pi_computer_test`).
        - [x] A picture on the HDMI screen: `pi::screen` and `pi::text_screen`, in the guide
              of `raspberry-pi` (`raspberry_pi_screen_test`, `kernel_parcel_counter_qemu`).
        - No guide shows `rng`, `aux_uart`, `sdhost`, `dma` or `gpclk` at work (from the
          batch's intent review).
        - [ ] The mini UART gives lines through `serial::port` (`mini_uart_receiver`), but
              it has no object like `pi::serial_port`, and tells no damage but a BREAK.
        - Held by the release check: `vtr/bcm2835/aux_spi.hpp aux_spi_config`,
          `vtr/bcm2835/bsc.hpp bsc_config`, `vtr/bcm2835/dma.hpp dma_channel_config`,
          `vtr/bcm2835/spi0.hpp spi0_config`, `tests/aux_spi_test.cpp`, `tests/bsc_test.cpp`,
          `tests/dma_test.cpp`, `tests/firmware_test.cpp`, `tests/gpio_asm_probe.cpp`,
          `tests/gpio_test.cpp`, `tests/soc_test.cpp`, `tests/spi0_test.cpp`.
        - Holds 5: no example reaches inside the library or works around a defect.
- From phase 21, Batch 15, device drivers (from phase 12m):
  - [ ] `sdhci` ([guide](../hal/sdhci/USAGE.md)): a board's slot in one object, and files on
        the card in one type.
        Target example: examples/sdhci_target.cpp (new): the door's log on a Pi's slot, on
        public headers, with one card type.
        - [x] `sd::card` says `not_connected` where nobody answers CMD8 and ACMD41, no longer
              `unsupported`, so an empty slot without card detect is called one.
        - `inline const char* why(vtr::io::error e) {` breaks 2: wanted
          `describe(met.error())`, the shared item on errors.
        - [x] `pi::card_slot slot(board)`, in the new component `raspberry-pi`, has the
              address, the pins, the clock and this chip's wait between two writes
              (decision 0246, item 16; `raspberry_pi_card_slot_test`,
              `kernel_guides_sd_qemu`).
        - [x] The examples for a machine sleep between interrupts, by `exec::on_line`.
        - [x] Files on the card with the one card type: `fat::drive` with `keep`, `load` and
              `append` (decision 0245; `hal/sdhci/examples/note_start.hpp`,
              `kernel_guides_card_log_qemu`).
          - [ ] A card of more than 32 GB has exFAT, and no `drive` takes it.
        - [x] `describe` of an `sdhci::init_error` says why the slot does not start, and the
              model is `<vtr/sdhci/testing/sim_sdhci.hpp>` for a program's own tests.
        - Holds 3: the same `report` runs on the model and on QEMU's Pi.
  - [ ] `dwc2` ([guide](../hal/dwc2/USAGE.md)): the keyboards of a Pi's sockets in a few
        lines.
        Target example: examples/dwc2_target.cpp (new): the program that reads a keyboard
        in any socket, without its sink, its addresses or its board code, on public headers.
        - [x] `usb::sockets` starts the hubs and gives out the addresses, on every controller
              (decision 0246, items 9 to 12). `dwc2`'s own guide keeps the hub in the
              program's hand, for one that wants it so.
        - [x] `usb::keyboards` is every keyboard in every socket, `co_await keys.pressed()`
              (item 13; `usb_keyboards_test`, `raspberry_pi_usb_port_test`,
              `kernel_guides_desk_qemu`). It tells of presses, not of releases.
        - [x] `pi::usb_port usb(board)`, in `raspberry-pi`, is switched on and started by one
              call (item 17).
        - [x] The examples for a machine sleep between interrupts, by `exec::on_line`.
        - [x] `describe(started.error())` says why the controller does not start, and the
              model is `<vtr/dwc2/testing/sim_dwc2.hpp>` for a program's own tests.
        - [x] `dwc2_root_watch_test` takes 1.5 s on linux-gcc, not 18.2, and 4.8 s at `-O0`
              (the standalone build took 93 to over 120 s); `dwc2_next_port_test` 1.0 s, not
              8.3, and 4.4 s. A bed ends with its `run()`s. While nothing moves a turn is up
              to a millisecond, not a microframe, as on the other controllers' beds; that
              was the larger part. The time without frames now begins at every turn, not at
              every seventh. What an early end does not see, a watcher that acts after its
              `run()`, has a case of its own ("after a run that ended"), which the old end
              did not check: it let the time go by and looked at nothing.
        - "Isochronous transfers, high-bandwidth endpoints" breaks 4: wanted isochronous
          transfers, as for `xhci`.
        - Holds 2: a refusal, a device that is silent and one that is gone are told apart by
          their errors, and `text()` of the examples is one `switch` over them.
        - Holds 3: the same `list_sockets` runs on the model and on QEMU's Pi.
  - [ ] `lan95xx` ([guide](../hal/lan95xx/USAGE.md)): a Pi's network socket as one object that
        finds its chip, its address and its cable by itself.
        Target example: examples/lan95xx_target.cpp (new): a PC woken over the network,
        without the card, the path and the keeper, on public headers.
        - [x] `pi::network_socket network(usb, board, time, buffers)`, in `raspberry-pi`, is
              the card, the path and the keeper in one: a taker of `usb::sockets`, beside
              keyboards and sticks, that asks the firmware for its address and starts the chip
              again (decision 0246, item 18; `raspberry_pi_network_socket_test`). The guide's
              examples use it.
          - [ ] It asks a `pi::board` for the address, so an adapter with a LAN9500 on another
                board still needs the driver, a path and a keeper of its own.
        - [x] The example for a board is on `pi::computer` (decision 0273), and runs on the
              simulated Pi (`lan95xx_pi_runs`), where it was only compiled.
        - [x] `usb::sockets` runs the network socket, so a program awaits `sockets.run()`
              alone (`runs_in_sockets`, decision 0273, item 5;
              `raspberry_pi_network_socket_test`).
        - `usb::cdc::root_path` finds only a CDC-ECM adapter: an adapter with a LAN9500 that is
          plugged in without a hub has no path. Wanted the finder as a parameter, as
          `hub_path` has it.
        - [x] The example for a Pi starts `raspberry-pi`'s USB port, and sleeps between
              interrupts. It has run nowhere: QEMU's Pi has no such chip.
        - [x] The model is `<vtr/lan95xx/testing/sim_lan95xx.hpp>`, for a program's own tests.
        - [ ] `usb::cdc::supervisor::last_error()` keeps `canceled` when the keeper is stopped
              during an attempt, does not hold `no_buffer_space` when the pool had no scratch
              buffer, and is never cleared after a start that succeeded.
        - [ ] A chip that takes nothing of any frame (its transmitter answers NAK for good) is
              never started again: only `tx_timeouts` counts it.
        - [ ] `receive_room()` before the first start is smaller than after it (1526, then
              2048 at high speed), so a pool sized by it too early is refused later.
        - Holds 2: the keeper keeps the last error, and `to_string` says why the chip does not
          start.
        - Holds 3: the same `wake` runs on the model and compiles for the board.
  - [ ] `raspberry-pi` ([guide](../hal/raspberry-pi/USAGE.md)), new with decision 0246: the
        parts of a Pi 3 as objects that start with one call.
        - [x] The board, the card slot and the USB port, on a simulated Pi and on QEMU's
              (`raspberry_pi_board_test`, `raspberry_pi_card_slot_test`,
              `raspberry_pi_usb_port_test`, `kernel_guides_desk_qemu`).
        - [x] `pi::network_socket`, step 7 of the record: the network and the keyboards of a 3B
              on one hub, on the simulated Pi with the chip's model and on QEMU's with a
              CDC-ECM adapter (`raspberry_pi_network_socket_test`,
              `kernel_guides_library_qemu`: a DHCP address and two web requests).
        - [x] A device's program in a screenful (decision 0273): `pi::computer` has the loop
              and its parts' interrupts, and with a screen, a barcode scanner, the box's
              heat, a serial port and a watchdog no program names an address or an interrupt
              (`raspberry_pi_parcels_test`, `raspberry_pi_scale_test`,
              `kernel_parcel_counter_qemu`, `kernel_scale_display_qemu`).
          - [ ] After a crash the Pi switches off and the screen stays dark. Wanted: the
                restart designed under `aarch64`.
          - [ ] The images of the desk and of the library's desk, and the Pi examples of
                `dwc2`, `sdhci` and `usb`, still have a loop of their own and `board_lines`.
                Wanted: `pi::computer`, where the example is not about the driver itself.
                It is one change with `platforms/aarch64-kernel`: each example is a function
                that takes the executor, the idle source and the interrupt source, and an
                `app_main` in `demo/` makes those, binds the lines and calls it.
            - To change there: `demo/guides_desk_demo.cpp` (`pi_at_desk`),
              `guides_library_demo.cpp` (`pi_in_library`), `guides_usb_demo.cpp`
              (`list_usb_of_pi`), `guides_pi_demo.cpp` (`usb_pi.cpp`),
              `guides_note_demo.cpp` (`usb_note_pi.cpp`), `guides_card_log_demo.cpp`
              (`sdhci_log_pi.cpp`) and `guides_sd_demo.cpp` (`sdhci_pi.cpp`), which then
              call the example with a `pi::computer`. Those of the note and of the card's
              log write to the medium before that, through `guide_board`, and need the
              computer there too. Then the SOURCES and DEPS of these images in
              `CMakeLists.txt`; and in `tools/tidy_profiles.py` the files that become an
              `app_main` themselves, as `parcel_counter_pi.cpp` is.
            - What stays: `demo/guides_board.hpp`, which `guides_cadence_demo.cpp` uses, the
              tests and what each expects, and the platform's headers and start-up.
              `sdhci_pi.cpp` shows the driver itself and may stay on a `pi::board`.
        - [ ] A paint can cost a scan. A slow scanner behind the 3B's hub is read by split
              transactions, whose second half may come 250 µs late at most; after that the
              report is lost, and the scan is asked for again. The loop that serves them
              also paints. A page of 640 by 360 that scrolls is about 3.9 million
              instructions, and its top line about 180,000 (linux-clang, x86-64, from
              `text_grid_bench` under `insn.py`: 281,450 for a row of 128 characters). The
              first is longer than 250 µs on any Pi 3; the second is near it. No time was
              taken on a Pi.
          - A paint harms only when it begins between the two halves. One that follows a
            scanner's own report does not: 1,440 scans with one scanner and 2,880 with two,
            each painted at up to 600 µs a row, lost none on the simulated Pi. Not measured:
            a paint that a clock or the network starts, since the model wakes a program only
            where a frame begins.
          - [x] A read whose second half came late is in doubt, and the next packet's data PID
                settles it (`usb::pipe::in_doubt`, decision 0277; `dwc2_doubt_test`,
                `raspberry_pi_parcels_test`). A poll that is lost while nobody scans costs no
                scan any more.
            - [ ] Two reads in doubt with no report between them cannot be settled so, and
                  count as a loss: the scan after them, within ten seconds, is asked for
                  again although it may be whole. So does one before a scanner's very first
                  report. With one split in 2,000 harmed, 183 questions for 2,400 scans
                  (455 before; `raspberry_pi_random_scans_test` keeps the bound).
            - [ ] A hub may give a report in two parts (PID MDATA) when it crosses a
                  microframe's end. Linux's and FreeBSD's drivers do not look for it, and no
                  public text says what the core reports. A part that comes alone is a short
                  report: the scan is asked for again, and is never wrong. Wanted: a look on
                  a real Pi (decision 0273's list), and the second part fetched if it needs
                  it.
          - [x] After a scan whose Enter was lost, the same code scanned once more is taken:
                two readings that agree (decision 0277, item 7; `usb_any_scanner_test`,
                `raspberry_pi_parcels_test`). A scanner's speed does not do: one that pauses
                in a code would pass half a number.
            - [ ] Another parcel scanned first, and a code of five characters or fewer, are
                  still refused once after it.
          - Dearer: the splits served in the interrupt handler, which ends both. A paint in
            slices does not do alone: the smallest, one line of text, is near the limit.
        - Holds 3: the same `sit_at_desk` runs on the model and on QEMU's Pi.
- From phase 13f, Carried from 13b:
  - [x] SDHOST, the BCM2835's other SD controller, by programmed I/O (`hal/bcm2835`'s
        `sdhost.hpp`, decision 0080): `bcm2835_sdhost_test` over a register model, and the
        card read, checked and written on QEMU (`rpi_3b_sdhost_qemu`) and in the twin. The web
        application's card stays on the Arasan SDHCI.
        - [ ] SDHOST by DMA (DREQ 13): the block does not pace the last words of a transfer
              (Linux moves them by the processor), and QEMU models no DREQ.
        - [x] The adversarial review. BSF-01: a data command succeeds only if its response
              says `tran` (`sd::card`, every host), since an empty slot may answer with
              zeros. OUT_OF_RANGE after the card's last block is no failure, and the data
              flag no longer keeps an idle `poll()` busy.
        - [x] SDHOST asks for no end of busy after CMD7 and after a read's CMD12: Linux sends
              both as R1 to this block, and nothing says that BUSY_IRPT comes for a card that
              does not go busy.
  - [ ] SD speed modes above default speed (CMD6 switch, high speed; UHS where a model
        can stand for the signalling), and an `sdhci-pci` composition on `q35` or `virt`.
        - [x] High speed, 50 MHz by CMD6: `sd::high_speed_card` over a controller that is an
              `sd::high_speed_host` (`hal/sdhci`), with a fall-back to default speed. The
              Pi 3B's demo runs its card at 41.7 MHz on QEMU (`rpi_3b_sd_qemu`).
        - [ ] SDHOST at high speed: it is not an `sd::high_speed_host`.
        - [ ] UHS modes: 1.8 V signalling and tuning, on a model.
        - [x] The `sdhci-pci` composition, on `virt`: `kernel_sd_pci_demo`.
  - [x] DWC2 split transactions, control, bulk and interrupt: a full- or low-speed device
        behind a high-speed hub. An option of the driver, `dwc2::host<dwc2::splits<Bus>,
        Dma>` (`hal/dwc2`, `splits.hpp`, decision 0231, auto-accepted), `dwc2_split_test`.
        - [x] A packet given up is dropped from the hub's buffer by Clear_TT_Buffer, which the
              driver sends after the transfer completed (decision 0231, item 6a).
        - [ ] After a dropped packet the endpoint's data toggle may be out of step: the
              device may have taken it. The class driver above has to clear the endpoint.
        - [x] Interrupt packets behind one hub do not collide: a start split waits until the
              hub can end the packet in time (item 4).
        - [ ] No schedule from frame to frame (USB 2.0 11.18). With more interrupt endpoints
              than fit a frame (six low-speed keyboards fit), the ones on the higher
              channels may wait for good; and a bulk or control packet in the hub can still
              make an interrupt packet late. A hub is taken to have one TT for all its ports.
        - [ ] The Pi 3B's web image does not select the option: it has a driver for one
              network function, and the board's own (LAN9514) is high speed. It would
              select it with a keyboard's driver, or for a full-speed CDC-ECM adapter.
  - [x] The USB hub's status-change endpoint read, for hot-plug on any port:
        `usb::hub_watcher` (decision 0070 item 6), with polling as its fall-back; run on the
        model and on QEMU, over xHCI (`kernel_xhci_hotplug_virt_qemu`) and over the DWC2
        (`kernel_usb_hotplug_raspi3b_qemu`).
        - [ ] Only demos use it, no application. The one that should is the Pi 3B's web image
              (`web_app_rpi_3b`, `web_app_rpi_3b_lan`), the only one with a hub. It keeps
              `hub_path`, which watches its function's port only, and the image stops when
              the bring-up finds no function. Claude's reading: not a small change.
              `usb::cdc::supervisor` answers a loss with a reset of the root port, which
              takes the hub and all behind it, and the two may not share a hub; so the hub
              needs an owner that outlives the function, and the supervisor a path that
              waits for the watcher's sink. It is worth it once a second device on the hub
              has a driver in the image (`usb-storage`, a keyboard). Starting without a
              function needs no watcher: the image could go on with the supervisor's
              attempts, but its stack is built with the function's MAC.
        - [ ] A hub behind a hub is not watched by any test.
  - [ ] The Pi 3B web image uses its SD card after boot: re-detection of a card changed
        in the slot and reads served (the image reads the card's first 8 blocks at boot
        only).
        - [ ] Not started, because phases 12i and 12d are about to change the same files.
              Serving a read needs a route in `examples/web-app/app.hpp`, whose handlers are
              plain functions, so one that awaits the card changes the router's shape. 12i
              renames `vtr::web_host` there and in `sim/`, and 12d moves the Pi compositions
              to host options. Detecting a changed card could be done alone in
              `examples/web-app/rpi_sd.hpp`, `rpi.cpp` and `sim/board_rpi.*`, but nothing
              would read the card then. What it needs: the card's controller in the serve
              loop with its interrupt, and a look at the card at intervals, since the
              BCM2835 has no card detect. Do it once 12i has landed.
  - [ ] P13BG-12: a test of the PHY poll backoff's use in `examples/web-app/kernel.cpp`
        (`phy::poll_backoff` is tested in `phy_test`; the composition's use is not, since
        QEMU's MDIO does not stick).
  - [x] P13BU-13: each hub status read has its own buffer, from the pool the hub is made
        with; a port polled while another is reset completes. An empty pool is refused at
        once and counted (`no_buffer()`).
        - [ ] It costs an image with a hub about 1.2 KB of symbols (`web_app_rpi_3b` +1228
              bytes, `web_app_rpi_3b_lan` +1212; one without a hub +0), half of it in
              `hub_device::start`'s resume function (1772 to 2400 bytes).
  - [ ] P13BS-13: the Pi twins' remaining differences from the image
        (`examples/web-app/sim/board_rpi.hpp`'s header): the controller serviced every
        pass (the image's on its interrupt), DMA through `host_dma` (no cache maintenance,
        no dma-ranges window), the power domain, tree and frame-allocator counters not
        modelled; the SD twin does not cover the GPIO routing or interrupt binding.
- From phase 15d, SD on real cards:
  - [ ] The card's controller needs its clock's rate from the firmware. In the trees that
        a Pi boots with, it is behind the clock manager, whose rates no tree says:
        `clock_rate` answers nothing there, and `start_sd` in `examples/web-app/rpi.cpp`
        serves without the card and says why. The mailbox knows
        (`bcm2835::clock_id::emmc`). For the mini UART
        `platforms/aarch64-kernel/src/board.cpp` takes 250 MHz where the tree says
        nothing: right for a Pi 3 at its default, wrong for a Pi 4 (500 MHz).
- From phase 15d, A check sheet for a Pi 3B:
  - [ ] SDIO: no image selects the bus. Item 19's Wi-Fi driver is its first user. What
        to look at is in decision 0219 and `libraries/storage/sdio/README.md`, "To
        verify on hardware".
  - [ ] The PL011 by DMA (decision 0215): no image selects it.

## The owner's part

What waits for the owner, and holds up nothing.

- From phase 15d, The owner's part:
  - [ ] Wi-Fi peer (13k item 19): the owner loads `mac80211_hwsim radios=0` once (root),
        and to keep it, a modules-load.d entry with `options mac80211_hwsim radios=0`.
        Then the hostapd peer test, which skips until then, runs and passes.

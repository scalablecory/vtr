# Phase 13f: The drivers no composition needs, on QEMU and register models (M8)

Part of M8, the Raspberry Pi drivers on QEMU and register models (`plan/milestones.md`,
"The milestones after M4"), after 13j's rest and 13i. On 2026-12-17, when the phases were
aligned with the milestones, 13h's two open correctness questions on driver barriers and
the ECM deadline (A5) moved here, since they touch these drivers and must land before
them. Split from phase 13b (the owner, 2026-12-13). [Phase
13b](done/phase-13b-emulated-devices.md) keeps the boot path, the devices the board
compositions use and the compositions themselves. This phase holds every other driver that
can be stood up before hardware. Nothing in 13b waits on an item here, and most items are
independent of each other (the order below names the exceptions), so they run in parallel,
at most two build-heavy agents at once.

13b's goal, inputs and rules apply unchanged: how each driver is tested before hardware
(a QEMU device model first, a simulated register model from a public specification
second, hardware only in phase 15), and Linux, Circle and other GPL sources as
behavioral references only.

Order within the phase (the dependencies its items state; everything else is free):
- the portable concept libraries (GPIO, SPI, I²C, I²S, PWM) come first, as one piece of
  work, since every bus driver here and RP1's are written against them;
- PCIe enumeration comes before xHCI and before the RP1 endpoint layer, which comes
  before the other RP1 blocks. This is the longest chain, so it starts first;
- BSC I²C on QEMU needs 13b's QEMU 11 item;
- clocks, thermal, OTP, the BCM DMA engine, the framebuffer, SDIO, PMU, Xh3irq and the
  TRNG wait for nothing.

Each open item's sources, register subset, model and test plan, and a recommended order,
are in [research/drivers-13f.md](../research/drivers-13f.md) (2026-12-13): read the
item's section before starting it.

## Carried from 13b

The gaps of 13b's driver items that no composition needs (moved 2026-12-13, Claude
under the delegation; each item's history is in the 13b file):

- [x] A console whose peer stops reading does not stop the image, on the PL011, the
      Cadence UART, the BCM2835 mini UART, the CMSDK UART and the NS16550:
      `machine::serial_line`, from `hal/x86_64`, with a bound for each text (100 ms, and
      a 64th of it for each character sent). Shown with a reader that stops on QEMU for
      the Cadence, CMSDK and NS16550 consoles and COM1 (`*console_stall*_qemu`).
      - [ ] Untested: the wait on a PL011 or a mini UART that takes nothing. QEMU's models
            hold the CPU in the write, so only a board can show it (a PL011 with CTS flow
            control held off, a clock switched off).
- [x] SDHOST, the BCM2835's other SD controller, by programmed I/O (`hal/bcm2835`'s
      `sdhost.hpp`, decision 0080): `bcm2835_sdhost_test` over a register model, and the
      card read, checked and written on QEMU (`rpi_3b_sdhost_qemu`) and in the twin. The web
      application's card stays on the Arasan SDHCI.
      - [ ] SDHOST by DMA (DREQ 13): the block does not pace the last words of a transfer
            (Linux moves them by the processor), and QEMU models no DREQ.
      - [ ] Untested: SDHOST on a board. Its README's "To verify on hardware" has the
            list, a full FIFO first.
      - [x] The adversarial review. BSF-01: a data command succeeds only if its response
            says `tran` (`sd::card`, every host), since an empty slot may answer with
            zeros. OUT_OF_RANGE after the card's last block is no failure, and the data
            flag no longer keeps an idle `poll()` busy.
      - [x] SDHOST asks for no end of busy after CMD7 and after a read's CMD12: Linux sends
            both as R1 to this block, and nothing says that BUSY_IRPT comes for a card that
            does not go busy.
      - [ ] What only a board settles (the README's "To verify on hardware"): what an empty
            slot reports, and whether BUSY_IRPT comes for a CMD12 after a write whose card is
            no longer busy.
- [x] exFAT repair keeps a sound file whose clusters a damaged one claims: it decides
      whose each is by valid data length, bitmap and chain before it changes anything, cuts
      the other, and changes nothing when that does not decide it
      (`libraries/storage/exfat/README.md`, "Crash consistency" point 8). `fsck.exfat -n`
      calls the repaired volumes clean (`exfat_check_test`, with exfatprogs).
- [x] `exfat_repair_fuzz` and `fat_repair_fuzz` check that a repair keeps the data (WR-T8):
      files whose entries and chains the damage did not touch survive byte for byte. They
      found two exFAT repairs that lost files (an entry of type 80h deleted became the end
      mark; a directory damaged to start at another's cluster cost the longer one) and
      show a FAT one (the first entry found kept a contested cluster); all three are fixed.
      - [ ] A repair that gives up (`undecided`, exFAT and FAT) counts the collisions and
            names no file, so its user has to compare every file copied off the volume. Not
            a small addition: where a collision is counted only its second entry is at hand,
            and for a cluster nobody proves neither is. Naming them takes another walk with
            each entry's path. A shape for it: a function of its own, over a volume that the
            repair left unchanged, which marks the clusters reached twice and calls back
            with the path of each entry that reaches one. It parses a damaged volume, so it
            needs its own bounds, tests and fuzz target, once for each library.
- [ ] SDMA and ADMA2 in `hal/sdhci`. Not for the Pi 3B: the BCM2835's Arasan block has
      neither (BCM2835 ARM Peripherals, chapter 5: ARG2 at offset 0, the DMA select bits
      reserved), so its card and its SDIO stay on programmed I/O. The Pi 4's second
      controller is its first board.
      - [x] ADMA2 with 32-bit descriptors: `sdhci::host<adma2<Bus, Domain>>`
            (`adma2.hpp`), a memory card's or an SDIO card's blocks, on `sdhci-pci`
            (`kernel_sd_pci_virt_qemu`). A host without it is unchanged: `rpi_3b_sd` +0.
      - [ ] On a board: "Known hazards" in `hal/sdhci/README.md` has what to verify, and
            the processor time of a request by DMA against programmed I/O is not measured.
      - [ ] ADMA2 with 64-bit descriptors, for memory above 4 GiB: such a request goes
            through the data port today.
      - [ ] SDMA, for a controller that has no ADMA2.
      - [x] A read into a lease that holds bytes already keeps them on every DMA domain, in
            `hal/nvme`, `hal/virtio`'s block driver, `hal/dwc2` and `hal/xhci` too
            (`machine::dma_read_direction`). The network drivers empty a lease before they
            map it, and the DMA engines (`bcm2835`, `designware`) write a destination
            whole.
- [ ] SD speed modes above default speed (CMD6 switch, high speed; UHS where a model
      can stand for the signalling), and an `sdhci-pci` composition on `q35` or `virt`.
      - [x] High speed, 50 MHz by CMD6: `sd::high_speed_card` over a controller that is an
            `sd::high_speed_host` (`hal/sdhci`), with a fall-back to default speed. The
            Pi 3B's demo runs its card at 41.7 MHz on QEMU (`rpi_3b_sd_qemu`).
      - [ ] High speed on a board: whether the Pi 3B's block wants High Speed Enable
            (`hal/sdhci/README.md`, "Known hazards").
      - [ ] SDHOST at high speed: it is not an `sd::high_speed_host`.
      - [ ] UHS modes: 1.8 V signalling and tuning, on a model.
      - [x] The `sdhci-pci` composition, on `virt`: `kernel_sd_pci_demo`.
- [x] DWC2 split transactions, control, bulk and interrupt: a full- or low-speed device
      behind a high-speed hub. An option of the driver, `dwc2::host<dwc2::splits<Bus>,
      Dma>` (`hal/dwc2`, `splits.hpp`, decision 0231, auto-accepted), `dwc2_split_test`.
      - [ ] Only the register model has run them: QEMU's DWC2 ignores HCSPLT and its hub is
            full speed. To verify on hardware (phase 15, a Pi 3B): a keyboard and a
            full-speed network adapter behind the LAN9514's hub; which halt reasons the
            core gives for each step; that it takes a status IN of a whole packet; the
            `late` and `abandoned` counts under load; a low-speed device behind a
            full-speed hub on the root port (PRE). The steps are 13k's check sheet.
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
- [ ] USB isochronous transfers (Claude, 2026-12-13: kept). USB audio is the use, and
      audio is one of the project's areas. It is testable on QEMU, so it stays out of
      phase 15. The transfer type lands in the usb core:
      - xHCI against QEMU's `usb-audio` (isochronous OUT, `-audiodev none`);
      - DWC2 against its register model, since QEMU's DWC2 has no frame timing;
      - a USB Audio Class 1 output sink for `audio_io`.

      Last among the USB items (research/drivers-13f.md, "DWC2 isochronous transfers").
- [ ] DWC2 device (gadget) mode for the Zero 2 W's OTG port, as its own item (Claude,
      2026-12-13). Start with a decision record for a device-side USB stack, a new
      portable component beside `usb`: its endpoints, its descriptors, and a CDC-ECM
      function, so the Zero 2 W can be a network device over USB. It is tested against
      a register model of DWC2's device registers and a simulated host. QEMU's DWC2 is
      host-only. Being doable on a model, it stays in M5 (condition 3).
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
- [ ] USB classes:
      - [x] The HID keyboard against QEMU's `usb-kbd`, keys sent through the QEMU monitor:
            over xHCI (`kernel_xhci_kbd_virt_qemu`) and over the DWC2, on the root port
            and behind a hub (`kernel_usb_kbd_raspi3b_qemu`,
            `kernel_usb_kbd_hub_raspi3b_qemu`). Behind a high-speed hub, as on a Pi 3B,
            only the register model has it (`dwc2_split_test`).
      - [x] Mass storage as an `io::block_device` over any controller (decision 0232):
            `usb::msc::disk`, the Bulk-Only Transport with the SCSI commands a stick
            needs. On the models of both controllers it passes the block contract and
            recovers from every fault the transport names (`usb_mass_storage_test`,
            `dwc2_storage_test`, `xhci_storage_test`, `usb_mass_storage_fuzz`). QEMU's
            `usb-storage` is the independent check: FAT and exFAT over DWC2, on the root
            port and behind a hub, and over xHCI, there also with 4 KiB blocks, 3 TiB,
            write protection, a medium inserted later, two units, and a stick pulled out
            during a read (the `kernel_*storage*_qemu` tests).
        - [ ] A real stick. The check sheet in 13k has the row
              (`kernel_usb_storage_demo`).
        - [ ] A stick pulled out over DWC2 on QEMU: its model asserts when a device it is
              to ask again after a NAK is gone (`usb_ep_get`), so only the register model
              shows it.
        - [ ] Logical units other than 0 (a reader with several slots), USB Attached SCSI,
              START STOP UNIT, UNMAP, and sticks that need special handling. No image asks
              for them.
        - [ ] Two sets of SCSI commands: `vtr/usb/scsi.hpp` and the few in
              `hal/hyperv/include/vtr/hyperv/storvsc_message.hpp`. One header for both
              would need a component that both may depend on.
        - [ ] FAT and exFAT take the disk through `mass_storage_legacy.hpp`; it goes when
              they are converted (13j's E9).
      - [ ] NCM, against a model written from the USB class specification.

Moved at 13b's close (2026-12-13, Claude under the delegation):

- [x] Waits that still spin while the... (done: plan/done/phase-13f-peripheral-drivers.md)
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
- [ ] QEMU 11 in CI: the GitHub workflows (`ci.yml`, `scheduled.yml`) run once the
      owner pushes them; verify their QEMU build and cache. The I²C controller check on
      QEMU 11 comes with the BSC I²C driver below.
      - [x] The I²C controller check: `kernel_bus_raspi3b_qemu`... (done: plan/done/phase-13f-peripheral-drivers.md)
- [ ] P13BG-12: a test of the PHY poll backoff's use in `examples/web-app/kernel.cpp`
      (`phy::poll_backoff` is tested in `phy_test`; the composition's use is not, since
      QEMU's MDIO does not stick).
- [x] P13BU-13: each hub status read has its own buffer, from the pool the hub is made
      with; a port polled while another is reset completes. An empty pool is refused at
      once and counted (`no_buffer()`).
      - [ ] It costs an image with a hub about 1.2 KB of symbols (`web_app_rpi_3b` +1228
            bytes, `web_app_rpi_3b_lan` +1212; one without a hub +0), half of it in
            `hub_device::start`'s resume function (1772 to 2400 bytes).
- [x] P13BS-10: the simulated host checks the data toggle of every function's endpoints,
      the HID keyboard's after a cleared halt included.
- [ ] P13BS-13: the Pi twins' remaining differences from the image
      (`examples/web-app/sim/board_rpi.hpp`'s header): the controller serviced every
      pass (the image's on its interrupt), DMA through `host_dma` (no cache maintenance,
      no dma-ranges window), the power domain, tree and frame-allocator counters not
      modelled; the SD twin does not cover the GPIO routing or interrupt binding.
- From phase 13h, Correctness questions (A5):
  - [x] The AArch64 DMA-barrier idiom: gem against xhci, nvme, e1000 and virtio. (done:
        plan/done/phase-13h-workability.md)
        - [ ] A missing `dma_rmb` (consume or return) is caught by no test, only by the
              source scan and review: a model cannot see the CPU's loads.
        - [x] `hal/bcm2835`'s legacy DMA has both barriers over a coherent domain too:
              control blocks before the start, the channel's status before its bytes.
        - [ ] `hal/lan95xx` was left alone (its worker).
  - [x] The missing ECM transmit deadline in `lan95xx`. (done: plan/done/phase-13h-workability.md)
        - [x] A send canceled at its deadline after some packets moved stops the device, so
              the supervisor runs detach and start (Lite Reset); one with nothing moved
              only frees the slot (decided by the lead, 2026-12-13: assume the device
              misframes). The same holds for a stall or a bus error inside a frame, and
              for a frame whose zero-length packet did not follow. The controllers say
              which it was (`usb::transfer::untouched`), and a failed transfer keeps its
              pipe until its completion ran. Phase 15 may relax this once a board shows
              that the device resynchronizes at a short packet.
        - [ ] On xHCI a packet that the device took, whose ACK was lost just before the
              stop, is reported as not taken (`hal/xhci`, README).
        - [x] The slot kept until a controller that ignores the cancel lets go is tested
              for `lan95xx` too, over the simulated host.

## BCM2837 on QEMU `raspi3b`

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
            - [ ] The watchdog's tick, and whether a stop clears its count, checked on
                  silicon (phase 15).
            - [ ] `rng::read()` right after `init()` may end at its bound while the block
                  discards its first samples; `random::hardware_source` tries again. How
                  long the warm-up takes has no source (Linux writes the same count and
                  waits without a bound): on a board, measure the time from `init()` until
                  the status register shows a word, and set `rng_max_polls` from it.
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
            - [ ] The model's readings (DEBUG.LITE on channels 7 to 14,
                  WAITING_FOR_OUTSTANDING_WRITES on a pause, the interrupt of an engine
                  error, and what decision 0215 lists) checked on silicon (phase 15).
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
            - [ ] A transfer that is waited for by its interrupt, on silicon (phase 15):
                  QEMU ends each one inside the register access that starts it, so SPI0's
                  interrupts are never turned on there, and it has no AUX SPI.
            - [ ] The models' readings of the manual (decision 0094: DLEN counting a byte
                  at load, a NACK dropping a queued START, DONE write-1-to-clear, the
                  chip selects' half-clock lead and lag; decision 0215: TXW with a
                  segment's bytes all queued, the time left to queue a repeated START)
                  checked on silicon (phase 15).
            - [x] The adversarial review. BDG-03: `next_due()` is due after a queued
                  transfer's cancel, here and in designware's SSI, I²C and DMA queue,
                  sifive's SPI, RP1's ADC and the simulated ADC, which had the same
                  fault. BDG-05: a canceled idle wait holds up no other device. BDG-07:
                  the BSC's clock-stretching defect is in the README's "Known hazards",
                  from a Broadcom engineer's note of 2013.
            - [ ] Two suspicions of the review that only a board settles (decision 0215,
                  "To verify on hardware"): C = CLEAR without I2CEN after an error may
                  leave a START queued (Linux writes the same; no source shows a better
                  order), and a START written as the STOP ends may show DONE without TA,
                  which reads as `fault` (no source; the model's STOP takes no time).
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
            - [ ] The model's readings (the FIFO's depth, clearing the error flags while
                  the block runs, TXSYNC and RXSYNC) checked on silicon (phase 15).
            - [x] The adversarial review. BSF-02: a read that a closed port ended is counted
                  in its own stream's format.
      - [x] PWM (decision 0216): `pwm.hpp`, both channels in mark and space mode; the
            `pwm` contract suite under both readings of when a write takes effect, and 13
            more cases (`bcm2835_pwm_test`). QEMU has no PWM block.
            - [ ] When RNG and DAT take effect, a stopped channel's level with POLA set,
                  and the spacing of writes checked on silicon (phase 15).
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
      - [ ] The PL011's requests as the engine takes them (one word each, on UART0's DREQ
            12 and 14) checked on silicon (phase 15).
      - [x] The adversarial review (BDG, the review of 2026-12-23): no fault in its lap,
            sleep and settle logic.

## Drivers called a second time

- [ ] What a second `probe`, `init`, `start`, `attach` or `open` on one object does: read in
      every driver of `hal/` on 2026-12-24, after `pci_transport::probe` was found to keep a
      first device's registers (`virtio` and `hyperv` are put right; `xhci` was another
      worker's then; `windows`, `x86_64`, `cortex_m` and `uefi` were read later the same day).
      The rule: the call means the new device, or it refuses in a way that cannot be missed.
      One rule for the four with a transfer running (`designware`, `rp1`, `bcm2835`,
      `rp2350`): refuse and touch nothing, as `axi_dmac`, the I²S controller, `rp1`'s PWM and
      `rp2350`'s own `transfer` already did. All these calls are `[[nodiscard]]`.
      - [x] `e1000`: each `pci_function::probe` forgets the last one, so a second function
            without an MSI-X table has none and a refused probe leaves no function. A probe
            under a running driver needs no panic: `nic_device::init` copies the bus, so its
            `shutdown()` still reaches its own device (the test shows it).
      - [x] `nvme`: each `pci_registers::probe` forgets the last one; one between `start_dma`
            and `stop_dma` panics, as `virtio`'s does.
      - [x] `designware`: `start` of the I²C and SPI controllers is `in_use` while a transfer
            is queued or running (`rp1`'s go through them). Found on the way: after a refused
            restart a bound device's transfer timed out (I²C) or never completed (SPI); it is
            `fault` at once.
      - [x] `rp1`: `adc_block::start` is `in_use` during a read or a capture. Found on the
            way: after a refused restart the ADC and PWM blocks still counted as started.
      - [x] `bcm2835`: `dma_channel::init` maps its control blocks once, and is `in_use` during
            a transfer. Found on the way: blocks mapped where the engine cannot reach stayed
            mapped.
      - [x] `rp2350`: `spi_master::open` is false during a DMA exchange.
      - [x] `x86_64`: `set_tsc_frequency`'s comment says once, and what a second call does to
            the clock. A panic there cost `hello_minimal` 152 bytes (32 of code, 96 of
            read-only data, 24 of data), so nothing checks it. The one caller
            (`platforms/x86_64-uefi`'s entry) calls it once.
      - [x] `x86_64`: `setup_local_apic_without_timer` in x2APIC mode after a call without it
            sends interrupts the new way; asked for the registers in x2APIC mode, it panics.
            `setup_cpu` again is harmless, and refused (an assertion) once other cores run;
            so is `start_cores`.
      - [x] `cortex_m`: `setup(board)` panics when called a second time.
      - [x] `cortex_m`: `setup` panics on a `board::line_count` above
            `interrupt_source::max_lines`.
      - [x] `windows`: a second `log::windows_console::console_out` is refused while one lives.
            The rest of `windows` opens in constructors and factories, and `uefi` holds no
            state: nothing to find there.
      - [x] `rp1`'s wrappers: only the I²S block's can refuse a restart before the controller,
            when clk_i2s has become unknown. It touches nothing then: an open port goes on
            (a test shows it), and `open` is refused until the clock is known. What the I²C and
            SPI wrappers refuse is fixed when they are made, so such a block never started.
- [x] `gpio::edge_latch::end(error)` ends a wait with a driver's error, and the pin stays
      armed. `rp1` needs no awaiter of its own any more.

## Portable buses and protocols

- [ ] Generic PCIe enumeration on `virt` with root ports and bridges (with phase 9's
      ECAM):
      - bus numbering, BAR sizing and assignment, and the capability walk;
      - INTx, MSI and MSI-X;
      - DMA-domain attachment, link and error reporting, and downstream reset.

      Landed (decision 0090, proposed): `pci::assign` and `topology<N>`, `pcie.hpp`
      (link, errors and AER, bounded secondary bus reset), MSI, the extended capability
      walk, `pci::testing::sim_config`, `devicetree::blob::map_interrupt`, the kernel
      platform's `pci_config`/`pci_resources`/`pci_bind_intx`/`pci_dma`;
      `pci_test` (topology, capability, MSI, link, AER, reset cases), `pci_topology_fuzz`,
      `kernel_pci_virt_qemu` (15 functions behind root ports, a PCIe-to-PCI bridge, a
      PCI bridge and a switch; INTx, MSI, MSI-X; reset and restore),
      `kernel_pci_aer_virt_qemu` (an injected error through a switch to the root port),
      `kernel_pci_footprint`.
      `partial: the adversarial review is not run`;
      `partial: the DMA domain is the identity, coherent one only (no IOMMU; refused when
      the tree has one)`;
      `partial: AER is exercised on QEMU from ports only (QEMU's endpoints cannot send
      error messages); uncorrectable errors and the header log are tested on the
      simulated space only`;
      `partial: no hot plug, ARI, SR-IOV or expansion ROMs (decision 0090)`;
      `partial: only the kernel-image platform composes it; the UEFI platforms keep
      firmware's assignment (read-only pci::enumerate)`.

  - [x] SXP-07: a bridge whose own BAR got no address forwards nothing of that kind, since
        the same command bit would turn the BAR on (`topology_test.cpp`,
        `pci_topology_fuzz`).
  - [x] SXP-11: a BAR larger than the aperture leaves its siblings behind the same bridge
        without addresses: accepted, a documented hazard (the README's). A hostile device
        there can already do worse by DMA, as there is no IOMMU, and a share for each
        device would be a policy that a legitimate large BAR runs into. To be looked at
        again with an IOMMU.
  - [x] What a function supplies, read against its bounds in `pci` and in the drivers that
        take their registers from it (not the adversarial review): virtio's probe hung on
        a capability list that loops and mapped an MSI-X table past its BAR; `mask_msi`
        could write the command register; `enumerate` took a retry for a function; the
        config fuzzer's own space hid the capability walks. Fixed, with tests.
  - [x] virtio's PCI transport takes a structure only at an offset, and with a notify
        multiplier, that VIRTIO 1.2 4.1.4 allows; it passes over any other and refuses a
        device with no usable one (`virtio_pci_test.cpp`, `virtio_pci_fuzz`).
  - [x] The PCIe link state in the... (done: plan/done/phase-13f-peripheral-drivers.md)
- [ ] xHCI on `qemu-xhci`. On hardware it is VL805 on 4B and RP1's two controllers on 5.

      Landed (decision 0091, proposed): `hal/xhci` (`vtr::xhci::host`, the usb core's
      `host_controller` and `root_hub`): bring-up with bounded waits, DCBAA, scratchpads,
      the command ring, one interrupter with its ERST (MSI-X, MSI, INTx or polling), USB 2
      and USB 3 ports with PSI speeds, Enable Slot, Address Device, Configure Endpoint and
      Evaluate Context mapped from the core's enumeration, transfer rings with link TRBs,
      residue, short packets, stalls (Reset Endpoint, Set TR Dequeue), babble and
      transaction errors, cancellation by Stop Endpoint keeping the lease, hubs (route
      string, hub and TT fields; `usb::hub_device` enumerates full speed behind high
      speed through `translates_transactions`), 32- and 64-byte contexts; the usb core
      learns super speed and the 512-byte 09h control endpoint.
      `xhci_test` (on the register model `tests/sim_xhci.hpp`), `xhci_event_fuzz`,
      `xhci_bench`, `xhci_first`, `kernel_xhci_net_virt_qemu` (usb-net ARP to 10.0.2.2
      and usb-storage enumerated at super speed), `kernel_xhci_kbd_virt_qemu`,
      `kernel_xhci_hub_virt_qemu`, `kernel_xhci_footprint`, `kernel_xhci_dwc2_footprint`,
      `kernel_xhci_demo_footprint`.
      `partial: the adversarial review is not run`;
      `partial: isochronous endpoints, streams, USB 3 hubs, link power management,
      suspend and remote wakeup, and more than one interrupter or event ring segment are
      not supported (decision 0091)`;
      (Mass storage came later: decision 0232, under "USB classes".)
      `partial: scratchpads, 64-byte contexts, port power switching and legacy handoff are
      tested on the register model only (QEMU has none of them)`;
      `partial: VL805's firmware load is written in 13k (item 12); RP1 and VL805 on hardware are phase 15`;
      `partial: only the kernel-image platform composes it with a class driver (x86-64:
      the guide's image, below)`.
  - [x] A PC: `examples/xhci_pc.cpp` finds the controller where the firmware has put it
        (`pci::enumerate`, `read_bar`), and `guides_qemu` boots it on `q35` behind a root
        port, where it names a stick, a keyboard and a hub.
    - [ ] A real PC: several controllers (the example takes the first), an IOMMU that the
          firmware left on, a legacy handoff. Closed in phase 15.
  - [ ] A DMA domain that is not coherent, which the Pi 4B and 5 have (phases 15f and
        15g): the driver refuses one at compile time (`static_assert(Dma::coherent)`).
        The board's side is RP1's `platform::pci_dma` item below. Closed by the driver's
        side: rings, contexts, the event ring and the scratchpads in memory that the
        processor does not cache, or cleaned and invalidated line by line around each
        access, transfers through the domain's `sync` calls, and `xhci_test` over a model
        domain that loses what was not cleaned.
  - [x] What the controller and the devices supply, read against its bounds (not the
        adversarial review): `init` takes the register window's size and refuses or
        passes over what the capability registers place outside it (`xhci_caps_test.cpp`,
        `xhci_caps_fuzz`). The event ring's and the USB descriptors' parsing had no gap.
  - [x] An expired bound's leftovers: a controller that does not halt within `halt_limit`
        keeps the leases, rings and contexts it was given until it has halted (`wedged()`,
        as decision 0215 item 4 for the BCM2835's DMA engine), then `init()` works again; a
        Disable Slot or Stop Endpoint whose completion code does not prove that DMA stopped
        halts the controller (`xhci_quarantine_test.cpp`).
    - [x] Stop Endpoint's Context State error, compared with Linux as a reference
          (`xhci_handle_cmd_stop_ep`; commits fd9d55d190c0 and 42b758137601), which
          contradicted the first table twice: some controllers start an endpoint
          milliseconds after its doorbell, so neither Stopped nor Running says what
          becomes of the buffer. Stop Endpoint is sent again, paced and bounded, and then
          the controller is halted (`xhci_restart_test.cpp`).
    - [ ] The README's table compared with the text of xHCI 1.2, 4.6.4 and 4.6.9, which
          could not be read, and with VL805 and RP1 (phase 15), of which nothing was
          found in Linux's handler or in those commits.
  - [x] The per-port and per-slot tables sized from the controller instead of `max_ports`
        and `limits`: `init` takes the pages the controller asks for, a device its own when
        it comes, given back after its Disable Slot (`xhci_pages_test.cpp`). QEMU's
        controller asks for no scratchpads and has fewer than 32 ports: scratchpads and
        the ports past 32 have the model only.
    - [x] SXP-01: a hub that left while a device behind it was being enumerated crashed
          the driver, which kept the index of the hub's record
          (`xhci_hub_loss_test.cpp`).
    - [x] SXP-02: only the endpoints that the Configure Endpoint command dropped give
          their rings back, and a transfer for one of them waits for the command
          (`xhci_configure_test.cpp`).
    - [x] SXP-03: an endpoint whose reconfiguration is refused keeps its ring
          (`xhci_configure_test.cpp`). That a failed command changes nothing is a reading,
          not compared with 4.6.6's text.
    - [x] SXP-09: a wedged driver sends no more commands (`xhci_configure_test.cpp`).
    - [x] A read that waits through SET_CONFIGURATION, SET_INTERFACE or a cleared halt
          loses no packet: it is stopped before the request and queued again after it
          (`xhci_configure_test.cpp`).
    - [x] A request to address 0 reaches the device on the port reset last, or fails. A
          device whose enumeration ended early had answered for the next port's, so that
          a write to one stick would have gone to another. The controller disables its
          root ports, `hub_device::enumerate_port` its hub's; the contract for both
          (`vtr/usb/testing/next_port.hpp`) runs over `xhci`, `dwc2` and `usb`'s model.
          The model only: no QEMU device fails its enumeration.
      - [x] Several hubs, and root ports beside them, on one controller: `usb::shared_bus`
            (`vtr/usb/shared_bus.hpp`) lets one of them at a time have a device at address
            0. It keeps the record {the hub's control pipe, port} across a refused
            coroutine frame and a hub that did not disable its port; the next enumeration
            first sends that disable, and fails if the hub refuses it. The record goes with
            the hub's address. The next-port contract runs over `usb`'s model from hub to
            hub and over `xhci`'s with two hubs and a root port; four images without it are
            the same size. It gives the addresses too, each once.
        - [ ] Only what goes through the `shared_bus` is covered. A program that has a hub
              and a root port and no such bus still has the hazard (`usb`'s README), and
              no image uses one yet: the models only, no QEMU run.
      - [x] The mutations proven again after the models of `xhci` and `usb` changed: all of
            `xhci`'s and `dwc2`'s, and `usb`'s but 33 (of #81 to #116), which no change
            since touches. One survived: `xhci`'s test of a transfer that waits as the
            controller halts polled once too often, and is stricter now.
- [x] SDIO bus and function protocol, against a simulated SDIO card written from the SDIO
      simplified specification (decision 0219): `libraries/storage/sdio`, and the SDIO
      option of `hal/sdhci` (`sdio_slot`), which adds nothing to a memory card's image.
      After a command without an answer the bus asks the card what became of it, and
      repeats only what is safe for certain (`sdio_fault_test.cpp`).
  - [ ] Independent check, partial: a published log of a real SD8686's start agrees with
        the bus, and with the simulated card after three corrections to it
        (`sdio_logged_card_test.cpp`). It has no CMD53 data, no errors and no interrupt:
        for those the models and the drivers still share one reading of the
        specification, since QEMU has no SDIO card and its controller never raises the
        card interrupt.
  - [x] What the review found in the bus (`sdio_enable_test.cpp`): SXP-04, an interrupt mask
        whose write failed is written again; SXP-05, a function enabled again is first
        waited for until it is off; SXP-06, a CIS pointer's unused bits refuse no card;
        SXP-08, a second `enable` of a function meanwhile is refused; SXP-10, a function
        whose `enable` threw is not enabled by another's. SXP-12 is in the documents: an
        error may be the last command's, and a removed card ends no interrupt's wait.
  - [x] `sdhci_status_fuzz` plays each input to a host with an `sdio_slot` too: the card
        interrupt, blocks of 7, 24 and 64 bytes, R5.
  - [ ] High speed (50 MHz) and the 1.8 V modes for SDIO. DMA for SDIO blocks is in
        `hal/sdhci`'s ADMA2, not on the Pi 3B's controller, which has none.
  - [ ] No image selects the bus yet: 13k item 19 (Wi-Fi) is its first user, and measures
        its size in an image.
  - [ ] On hardware (phase 15): 0219's "To verify on hardware", the Arasan's card
        interrupt and the chip's own answers among it.
- [x] SPI NOR flash (JEDEC SFDP) on QEMU's emulated flash; the raw flash item below
      starts here. `libraries/storage/spi-nor` over any `spi::device`, `hal/sifive` for
      the controller of QEMU's `sifive_u`, and `rv_spi_nor_sifive_u_qemu`, which checks
      the flash's file after the run.
  - [ ] Every page is copied through a buffer of the driver's, because `spi::message` takes
        a command and its data in one lease. `spi::message` to carry a few command bytes
        inline, before a write or a read of the caller's lease; then the driver and its
        README's "What the copy costs" follow. `spi` is not this phase's to change alone:
        its other controllers take the same message.
  - [ ] JESD216 read against `sfdp.hpp`: the fields' meanings are Linux's reading of it.
  - [ ] On hardware (phase 15): the lists under "To verify on hardware" in the READMEs of
        `spi-nor` and `hal/sifive`.
- [ ] Raw flash and a power-loss-safe filesystem for it, compatible with littlefs. These
      are the storage for M3's constrained targets, which have flash and no block
      device. The flash contract has three implementations: memory with power cuts, 13f's
      SPI NOR on QEMU, and RP2350 QSPI against its model. A decision record comes first
      (gap review GAP-7).
  - [x] The contract and its suite (`libraries/storage/flash`, decision 0218), and two
        implementations that pass it: memory with power cuts, and `spi-nor`.
  - [ ] RP2350 QSPI as a `flash::device`, against its model. Decision 0218 stays a proposal
        until it passes the suite.
  - [ ] The filesystem. Its tests take the wide damage of a power cut (`flash`'s
        `cut_damage`), not only the operation's own range.

## Measurement

- [ ] PMU cycle and event counting for measurement, as a counter concept of its own (a
      cycle count is not a `time::clock`; research/drivers-13f.md).
- From phase 12k, Items:
  - [ ] 12. FAT and exFAT in runs of sectors. Not on hello-web's path; last for that reason.
    - **Defect**, until 2026-12-23: a file read asked the device for one sector at a time and
      copied it: 64 KiB were 128 requests.
    - **A USB stick on QEMU** (2026-12-23, three runs, a load of 1 on 32 threads): the
      64 KiB take 0.41 to 0.46 ms by one request and 12.8 to 13.6 ms by 128 over xHCI, 0.47
      to 0.48 and 24.4 to 25.0 ms over DWC2. With 4 KiB blocks, 16 requests take 2.1 to
      2.3 ms. These are the device's requests alone, with no file system
      (`kernel_xhci_storage_virt_qemu`, `kernel_usb_storage_raspi3b_qemu`; a real stick
      prints the same line).
    - **Ends with no change if** 64 KiB from QEMU's SD card and NVMe take under twice as
      long as one request of that size. Not met on NVMe (kvm-x86_64, through the old FAT):
      8.1 to 8.4 ms read, 8.3 to 9.0 ms written, against 0.10 to 0.11 ms for one request.
      Met on SD, for a reason of QEMU's own (below), so the change went ahead.
    - **Change:** whole sectors in neighbouring clusters go straight to or from the caller's
      buffer; the cache keeps the ends and the tables. FAT first, then exFAT.
      **Given up:** one path for all data.
    - **Size:** estimated 600 bytes, measured 2.0 KB (x86-64) and 1.0 KB (aarch64) of
      `.text` for a FAT volume type, accepted by the PC's lead (2026-12-23); now 1.5 and 0.7
      KB, since two helpers are compiled once. exFAT takes 2.0 and 1.3 KB; the PC's lead had
      asked to be told above 2.5. The estimate, in this plan, was wrong. Who pays, `.text` in
      bytes of one object file; the cache's fix (below) came first and made FAT smaller:

      | A program that | kvm-x86_64: before, fix, runs | qemu-aarch64: before, fix, runs |
      |---|---|---|
      | uses no FAT | 10,643, 10,643, 10,643 | 11,468, 11,468, 11,468 |
      | reads files | 70,018, 69,473, 70,975 | 65,976, 65,824, 66,540 |
      | reads and writes | 71,377, 70,832, 72,334 | 67,188, 67,036, 67,740 |

      | A program that | kvm-x86_64: fix, runs | qemu-aarch64: fix, runs |
      |---|---|---|
      | uses no exFAT | 10,643, 10,643 | 11,468, 11,468 |
      | reads files | 75,006, 76,321 | 69,952, 70,568 |
      | reads and writes | 78,501, 80,550 | 73,072, 74,388 |

      So a FAT volume is 57 to 62 KB in all. `storage_demo_uefi`, with three FAT
      volume types, grows by 6,144 and 4,096 bytes for both changes together.
    - **Regression guard:** the crash sweeps at every write, the fuzz targets, `fsck`, a
      count of requests, and a case with a dirty cached sector inside a run.
    - [x] FAT reads and writes in runs of sectors (`vtr/block/sector_run.hpp`,
          `fat_run_test`). 64 KiB of a file on QEMU's NVMe, three runs, a load of 2 on 32
          threads: 112 to 138 us written and 83 to 97 us read, one request 104 to 109 us.
          From memory (`fat_bench`): 27.1 to 2.4 us written, 15.0 to 2.4 us read.
    - [x] A cache full of dirty sectors, in FAT and exFAT since their first versions: FAT
          asked for two FAT sectors in turn without end, and exFAT failed a write as corrupt
          before its new size. Found by `fat_fuzz` over the runs, reproduced on the old code
          (`fat_cache_test`, `exfat_cache_test`). The cache keeps the sectors used last
          (`vtr/block/sector_cache.hpp`).
    - [x] exFAT reads and writes in runs of sectors (`exfat_run_test`): a contiguous file
          without a FAT look-up, a read run no further than the valid data, and the gap
          before a write zeroed. From memory (`exfat_bench`), 64 KiB: 20.8 to 1.24 us
          written, 16.3 to 1.03 us read. Not measured on a device.
      - [ ] **exFAT's interop cases have not run over the runs:** `exfat_test` and
            `exfat_check_test` skip them on the PC, which has no exfatprogs. The Linux
            lead's gate runs them.
    - [ ] **SD on QEMU is slower through SDHCI**, not faster. 64 KiB of a file, three rounds
          in one boot each, before and after, in ms:

          | Card | Written | Read |
          |---|---|---|
          | Pi 3B, SDHCI | 13.4 to 16.8, now 18.0 to 20.1 | 12.8 to 14.9, now 17.8 to 18.2 |
          | Pi 3B, SDHOST | 25.4 to 28.3, now 21.4 to 24.9 | 26.1 to 26.6, now 22.1 to 23.2 |
          | virt, SDHCI over PCI | 9.6 to 11.7, now 11.8 to 13.9 | 8.7 to 8.9, now 11.5 to 12.5 |

          The cause, from QEMU's source and not confirmed with a changed QEMU: its card
          copies a block of a single read (CMD17) whole, but hands over a multiple read
          (CMD18) one byte a call (`hw/sd/sd.c`, `sd_read_data`). A real card gains from a
          long transfer, so the change stays; to verify on hardware.
    - [ ] **A request of one sector costs more from memory:** a 512-byte append went from 327
          to 388 ns (`fat_bench`), half for the slot's choice and half for the request's own
          coroutine. Choosing in one pass over the slots takes back 35 ns for 760 bytes
          (x86-64), not taken: a device's request is microseconds.
    - [ ] **A read-only volume** as a compile-time choice, without the code that writes. A
          program that only reads is just 1,359 bytes (x86-64) smaller than one that writes
          too, because `mount`, the cache and `sync` keep the write path.
    - [x] FAT mounts an SD card (`sd_volume_test`): `sd::card` and `sd::high_speed_card` are
          `io::block_device`s, asserted in each. Their requests were tasks, which are no
          awaiters (now `vtr/coro/task_awaiter.hpp`), and no test had asked. The SD numbers
          above went through a wrapper in a scratch image.
      - [x] A card exchanged under a mounted volume is not written to
            (`sd_exchange_test.cpp`, `sd_volume_test`): a lost card is compared by its CID,
            and another card, an unreadable one or none fails every request with
            `not_found` until `init()`. The same card, changed elsewhere and put back, and
            two cards with one CID are not told apart (hazards in `sd`'s README).
      - [x] `usb::msc::disk` ends the use of a medium when a command failed and its sense
            cannot be read. It ended it on a reported change (28h, 2Ah/09h, 3Ah) before.
      - [x] `usb::msc::disk` calls no writes saved that the stick may have forgotten: when a
            reset (29h), a power loss (2Fh/01h) or a deferred error is reported, or the disk
            is started again or detached, after a write that no good flush covered, the next
            flush fails once (decision 0232, item 7; `usb_mass_storage_test`). It repeated
            the flush and reported success before.
      - [ ] **`usb::msc::disk` can miss a changed medium** in a reader. The sequence: the
            medium is exchanged; the next command fails with the unit attention (28h); a bus
            error or a time limit loses that command's status; the reset recovery succeeds;
            the unit has reported the change and carries out the next write, on the new
            medium. Ending the use at every broken command would close it, and would end a
            volume at each bus error, since a medium has no identity to compare.
- From the whole-repository review (placed by the lead, 2026-12-23):
  - [x] exFAT's lookup leaves an entry set at the first entry that shows another name, by
        its length and then its characters, before the sum and the UTF-8 (WR-A9): `stat`
        among 1000 names takes 89 to 123 µs, from 335 to 444. The stored NameHash is not
        used: it would save another 21 to 23% among names of one length, and lose a file
        whose stored hash alone is wrong, which is found today. `exfat_lookup_test`
        compares lookups with a listing over damaged directories.
  - [x] exFAT looks for a free cluster 64 bits of the bitmap at a time (WR-A2): the one
        free cluster of 40,000 in 1.17 µs, from 348. FAT's search stays an entry at a
        time: 1.9 µs a FAT sector, where reading one takes over 60 µs on QEMU's NVMe
        (`libraries/storage/fat/README.md`, "Benchmarks").
        - [ ] The sector cache that exFAT and FAT keep twice, shared and ordered (M): only
              if a write benchmark asks for it.

## Precision-time hardware

Moved from 13k on 2026-12-14 (the owner; the 13f, 13k and 15 boundary in
`plan/rules.md`): GPIO PPS capture and the GEM's TSU are public registers (UG1085, the
RP1 datasheet).

- [ ] 6. Precision-time hardware drivers behind the timestamp-source HAL, against register
      models:
      - GPIO PPS capture on each board;
      - the GEM's PTP timestamps (ZynqMP, and RP1's GEM on the Pi 5).

      Moved from phase 13's "hardware timestamps come in phase 15".

## RP1 against register models (Pi 5)

RP1's peripheral specification is public, so its blocks get models.

- [ ] From 13k's item 16 (**5, RP1:**, moved 2026-12-14; PIO stays in 13k):
      - the GEM behind RP1, with PTP timestamps (item 6): ETH_CFG's TSU registers are in
        the public RP1 datasheet, and the GEM's 1588 registers in UG1085;
      - RP1's two USB controllers, DWC3 v3.30b in host mode. The DWC3 path runs first on
        QEMU `xlnx-zcu102`, whose DWC3 with xHCI sits at 0xfe200000. vtr's zcu102 tree
        gains its USB node for that;

- [x] RP1 endpoint layer, against a simulated RP1 on the simulated PCIe bus... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] RP1's RESETS block: no public register description; blocks reset through
            their own drivers, the chip through the secondary bus reset.
      - [ ] The clock generators' parent tables and frequency counter (not public): a
            block's rate comes from the chip's table, which the composition corrects.
      - [ ] `platform::pci_dma` offering RP1's translating, non-coherent DMA domain, for
            RP1's own DMA and USB to reach host memory; the BCM2712 MIP as the lines is
            13k item 15.
      - [ ] The adversarial review.
- [x] RP1 GPIO, pin mux and pads. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] GPIO banks 1 and 2: "reserved for internal use" (3.1), not driven.
      - [ ] Filtered and debounced interrupts (F_M counts IO_BANK0 ticks: needs the TICKS
            block, 3.8).
      - [ ] The adversarial review.
      - [x] The `level_input` concept (a one-shot wait for a level, its interrupt on only
            while waiting; `vtr/gpio/level.hpp`): RP1's `wait_level`, the simulated bank
            and the BCM2835's GPHEN and GPLEN (`gpio_bank`'s `Levels`), with four cases in
            the GPIO contract suite. Decision 0088's amendment for it is proposed. The
            BCM2835 refuses edges and a level wait on one pin at once (one GPEDS bit for
            both).
      - [x] BCM2835: an edge between the write that clears GPEDS and GPLEV's read is
            reported once. The poll reported it, and so did the next (found while adding
            level waits).
            - [ ] An edge just before `arm`'s detectors are on goes unseen and makes the
                  next one read as `both` (README, "Known hazards").
      - [x] An edge between STATUS's read and IRQRESET is delivered: STATUS is read again
            after IRQRESET, only when it lacked a kind the pin is armed for (one more PCIe
            read an edge on a pin armed for both, none on a pin armed for one). RIO_IN,
            which this item proposed, cannot tell an edge before IRQRESET from one after
            it, and would have reported the second one twice. An even number of edges
            within the window stays unseen (README, "Known hazards").
- [x] RP1 DesignWare SSI (SPI) and DesignWare I²C. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [x] DMA for SSI: landed with the RP1 DMA item (`ssi_dma.hpp`).
      - [ ] DMA for I²C (IC_DMA_CR, IC_DMA_TDLR, IC_DMA_RDLR and the model's handshakes).
      - [ ] `rp2350`'s synchronous `i2c_master` ported onto `designware::i2c_controller`
            (its poll-count bounds stay until then).
      - [x] The two copies of the submission... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [x] CTRLR0's SSTE (bit 24) is named and written 0, and the model has an
            SSTE-at-reset option with a test. The bit was written 0 before too (CTRLR0 is
            written whole for each transfer, never modified), so no transfer was wrong.
            SSTE is on the README's "To verify on hardware" list.
      - [x] `rp1::spi_block` refuses a `native_selects` count above the instance's
            (`invalid_argument` at start, before any access) rather than capping it.
      - [ ] The adversarial review.
- [x] RP1 PWM, I²S, clock outputs, and the ADC with its temperature sensor. (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] PWM's other modes (leading edge, phase-correct, PDM, PPM, the serialisers), the
            duty FIFO and its DMA, BIND and COMMON_RANGE, the sigma-delta modulator, PHASE
            offsets between channels.
      - [ ] GPCLK as an input (frequency counting).
      - [ ] The ADC's RROBIN and DMA, and the temperature sensor's calibration.
      - [ ] I²S DMA; the left-justified, right-justified and DSP formats; channels 1 to 3
            (TDM over more data lines); WLEN 12 and 20; SCLKG clock gating.
      - [ ] The adversarial review.
- [x] RP1 DMA controller.... (done: plan/done/phase-13f-peripheral-drivers.md)
      - [ ] I²S DMA: designware's I²S controller uses TFCR as its probe of what has left
            the FIFO, and DMA's handshake reads the same threshold; it needs per-block
            progress from the channel (written-back items while running) and a completion
            rule for DMA writes. The DREQ numbers are in `rp1/dma.hpp`. The design (from the
            self-review): a parallel DMA path with a fixed TFCR watermark while the chain
            runs, progress read from the chain, then a bounded wait at TFCR 0 for the last
            frames; about the size of the SSI DMA part.
      - [ ] Host memory: `platform::pci_dma`'s translating, non-coherent domain (13k item
            15), then `dma_block` over it as well as the SRAM.
      - [ ] One DMA engine concept shared by `bcm2835::dma` and `designware::axi_dmac`
            (the queues are mirrored in shape), with a contract suite: a `dma_engine`
            concept in `libraries/platform` beside `machine::dma_domain`, and a
            `dma_queue<Engine, Clock, Depth>` holding the lease queue, time bound,
            completion and quarantine. Both have the quarantine already (`wedged()`;
            `bcm2835_dma_test`'s "wedged" cases), so what is left is the shared concept,
            queue and suite.
      - [ ] The adversarial review.

## RP2350

- [ ] RP2350 Xh3irq (the Hazard3 cores' external interrupt controller: `meiea`, `meipa`,
      `meifa`, `meinext`, `meicontext` CSRs) in `hal/riscv`, behind a CSR accessor a host
      model implements, as the PLIC's lines are on QEMU (moved from phase 9 by Claude
      under the delegation, 2026-12-10: QEMU does not model it).
- [ ] The RP2350 TRNG against a register model, as the constrained profile's entropy
      source (moved from phase 10's entropy item on 2026-12-13). The constrained
      profiles have no TRNG under QEMU (the AN505 has none; Hazard3 has no Zkr), so
      until this lands their compositions have no hardware entropy source.

Exit criteria (M8, with phase 13b's): every driver in this phase and in 13b passes its
contract suite against QEMU or its model, and the bring-up phases' (15 to 15h) remaining
items are only those that need a board.

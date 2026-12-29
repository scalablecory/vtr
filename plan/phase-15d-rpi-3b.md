# Phase 15d: Raspberry Pi 3B bring-up

*Milestone numbers below are the ones before 2026-12-28:
[old and new](done/README.md#the-milestones-old-numbers).*

Hardware bring-up on the Raspberry Pi 3B, by phase 15's method (its introduction: the
bring-up image turns the subsystems on in order, the contract suites run on the board as
the third backend, each README's "To verify on hardware" list is walked, and what the
board shows is fixed in the model first, then the driver). It writes no new drivers or
features: the code is 13b's, 13f's and 13k's (M8). It needs the owner's board. Split
from phase 15 on 2026-12-17, one phase per hardware target; the items moved word for
word, phase 15's every-board items became one item each per target, and its lists that
named several boards were split by board, each line kept.

The Raspberry Pi boards go by dependency depth: 3B (M13), then Zero 2 W (M14), 4B (M15)
and 5 (M16). The 3B is the first Arm board, so the checks any Arm board can answer are
here.

## Items

- [ ] The bring-up image on the 3B, to its last step. The results go in
      `design/hardware/`, with each difference from the emulated machine explained. Each
      run is recorded with `tools/boards.py record`.
- [ ] The compositions and contract suites on the 3B, and the DMA, cache-coherency,
      interrupt and reset tests (13k item 3) run on it.
- [ ] Cycle and latency costs on the 3B, with 13k item 4's harness (phase 15's list).
- [ ] Entry from the real firmware on the 3B (13k item 9): the exception level actually
      handed over.
- [ ] Verify what emulation could not show (moved from 13b on 2026-12-13), on the 3B:
      - PL011 DMA (13f's item 5, from 13k);
      - P13BS-7: whether the LAN9514 sends its RX zero-length packet (decision 0081);
      - the BCM2837's raw OTP registers, with 13k item 23's probe;
      - DWC2, SD and LAN95xx on a board, with an independent check of the LAN95xx model;
      - the Pi 3B and Zero 2 W compositions' link flap and recovery after a USB loss
        (P13BU-11), which so far ran only in the twins;
      - the 3B's LAN9514 build booted;
      - I²C with SDA held low, and with SCL held low: that GPLEV shows the level of a pin
        that is routed to the BSC, that both lines are high at most one clock after DONE,
        and that the driver answers `bus_stuck` (decision 0243, item 15;
        `libraries/platform/i2c/examples/i2c_pi.cpp` with `on_qemu` false);
      - the coherent-memory test (`kernel_coherence_*_qemu`) under weak ordering, which
        TCG does not show.
- [ ] The 13b review's findings only a board can show, on the 3B
      (`plan/reviews/2026-12-11-p13b-devices.md`; fixed per the manuals already):
      - P13B-5: the BCM2836 doorbell's clear ordered by a DSB (two cores ringing each
        other, no lost wakeup in a soak);
      - P13B-8: whether the BCM2835 shortcut interrupts also set basic-pending bits 8/9
        (Pi 3);
      - P13B-3: memory reservations from the boards' firmware (the Pi's framebuffer and
        CMA).
- [ ] The NEON head scans (`http`) and checksum (`ip`) on an Arm board: their agreement
      tests and benchmarks, which so far ran only under qemu-user (M3 review M3N-12).
- [ ] SD on real cards. (Split from phase 15's "SPI NOR flash on a real part (13f's
      driver), and SD on real cards"; SPI NOR is 15b's.)
- [ ] Wi-Fi and Bluetooth on the 3B: 13k items 19 and 20, on its chip revision.
- [ ] Multimedia on the 3B (optional, last): 13k item 21's drivers.
- From phase 15, Raspberry Pi:
  - [ ] **3B:** `rpi-3b` with the LAN9514 hub and Ethernet, in place of QEMU's CDC-ECM;
        the BCM peripherals checked against their models.
- [ ] AArch64 saves all 32 vector registers on each interrupt (WR-H7, S; from the
      whole-repository review, placed by the lead 2026-12-23): 816 bytes a frame
      (`hal/aarch64/src/vectors.cpp`). QEMU does not show the time; measure the entry on
      the 3B, the first Arm board, and save the vector registers only where a handler
      can use them if the cost shows.
- From phase 25, Raspberry Pi (from phase 13k):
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
- From phase 25, SDHOST, the BCM2835's other SD controller, by programmed I/O (hal/bcm2835's sdhost.hpp, decision 0080):
  - [ ] Untested: SDHOST on a board. Its README's "To verify on hardware" has the
        list, a full FIFO first.
  - [ ] What only a board settles (the README's "To verify on hardware"): what an empty
        slot reports, and whether BUSY_IRPT comes for a CMD12 after a write whose card is
        no longer busy.
- From phase 13f, SDMA and ADMA2 in hal/sdhci:
  - [ ] On a board: "Known hazards" in `hal/sdhci/README.md` has what to verify, and
        the processor time of a request by DMA against programmed I/O is not measured.
- From phase 25, SD speed modes above default speed (CMD6 switch, high speed; UHS where a model can stand for the signalling), and an sdhci-pci composition on q35 or virt:
  - [ ] High speed on a board: whether the Pi 3B's block wants High Speed Enable
        (`hal/sdhci/README.md`, "Known hazards").
- From phase 20, any-drive (guide):
  - [ ] No real card, slot or stick was tried.
- From phase 20, fat (guide): write a text at the end of a file, or replace a file safely, in one line each, on a volume that needs nothing but its card:
  - [ ] A drive was not run on a real card or a stick.
- From phase 25, On a Raspberry Pi 1 to 3 the DWC2 waits for its writes to memory before a transfer counts as done:
  - [ ] Not seen on a board: QEMU ignores these bits. Phase 15's first Pi runs the USB
        demos with it.
- From phase 25, lan95xx (guide):
  - [ ] To check in the manual, or on a real Pi: MAC_CR.RCVOWN in half duplex (is it
        wanted set, so that the chip does not hear itself?), LED_GPIO_CFG (never
        written: do the socket's lamps work?), and HW_CFG.RXDOFF, which the driver
        expects to be 0 after a reset.
- From phase 25, The board, the card slot and the USB port, on a simulated Pi and on QEMU's (raspberry_pi_board_test, raspberry_pi_card_slot_test, raspberry_pi_usb_port_test, kernel_guides_desk_qemu):
  - [ ] Nothing of it has run on a real Pi: the interrupts, the firmware's answers and
        split transactions for a slow keyboard behind the 3B's own hub (QEMU's hub is
        full speed, and makes none).
- From phase 18, Hardware and console (from phase 12h):
  - [ ] On AArch64 the paced console's wait on a stalled UART is shown by the
        PL011 model only (`arm_test`'s `put_some` case): QEMU's PL011 blocks
        the CPU's thread in its write (hw/char/pl011.c), so no QEMU run can
        show it; phase 15's hardware can.
- From phase 13f, A console whose peer stops reading does not stop the image, on the PL011, the Cadence UART, the BCM2835 mini UART, the CMSDK UART and the NS16550:
  - [ ] Untested: the wait on a PL011 or a mini UART that takes nothing. QEMU's models
        hold the CPU in the write, so only a board can show it (a PL011 with CTS flow
        control held off, a clock switched off).
- From phase 25, DWC2 split transactions, control, bulk and interrupt:
  - [ ] Only the register model has run them: QEMU's DWC2 ignores HCSPLT and its hub is
        full speed. To verify on hardware (phase 15, a Pi 3B): a keyboard and a
        full-speed network adapter behind the LAN9514's hub; which halt reasons the
        core gives for each step; that it takes a status IN of a whole packet; the
        `late` and `abandoned` counts under load; a low-speed device behind a
        full-speed hub on the root port (PRE). The steps are 13k's check sheet.
- From phase 13f, Mass storage as an io::block_device over any controller (decision 0232):
  - [ ] A real stick. The check sheet in 13k has the row
        (`kernel_usb_storage_demo`).
- From phase 25, cprman.hpp (decision 0092):
  - [ ] The watchdog's tick, and whether a stop clears its count, checked on
        silicon (phase 15).
  - [ ] `rng::read()` right after `init()` may end at its bound while the block
        discards its first samples; `random::hardware_source` tries again. How
        long the warm-up takes has no source (Linux writes the same count and
        waits without a bound): on a board, measure the time from `init()` until
        the status register shows a word, and set `rng_max_polls` from it.
- From phase 25, dma.hpp (decision 0094):
  - [ ] The model's readings (DEBUG.LITE on channels 7 to 14,
        WAITING_FOR_OUTSTANDING_WRITES on a pause, the interrupt of an engine
        error, and what decision 0215 lists) checked on silicon (phase 15).
- From phase 25, BSC I²C, SPI0 and AUX SPI (decision 0094, hal/bcm2835):
  - [ ] A transfer that is waited for by its interrupt, on silicon (phase 15):
        QEMU ends each one inside the register access that starts it, so SPI0's
        interrupts are never turned on there, and it has no AUX SPI.
  - [ ] The models' readings of the manual (decision 0094: DLEN counting a byte
        at load, a NACK dropping a queued START, DONE write-1-to-clear, the
        chip selects' half-clock lead and lag; decision 0215: TXW with a
        segment's bytes all queued, the time left to queue a repeated START)
        checked on silicon (phase 15).
  - [ ] Two suspicions of the review that only a board settles (decision 0215,
        "To verify on hardware"): C = CLEAR without I2CEN after an error may
        leave a START queued (Linux writes the same; no source shows a better
        order), and a START written as the STOP ends may show DONE without TA,
        which reads as `fault` (no source; the model's STOP takes no time).
- From phase 25, PCM/I²S (decision 0216):
  - [ ] The model's readings (the FIFO's depth, clearing the error flags while
        the block runs, TXSYNC and RXSYNC) checked on silicon (phase 15).
- From phase 25, PWM (decision 0216):
  - [ ] When RNG and DAT take effect, a stopped channel's level with POLA set,
        and the spacing of writes checked on silicon (phase 15).
- From phase 25, 5. PL011 DMA through the BCM DMA engine (decision 0215):
  - [ ] The PL011's requests as the engine takes them (one word each, on UART0's DREQ
        12 and 14) checked on silicon (phase 15).
- From phase 25, A program with keyboards or scanners alone needs one object:
  - [ ] No real scanner has been used with it.
- From phase 25, A device in any socket, directly or behind hubs, comes to the program by itself (usb::sockets), and a stick in any of them is one block device (usb::stick), over xhci and dwc2 alike (usb_sockets_test, xhci_sockets_test, dwc2_sockets_test):
  - [ ] No real hub, keyboard or stick has been used with them. On QEMU
        `usb::sockets` runs with a keyboard and a stick behind a hub
        (`kernel_guides_desk_qemu`, `kernel_guides_note_qemu`). No hub of USB 3 was
        tried but the model's.
- From phase 25, watchdog_start takes a duration, never fires before it, and pi::watchdog has it without an address (decision 0273, raspberry_pi_watchdog_test):
  - [ ] QEMU's Pi starts again at once when it is started, so no image has tried it.
- From phase 25, pi::network_socket network(usb, board, time, buffers), in raspberry-pi, is the card, the path and the keeper in one:
  - [ ] No chip has run it. On QEMU's Pi it drives a CDC-ECM adapter
        (`kernel_guides_library_qemu`), which says nothing about `lan95xx`.
- From phase 25, A device's program in a screenful (decision 0273):
  - [ ] It has run in QEMU and on models only. The record lists what a real Pi has
        to answer.

## The owner's part

Items that need the owner, moved here from phase 15's "The owner's items" on
2026-12-17. As with the hardware, only the part that needs the owner moved.

- From phase 15, The owner's items:

# Phase 25: The Raspberry Pi 3B on QEMU and models: what is done

Moved word for word from [the open file](../phase-25-pi-3b-emulated.md).

## BCM2837 on QEMU `raspi3b` (from phase 13f)

- Under "framebuffer.hpp (decision 0092)":
  - [x] The adversarial review. BSF-08: a framebuffer whose message has another tag
        unanswered is given back. One not aligned as asked is refused, and the
        mailbox is waited for as long as Linux waits (1 s).
    - [x] A request waits at most 1 s in all, by the caller's clock, for an earlier
          late answer, room to send and its own answer; each had a bound of its
          own. (The PC's pi batch, 2026-12-23.)
- Under "BCM SPI, AUX SPI, BSC I²C, PCM and I²S, PWM and GPCLK":
  - [x] PCM/I²S (decision 0216): `pcm.hpp`, one port of one or two channels in all
        five formats, controller or target, its FIFOs served by `poll()`; the `i2s`
        contract suite and 22 more cases over a register model
        (`bcm2835_pcm_test`). QEMU has no PCM block.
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
- [x] 5. PL011 DMA through the BCM DMA engine (decision 0215): `pl011_dma.hpp`, a device
      under `arm::pl011::port`, against register models of the engine and the UART; the
      byte stream contract over two ports, and writes that do not land
      (`bcm2835_pl011_dma_test`, 20 cases). QEMU wires no DMA to its PL011.
      - [x] The adversarial review (BDG, the review of 2026-12-23): no fault in its lap,
            sleep and settle logic.

## Measurements that need no board (from phase 13k)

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

## Raspberry Pi (from phase 13k)

- Under "usb (guide): from a port to a keyboard in one call":
  - [x] A program with keyboards or scanners alone needs one object:
        `usb::any_keyboard` and `usb::any_scanner`, whose `read_line()` gives whole
        lines and says when one was lost (decision 0273; `usb_any_keyboard_test`,
        `usb_any_scanner_test`, `usb_scanner_runs`). `usb::sockets` runs a taker that
        has work of its own (`runs_in_sockets`).
  - [x] A device in any socket, directly or behind hubs, comes to the program by itself
        (`usb::sockets`), and a stick in any of them is one block device (`usb::stick`),
        over `xhci` and `dwc2` alike (`usb_sockets_test`, `xhci_sockets_test`,
        `dwc2_sockets_test`).
  - [x] On a Raspberry Pi 1 to 3 the DWC2 waits for its writes to memory before a transfer
        counts as done. The BCM2835 ARM Peripherals manual (15.2, USB_GAHBCFG) gives bit 4 as
        "Wait for all outstanding AXI writes to complete before signalling (internally)
        that DMA is done", and bits 2:1 as an inverted burst length; the driver wrote
        Synopsys's burst type there, which left the wait off and made bursts of 1.
- Under "sdhci (guide)":
  - [x] `pi::card_slot slot(board)`, in the new component `raspberry-pi`, has the
        address, the pins, the clock and this chip's wait between two writes
        (decision 0246, item 16; `raspberry_pi_card_slot_test`,
        `kernel_guides_sd_qemu`).
- Under "dwc2 (guide)":
  - [x] `dwc2_root_watch_test` takes 1.5 s on linux-gcc, not 18.2, and 4.8 s at `-O0`
        (the standalone build took 93 to over 120 s); `dwc2_next_port_test` 1.0 s, not
        8.3, and 4.4 s. A bed ends with its `run()`s. While nothing moves a turn is up
        to a millisecond, not a microframe, as on the other controllers' beds; that
        was the larger part. The time without frames now begins at every turn, not at
        every seventh. What an early end does not see, a watcher that acts after its
        `run()`, has a case of its own ("after a run that ended"), which the old end
        did not check: it let the time go by and looked at nothing.
- Under "lan95xx (guide)":
  - [x] `pi::network_socket network(usb, board, time, buffers)`, in `raspberry-pi`, is
        the card, the path and the keeper in one: a taker of `usb::sockets`, beside
        keyboards and sticks, that asks the firmware for its address and starts the chip
        again (decision 0246, item 18; `raspberry_pi_network_socket_test`). The guide's
        examples use it.
- Under "raspberry-pi (guide), new with decision 0246":
  - [x] `pi::network_socket`, step 7 of the record: the network and the keyboards of a 3B
        on one hub, on the simulated Pi with the chip's model and on QEMU's with a
        CDC-ECM adapter (`raspberry_pi_network_socket_test`,
        `kernel_guides_library_qemu`: a DHCP address and two web requests).
  - [x] A device's program in a screenful (decision 0273): `pi::computer` has the loop
        and its parts' interrupts, and with a screen, a barcode scanner, the box's
        heat, a serial port and a watchdog no program names an address or an interrupt
        (`raspberry_pi_parcels_test`, `raspberry_pi_scale_test`,
        `kernel_parcel_counter_qemu`, `kernel_scale_display_qemu`).
- Under "A paint can cost a scan":
  - [x] A read whose second half came late is in doubt, and the next packet's data PID
        settles it (`usb::pipe::in_doubt`, decision 0277; `dwc2_doubt_test`,
        `raspberry_pi_parcels_test`). A poll that is lost while nobody scans costs no
        scan any more.
  - [x] After a scan whose Enter was lost, the same code scanned once more is taken:
        two readings that agree (decision 0277, item 7; `usb_any_scanner_test`,
        `raspberry_pi_parcels_test`). A scanner's speed does not do: one that pauses
        in a code would pass half a number.
  - [x] SDHOST, the BCM2835's other SD controller, by programmed I/O (`hal/bcm2835`'s
        `sdhost.hpp`, decision 0080): `bcm2835_sdhost_test` over a register model, and the
        card read, checked and written on QEMU (`rpi_3b_sdhost_qemu`) and in the twin. The web
        application's card stays on the Arasan SDHCI.
        - [x] The adversarial review. BSF-01: a data command succeeds only if its response
              says `tran` (`sd::card`, every host), since an empty slot may answer with
              zeros. OUT_OF_RANGE after the card's last block is no failure, and the data
              flag no longer keeps an idle `poll()` busy.
        - [x] SDHOST asks for no end of busy after CMD7 and after a read's CMD12: Linux sends
              both as R1 to this block, and nothing says that BUSY_IRPT comes for a card that
              does not go busy.
  - [x] DWC2 split transactions, control, bulk and interrupt: a full- or low-speed device
        behind a high-speed hub. An option of the driver, `dwc2::host<dwc2::splits<Bus>,
        Dma>` (`hal/dwc2`, `splits.hpp`, decision 0231, auto-accepted), `dwc2_split_test`.
        - [x] A packet given up is dropped from the hub's buffer by Clear_TT_Buffer, which the
              driver sends after the transfer completed (decision 0231, item 6a).
        - [x] Interrupt packets behind one hub do not collide: a start split waits until the
              hub can end the packet in time (item 4).
  - [x] The USB hub's status-change endpoint read, for hot-plug on any port:
        `usb::hub_watcher` (decision 0070 item 6), with polling as its fall-back; run on the
        model and on QEMU, over xHCI (`kernel_xhci_hotplug_virt_qemu`) and over the DWC2
        (`kernel_usb_hotplug_raspi3b_qemu`).

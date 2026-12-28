# raspberry-pi

Status: experimental (0.1.0). Decisions 0246 and 0273. It has run in QEMU and on models,
on no real Pi.

Names: target `vtr::raspberry-pi`, include `<vtr/raspberry_pi/...>`, namespace `vtr::raspberry_pi`.

New here? [USAGE.md](USAGE.md) makes a parcel counter of a Raspberry Pi 3, with a barcode
scanner and a screen, and goes on to a card, the network and a scale.

A Raspberry Pi's parts as objects that start with one call, for a program that has the Pi
to itself. Each is made of a chip driver ([sdhci](../sdhci/README.md),
[dwc2](../dwc2/README.md), [lan95xx](../lan95xx/README.md)) and of what only the whole
board knows: where its registers are, how its devices see the memory, what its firmware
has to switch on, which pins go where, and which workaround this chip needs. It has no
start-up code and no interrupt handler: those are the platform's.

- The computer, for who writes a device's program: the board, the timers, the interrupts
  of its parts and the loop. It asks the firmware for the heat and the power supply
  without holding the program up.
- The screen at the HDMI socket, as pixels or as a page of text.
- The serial port at the header: whole lines, texts to a printer, and a scale that is
  asked, by `serial-port`.
- The watchdog, which starts the Pi again when the program hangs.
- The board, for who has a loop of their own: checked with the firmware before anything is
  touched, refused by its name when its chip is another one. The firmware's other answers
  (temperature, network address) through the same connection.
- The card slot: an `sd::high_speed_host` for `sd::card`.
- The USB port: a `usb::host_controller` with split transactions, for `usb::sockets` and
  its takers.
- The network socket: an `io::packet_device` that is such a taker, beside keyboards and
  sticks. Behind it is the chip of a 3B, or a USB adapter with CDC-ECM. It starts the chip
  when it comes, and again when it fails.
- A start is whole or not at all, says in words why it failed, and may be tried again.
- The slot and the port sleep between interrupts, and answer late, but do answer, when the
  interrupt never comes.
- A simulated Pi, whose board stands where the real one does.

API: `vtr/raspberry_pi/computer.hpp` (`computer`, `start_up`),
`vtr/raspberry_pi/text_screen.hpp` (`text_screen`), `vtr/raspberry_pi/screen.hpp`
(`screen`), `vtr/raspberry_pi/serial_port.hpp` (`serial_port`),
`vtr/raspberry_pi/watchdog.hpp` (`watchdog`),
`vtr/raspberry_pi/board.hpp` (`board`, `pi3`, `usb_interrupt`, `card_interrupt`),
`vtr/raspberry_pi/card_slot.hpp` (`card_slot`), `vtr/raspberry_pi/usb_port.hpp`
(`usb_port`), `vtr/raspberry_pi/network_socket.hpp` (`network_socket`, `own_chip`,
`ecm_adapter`), and for tests `vtr/raspberry_pi/testing/sim_pi.hpp` (`sim_pi`).

```cpp
static pi::computer<platform::raspberry_pi_start_up> computer;
static pi::usb_port usb(computer);
usb.start();
computer.run(work(computer, usb));
```

Examples: `examples/parcel_counter.hpp` and `examples/scale_display.hpp`, each on the
simulated Pi and as an image that a test boots on QEMU's; `examples/parcel_scale.hpp`, a
scale that is asked, on the simulated Pi. With a `board` and a loop of the
program's: `examples/raspberry_pi_first.cpp` on the simulated Pi, and
`examples/raspberry_pi_desk.cpp`, the same program on a board, which a test boots on
QEMU's. `examples/raspberry_pi_library.cpp` and `examples/raspberry_pi_library_pi.cpp` are
such a pair with a keyboard and the network: an address by DHCP, and web requests.

Standards: Broadcom's BCM2835 ARM Peripherals (the BCM2837's blocks are the same, at
other addresses), and the Raspberry Pi firmware's property interface.

Untrusted input: none of its own; what a card, a USB device or the network chip says is read by `sd`, `usb` and `lan95xx`, which are fuzzed.
Footprint gate: `raspberry-pi_footprint`.

## Files

- `include/vtr/raspberry_pi/board.hpp`: `model`, `pi3`, the interrupts and register
  blocks, `board`, `mapped_chip`, the errors of the firmware and of another board. Bodies
  in `include/vtr/raspberry_pi/detail/board_impl.hpp`.
- `include/vtr/raspberry_pi/computer.hpp`: `computer`, `start_up`, the answers `heat` and
  `supply`. Bodies in `include/vtr/raspberry_pi/detail/computer_impl.hpp`.
- `include/vtr/raspberry_pi/seat.hpp`: a part's place in the computer's loop.
- `include/vtr/raspberry_pi/screen.hpp`: `screen`, a picture at the HDMI socket. Bodies in
  `include/vtr/raspberry_pi/detail/screen_impl.hpp`.
- `include/vtr/raspberry_pi/text_screen.hpp`: `text_screen`, a page of text on it.
- `include/vtr/raspberry_pi/card_slot.hpp`: `card_slot`, `slot_error`. Bodies in
  `include/vtr/raspberry_pi/detail/card_slot_impl.hpp`.
- `include/vtr/raspberry_pi/serial_port.hpp`: `serial_port`, `serial_error`. Bodies in
  `include/vtr/raspberry_pi/detail/serial_port_impl.hpp`.
- `include/vtr/raspberry_pi/usb_port.hpp`: `usb_port`. Bodies in
  `include/vtr/raspberry_pi/detail/usb_port_impl.hpp`.
- `include/vtr/raspberry_pi/network_socket.hpp`: `network_socket`, `own_chip`,
  `ecm_adapter`, `network_socket_stats`. Bodies in
  `include/vtr/raspberry_pi/detail/network_socket_impl.hpp`.
- `include/vtr/raspberry_pi/watchdog.hpp`: `watchdog`, `watchdog_max`, `watchdog_error`.
- `include/vtr/raspberry_pi/testing/sim_pi.hpp`: the simulated Pi, made of the models of
  `bcm2835`, `sdhci`, `sd` and `dwc2`, with the interrupt lines between them and the
  program, and the faults.
- `tests/bench.hpp`: a simulated Pi with a program's loop on it.

## Ownership, interrupts, allocation

The board or computer outlives its parts, and a part outlives what uses it. The devices
write into it (the firmware's answers) and into `usb_port` (the transfers) by themselves,
so both are `static`. To destroy a `computer` while the firmware owes it an answer panics.
`network_socket` is in memory that the controller writes into, too. Of the parts only
`network_socket` has coroutines. The rest allocates nothing; a question to the firmware is
64 bytes in the frame that awaits it. `start()` holds the core while the firmware answers,
about a millisecond for each question, and at most a second.

`network_socket` outlives the `usb::sockets` that it is given to. While nothing happens
`run()` has six frames from the default pool, of 944 bytes together with Clang 20 on
x86-64 and 1,240 with GCC 14. A start adds up to 4.4 and 2.7 KB. The driver keeps one
buffer of the pool while the chip runs, and a start borrows one more. A frame that is
refused is one start that failed. Sending and receiving allocate nothing, and own their
buffers as [lan95xx](../lan95xx/README.md) and
[usb](../../libraries/platform/usb/README.md) say. `sockets.run()` awaits it, in one frame
more. To end, stop that, wait for it, and shut the port down.

Every device of this chip holds its interrupt until it was served. The platform's handler
shuts the line, and the `computer` opens it again after it polled the part. With a `board`
that is `exec::on_line`'s. `next_deadline()` has the loop look at a part every 100 ms
while something runs, and at the card slot every millisecond while a card is busy, since
the end of that raises no interrupt. With nothing running the processor sleeps as long as
it likes.

A shutdown, or the destructor, ends every request and transfer with `closed`. After it the
device touches no memory.

### Errors

`start()` throws, and then holds nothing and can be called again:

| What happened | Kind | Code |
| --- | --- | --- |
| the firmware does not answer | `io_failure` | `timed_out` |
| its answer makes no sense | `io_failure` | `io_failure` |
| the board has another chip, or the firmware does not know the question | `invalid_argument` | `unsupported` |
| the slot's controller has no clock, or no 3.3 V | `invalid_argument` | `unsupported` |
| a controller does not come out of its reset | `io_failure` | `timed_out` |
| no USB controller answers | `io_failure` | `not_connected` |
| the start-up cannot map or bind something (`start_up_error`) | `invalid_argument` | `unsupported` |
| a baud rate that the serial port cannot have (`serial_error`) | `invalid_argument` | `unsupported` |
| a time that the watchdog cannot count (`watchdog_error`) | `invalid_argument` | `invalid_argument` |

A question to the firmware does not throw: its answer is `known()` or not, within two
seconds. Lines of the serial port that are dropped are counted (`stats()`). What its
`write()` and `ask()` throw is in [`serial-port`'s
README](../../libraries/platform/serial-port/README.md#errors).

`what()` says which. A refusal of the firmware to switch USB on is an error only when the
controller then does not answer: some firmwares say so of one that is on. An empty slot
and an empty socket are no errors of a start: `sd::card::init` says `not_connected`, and
`usb::sockets` tells of nobody.

`network_socket::start()` throws the rows about the firmware and the board. The chip's own
trouble is no throw: `last_failure()` has the last one, and `run()` goes on trying.
`receive()` and `try_transmit()` throw `io_failure` while there is no chip
(`not_connected`; `io_failure` between the pull and the hub's word), and what the driver
throws. A full send queue is a value, `no_buffer_space`.

## Limits and frames

- One board and one part of each kind in a program.
- `network_socket`: one chip or adapter at a time. It looks every 100 ms whether to start
  one, a second after a start that failed. After three in a row the socket on the hub is
  reset, unless it was for want of memory or of an address. An adapter with another
  address than the first one is left alone.
- A `computer` binds up to 8 interrupts (`most_lines`): each part has one, and the
  firmware's answers. A part more does not start.
- Sizes on 64 bits (GCC): `usb_port` 36 KB, for the transfers; `text_screen<640, 360>`
  4,032 bytes with its page; `computer` 1,664; `serial_port` 512.
- The board's registers are at the same place on the Raspberry Pi 3 A+, B and B+, the Zero
  2 W, the Compute Module 3 and the 2B from version 1.2 on. `pi3` stands for them all.

## Known hazards

- **A second board.** Two connections to the firmware can take each other's late answers.
  Nothing refuses a second `board`: a program has one.
- **An object that ends too early.** The destructor stops the device, but an exception or
  a jump past it leaves a device that writes into memory which somebody else has by then.
  Make the board and the USB port `static`.
- **On a 3B a slow scanner can lose a digit while the program paints.** The scan is told
  as a bad one, and never as a wrong number: whoever scans is asked to do it again. A
  paint while nobody scans costs nothing.

## Not supported

- A second serial port: the header has one, so a scale and a label printer do not go
  together.
- Flow control at the serial port: a printer that says "wait" is not heard.
- After a crash the Pi switches off, and nothing starts it again. The watchdog starts one
  that hangs.
- The Raspberry Pi 1, the first 2B, the Zero and the Zero W (32-bit chips), and the 4 and
  5, whose devices are elsewhere: `start()` refuses them by name.
- The network chip of a 3B+, a LAN7800.
- The radio on the slot's controller, and a card on the chip's other one
  (`bcm2835::sdhost`).
- A keyboard behind a high-speed hub while the USB interrupt never fires: its transfers
  need an answer within a millisecond, and are tried again for good.

## Verification

- `raspberry_pi_board_test`: 7 cases: the addresses, each board's number, a refusal by
  name, a firmware that is silent, wrong or damaged, and the caches.
- `raspberry_pi_computer_test`: 18 cases: the firmware's answers by interrupt and without,
  at each moment around the limit, its silence, its refusals and its return, the parts'
  places, and the destructor.
- `raspberry_pi_screen_test`: 7 cases: a picture and a page of text, the firmware's order
  of colors and length of a line, and each way in which there is none.
- `raspberry_pi_random_scans_test`: 3 cases: random codes over a bus that is harmed at
  random: no number is read that nobody scanned, and few are asked for again.
- `raspberry_pi_parcels_test`: 11 cases: the example's screen over a silence, and with
  each split transaction of a scan lost in turn, at four distances between two parcels; a
  parcel that is scanned again counts once; a scanner that cannot be read is told of.
  `kernel_parcel_counter_qemu` boots it on QEMU's Raspberry Pi 3B, types codes and reads
  the screen.
- `raspberry_pi_card_slot_test`: 9 cases on the simulated Pi: a card met, written and
  read; the interrupt, a dead line, a busy card; no card, one pulled out, a start that
  fails half way, a shutdown.
- `raspberry_pi_serial_port_test`: 14 cases: lines by the interrupt and without it, the
  pins, damage and loss, lines cut by the start, the cable or a stop, at four baud rates,
  starts that fail, a shutdown, when it asks to be looked at, a text that goes out while
  the loop goes on, a scale that is asked, and each way in which a write ends early.
- `raspberry_pi_scale_test`: 5 cases: the scale's display while the cable is out between
  two lines, twice, or plugged in later, a weight below zero, lines that are none, and
  control characters from the wire.
  `kernel_scale_display_qemu` boots it on QEMU's Raspberry Pi 3B, and reads that a weight
  goes when the scale is silent.
- `raspberry_pi_watchdog_test`: 5 cases: a loop that stands still, one that goes round, a
  stop, times that it cannot count, another board.
- `raspberry_pi_usb_port_test`: 8 cases: a slow keyboard and a stick behind the hub, a
  dead line, nobody plugged in, the hub pulled out and back, a shutdown, no power, a
  controller that does not start.
- `raspberry_pi_network_socket_test`: 17 cases: frames both ways beside a keyboard on one
  interrupt, a dead line, a start that breaks at each request, a socket that is reset, a
  cable and a chip that are pulled, a send that is cut, a shutdown, a stop, no address, no
  memory, and adapters with CDC-ECM.
- `kernel_guides_library_qemu` boots the library's example on QEMU's Raspberry Pi 3B: an
  address by DHCP and two web requests over a CDC-ECM adapter, typed on a keyboard on the
  same hub. QEMU has no LAN9514, so `own_chip` has met only its model.
- `kernel_guides_desk_qemu` boots the board's example on QEMU's Raspberry Pi 3B, whose
  interrupts are bound; so do the guides' tests of `usb`, `dwc2` and `sdhci`. Nothing of
  it has run on a real Pi.
- The mutations are in `tests/mutations.json`; what each test shows, in
  [tests/README.md](tests/README.md).

## Benchmarks

`raspberry_pi_bench` (2026-12-25, AMD Ryzen 9 5950X under WSL2, `linux-clang`, not pinned,
fastest of 5 runs, load average 0.83 to 0.97): a command to the card through `card_slot`,
the simulated controller included, 144.0 ns; the same through `sdhci`'s host, 143.5 ns;
`next_deadline()` of a slot with nothing to do, 0.4 ns. So the object costs nothing that
shows.

A round of a `computer`'s loop with three parts that have nothing to do is 318
instructions, against 110 when each is named to the loop (2026-12-27, `linux-clang`, by
`tools/perf/insn.py build/linux-clang/vtr/raspberry-pi/raspberry_pi_bench --filter
three`). That is what it costs that a part takes its place when it starts.

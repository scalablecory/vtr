# raspberry-pi

Status: experimental (0.1.0). Decision 0246.

Names: target `vtr::raspberry-pi`, include `<vtr/raspberry_pi/...>`, namespace `vtr::raspberry_pi`.

New here? [USAGE.md](USAGE.md) reads a keyboard and a card on a Raspberry Pi 3.

A Raspberry Pi's parts as objects that start with one call, for a program that has the Pi
to itself. Each is made of a chip driver ([sdhci](../sdhci/README.md),
[dwc2](../dwc2/README.md)) and of what only the whole board knows: where its registers
are, how its devices see the memory, what its firmware has to switch on, which pins go
where, and which workaround this chip needs. It has no start-up code and no interrupt
handler: those are the platform's.

- The board: checked with the firmware before anything is touched, refused by its name
  when its chip is another one. The firmware's other answers (temperature, network
  address) through the same connection.
- The card slot: an `sd::high_speed_host` for `sd::card`.
- The USB port: a `usb::host_controller` with split transactions, for `usb::sockets` and
  its takers.
- A start is whole or not at all, says in words why it failed, and may be tried again.
- Both parts sleep between interrupts, and answer late, but do answer, when the interrupt
  never comes.
- A simulated Pi, whose board stands where the real one does.

API: `vtr/raspberry_pi/board.hpp` (`board`, `pi3`, `usb_interrupt`, `card_interrupt`),
`vtr/raspberry_pi/card_slot.hpp` (`card_slot`), `vtr/raspberry_pi/usb_port.hpp`
(`usb_port`), and for tests `vtr/raspberry_pi/testing/sim_pi.hpp` (`sim_pi`).

```cpp
static pi::board<aarch64::noncoherent_memory> board(pi::pi3, time);
static pi::usb_port usb(board);
usb.start();
exec::on_line usb_line(interrupts, 0, usb); // pi::usb_interrupt is bound to line 0
exec::run(time, work(usb), idle, interrupts, usb_line);
```

Examples: `examples/raspberry_pi_first.cpp` on the simulated Pi, and
`examples/raspberry_pi_desk.cpp`, the same program on a board, which a test boots on
QEMU's.

Standards: Broadcom's BCM2835 ARM Peripherals (the BCM2837's blocks are the same, at
other addresses), and the Raspberry Pi firmware's property interface.

Untrusted input: none of its own; what a card or a USB device says is read by `sd` and `usb`, which are fuzzed.
Footprint gate: `raspberry-pi_footprint`.

## Files

- `include/vtr/raspberry_pi/board.hpp`: `model`, `pi3`, the interrupts and register
  blocks, `board`, `mapped_chip`, the errors of the firmware and of another board. Bodies
  in `include/vtr/raspberry_pi/detail/board_impl.hpp`.
- `include/vtr/raspberry_pi/card_slot.hpp`: `card_slot`, `slot_error`. Bodies in
  `include/vtr/raspberry_pi/detail/card_slot_impl.hpp`.
- `include/vtr/raspberry_pi/usb_port.hpp`: `usb_port`. Bodies in
  `include/vtr/raspberry_pi/detail/usb_port_impl.hpp`.
- `include/vtr/raspberry_pi/testing/sim_pi.hpp`: the simulated Pi, made of the models of
  `bcm2835`, `sdhci`, `sd` and `dwc2`, with the interrupt lines between them and the
  program, and the faults.
- `tests/bench.hpp`: a simulated Pi with a program's loop on it.

## Ownership, interrupts, allocation

The board outlives its parts, and a part outlives what uses it. The devices write into the
board (the firmware's answers) and into `usb_port` (the transfers) by themselves, so both
are `static`. Nothing here allocates, and nothing is a coroutine. `start()` holds the core
while the firmware answers, about a millisecond for each question, and at most a second.

Every device of this chip holds its interrupt until it was served. So a part is polled
through `exec::on_line`, which opens the line again after the poll, and the platform's
handler shuts it. `next_deadline()` has the loop look at a part every 100 ms while
something runs, and at the card slot every millisecond while a card is busy, since the end
of that raises no interrupt. With nothing running the processor sleeps as long as it
likes.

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

`what()` says which. A refusal of the firmware to switch USB on is an error only when the
controller then does not answer: some firmwares say so of one that is on. An empty slot
and an empty socket are no errors of a start: `sd::card::init` says `not_connected`, and
`usb::sockets` tells of nobody.

## Limits and frames

- One board and one part of each kind in a program.
- `usb_port` is 35 KB, for the transfers. The other two are a few hundred bytes.
- The board's registers are at the same place on the Raspberry Pi 3 A+, B and B+, the Zero
  2 W, the Compute Module 3 and the 2B from version 1.2 on. `pi3` stands for them all.

## Known hazards

- **A second board.** Two connections to the firmware can take each other's late answers.
  Nothing refuses a second `board`: a program has one.
- **An object that ends too early.** The destructor stops the device, but an exception or
  a jump past it leaves a device that writes into memory which somebody else has by then.
  Make the board and the USB port `static`.

## Not supported

- The Raspberry Pi 1, the first 2B, the Zero and the Zero W (32-bit chips), and the 4 and
  5, whose devices are elsewhere: `start()` refuses them by name.
- Keyboards and the network of a 3B at once: its Ethernet is a USB device that
  `usb::sockets` does not take. `hal/lan95xx` drives it with the hub to itself.
- The radio on the slot's controller, and a card on the chip's other one
  (`bcm2835::sdhost`).
- A keyboard behind a high-speed hub while the USB interrupt never fires: its transfers
  need an answer within a millisecond, and are tried again for good.

## Verification

- `raspberry_pi_board_test`: 7 cases: the addresses, each board's number, a refusal by
  name, a firmware that is silent, wrong or damaged, and the caches.
- `raspberry_pi_card_slot_test`: 9 cases on the simulated Pi: a card met, written and
  read; the interrupt, a dead line, a busy card; no card, one pulled out, a start that
  fails half way, a shutdown.
- `raspberry_pi_usb_port_test`: 8 cases: a slow keyboard and a stick behind the hub, a
  dead line, nobody plugged in, the hub pulled out and back, a shutdown, no power, a
  controller that does not start.
- `kernel_guides_desk_qemu` boots the board's example on QEMU's Raspberry Pi 3B, whose
  interrupts are bound; so do the guides' tests of `usb`, `dwc2` and `sdhci`. Nothing of
  it has run on a real Pi.
- The mutations are in `tests/mutations.json`; what each test shows, in
  [tests/README.md](tests/README.md).

## Benchmarks

`raspberry_pi_bench` on an AMD Ryzen 9 5950X, `linux-clang`, load average 4.6 (not a quiet
machine): a command to the card through `card_slot`, the simulated controller included,
158 ns; the same through `sdhci`'s host, 157 ns; `next_deadline()` of a slot with nothing
to do, 0.3 ns. So the object costs nothing that shows.

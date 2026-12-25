# raspberry-pi tests

The evidence behind the Verification summary in `../README.md`. The mutations are in
`mutations.json` (`tools/mutate.py --spec hal/raspberry-pi/tests/mutations.json`).

All of them run over the simulated Pi (`vtr/raspberry_pi/testing/sim_pi.hpp`): one set of
registers with the models of the mailbox and the firmware behind it, the pins, the slot's
controller with a card, and the USB controller. `bench.hpp` adds a program's loop, and
checks after each case that no driver broke a rule of its chip, that nobody reached a
block that is not there, and that no memory is still mapped for the USB controller.

## raspberry_pi_board_test

- The addresses, as the device tree of a Pi 3B has them, and the interrupts' numbers.
- Each board with a BCM2837 is taken, and a Pi 4 refused by its name at each try.
- A silent firmware ends the wait after a second, also where the clock stands still. An
  answer without the board's number is asked for again.
- The question is cleaned out of the caches, and the answer is read past them.
- Each error of the firmware keeps its words through a `failure`, and has a code.

## raspberry_pi_card_slot_test

- A card met, written and read, with interrupts and with a line that never fires, and the
  time that this costs.
- The deadlines: none with nothing to do, each millisecond while the controller is busy.
- No card; one pulled out while a request runs; a start against each thing that fails in
  it, and the next one; another board, on which nothing is touched; a shutdown.
- No case has another device on the line: the chip gives this controller an interrupt
  number of its own (`pi::card_interrupt`), so nothing else can raise it.

## raspberry_pi_usb_port_test

- A slow keyboard and a stick behind the board's hub, by `usb::keyboards`, `usb::stick`
  and `usb::sockets`, with split transactions.
- A line that never fires; nobody plugged in; the hub pulled out and back; a shutdown and
  a start again.
- No power; a firmware that is wrong about the power; a controller that is not there, or
  hangs in its reset.

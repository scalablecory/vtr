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

## raspberry_pi_computer_test

- The heat and the power supply, asked with an interrupt for each answer, and without one.
- A firmware that is silent, refuses, or answers wrong is "not known", with the reason,
  and is known again when it answers. The mailbox of a stopped one fills up.
- Tasks that ask at once, one that ends while it asks, and a part that starts meanwhile.
- A part sits in the loop from its start to its shutdown. A start-up that cannot do what a
  part needs is named by that part.
- To destroy the computer while the firmware owes it an answer panics, as the answer would
  be written into memory that somebody else has by then.

## raspberry_pi_screen_test

- A picture that a text grid fills, in both orders of colors, with a longer line than it
  asked for. `text_screen` has no page before its start, nor after one that failed.
- Each way in which there is no picture has its words, and gives back what it took.
- It starts at each place in a page of memory, also where its question to the firmware
  lies across two.

## raspberry_pi_parcels_test

The usage guide's parcel counter, by what its screen shows.

- A firmware that is silent for a while: no old heat, and no parcel lost.
- Each split transaction of a scan in turn comes late, or stays without an answer, with
  one scanner and with two that type at once, and with 0.3 to 3 s between two parcels.
  Every scan is on the screen as it was, or the person is asked for the last ones again,
  and only then. Nothing else is there. Whoever then scans all of them again, as long as
  the screen asks, has each on the list once. The same with two late splits, one to three
  apart.
- Three parcels, one after the other, by somebody who scans again when asked: whichever
  split is lost or late, that is once at most.
- A scanner that is not asked, or sends a report twice, and a poll that is lost while
  nobody scans: every scan is on the list, and nobody is asked. One exception: a scanner
  that is not asked before its very first report, of which nobody knows yet where its data
  PID begins.
- Three reads that fail after a parcel was counted: nothing is counted twice.
- A scanner whose reads all fail, and a loop that is late at each of them: the screen says
  so within two seconds, and again every ten.
- A scanner that is closed: why stays on the screen, and the program goes on, since at its
  end the Pi switches off.

## raspberry_pi_random_scans_test

Twelve random codes of eight digits a run, with random pauses, through a hub.

- 60 random runs in which one split in 25 to 2,000 is late, unanswered, lost, sent twice,
  broken or overrun, and in some the scanner's endpoint halts, the scanner is pulled out,
  or its data PID never goes back: each number that is read was scanned.
- 40 runs with one harm in 2,000: fewer than one question for four harms, and more than
  nine scans in ten are read.
- 4 runs without harm: no question, and every scan is read.

## raspberry_pi_serial_port_test

- Two lines by the interrupt, one without it within `look_period`, and one on a board with
  a loop of its own.
- The pins: the header's two get the UART, the radio's two let go of it, and the receiver's
  is pulled up. No refused access and no misuse of the UART in any case.
- A damaged character, and more than the UART holds while the loop is busy: neither line
  is given, the next one is.
- A character that waited in the UART at the start, and the rest of its line at once, a
  second and 100 seconds later: that rest is not given. QEMU showed this first.
- Starts that fail: a baud rate, a clock of 0, a silent firmware, an interrupt that cannot
  be bound; the next start runs. A shutdown while a task waits.
- A hundred characters at 9600 baud take 104 to 108 ms, and another task runs meanwhile. A
  scale that is asked answers, and one that is silent is given up after two seconds. A
  write ends with a UART that stands still, a token and a shutdown, and the next is whole.

## raspberry_pi_scale_test

- The cable is out between two lines and back within the next, twice, at different places:
  the port gives the rests, and the screen never shows one. A cable that cuts two lines in
  a row at the same place is not caught, and the guide says so.
- A cable that is plugged in seconds after the start, and a scale below zero.
- Lines in a form that the program does not know stand on the screen as they came; after a
  scale that is off, no old line does.

## raspberry_pi_watchdog_test

- The Pi starts again when its time is over, not before, and not while it is called again
  or after a stop. The simulated chip counts the world's time, also while the program does
  nothing. A time that it cannot count is refused, and one that runs goes on.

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

## raspberry_pi_network_socket_test

The chip is `lan95xx`'s model, on the hub, with a slow keyboard two sockets further.

- Frames both ways, and a key each time, by one interrupt; the firmware's address in the
  chip. With a line that never fires, the frames come late.
- A start that breaks at each of its requests, by a stall, an error, a lost answer and
  silence (every fifth request, since each costs its limits), is made again.
- A chip that hangs in its reset: three starts, one reset of its socket, and the keyboard
  stays. The model comes out of it because the test says so, not because of the reset.
- The cable out and in, told by `io::link_change`; the chip out at 35 moments of its start
  and after it, with a frame on its way; a send that is cut inside a frame.
- A shutdown of the port and the next start, three times; a stop at 40 moments.
- No address, no buffer, and no coroutine frame, for which no socket is reset.
- An adapter with CDC-ECM in its second configuration, after a device that only looks like
  one; another adapter, whose address is not the first one's, is left alone, and one that
  waited is taken after it. An adapter without a hub, in a board's one port. What an
  adapter says of its cable, after a shutdown and after one that says nothing.

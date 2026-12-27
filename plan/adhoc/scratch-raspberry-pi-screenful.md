# Scratch: a Raspberry Pi 3 program in a screenful (decision 0273, design)

Status: a proposal, nothing of it is in the tree. A throwaway prototype of items 1, 2, 4
and 5 ran on QEMU's raspi3b; the numbers marked "measured" are its (Clang 20,
qemu-aarch64-kernel). Removed before the batch is reported.

## The program as it should read

A parcel counter: a barcode scanner, a screen, a closed box without a fan. A USB scanner
is a keyboard: it types the number and presses Enter.

```cpp
// Shows every parcel that is scanned.
task<void> take_parcels(auto& scanner, text::grid& page) {
  std::array<char, 40> room;
  for (;;) {
    const std::string_view number = co_await scanner.read_line(room);
    page.write(number, {text::color::bright_white});
    page.write("  has arrived\n", {text::color::green});
    page.paint();
  }
}

// The heat of the processor in the top line, red when the power supply is too weak.
task<void> watch_box(auto& board, text::grid& page) {
  for (;;) {
    const auto heat = co_await board.temperature();
    const auto supply = co_await board.power_supply();
    page.status(heat.text(), {text::color::bright_white,
                              supply.weak() ? text::color::red : text::color::blue});
    page.paint();
    co_await board.time().sleep_for(seconds(5));
  }
}

task<void> count_parcels(auto& board, auto& scanner, text::grid& page) {
  co_await when_all(take_parcels(scanner, page), watch_box(board, page));
}

void parcel_counter(auto& board) { // throws vtr::failure, whose what() says why
  static pi::screen<640, 360> screen(board); // the HDMI socket
  static pi::usb_port usb(board);
  static vtr::paged_buffer_pool<> buffers{2048};
  static vtr::usb::any_keyboard scanner(usb, board.time(), buffers);
  static std::array<text::cell, screen.cells> cells;
  screen.start();
  usb.start();
  scanner.start();
  static text::grid page(screen.view(), cells);
  board.run(count_parcels(board, scanner, page));
}
```

On a Pi, `board` is `static pi::computer<start_up> board;`; on the bench it is
`chip.computer()` of the simulated Pi. The function is the same.

## The parts

1. **`pi::computer<StartUp>`** is `pi::board` with the executor, the interrupts and the
   loop. A part that is started takes its seat there: its interrupt is bound and opened,
   and the loop polls it, until its `shutdown()`. So nobody lists parts, binds numbers or
   forgets a line. `run(task, more...)` takes further sources, such as a network stack.
   `StartUp` is what a start-up gives: a clock, an idle source, the memory type, and four
   functions (map the registers, map a screen, bind an interrupt, open it). `pi::board`
   stays for those who write a start-up or a driver, and is unchanged.
2. **`co_await board.temperature()`, `.power_supply()`** are plain awaiters on the
   computer, ended by the mailbox's interrupt. Questions wait in a queue that is made of
   the awaiters. A failure throws what `board.check()` throws. The bound is 1 s for the
   one that is out (`mailbox_wait`); after a lost answer the next ones are refused at
   once, as today. With a dead interrupt line the loop looks every 100 ms. A question that
   is destroyed leaves the queue, and its answer is dropped. A blocking call in between (a
   part's `start()`) takes the mailbox, and the waiting question is asked again.
3. **`serial::port<Uart>`**, a new library `serial-port` in `libraries/platform/`, with
   `co_await port.read_line(room)` over a small concept: turn the receive interrupt on,
   and take the next character with its flaw, or nothing. The PL011, the mini UART and the
   cadence UART implement it. `pi::serial_port port(board, 115'200)` is the PL011 on the
   header's pins, with its clock from the firmware; `pi::mini_uart{}` names the other one.
   - A line ends with CR, LF or both. What is given is always a whole, good line.
   - Too long, a lost character (overrun, or nobody read for 256 characters), a damaged
     one: the whole line is dropped, up to the next line end, and counted by its reason in
     `stats()`. The call goes on waiting. A BREAK drops what came before it, and is
     counted.
   - With a stop token it returns an optional, empty after the stop (decision 0261).
4. **`pi::screen<Width, Height>`**: `start()` asks the firmware for the picture, checks
   that it lies outside the program's memory and the registers (existing code), maps it
   write-combining. `view()` is what `text-grid` and `canvas` draw on; `cells` is the
   number that a grid needs.
5. **`usb::any_keyboard`** is `usb::keyboards` with its `usb::sockets`: `start()`,
   `pressed()`, `read_line()`, `close()`, which ends both in the right order. Not inside
   `usb::keyboards`: that made `close()` 352 bytes larger in each program with sticks
   beside its keys. `usb::sockets` runs a taker that says so (`runs_in_sockets`), so
   `network.run(..)` goes from the programs with a `pi::network_socket`, and closes
   `usb::keyboards` at its end.
6. **`watchdog_start(seconds(10))`**, with `watchdog_max` and `watchdog_left()` as
   durations. `pi::watchdog dog(board)` has it without an address.
7. The example above, on the simulated Pi and on QEMU's, there with a screendump.

## What it costs

| | bytes | allocates |
|---|---|---|
| a program that uses none of it | **+0** in every section of the desk and the library demo, for the changed mailbox, firmware and USB port (measured) | nothing |
| `computer` (of it 320 `board`, as today) | 1,152 (measured) | nothing |
| a question to the firmware | 56 in the frame that asks, no frame of its own (measured) | nothing |
| a part's seat | 48 in the part, only with a `computer` (measured) | nothing |
| `screen` | 256 (measured); 640 by 360 needs 1,760 cells, 3,520 bytes | the firmware's memory |
| `any_keyboard` | about 5.5 KB with its `sockets` (estimate) | `start()`: the frames of `sockets.run`; a keyboard's and a hub's as today |
| `read_line` of a keyboard | a frame of 400, and 256 while it waits (measured) | both frames, or none where Clang puts them in the caller's |
| `serial::port` | about 700, of it 512 for 256 characters (estimate) | nothing; `read_line` is an awaiter |
| frames of the example | 1,128 with both tasks in it (measured) | one for the program |

Not measured yet: that `usb::sockets` without a taker that wants to run stays at +0. The
batch stops there if it does not.

The prototype on QEMU: heat and supply every second, one mailbox interrupt for each of the
questions; six typed lines through a hub; the picture in a screendump.

## Who can break it

| | what refuses or bounds it |
|---|---|
| a part destroyed before the computer | its seat leaves the list by itself |
| a part that is started twice | keeps its seat and its line |
| the start-up cannot bind the interrupt | `start()` throws `invalid_argument` (unsupported) |
| the firmware never answers | the question throws `timed_out` after 1 s; no loop asks by itself |
| a blocking question while others wait | they are asked again, once each |
| an interrupt without work | the line is opened after the poll, as `exec::on_line` does |
| characters that never end | 256 for each poll, then the loop goes on |

The interrupt handler stays the start-up's: it raises a line, and takes no lock.

## Only a real Pi can answer

The mailbox's interrupt (bank 0, number 1, by the devicetree; its enable bit 0 of the
register at 0x1c by Linux's bcm2835-mailbox.c, and QEMU's model agrees; the BCM2835 manual
does not describe the mailbox). How the firmware fits 640 by 360 to a display, the order
of the colors, the speed of write-combining. The power supply's bits under load. A scanner
of low speed behind the 3B's own hub. The PL011 on the header while the firmware gave it
to Bluetooth.

## Questions, with what I would do

1. The start-up for vtr's own image is 25 lines over `vtr::platform`. It belongs in
   `platforms/aarch64-kernel`, the Linux lead's. I would put it beside that directory's
   demos, as `guides_board.hpp` is, with a note to them to take it into the platform.
2. A new library `serial-port`. The alternative is a header in `hal/arm`, which `cadence`
   and `bcm2835` would then depend on.
3. A bad line is dropped and counted, so that the short loop is the right one for a device
   that runs for months. The alternative tells each one as an error; then every program
   needs four more lines, or stops at the first noise on the wire.
4. Parts take their seat when they start. The alternative, `board.run(task, usb, screen)`,
   is static and saves the 48 bytes and an indirect call for each round, but a part that
   is left out waits for ever.

## Order

mailbox, firmware and `computer`; `screen`; `any_keyboard` and `sockets`; the example;
`serial-port` with its fuzz target and three UARTs; the watchdog; guides. A fresh reader
after the example runs, before the serial port's.

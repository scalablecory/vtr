# Scratch: what a Pico 2 says on its USB cable (12m, decision 0280)

The design, sent to the lead before any code. Removed before the report.

"DS" is the RP2350 data sheet of 19 November 2026, chapter 12.7 unless a number is given.
"Not checked" means that no source was found or opened.

## What a person writes

```cpp
static pico::computer computer(pico::usb_text);

int vtr::platform::app_main() noexcept {
  auto [text] = computer.start();
  computer.run(greet(text));
  return 0;
}

vtr::task<void> greet(auto& text) {
  std::array<char, 80> room;
  for (;;) {
    pico::say("What is your name?");
    const std::string_view name = co_await text.read_line(room);
    vtr::platform::print("Hello, %.*s!\n", static_cast<int>(name.size()), name.data());
  }
}
```

A program that only talks changes `pico::text<0>` to `pico::usb_text`, and nothing else.
`read_line` is for a person: it shows what is typed, takes backspace, and ends at Enter.
`co_await text.read()` gives single characters and shows nothing.

## Layers

1. A new component beside `usb`, usb-device (`vtr::usb_device`), portable, for who builds a device
   or writes a controller's driver. It takes setup packets and descriptor constants from
   `vtr/usb/usb.hpp`.
   - descriptors as a constant array, checked by the compiler (an endpoint used twice, a
     packet size that full speed does not have);
   - `device_controller`, a concept of packets, not registers: `connect(bool)`,
     `address(n)`, `open(endpoint)`, `send(endpoint, bytes)`, `receive(endpoint)`,
     `stall`, `revoke`, and events from `poll()`: reset, asleep, awake, setup, sent,
     received. DWC2 can meet it from its FIFOs. Its DMA over many packets would be an
     addition for speed, which this batch does not design;
   - chapter 9 for one configuration, with a concept for a function (CDC-ECM, HID and mass
     storage would be others).
2. `usb_device::serial`: the CDC-ACM function with the two rings.
3. `rp2350::usb_device`: the controller.
4. `pico2/usb_text.hpp`: the part.

## Whether somebody reads

The rule is what the computer takes, not DTR: some programs on Windows never set DTR, and
a text that waits for it never comes. While nobody reads, an empty packet lies ready. The
computer takes it when a program there opens the port. Then the text waits 100 ms and
goes. The reason for the pause: Linux opens a serial port with echo on, so what is sent
before the terminal has switched that off comes back as if somebody had typed it. DTR
going low puts the empty packet back at once.

Not checked: whether Windows' `usbser.sys` reads while no program has the port open. If it
does, what was said before the terminal is lost there.

## A life with a cable

| What happens | The program | The text | What is told |
| --- | --- | --- | --- |
| A charger | goes on | the last 1,024 characters stay in the board | `text.heard()` is false |
| A computer, no terminal | goes on, never waits | the same | the same |
| The terminal is opened late | goes on | what was kept comes first | first line: how many characters are missing before it |
| It reads slower than the program talks | `say` waits for room, at most 20 ms without a packet taken; then nobody reads | the oldest goes | the same line, at its place |
| Closed in the middle | goes on | at most 64 characters went to nobody; the rest is kept | the same |
| The computer sleeps and wakes | goes on | kept. The board draws more than USB allows a sleeping device: a limit in the README | the same |
| Cable pulled and put back (board has other power) | goes on | kept. The chip cannot tell this from sleep | the same |
| Bus reset in the middle of a text | goes on | nothing lost; at most one packet comes twice | nothing |
| The program is stuck for a second | | nothing lost, the controller answers "later" | nothing |
| Stuck while the computer meets the board | | the computer tries again some times, then gives up until the cable is put in again | the computer's own message |
| The program ends | the end goes on serving the port | the last text arrives, later too | |
| Panic, terminal open | the lamp blinks | the text arrives in milliseconds | |
| Panic, no terminal, or before the computer has met the board | the lamp blinks and the port is served for ever | it waits in the board until somebody opens a terminal | |
| Panic with `watchdog` in the list | restarts after the time that is left | lost unless a terminal was open. Keeping it over the restart is an open item | |
| Fault inside the USB code, or memory overwritten | the lamp, or nothing | none | |
| Start errors 3 to 6 | the lamp's blinks | none: they come before the port | |
| The watchdog restarts the board | starts anew | the ring is empty | the port goes and comes; most terminals must be opened again |
| BOOTSEL | does not run | none: the boot ROM has the cable | the drive `RP2350` |

## Each part that fails, once and for good

| | Once | For good |
| --- | --- | --- |
| Cable: a packet or its answer is damaged | sent again by the hardware, not twice in the text | as a pulled cable |
| Computer: a request nobody knows | refused, and the next one is served | each is refused; the text goes on |
| Computer: stops in the middle of a request | the next setup packet ends it | no text; the program goes on |
| Computer: sends and nobody reads | thrown away until the program's first read | after a first read the computer waits, as with any serial port |
| Controller: a bound expires | the packet is given up and the port connects anew | `heard()` stays false; the program goes on |
| Controller: does not leave its reset | `start_error::blocks`, five blinks | the same |

## Assumptions about the chip: each is a knob of the model

| The driver needs | Source | If it is wrong | Noticed by |
| --- | --- | --- | --- |
| After a watchdog's restart the computer sees the board leave | not said. PHY_ISO goes back to 1 and may hold the pull-up | it speaks to the old address and the board is silent | frames come and no bus reset did: the pull-up is dropped again |
| How long the pull-up must be off | USB 2.0 7.1.7.3 for hubs, not yet read for the number | as above | as above |
| An EP0 buffer that is still ready when a new setup packet comes | not said | old data answers a new request | not in time. Only after a request that the computer gave up |
| A second setup packet while the first is read | not said | halves of two requests | SETUP_REC is cleared first, and looked at again after the read |
| What EP_ABORT does to a packet on its way | "safe to modify" when EP_ABORT_DONE is set | a packet counts as unsent and comes twice | BUFF_STATUS is looked at after it |
| A repeated OUT packet with the old PID is acknowledged | only DATA_SEQ_ERROR is described | the computer repeats it until it gives up | the error's bit, counted |
| AVAILABLE is seen after the length and PID | DS: write it later, one cycle of clk_usb. A double read is on after reset | a packet with the old length | not noticed |
| SUSPENDED and CONNECTED can be cleared | the register table says read-only, INTR says "cleared by writing" | the processor no longer sleeps | the line is still up after the write: that interrupt is switched off |
| Address and buffers after a bus reset | not said | answers at the old address | the driver sets both itself |
| VBUS counts as present | USB_PWR can force it. The pin that senses VBUS on the board was not checked | the pull-up is on without a computer's power | a limit in the README |

Erratum E12 (events lost when clk_sys is not 10 % faster than clk_usb) is met at 150 to 48
MHz.

SET_ADDRESS is the one place with a deadline: the new address must hold 2 ms after the
status stage (USB 2.0 9.2.6.3). `poll()` holds the core there until the stage is over, at
most 1 ms.

## Numbers of the vendor and the product

- Default: 1209:0001 of pid.codes, a number for private tests. Its page says that it "MUST
  NOT be used on any device that will be redistributed, sold, or manufactured". So the
  README, the guide and the product's name, which the computer shows, say that it is a
  test number.
- `pico::usb_text_as<numbers>` takes one's own. Who gives boards away or sells them needs
  that: a vendor number from USB-IF, or a product number from somebody who may give one
  out (pid.codes for open source; Raspberry Pi has a form for its vendor number).
- Not 2E8A:0009, "Raspberry Pi Pico SDK CDC UART": this is not that program.
- No serial number. Two boards at one Linux computer share a name in `/dev/serial/by-id`.
  The chip's own number is an open item.
- Drivers: device class 2, subclass 2 (Microsoft's page asks for that in the device
  descriptor); interface class 2, 2, protocol 0 with a union descriptor and an interrupt
  endpoint (Linux's cdc-acm needs these); data interface class 10. Protocol 0 says "no AT
  commands", so that ModemManager has less reason to type into the port: not tried. macOS:
  not checked.

## Cost

No allocation and no coroutine frame of its own: `read_line` is an awaiter. About 1,024
characters of ring for text, 128 for what is typed, and some tens of bytes; packets lie in
the controller's own memory. These are estimates until the first footprint. Interrupt line
14 ends the sleep; the frame interrupt, once a millisecond, is on during the 100 ms pause
only. Without the part in the list the block stays in its reset. Serving after a panic
must cost such a program 0 bytes; a footprint of `pico2_blink` decides how it is hooked
in.

## Tests

1. A wire (`usb_device/testing`): token, data, handshake, with time from its first
   version. On it a plain controller and the register model of the RP2350, whose clk_usb
   is not the processor's clock and whose register reads take cycles. The data sheet's
   numbers are literals in the test.
2. A host that is moved by hand, packet by packet; faults are planted in it first. Then
   our own `usb` host over the same wire: damaged packets, NAKs, a reset at each step,
   sweeps of each cycle over a hundred around each hand-over.
3. Whole programs on `sim_pico` with a computer at the cable: each row of the two tables.
4. `tools/interop`: a USB/IP server on 127.0.0.1 that has the portable half, and the
   driver on its model, behind it. A helper that needs root gives the socket to
   `vhci_hcd`; then it opens `/dev/ttyACM*`. Skipped without the module. Run by the lead
   alone.
5. Fuzz: control requests in any order, and data, with seeds in the same commit.

## Open items that this leaves

DWC2's device mode; CDC-ECM, mass storage and HID as functions; a panic's text kept over
the watchdog's restart; the chip's serial number; the VBUS pin; a computer that asks for
BOOTSEL; remote wake-up; the drawing of little current while the computer sleeps.

## Order

- [x] design
- [ ] the lead's answer
- [ ] wire, plain controller, hand-moved host with planted faults
- [ ] descriptors, chapter 9, fuzz; serial function
- [ ] register model, driver
- [ ] the part, the ends of a program, sim_pico
- [ ] readers (portable half; controller), repairs, mutants
- [ ] USB/IP judge
- [ ] guide, README, CHANGELOG, decision 0280, UF2, footprint
- [ ] closing checks

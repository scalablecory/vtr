# A Pico 2 in one object (12m, decision 0276): the design

A proposal, before any library code. "Measured" means that a prototype outside the tree
was compiled with GCC 16.1 for the Cortex-M33 (`-Os`, exceptions on) and linked; the
prototype has outputs, inputs, I2C, the clock, the sleep and a start-up, and nothing else.
So of the programs below, the blinking lamp and the lamp (without `text`) were compiled;
the fan, the sound, the CMake function and the file were not. **Nothing here has run, on a
board or in QEMU.** Datasheet: RP2350, release 9.

## 1. The target programs

The smallest one, complete:

```cpp
// blink.cpp: the Pico 2's own lamp, half a second on, half a second off.
#include <vtr/coro/task.hpp>
#include <vtr/pico2/computer.hpp>

namespace pico = vtr::pico2;

vtr::task<void> blink(auto& time, auto& lamp) {
  for (;;) {
    lamp.toggle();
    co_await time.sleep_for(vtr::time::milliseconds(500));
  }
}

int vtr::platform::app_main() noexcept {
  static pico::computer computer(pico::led);
  auto [lamp] = computer.start();
  computer.run(blink(computer.time(), lamp));
  return 0;
}
```

```cmake
cmake_minimum_required(VERSION 3.28)
project(blink LANGUAGES C CXX ASM)
include(vtr/cmake/vtr.cmake) # vtr is a copy of the repository
vtr_require(pico2)
vtr_pico2_image(NAME blink SOURCES blink.cpp)
```

```sh
cmake -B build -DCMAKE_TOOLCHAIN_FILE=vtr/cmake/toolchains/cortex-m33-freestanding.cmake
cmake --build build        # makes build/blink.uf2
```

Hold the board's BOOTSEL button while you plug it in, and copy `blink.uf2` onto the drive
named `RP2350` that appears. The board starts the program by itself. That is all; there is
no start-up or linker script to write.

The lamp of `ti_lamp.hpp`. Its tasks stay as they are but for one word,
`co_await sensor.latest({.cycle = 2})` (section 7). This replaces the 66 lines of
`ti_lamp_pico2.cpp`:

```cpp
#include "ti_lamp.hpp"
#include <vtr/pico2/computer.hpp>

namespace pico = vtr::pico2;

void say(const char* text) { vtr::platform::print("%s\n", text); }

int vtr::platform::app_main() noexcept {
  static pico::computer computer(pico::output<17, pico::high>, // lit until it is cool
                                 pico::input<4>,               // the button, to ground
                                 pico::i2c<2, 3>,              // SDA, SCL
                                 pico::text<0>);               // what `say` says, on GPIO 0
  auto [lamp, button, bus, text] = computer.start();
  vtr::ti::tmp117::thermometer sensor(bus.chip(0x48), computer.time());
  computer.run(guard(computer.time(), sensor, button, lamp, say));
  return 0;
}
```

The fan of `pwm_cooler.hpp`. The task loses its register numbers, and no longer believes a
thermometer that has stopped, since `latest()` answers `empty` when there is no new value:

```cpp
vtr::task<void> cool(auto& time, auto& thermometer, vtr::pwm::channel auto& fan,
                     auto& dog, void (*say)(const char*), vtr::io::cancel_token stop = {}) {
  while (!stop.requested()) {
    dog.start(vtr::time::seconds(8)); // the board begins again if this does not come round
    const auto now = co_await thermometer.latest({.cycle = 2});
    if (!now)
      say(describe(now.error()));
    const auto set = co_await fan.apply(vtr::pwm::duty(25'000, now ? speed_at(now->celsius()) : 1));
    if (!set)
      say(describe(set.error())); // the fan goes on as it did
    co_await vtr::io::pause_until(time, time.now() + vtr::time::seconds(1), stop);
  }
}

int vtr::platform::app_main() noexcept {
  static pico::computer computer(pico::i2c<2, 3>,
                                 pico::pwm<16, pico::inverted>, // through a transistor
                                 pico::watchdog, pico::text<0>);
  auto [bus, fan, dog, text] = computer.start();
  vtr::ti::tmp117::thermometer sensor(bus.chip(0x48), computer.time());
  computer.run(cool(computer.time(), sensor, fan, dog, say));
  return 0;
}
```

A sound, with `play_a440` of `i2s_tone.hpp` as it is:

```cpp
int vtr::platform::app_main() noexcept {
  static pico::computer computer(pico::i2s_out<20, 18>, pico::text<0>); // data; 18 and 19: clocks
  auto [speaker, text] = computer.start();
  int gaps = 0;
  auto port = speaker.open(sound_form); // 48 kHz, 16 bits, two channels
  if (!port)
    vtr::raise<vtr::io_failure>(port.error());
  say(describe(computer.run(play_a440(*port, speaker.memory(), gaps))));
  return 0;
}
```

## 2. What a program names, and what it gets

One object takes the list of all that the program uses. `start()` is the only way to the
parts, and gives them in the order of the list. (On a Pi each part is an object that is
made from the computer. There most parts are blocks; here the thing that two parts fight
for is the pin, and only an object that has the whole list can refuse a clash when it is
compiled.)

| Named | Gives | Refused by the compiler |
| --- | --- | --- |
| `led`, `output<17, high>` | `write`, `toggle`, `read` | a pin over 29 |
| `input<4>`, `input<4, pull::down>` | edges and levels, for `gpio::button` | the same |
| `i2c<2, 3>`, `i2c<2, 3, 100'000>` | `chip(address)`, an `i2c::chip` | not SDA and SCL of one block |
| `spi<16, 18, 19>` (in, clock, out) | `chip<17>(max_hz)`, an `spi` chip | pins of no one block; no `max_hz`; 17 not an `output` of the list |
| `pwm<16>`, `pwm<16, inverted>` | a `pwm::channel` | two pins of one slice and channel (n and n + 16) |
| `analog<26>`, `analog<26, 100>` | an `adc::channel`; `memory()` for 100 | a pin outside 26 to 29 |
| `temperature` | the chip's own sensor, an `adc::channel` | |
| `i2s_out<20, 18>` | `open(form)`, `memory()` | no more state machines or DMA channels |
| `text<0>` | where `print` goes | not a UART's TX pin |
| `watchdog` | `start(time)`, each call begins again, and `stop()`, as on the Pi | (over 16 s: a panic) |

- **Twice the same:** each entry says which pins, blocks, PWM channels, state machines and
  DMA channels it takes, and two that take the same do not compile. The prototype does
  this for pins: `static assertion failed: a pin is named twice`. `i2c<0, 1>` with
  `i2c<4, 5>` is two sets of pins on one block, and is refused by the block.
- **A pin number known only at run time** goes through `computer.pins()`, the present
  `gpio_bank`, which answers `in_use` for a pin of the list.
- **Two PWM pins of one slice** share their period. That is legal, and `apply` answers it
  as the `pwm` library defines for shared timers.
- **A swapped name** in `auto [button, lamp] =` does not compile when the two are of
  different kinds. Two outputs that are swapped do compile; nobody can see that but the
  user.
- **One way to fail, as on the Pi:** `start()` throws a `vtr::failure` with a text ("the
  crystal or a PLL did not start"). A program that does not catch it ends in the panic of
  section 6, which says the same text. What goes wrong later (a chip that does not answer)
  stays a value.

## 3. What each block demands of its caller, and how soon

- **GPIO.** Nothing. The chip keeps an edge until it is looked at; two of a kind in
  between are one. Pins are looked at after each wake, so a button is late by the longest
  hold below.
- **I2C.** The core, for the length of each transaction: 0.12 ms for a register at 400
  kHz. An absent chip costs about 25 us (computed). A chip that holds the clock low blocks
  until the driver's bound of 100,000 looks, some tens of milliseconds (an estimate), then
  `timeout`.
- **SPI.** The core, for the length of each transfer: 1 KB at 10 MHz is 0.8 ms.
- **PWM.** Nothing. A new duty begins at the end of the period in hand. It goes on alone,
  also when the program has died; hence the watchdog.
- **ADC.** One reading holds the core 2 us. A series is paced by the converter and moved
  by DMA; its memory is the part's, and nothing is due before it ends.
- **I2S.** The next half within one half: 10 ms of the 20 that `memory()` has. When it is
  late the listener hears silence and `block.after_gap()` says so. A DMA channel is
  chained to the next half only once that half is filled: otherwise a late program would
  play whatever lies behind the buffer, since the chip does not wind a read address back.
- **Timer.** Nothing. Its alarm reaches 35 minutes, and a longer sleep is taken in pieces.
- **Text.** The core, when more than the UART's 32 bytes are waiting: 87 us for each
  character at 115,200 baud, so a line of 80 costs about 4 ms. A program with a sound says
  little.
- **Watchdog.** A `start` within the time of the last one. The task whose work matters
  calls it, so a task that waits for ever is noticed too; the loop never calls it.

## 4. The wrong order, and what makes it impossible

| What a user could do | What stops it |
| --- | --- |
| declare the buffers after the bus (three guides warn of it) | no buffer to declare: the part has its pool or its memory, before its driver |
| use a part before the start | parts come only out of `start()` |
| start a bus before the clocks | `start()` has the one order |
| light the lamp late | outputs get their level right after the pads, before the clocks |
| let the computer go while DMA writes to its memory | the memory is in the same object, whose destructor stops the channels first |
| keep a part longer than the computer | **not stopped by the compiler**; the guide always writes `static`, and `run` blocks |
| call `start()` twice, or `run` before it | a panic with that text |

The pool of `i2c` and `spi` grows by pages and has no limit that somebody would have to
set.

## 5. Sleep

`computer.run` looks at every part, runs what is ready, and then waits:

1. Interrupts stay masked (PRIMASK) for the whole program. The lines of the named parts,
   and the timer's, are enabled in the NVIC.
2. The timer's alarm is set for the next deadline, then `wfi`. An interrupt that is
   pending ends the `wfi` although it is masked, also one that came just before it, so
   none is missed. `cortex_m`'s `idle_source` waits the same way.
3. The pending bits are cleared and all parts are looked at. A line that is still up sets
   its bit again, which costs one more look and loses nothing.

So there is no handler, no vector to fill, and nothing for the user to name. While it
sleeps the core stops and the blocks' clocks go on: this is not the chip's deep sleep, and
no current has been measured. A blinking lamp wakes twice a second. What holds the core is
in section 3; what a waiting task misses meanwhile is time, not events, except the I2S gap
and merged edges.

## 6. Start-up, panic, text, and the file for the board

**Start-up:** the vector table, the image definition (five words within the first 4 KB of
flash, datasheet 5.9), the stack's limit in MSPLIM, `.data` and `.bss`, then `app_main`.
The clocks are started by `computer.start()`, not before `main`: a failure there can then
be thrown and said. Until then the chip runs from its ring oscillator. The boot ROM's
setting of the flash stays; how fast code runs from it at 150 MHz is **not known**, and is
the first thing to measure on a board.

**What an earlier program can leave**, each written by us or without effect. "Reset" is
SYSRESETREQ, which resets one processor and nothing else (3.7.5, AIRCR). A jump to the
ELF's entry by a debugger resets nothing at all.

| State | A reset | Who writes it, or why it does not matter |
| --- | --- | --- |
| VTOR | clears it | `vtr_pico2_first` |
| MSP, MSPLIM, CONTROL, PRIMASK | sets them | `vtr_pico2_reset`, in the order that a jump needs |
| BASEPRI | clears it | `vtr_pico2_reset`; 0 again once the variables have their values |
| SysTick, SCR, MPU, PendSV pending, CFSR, HFSR | clears them | `clear_processor` |
| NVIC's enables and pending lines | clears them | `clear_processor`; then `start()` enables its own |
| NMI_MASK0 and 1, which lines come as an NMI | clears them | `clear_processor`, first of all: PRIMASK masks no NMI. No emulator has these registers |
| NVIC's priorities, SHPR | clears them | do not matter: no handler ever runs, and WFI wakes for any line that is enabled, but for one that BASEPRI masks, which is 0 |
| FAULTMASK, an active exception after a jump out of a handler | clears them | **not written**: a debugger that jumps out of a handler has to reset. WFI may not wake then |
| the FPU's lazy state | clears it | does not matter: the images are soft float |
| the Secure and Non-secure split (SAU) | clears it | does not matter: the program is Secure and never leaves it |
| core 1 | runs on | `end_earlier_program`: off, then back in the boot ROM |
| clock gates WAKE_EN, SLEEP_EN | stay | `end_earlier_program`: all on |
| CLK_SYS_RESUS | stays | `clocks::start`: cleared and off, **after** clk_sys is on a clock that runs (8.1.5). Until then a rescued clk_sys runs from clk_ref |
| the sources and dividers of clk_ref, clk_sys, clk_peri; XOSC; both PLLs | stay | `clocks::start`, in an order without a glitch, each clock moved only to one that runs (`pico2_ends_test`). Until then the processor runs at what it had |
| clk_usb, clk_adc, clk_hstx, the GPOUT clocks | stay | do not matter: no part of a list uses them. A GPOUT needs its pin's function, which is reset |
| ROSC | stays, after the watchdog's reset too | `clocks::start` goes over it on its way, so it enables it and waits for STABLE first; four blinks when it does not come, as when it was sent to its dormant state. Its range and divider stay: the way takes longer then |
| TICKS | stays | a part writes the generator that it uses, stopped first |
| every block in RESETS but six | runs on | `end_earlier_program` holds it, `start()` releases what it uses |
| the six: IO_QSPI, PADS_QSPI, PLLs, SYSCFG, JTAG | run on | the flash needs the first two; the PLLs as above. SYSCFG: **not written**; its debug and memory power bits could be wrong only by intent |
| SIO: outputs, directions | stays | outputs off, then the list's levels. Spinlocks, FIFO, interpolators: nothing uses them |
| pads, their ISO | stay | `end_earlier_program` |
| watchdog, PSM's WDSEL | stay | off; `watchdog.start` writes WDSEL |
| SCRATCH4, POWMAN's BOOT0 | stay | 0, or the next reset begins another program (5.2.4) |
| POWMAN: the regulator, brown-out, the AON timer | stay | **not written**: the regulator's voltage is what the earlier program set, enough for its clock. One that lowered it for a slow clock could be too low for 150 MHz |
| QMI, XIP cache | stay | do not matter: this code runs through them already. A slower setting than the boot ROM's stays |
| ACCESSCTRL | stays | **not written**: an earlier program that took blocks from the Secure side is a program of the same owner, and power-on ends it |
| DMA's channels | run on | in the row of RESETS |
| `.data`, `.bss` | stay | copied and cleared after all of the above |

**What the start-up itself uses on its way**, before the program: the clock that it finds
(the row of RESUS), the ROSC, the flash through QMI, the SRAM, the stack, the timer's tick
(stopped and set by `start()`), and RESETS and PSM, which no program can switch off.

The four rows "not written" need a program that did such a thing, and a debugger; pulling
the plug ends each. After the watchdog's reset the blocks that PSM's WDSEL names are reset
too, so only the rows with the pads and the scratch register count.

**What there is, and what is shared:**

| Piece | Today | Proposed |
| --- | --- | --- |
| pages, frames, exceptions, `app_main` | `platforms/mps2-an505/src/runtime.cpp` | used unchanged in the prototype; one shared file |
| memory functions | a copy in each of four platforms | the same shared file, or a fifth copy |
| `wfi`, `halt`, MSPLIM, fault report | `hal/cortex_m` | used; its report must go to our text, not to the CMSDK UART |
| image definition, 52 vectors | in the HAT's `startup.cpp` | a copy in the new start-up |

The HAT keeps its start-up: it has no heap and its footprint gate forbids
`vtr::cortex_m::`. Its image must be the same to the byte before and after each commit,
compared as files.

**Text.** `text<0>` sends `print` to GPIO 0 at 115,200 baud. The user needs a
USB-to-serial adapter: the USB cable that powers the board shows nothing, since the tree
has no USB device stack. **This is the largest gap for the person of the brief,** and
wants an item of its own. Without `text`, `print` goes nowhere.

**A panic** says its text, if there is a `text`, and then blinks the board's own lamp
fast, for ever. The other pins stay as they are, so a lamp that is lit stays lit. With a
watchdog the board starts again after its time instead. A Pico 2 W has no lamp on that
pin, and shows nothing.

**The file.** UF2 is 512-byte blocks of 256 bytes each with an address and a family. A
Python writer of our own, from the format's specification (github.com/microsoft/uf2) and
the datasheet (5.5.2): family `0xe48bff59`, addresses from `0x10000000`. The lamp of
45,376 bytes becomes 178 blocks, 91 KB. Its test reads the file back and compares it with
the ELF's segments.

## 7. One driver for both kinds of bus

Yes, for what `latest()` does. The prototype writes it once, as steps that know no bus:
"read register 1", "write register 1", "wait a millisecond", "this is the answer". Two
short loops carry them out, one that calls a synchronous bus and one that awaits an
`i2c::chip`.

| The lamp program, measured | Flash | Its frames |
| --- | --- | --- |
| the driver as it is | 41,768 | no frame of its own |
| the steps, synchronous | 41,544 | no frame of its own |
| the steps, awaited | 45,376 | `latest` 328 bytes, `watch` 136 for 128 |

- The awaited form costs 3.8 KB of flash and 328 bytes. On a Pico it frees no time, since
  the bus holds the core either way. It is proposed for the guide's program nevertheless:
  the same tasks then run on a Pi, and the user meets one kind of chip.
  `bus.synchronous()` is there for who wants the bytes.
- `tmp117::sensor` keeps its other calls (`probe`, `configure`, `measure`) as they are.
  The HAT uses the sensor but not `latest()`, so its image should not change; the
  comparison decides.
- Both loops run one list of test cases, so they cannot drift apart.
- Not proposed: the whole driver as a coroutine (the HAT has no memory for frames), or a
  second driver by hand (the fan's fault came from exactly that).

The HAT's other chips (the clock, the time converter and the DAC) stay synchronous until a
program needs them awaited.

## 8. What it costs, measured

| Program | Flash before | Flash after | RAM before | RAM after |
| --- | --- | --- | --- | --- |
| nothing (`app_main` returns) | 15,390 | | 996 | |
| the blinking lamp | 21,290 | 24,254 | 1,012 | 1,188 |
| the lamp, today's driver | 38,628 | 41,768 | 1,012 | 2,212 |

"Before" is the same program written by hand on today's libraries with the same start-up.
RAM is `.data` and `.bss`; to it come 16 KB of stack, and the frames, from pages that are
taken 16 KB at a time. The computer is 168 bytes for the blinking lamp and 1,192 for the
lamp.

- **The 3 KB more** are mostly the `start()` that throws, the sleep (the old loop polled)
  and a 64-bit division. The division goes if the clock counts microseconds by shifting;
  to be tried.
- **Frames:** `blink` 104 bytes, before and after. In the lamp: `set_limit` 440, `watch`
  128, `guard` 88, the two under `when_all` 32 each. The loop's own is 44 and is new.
- **Only what is named:** the blinking lamp's image has no symbol of I2C or of the pin
  bank. This becomes a test on the image, as do the sizes above.
- **Not measured:** PWM, ADC, I2S, SPI, text and watchdog, which have no driver yet.

## 9. Tests without a board

- **A simulated Pico 2** from the register models that `rp2350` has (clocks, timer, pins,
  I2C, SPI, PIO, DMA), with new ones for PWM, ADC, UART lines, watchdog and the NVIC. Its
  sleep goes on to the next *enabled* interrupt. A part that forgets to enable its line
  then sleeps for ever, and the test says `stalled`; that fault is planted once to show
  it. The models keep time: a transaction, a conversion and a character take as long as
  the datasheet says.
- **The four target programs** run on it as they are written, each with a chip that
  disappears, a button that is pressed during a transaction, and a late `fill` for the
  sound.
- **What must not compile** (each cell of section 2's last column) is a compile test with
  its message.
- **QEMU 11.1.4 has no RP2350** (`-M help`); its Cortex-M33 boards are the `mps2`/`mps3`
  and `musca` ones. The masked `wfi` with a pending timer, the stack limit and an uncaught
  failure can be shown on `mps2-an505`; nothing of the chip's own blocks can.
- **What stays unproven until a board runs it:** that the boot ROM takes the image and the
  file, the flash's speed, the clocks, every block's electrical side, the pull-down fault
  (E9) of early chips, and any current. Each guide and README says "it has not run on a
  board".

## 10. The plan's six differences, one by one

1. **25 lines of addresses, resets and clocks:** gone; the list of parts knows them.
2. **A start that fails** throws a `vtr::failure`, as on the Pi.
3. **The wrong board:** a first Pico ignores the file, since its family is another.
   Another board with an RP2350 cannot be told apart, because nothing on it says what it
   is; the README does.
4. **The loop polls at full speed:** it sleeps, and needs no named interrupts (section 5).
5. **A transaction holds the core:** still so, and written down per block. An
   interrupt-driven I2C would free 0.12 ms at a time and cost code in each program; 0243
   left it until a program needs it, and none of the four does. The sound survives it,
   since DMA carries 10 ms.
6. **The flag for edges:** none here. The Pi's half is for the Pi 3 batch.

## 11. Left out, and why

- `chip.hold()`, for a picture behind a display's command: no target program has a
  display. `spi::command` with a command of several bytes is small and is built.
- `core_hz` in the bus configuration: the user of the board never sees it. Moving
  `restart_may_become_stop_start` to the chip concerns the Pi's controller, not this one.
- `adc::divided_by`: useful, but it has nothing to do with the board. I2S input and full
  duplex: no program.
- The second core, deep sleep, writing to flash, USB, the radio of a Pico 2 W, the RP2040.
- The chip's RISC-V cores: the parts would serve, the start-up, sleep and image definition
  would not; they are not built.

## 12. Decided without being asked

- The component is hal/pico2 (`vtr::pico2`), and the new drivers for PWM, ADC, I2S and
  the watchdog are in `hal/rp2350`: who uses the chip on another board does not get the
  board.
- One object with a list, not separate parts as on the Pi. The alternative keeps the Pi's
  shape and finds a clash only at the start.
- Parts are named by pin, never by block number: the board's print shows pins.
- When `app_main` returns, the board halts with its pins as they are.
- The watchdog is in this batch, because a fan that keeps its last speed after a panic is
  the one harm these four programs can do.
- The inverted fan: at rest the pin is low, the transistor is off, and a usual four-wire
  fan runs at full speed. So a board that does not start cools.

## 13. What I need from others, and the order of the work

From the Linux lead: consent to platforms/rp2350-pico2 (start-up, linker script,
support entry), a UF2 writer in `tools/image-builder/`, `vtr_pico2_image` in `cmake/`, one
shared file for the runtime and memory functions of `mps2-an505`, and whether the preset
`qemu-cortex-m` may build images for a real chip under that name. Without the shared file
I copy it, marked as the others.

Order, each a commit with its tests: (1) the start-up, the file and the blinking lamp; (2)
I2C, inputs, text and the lamp, with the TMP117's steps; (3) PWM, watchdog and the fan;
(4) I2S and the sound; (5) ADC and SPI. If it grows too large, (5) goes to a batch of its
own: no target program uses it.

Questions that a judge should press on: is the list in one object worth being unlike the
Pi, and is 3.8 KB a fair price for one kind of chip driver in the guide?

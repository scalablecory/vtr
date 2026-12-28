# 0276: A Pico 2 in one object

- Status: auto-accepted (implemented before the owner could accept it, 2026-12-27)
- Date: 2026-12-27
- Phase: 12m
- Governs: `hal/pico2/`, `platforms/rp2350-pico2/`, `cmake/vtr-pico2.cmake`,
  `tools/image-builder/elf2uf2.py`, `tools/image-builder/elf2uf2_test.py`

## Context

A program for a Raspberry Pi Pico 2 was about 60 lines of the board before its first line of
its own: register blocks, resets, clocks and pin functions in an order that nothing checks,
a loop that never sleeps, buffers that must outlive a DMA channel, and no way to make a file
that the board takes. The one start-up for the chip belongs to the GPSDO HAT.

The owner wants a layer with a refined, easy interface over the drivers, and to see where it
allocates, how large a coroutine is and whether errors are simple. Nothing of this has run
on a board: QEMU has no RP2350.

## Decision

1. **The program gives one object the list of all that it uses.**
   `static pico::computer computer(pico::led, pico::input<4>);` and
   `auto [lamp, button] = computer.start();`. Only an object that has the whole list can
   refuse a pin that is named twice when it is compiled. Two parts that need one block of
   the chip, and two PWM pins that are one output, are refused likewise. State machines and
   DMA channels are not counted by the compiler: a second taker is refused by `start()`.
   The alternative was an object for each part, made from the computer, as on the
   Raspberry Pi: there most parts are blocks of their own, here all share the pins.
2. **`start()` throws**, a `vtr::failure` that says what did not start. The parts that had
   started are stopped, outputs keep their levels, and it may be called again. Nothing is
   taken from the chip in the constructor.
3. **Outputs have their levels first**, before the clocks. A lamp that means "still hot" is
   on when the crystal does not start.
4. **Interrupts stay masked in the whole program** and there is no handler. The lines of the
   parts in the list are enabled, so that one that is pending ends the sleep, also when it
   came before the sleep began. Every wake looks at all parts. A handler for each part, as
   `hal/cortex_m` has, would need a vector table that the program fills, and state shared
   with it. An interrupt that is taken all the same is a panic that says so.
5. **A panic blinks the board's lamp**, since most boards have nothing else to say it with: a
   start that failed as many times as its error's number says, anything else on and on. What
   is common to every program (`start_error`: pins, crystal, clocks, blocks, timer) fails
   before a serial port works, so the count is all there is. A part has an error and a text
   of its own, so that a program holds only the texts of its parts, and `text` starts before
   the other parts and says them. All other pins stay as they are.
6. **A program runs in a test as it is.** `basic_computer` is a template over the chip, and
   `testing::sim_pico` is one made of the register models of `hal/rp2350`, with a time that
   passes and a processor that sleeps. The list is a constant (`pico::parts`) and the tasks
   are templates in a header, which the image and the test include.
7. **The start-up is a platform of its own**, `platforms/rp2350-pico2`, whose runtime is a
   marked copy of parts of `platforms/mps2-an505`. Its fault report goes on below the
   program's stack, so no second stack is kept back.
8. **The start-up is tested on `mps2-an505`**, which has the same processor and finds its
   vector table at the same address: a linker symbol moves the memory. That shows the
   start, the panics, the stack's limit and the sleep. It shows nothing of the chip's own
   blocks.
9. **The file for the board is written by our own tool** from the UF2 specification and the
   RP2350's datasheet, in the family of Secure Arm programs, which an RP2040 does not take.
10. **An I2C transaction holds the core, although it is awaited.** The driver waits, and
    `i2c::immediate` makes it a controller for tasks. An interrupt for each byte would free
    0.1 ms of a program that has nothing to do in it, for more code in every list with a
    bus. The buffers lie in the part, before the bus, where a program cannot put them in the
    wrong order.

## Consequences

- A name in `auto [fan, heater] =` can stand at the wrong pin, and two outputs that are
  swapped compile. `computer[fan]`, with `fan` a name for `pico::output<17>`, puts the name
  beside the pin.
- An interrupt costs a look at every part. A list has a handful.
- The computer is static in every program: its parts are used by reference.
- What stays unknown until a board runs it: whether the boot ROM takes the image and the
  file, the speed of code in the flash, the clocks, and the electrical side of every block.

## Evidence

- `pico2_start_ok_qemu` and its five neighbours (`platforms/rp2350-pico2/tests/`): items 4,
  7 and 8 on QEMU's Cortex-M33.
- `pico2_computer_test`: items 1 to 5 on the simulated Pico. `pico2_wires_test`: items 5 and
  10. `ti_lamp_pico2_test`: item 6, with a whole program.
- RP2350 datasheet: 5.5.2 and 5.5.3 (UF2), 5.9.5 (image definition), 7.5 (resets), 8.1
  (clocks), 8.5 (ticks), 9 (GPIO), 12.1 (UART), 12.2 (I2C), 12.8 (timer).

# rp2350-pico2

Status: experimental (0.1.0). Decisions 0276, 0280.
How far each function of the board has come:
[its support page](../support/rp2350-pico2.md).

Names: target `vtr::rp2350-pico2`, include `<vtr/platform/platform.hpp>`, namespace
`vtr::platform`.

Programs for a Raspberry Pi Pico 2: the start-up, the C++ runtime, and the file for the
board. What the program does with the board is [pico2](../../hal/pico2/README.md)'s.

**No program made with it has run on a board yet.** QEMU has no RP2350. The start-up was run
on QEMU's `mps2-an505`, which has the same kind of processor and none of the chip's parts.

A program is a directory with two files. `blink.cpp` is [the example](examples/blink.cpp)
with [its header](examples/blink.hpp), or [the first program of `pico2`'s
guide](../../hal/pico2/USAGE.md#a-first-program), whose text a computer shows, or [the one
after it](../../hal/pico2/USAGE.md#tell-it-what-to-do), which does what you type
(`pico2_answers`), or [the lamp of `ti`'s guide](../../hal/ti/USAGE.md#put-it-on-a-board),
or [the fan of `pwm`'s](../../libraries/platform/pwm/USAGE.md#put-it-on-a-board), or [the
tea timer of `i2s`'s](../../libraries/platform/i2s/USAGE.md#a-timer-for-tea), and:

```cmake
cmake_minimum_required(VERSION 3.28)
project(blink CXX)
include(/path/to/vtr/cmake/vtr.cmake)
vtr_require(rp2350-pico2)
vtr_pico2_image(NAME blink SOURCES blink.cpp)
```

```sh
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel \
  --toolchain /path/to/vtr/cmake/toolchains/cortex-m33-freestanding.cmake
cmake --build build        # makes build/blink.uf2
```

To put it on the board (these steps are the datasheet's, 5.5; nobody has done them with such
a file yet): hold BOOTSEL while you plug the board in, and copy `blink.uf2` onto the drive
`RP2350` that appears. By the datasheet the board then starts the program by itself, and
again each time it has power.

If the board's lamp blinks in groups with a pause between them, `start()` failed: 3
crystal, 4 clocks, 5 a part of the chip, 6 timer, 7 an I2C block, 8 the watchdog, 9 the
analogue-to-digital converter. A fast blink without a pause is any other panic. With
`usb_text` in the program's list, 7 to 9 and every later panic are also said in words, to
a terminal on the computer at the USB cable; with `text<0>`, on GPIO 0 at 115,200 baud. 3
to 6 come before the port works. Over USB the words wait until a terminal is opened. With
`watchdog` in the list the board starts anew before that, and the program that begins then
says them.

Untrusted input: none of its own; `usb_device_fuzz` covers what a computer sends
Footprint gate: `pico2_blink_footprint`, `pico2_hello_footprint`, `pico2_part_adc_footprint`, `pico2_part_temperature_footprint`, `pico2_part_spi_footprint`, `pico2_part_text_footprint`, `pico2_part_typing_footprint` (qemu-cortex-m)

## Files

- `include/vtr/platform/platform.hpp`: `app_main`, `print`, `write`, `finish`.
- `src/startup.cpp`: the vector table, the boot ROM's block, reset, the report of a fault.
- `src/runtime.cpp`: memory functions, panic, the memory for tasks. Mirrored in
  `platforms/mps2-an505/src/runtime.cpp`.
- `src/board.cpp`: what both do with the board's own blocks.
- `src/serving.cpp`: the end of a program with `usb_text`, whose port goes on after it.
  Only such a program links it, and `src/lamp.cpp`, its lamp of a panic.
- `include/vtr/platform/detail/panic_text.hpp`: the words of a panic.
- `link.ld`: 4 MB of flash, 512 KB of memory with a stack of 16 KB at its end.
- `cmake/vtr-pico2.cmake`: `vtr_pico2_image`.
- `tools/image-builder/elf2uf2.py`: writes the `.uf2` file.
- `tests/rp2350_pico2_start.cpp`: what the start-up does, on `mps2-an505`; `tests/an505.hpp`:
  that board's serial port and timer.
- `tests/rp2350_pico2_parts.cpp`: a small program for each part of a list, for its size.

## Ownership, interrupts, allocation

Everything between the static objects and the stack is one region that tasks and stored
exceptions are allocated from, some 495 KB. When it is full, the call of a task throws
`out_of_space`. There is no general heap: `new` does not link.

Interrupts are masked at reset and stay so. A stack that runs over is stopped by the
processor's limit register and is a panic, not overwritten memory.

### Errors

`app_main` is `noexcept`. An exception that leaves it is a panic that prints its text.
After a panic, a fault, a full stack and a return from `app_main`, every pin has the level
that the program's list gives it (`vtr/pico2/rest.hpp`), before a word is said, also with
`throw_trace::print_uncaught()`. If `usb_text` itself faults or panics while it says the
last words, the lamp alone shows the end. When it does so in the report of a fault, the
processor stands still with the lamp dark, until a watchdog ends that.

## Limits and frames

16 KB of stack. The two banks of 4 KB behind the 512 KB are not used.

## Known hazards

- **Another board with the same chip**: every RP2350 takes the file, and nothing on a board
  says which it is. GPIO 25 is a lamp on a Pico 2, and may be anything elsewhere. A first
  Pico (RP2040) refuses the file by its family.
- **What an earlier program can leave after a debugger's restart**: the regulator's
  voltage, the access rules and two more, which the start-up does not write. Pulling the
  plug ends them; `tests/README.md` has the whole list.

### To try on the first board

No Pico 2 has run this yet. What neither the datasheet nor a model tells, about
`usb_text`:

- Does the memory keep a panic's words over the watchdog's reset, and does the boot ROM
  leave their place alone? If not, nothing is said of the last program.
- Does the USB controller's PHY come back from the watchdog's reset by itself, and does
  the computer notice that the board has left for 10 ms?
- What does Windows do with text while no program has the port open: is it kept for the
  terminal, or lost?
- Does macOS show the port, and do its terminals switch on DTR?
- Does Linux's ModemManager open the port and take the first lines, or type into it?
- Does the board behave with a second supply at its pins while the cable is out? The
  program does not look at the cable's voltage.

## Not supported

- The chip's RISC-V cores, and a second core.
- Writing the flash from a program, and signed images.

## Verification

- `rp2350_pico2_examples_test` (1 case): `pico2_blink`'s program on the simulated Pico 2.
  `pico2_heat_lamp`'s is run by `ti_lamp_pico2_test`, `pico2_cooler`'s by
  `pwm_pico2_test`, `pico2_tea_timer`'s by `i2s_pico2_test`, `pico2_hello`'s by
  `pico2_hello_runs` and `pico2_answers`' by `pico2_answers_runs`.
- `pico2_blink_file`, `pico2_hello_file`, `pico2_answers_file`, `pico2_heat_lamp_file`,
  `pico2_cooler_file` and `pico2_tea_timer_file`: the `.uf2` file read back and compared
  with the program, its vectors, and the boot ROM's block within the first 4 KB.
- `pico2_start_ok_qemu`: variables, constructors, tasks and the sleep, on `mps2-an505`;
  and that an earlier program is ended before the variables have their first values. What
  ends it is tried on the simulated Pico 2 (`pico2_ends_test`).
  `pico2_start_uncaught_qemu`, `pico2_start_overflow_qemu`, `pico2_start_fault_qemu`,
  `pico2_start_unmasked_qemu` and `pico2_start_failed_qemu`: what each panic says, and
  that the pins are at rest before it; `pico2_start_ended_qemu`: that they are after a
  return. `pico2_start_early_qemu`: a fault before the variables have their first values.
  `pico2_start_served_qemu` and `pico2_start_kept_qemu`: a part that goes on is served
  after a return, and a panic's words are there after a second start; the USB controller
  itself is not on that board. `pico2_start_panicked_qemu`: the handler of a panic serves
  that part beside the lamp. `pico2_start_faulty_qemu` and `pico2_start_failing_qemu`: a
  part that faults or panics itself is asked once, and the lamp goes on;
  `pico2_start_early_served_qemu`: one is not asked before the variables have their first
  values. `pico2_start_traced_qemu` and `pico2_start_traced_task_qemu`: the pins are at
  rest before an exception's trace, which is one of the last words.
  `pico2_start_again_qemu`: a second start without a reset, as a debugger may do. QEMU
  does not have the chip's NMI_MASK registers, so no test sees that the start-up clears
  them.
- `pico2_runtime_bench_qemu`: what the runtime costs, below.
- `elf2uf2_test`: the writer of the file.
- `pico2_blink_footprint`: a blinking lamp has no I2C, PIO, DMA, USB or serial port in it.
  `pico2_hello_footprint`: the one that talks over USB has no other of these.
  `pico2_heat_lamp_footprint` and `pico2_cooler_footprint`: no PIO, DMA or SPI in these
  two. `pico2_tea_timer_footprint`: no I2C, PWM or serial port in the one with sound.
  `pico2_part_adc_footprint` and its five neighbours: a program with one part of a list
  has the code of that part and of none of the others.
- The mutations: `tests/mutations.json`.

## Benchmarks

Image size, MinSizeRel, GCC 16.1: `pico2_blink` takes 23,784 bytes of flash and 1,188 of
memory besides the stack. Most of it is what every program has: exceptions, the allocator
and the clocks. `pico2_hello`, the same with text over USB, takes 33,172 and 3,000, of
which 1,024 are the text that waits and 516 a panic's words. `pico2_answers`, which reads
what is typed and the chip's temperature, takes 53,160 and 4,248. `pico2_heat_lamp`, with
inputs, I2C, text and the watchdog, takes 45,560 and 1,412; `pico2_cooler`, with PWM in
place of the inputs, 45,156 and 1,620; `pico2_tea_timer`, with a button and sound, 43,940
and 5,620, of which 3,840 are the sound's.

### What a part takes

The smallest program with a lamp and a task that waits (25,940 bytes of flash and 1,188 of
memory), and what it grows by with one part more that is used once:

| Part | Flash | Memory |
|---|---|---|
| `spi`, one transaction | 4,124 | 176 |
| `adc`, one voltage | 7,568 | 928 |
| `temperature` | 8,904 | 928 |
| `usb_text`, one line said | 9,020 | 1,812 |
| `usb_text`, a line said and one read | 14,480 | 2,132 |

`pico2_runtime_bench`, in instructions, which QEMU counts on its `mps2-an505`
(`tools/check.py test -p qemu-cortex-m pico2_runtime_bench_qemu` runs it). The chip's flash and
its cache add time that is not in them.

| Operation | Instructions |
|---|---|
| a task called and ended | 292 |
| a failure thrown and caught | 18,863 |
| `memcpy` of 256 bytes (byte by byte) | 1,292 |

At 150 MHz a failure would be some tenths of a millisecond: for what goes wrong, not for what
happens in every round.

# Changelog: rp2350-pico2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The start-up, runtime and linker script of a Raspberry Pi Pico 2 (decision 0276), and
  `vtr_pico2_image`, which makes the `.uf2` file that the board takes from its USB drive.
- The start-up ends what an earlier program left running, before it touches the memory,
  and puts the pins of the program's list at their levels.
- Four programs: `pico2_blink`, `pico2_heat_lamp`, the lamp of `ti`'s guide,
  `pico2_cooler`, the fan of `pwm`'s, and `pico2_tea_timer`, the bell of `i2s`'s.
- `pico2_hello`, a first program that talks over the USB cable (decision 0280). After the
  end of a program with `usb_text` its port goes on, and a panic's words are kept over the
  watchdog's restart. A program without it has the same code as before.
- `pico2_answers`, a program that does what is typed at the computer. A small program for
  each part of a list measures what that part takes.
- The pins are at rest before the text of `throw_trace::print_uncaught()` too, which takes
  milliseconds (`vtr_program_ends`).
- Known hazards: "Another board with the same chip", "What an earlier program can leave after
  a debugger's restart".

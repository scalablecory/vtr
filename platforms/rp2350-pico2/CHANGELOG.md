# Changelog: rp2350-pico2

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- The start-up, runtime and linker script of a Raspberry Pi Pico 2 (decision 0276), and
  `vtr_pico2_image`, which makes the `.uf2` file that the board takes from its USB drive.
- The start-up ends what an earlier program left running, before it touches the memory.
- Two programs: `pico2_blink`, and `pico2_heat_lamp`, the lamp of `ti`'s guide.
- Known hazards: "Another board with the same chip".

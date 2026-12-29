# Changelog: desk-board

Versions follow [decision 0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## 0.1.0 (unreleased)

- Added: `desk::board` and `desk::plain_board`, a computer with Linux as the board of
  `net::machine` (decision 0271); `desk::network_card`, a TAP device as its card;
  `desk::ctrl_c`, Ctrl-C and `kill` as a token.
- Added: a usage guide, `USAGE.md`: a plant pot on the desk, in an image and in a
  simulated office, and the card alone.
- The guide's plant pot is also a virtual machine of Hyper-V (`plant_pot_hyperv.cpp`),
  switched off by "Shut Down".
- `board_card::crypto_features`: what the processor has for AES-GCM, which `net::machine`
  passes on.
Usage guide unchanged: a library that has TLS asks, and a program does not.
- Known hazards: The signals are the process's. A program that never asks for `off()`
  needs two presses. A card that nothing looks at and nobody receives from does not
  recover. A cable that is out for less than a quarter of a second. A device's name in a
  sentence is what the program gave.

# Changelog: sdio

Versions follow [decision
0003](../../../design/decisions/0003-versioning-and-release-topology.md); unreleased and
unlicensed (decision 0001).

## 0.1.0

- Changed: `sdio_cost` and its usage guide give the frame bytes with `VTR_ASYNC_FRAMES` (on
  by default on Linux, `cmake/vtr.cmake`): each frame's header is 16 bytes larger.
- Fixed: a bus destroyed while an operation ran left the controller with an address inside
  it. It panics now.
  Usage guide unchanged: no call of it changes.
- Fixed: an operation whose token had already stopped was carried out when the bus was
  free. It now returns `canceled` with nothing sent, as the header says.
- A usage guide, `USAGE.md`: what card it is, and frames from a radio chip through lost
  answers. Its examples replace `sdio_example`.
- New: SDIO cards over a controller that can take them (decision 0219): the commands,
  registers and CIS reader without I/O, the bus with its functions, turns, repeats and
  interrupt, and a simulated card and controller. Hazards: the README's "An `io_failure`
  leaves the effect unknown", "A write that succeeded may still have failed in the
  function", "A card that is removed does not end an interrupt's wait", "An interrupt
  whose cause is not cleared comes back at once" and "A controller that is not polled
  stops every wait".

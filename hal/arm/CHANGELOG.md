# Changelog: arm

Versions follow [decision 0003](../../design/decisions/0003-versioning-and-release-topology.md); unreleased and unlicensed (decision 0001).

## Unreleased

- Changed: `pl011_stream` takes an `io::write_mode`.
  Usage guide unchanged: no program of it names one.
- `pl011::receiver` (`vtr/arm/pl011_receiver.hpp`): the PL011 for `serial::port`, which
  gives a program whole lines and sends its texts (decision 0273). The register model
  says that it is busy until the last character is out.
  Usage guide unchanged: `serial-port`'s guide shows how to send.
- `describe` for `pl031::absent`: why there is no time, in words.
- The example `arm_scanner_virt` serves its port from a coroutine that waits for the
  interrupt (decision 0237), where it wrapped the event source.
- [USAGE.md](USAGE.md), a guide, with the examples `arm_scanner`, `arm_scanner_virt`,
  `arm_queue` and `arm_silence` in place of `arm_example`.
- Fixed: characters typed before `uart::open` could stop QEMU's PL011 for good (it waits
  for a read of DR). Known hazard: "What arrives before `open` may be lost".
- Fixed: `stream = port.connect()` over a stream that is still open gave a closed one. A
  port has one stream now: `connect` closes the last one's handle, and what waits on it
  ends with `closed`.
- Fixed: one overrun counted twice, by the interrupt and by the next character's flag.
- `pl011::uart` has `room` and `send`, for a writer with a wait of its own.
- `pl011::port` takes the device that moves its bytes as its last template argument
  (`uart<B>` by default, as before), built in place with `std::in_place`; the PL011's
  DMACR is in `pl011.hpp`. `hal/bcm2835`'s `pl011_dma.hpp` is such a device (decision
  0215).
- The PL011's register model is `vtr/arm/testing/pl011_model.hpp` (from `tests/`).

## 0.1.0

- `uart::put_some`: the bytes the transmit FIFO has room for now, without waiting (the
  AArch64 console's `write_some`).

- `pl031.hpp`: the PL031 RTC's seconds counter, read only (`read_seconds`), for
  aarch64-uefi's `rtc_seconds()`.
- The PL011 stream throws its failures (decision 0096, phase 13j E8): `state_conflict`
  (`closed`) for a closed handle and for a write after the shutdown (which returned
  `invalid_argument`), `invalid_argument` for a read into a full lease;
  `shutdown_write()` returns nothing and throws on a closed handle.
- 13b review fixes: the PL011 keeps its interrupt masks while open, so a full receive
  ring with nothing to send no longer stops transmission for good (P13B-1); the stream's
  BREAK is taken in steps at polls, never a busy wait (P13B-14); GIC init clears the
  active state and pending SGIs an earlier stage left (P13B-12).
- First version (phase 13b): the GICv2 (GIC-400) distributor, CPU interface and v2m MSI
  frame and the PL011 UART, moved from `hal/aarch64` (decision 0059) because the
  Raspberry Pi 4 and the ZynqMP use them too. New: SGIs (`send_sgi`, `send_sgi_self`),
  wired SPIs decoded from the binding (`decode_spi`), the IAR handed to the caller for
  lines it does not claim; the PL011's baud divisors, interrupts and error flags, and
  `port`/`stream`, an interrupt-driven `io::byte_stream` with BREAK as end of stream.
  Register-model tests and the stream contract suite; booted on QEMU raspi3b, raspi4b
  and virt by `platforms/aarch64-kernel`.

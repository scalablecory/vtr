# A chip on a wire: the design

Phase 12m, `serial-bus`, `gpio`, `pwm`, `i2s`; to become decision 0274. Nothing here is
built. Numbers marked (m) were measured on a prototype that is no longer in the tree: GCC
14 for `qemu-cortex-m` (Cortex-M33), image `gpsdo_hat_fw`, the RP2350 image with an SPI
and an I2C bus. The rest is intent.

## 1. Who writes the device's program

A Pico 2 with a TMP117, a button and a lamp. The lamp is lit above a limit; a short press
puts the limit up by a degree, a long one sets it to 30 again. **A sensor that does not
answer lights the lamp too**: the program never goes on with the last temperature.

```cpp
vtr::task<void> watch(auto& time, auto& sensor, auto& button, auto& lamp, auto say) {
  double limit = 30;
  for (;;) {
    const auto now = sensor.read(); // on the wire each time; no old value is kept
    lamp.write(!now || now->celsius() > limit);
    if (!now)
      say(describe(now.error())); // "nobody answers at this address: check the wiring ..."

    const auto press = co_await io::within(
        time, seconds(1), [&](io::cancel_token over) { return button.pressed(over); });
    if (!press && press.error() == gpio::error::timed_out)
      continue; // nobody pressed for a second: look again
    if (!press)
      co_return say(describe(press.error())); // the pin is gone: not a press, not a loop

    const auto up = co_await io::within(
        time, milliseconds(800), [&](io::cancel_token over) { return button.released(over); });
    if (up)
      limit += 1;
    else if (up.error() == gpio::error::timed_out)
      limit = 30; // still down after 0.8 s: a long press
    else
      co_return say(describe(up.error()));
  }
}
```

What the board needs to start, in full. The new calls take none of it away: there is no
`rp2350::board`, which is another item (12m, `i2c`), and the guide shows this once.

```cpp
bool start(void (*say)(const char*)) { // false: a clock, a pin or the bus did not start
  const registers resets(rp::base::resets);
  rp::clocks<registers> clocks({registers(rp::base::clocks), registers(rp::base::xosc),
                                registers(rp::base::pll_sys), registers(rp::base::pll_usb),
                                resets});
  if (!clocks.start(rp::plan_12mhz) ||
      !rp::resets<registers>(resets).release(
          rp::reset_bit(rp::block_reset::io_bank0) | rp::reset_bit(rp::block_reset::pads_bank0) |
          rp::reset_bit(rp::block_reset::timer0) | rp::reset_bit(rp::block_reset::i2c1)))
    return false;
  rp::timer<registers> timer{registers(rp::base::timer0)};
  timer.set_source(rp::timer<registers>::source::clk_sys);
  rp::timer_clock clock(timer, clock_hz);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  rp::gpio<registers> gpio(
      {registers(rp::base::io_bank0), registers(rp::base::pads_bank0), registers(rp::base::sio)});
  rp::gpio_bank pins(gpio);
  auto key = pins.take_input<4>(gpio::pull::up);
  auto lamp = pins.take_output<17>(false);
  rp::i2c_master wire(registers(rp::base::i2c1), resets, rp::block_reset::i2c1,
                      rp::gpio_i2c_lines(gpio, 2, 3), clock, clock_hz, 400'000);
  if (!key || !lamp || !wire.open())
    return false;

  sb::i2c_device chip(wire, 0x48);
  tmp117::sensor sensor(chip, clock);
  if (const auto found = sensor.probe(); !found)
    return say(describe(found.error())), false;
  if (const auto set = sensor.configure({.conversion_mode = tmp117::mode::continuous}); !set)
    return say(describe(set.error())), false;
  gpio::button button(*key, time);
  vtr::exec::run(time, watch(time, sensor, button, *lamp, say), pins);
  return true;
}
```

**A fan behind a transistor that inverts.** How the wire is connected is said once:

```cpp
auto fan = pwm::attach_inverted(timer, 0); // `unsupported` here, if the timer cannot
if (!fan)
  return say(describe(fan.error()));
while (!stop.requested()) {
  const auto now = sensor.read();
  if (!now)
    say(describe(now.error()));
  const double part = now ? std::clamp((now->celsius() - 25) / 20, 0.0, 1.0) : 1.0;
  const auto set = co_await fan->apply(pwm::duty(25'000, part)); // no thermometer: full speed
  if (!set)
    say(describe(set.error())); // the fan keeps its last speed, and that is said
  co_await io::pause_until(time, time.now() + seconds(1), stop);
}
```

**A tone, and a meter.** Frames are in 32-bit full scale, whatever the wire carries.

```cpp
const auto end = co_await i2s::play(port, memory, [&](i2s::frames block) {
  for (i2s::stereo& frame : block) {
    const std::int32_t sample = tone.next();
    frame = {sample, sample};
  }
}, stop);
if (!end)
  say(describe(end.error()));

const auto end = co_await i2s::record(port, memory, [&](i2s::heard block) {
  std::int64_t peak = 0;
  for (const auto [left, right] : block)
    peak = std::max({peak, std::abs(std::int64_t{left}), std::abs(std::int64_t{right})});
  show(peak, block.after_gap()); // a gap is shown, not hidden
}, stop);
```

`memory` is one `std::span<std::byte>`, `i2s::bytes_for(milliseconds(20), config)` long,
declared before the controller that writes to it. The library plays one half while the
other is filled.

## 2. Who writes the chip's driver

The register table as the data sheet prints it, then its procedures (TMP117, SNOSD82D):

```cpp
namespace reg {
using word = sb::register_of<std::uint16_t>; // MSB first; std::endian::little for others
inline constexpr word temperature{0x00}, configuration{0x01}, eeprom_unlock{0x04},
    device_id{0x0F};
}

sb::result<void> configure(const config& wanted) noexcept {
  if (!wanted.valid())
    return std::unexpected(sb::device_error::out_of_range);
  const std::uint16_t bits = config_word(wanted);
  if (const auto done = sb::write_register(*bus_, reg::configuration, bits); !done)
    return done;
  const auto back = sb::read_register(*bus_, reg::configuration);
  if (!back)
    return std::unexpected(back.error());
  if ((*back & cfg::writable) != bits)
    return std::unexpected(sb::device_error::verify_failed);
  cfg_ = wanted;
  return {};
}
```

An EEPROM (24C32): a page at a time, and it does not answer while it stores one.

```cpp
// Stores `data` from `address` on. After an error, the pages before it are stored, and the
// page under way may hold a part of its new bytes: nothing is written twice by itself.
sb::result<void> write(std::uint16_t address, std::span<const std::uint8_t> data) {
  while (!data.empty()) {
    const auto part = data.first(std::min<std::size_t>(data.size(), page - address % page));
    const auto stored = sb::when_ready(delay_, milliseconds(10), [&] {
      return sb::write<page>(bus_, sb::bytes(address >> 8, address), part);
    });
    if (!stored)
      return stored;
    address += part.size();
    data = data.subspan(part.size());
  }
  return {};
}
```

## 3. The wishes, and what I propose

| Wish | Proposal |
|---|---|
| `chip.read_registers(0x00, r)` | `sb::read_registers(chip, 0x00, r)`, and `read_register` / `write_register` with a typed register. A width taken from an `int` argument would send four bytes without a word. Free functions, so an endpoint stays three calls |
| `return done;` | **One error type.** `bus_error` becomes a name for `device_error`, whose first five values it already has. The other way, bindings that convert, made the image 32 bytes larger (m); this one makes nothing larger |
| `bus.write(address, data)` | `sb::write<page>(bus, head, body)`: above the controller, from `head + page` bytes of stack; a longer body is `out_of_range`, nothing sent. **The copy stays, inside the call.** In the controller it cost 374 bytes as a second loop, or 104 in an image that never uses it (m), against 22 here |
| `sb::retry_for(delay, 10ms, ...)` | `sb::when_ready`, as `i2c` has it. It repeats **only** `nak_address`: the chip took nothing. A NAK of a data byte, a timeout or a lost bus is returned at once. With it `sb::wait_until(delay, limit, every, ask)` for a status bit, `not_ready` at its end; four loops in `ti` and `skyworks` go |
| `bus.probe(address)` | `sb::probe(bus, address)`, free: reads one byte, since an address alone cannot be sent by RP2350's block. Returns `result<void>`, not `bool`: a stuck bus is not "nobody there" |
| `bus.recover()` in the concept | **No.** RP2350's controller frees the bus itself after a failure; the contract will say that every one with its own lines does. A program could only ask again |
| `chip.exchange(out, in)` | **Not now.** No chip in the tree needs the bytes that come during the command, the RP2350's PL022 could (12.3), and the asynchronous `spi` has it |
| `sb::pin_spi` | Yes, a header of its own: four modes, several selects, `max_hz` kept with `delay` (500 kHz at most). A rate of 0 is `fault` |
| `button.released(stop)` | Yes. At once when the button is up and at rest, so a release while the program was busy is not missed. Long press, double press and repeat are `within` and a loop; no call for each |
| `pressed()` without a heap frame | The frame lies in the button (section 4) |
| `timer.attach(0, inverted)` | `pwm::attach_inverted(timer, 0)`: a wrapper that is a `pwm::channel`. In `attach` it would be a field in every channel, and a change of every driver |
| `i2s::stream(port, memory, fill)` | `i2s::play` and `i2s::record`: one name for two directions made the lambda's type decide |

## 4. What it costs

**A program that uses none of it: 0 bytes.** `gpsdo_hat_fw` with only the library changed:
92380 bytes of text before and after (m). Measured by comparing the two images' sizes;
`footprint.py diff --symbols` has not run. `serial-bus` gains `time` as a dependency.

**TMP117 rewritten, the proof:** the file from 265 to 237 lines, `sensor` from 137 to 113;
its `read_reg`, `read16`, `write16` and both wait loops are gone. The image stays at 92380
bytes (m). 22 of its 25 cases pass unchanged; the other three count waits and see that the
two spare looks after the limit, and the wait before the first look, are gone. They would
be changed. Two things the prototype showed: a wait counted in 64-bit nanoseconds cost 128
bytes, so durations are turned into 32-bit microseconds inline, and a driver whose
interval is a run-time setting, as this one's, needs a form that takes microseconds.

**The EEPROM's write:** 226 bytes against 204 by hand (m); the 22 are more than "not more
than the lines it replaces". The check of the page is among them.

**Allocation and frames** (m, with the trailer; Clang then elides what is awaited at
once):

| | Cortex-M33, GCC | 64-bit GCC | 64-bit Clang | from |
|---|---|---|---|---|
| all of `serial-bus` | none | none | none | no coroutine, no heap |
| `pressed` / `released`, one shared coroutine | 236 | 408 | 288 | the button |
| `i2s::play`: itself, two halves, two joins | 100 + 2 x 208 + 2 x 44 | 240 + 2 x 376 + 2 x 88 | 168 + 2 x 224 + 2 x 56 | the pool, once at the start; none for a block |
| `attach_inverted` | none of its own | | | |

A button grows from 24 bytes (64-bit) by its frame's room, aligned to 64: about 320 bytes
on a Cortex-M33. It is not extra there: a program that waits for a button holds that frame
nearly all the time. What it buys: no press can fail because memory is out. Where Clang
elides the frame the room is wasted. If the room is taken or too small the pool is used,
and a test for each preset fails when it no longer fits.

## 5. What a failure looks like

| | the program's author | the driver's author |
|---|---|---|
| no chip, wrong address | `nak_address`, in words | the same value, returned as it came |
| another chip there | `wrong_id` from `probe()` | writes the comparison |
| chip busy past its bound | `not_ready`, or `nak_address` after `when_ready` | the bound is an argument, never a default |
| a line held low | `arbitration` or `timeout`; the next call tries again | nothing to do; no repeat hidden |
| a write cut off | an error, never a repeat; the guide says what may be stored | says in the comment what may be stored |
| button's pin off | `disarmed`, not a press | |
| sound: a gap | `after_gap()` for the block that follows | |
| sound: the clock stops | `play` ends with `timeout`, the port stopped | |

## 6. The controllers

**None has to change.** The two that write inverted PWM do it already, and i2s, gpio and
the asynchronous buses are used as they are. What each cannot do:

| Block | Cannot | Where |
|---|---|---|
| RP2350 I2C (DW_apb_i2c) | send an address alone; free a bus whose SCL is held low; abort a stuck SDA by a register bit | RP2350 12.2, 12.2.13 |
| RP1 I2C (same block) | send an address alone | RP1 3.5 |
| BCM2835 BSC | see that its lines are held, lose arbitration, free the bus, use 10-bit addresses, write after the read part | BCM2835 3 |
| BCM2835 AUX SPI | free choice of the select's set-up and hold time | BCM2835 2.3.1 |
| BCM2835 PWM | say what a stopped channel puts out when inverted; so "off" runs on with no pulse | BCM2835 9 |
| RP1 PWM | nothing asked here | RP1 3.4 |
| RP2350 | has no PWM and no I2S driver in the tree: the fan and the sound are for a Raspberry Pi | |

## 7. What I am least sure of

1. The room for the frame in the button: is it worth about 320 bytes to somebody whose
   compiler elides it? The other way is an allocator argument, which every program then
   writes.
2. `sb::write<page>` still copies. The wish said "neither a copy".
3. `i2s::play` for two-channel sound alone; another number of channels is `unsupported`.

Order when accepted: `serial-bus` with TMP117, DAC8830, AS6500 and Si534x; `gpio`; `pwm`;
`i2s`; then the guides.

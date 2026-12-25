# i2s: sound in and out, without a gap that nobody noticed

Sound does not wait. A loudspeaker takes 48,000 samples a second, and if the next one is
not there it plays silence, which is a click. A microphone sends its samples whether you
take them or not. I2S is the wire for both: a small chip turns the numbers into sound, or
sound into numbers.

Here you hand over buffers, one behind the other, and sleep. While one plays you fill the
next. If you were too late, the next buffer says so.

## A first program

This plays a tone of 440 Hz for a second, and counts what arrives at the other end:

<!-- example: examples/i2s_first.cpp -->
```cpp
// Plays a tone of 440 Hz for a second on a simulated port, and counts what the far end hears.
#include "i2s_tone.hpp"

#include <array>
#include <cstdio>
#include <vtr/exec/run.hpp>
#include <vtr/i2s/sim.hpp>
#include <vtr/sim/world.hpp>

namespace i2s = vtr::i2s;

struct listener final : i2s::sim::sink {
  void frame(std::span<const std::int32_t> samples) noexcept override {
    periods += before < 0 && samples[0] >= 0 ? 1 : 0;
    before = samples[0];
    ++frames;
  }
  std::int32_t before = 0;
  int periods = 0, frames = 0;
};

int main() {
  std::array<std::byte, 480 * 4> one, two; // 10 ms each; they outlive what reads them
  listener ear;
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(&ear, nullptr);
  auto port = controller.open({.frame_rate = 48'000, .channels = 2, .sample_bits = 16});
  if (!port)
    return 1;

  tone a440(440, port->frame_rate());
  world.after(vtr::time::milliseconds(1001), [&] { port->stop(); }); // after the hundredth buffer
  const i2s::error end = vtr::exec::run(time, play(*port, a440, one, two), world, controller);
  std::printf("%d frames, %d periods, %u gaps\n", ear.frames, ear.periods, a440.gaps);
  std::puts(describe(end));
}
```

<!-- output: examples/i2s_first.out -->
```text
48000 frames, 440 periods, 0 gaps
the sound was stopped
```

`play` is a task that ends when the port is stopped. `exec::run` runs it, keeps the port's
clock in step with the simulated one, and gives back what `play` returned. The tone stays
in tune over the seams between the buffers:

<!-- example: examples/i2s_tone.hpp#tone -->
```cpp
// A triangle wave: `next()` is one sample of it, in 32 bits.
struct tone {
  tone(std::uint32_t hz, std::uint32_t frame_rate)
      : step(static_cast<std::uint32_t>((std::uint64_t{hz} << 32) / frame_rate)) {}
  std::int32_t next() {
    phase += step;
    const auto up = static_cast<std::int32_t>(phase >> 1);     // rises through one period
    return (up < 1 << 30 ? up : 0x7fff'ffff - up) - (1 << 29); // a quarter of full loudness
  }
  std::uint32_t step, phase = 0;
  std::uint32_t gaps = 0; // times that the listener heard silence in between
};

// Plays `sound` from `memory`, again and again, until the port is stopped or fails. One that
// fails stops the port, so that the other one below ends too.
vtr::task<void> play_from(std::span<std::byte> memory, vtr::i2s::port auto& port, tone& sound,
                          vtr::i2s::error& out_end) {
  const auto form = port.config();
  const auto frames = static_cast<std::uint32_t>(memory.size() / vtr::i2s::frame_bytes(form));
  for (;;) {
    vtr::lease buffer = vtr::lease::borrow(memory);
    const auto room = buffer.append(frames * vtr::i2s::frame_bytes(form));
    for (std::uint32_t i = 0; i < frames; ++i) {
      const std::int32_t sample = sound.next() >> (32 - form.sample_bits);
      for (std::uint32_t side = 0; side < form.channels; ++side) // left, then right
        vtr::i2s::store_sample(room, form.channels * i + side, form.sample_bits, sample);
    }
    const auto played = co_await port.write(std::move(buffer));
    if (!played.status) {
      out_end = played.status.error();
      if (out_end != vtr::i2s::error::stopped)
        port.stop();
      co_return;
    }
    sound.gaps += played.discontinuity ? 1 : 0;
  }
}

// Plays from two memories in turn: while one buffer plays, the other waits behind it. Returns
// why it ended.
vtr::task<vtr::i2s::error> play(vtr::i2s::port auto& port, tone& sound, std::span<std::byte> one,
                                std::span<std::byte> two) {
  vtr::i2s::error end_one{}, end_two{};
  co_await vtr::when_all(play_from(one, port, sound, end_one),
                         play_from(two, port, sound, end_two));
  co_return end_one == vtr::i2s::error::stopped ? end_two : end_one;
}
```

`play_from` fills a buffer, hands it over and waits. `write` returns when its last sample
has been played, so with one buffer there would be a hole after each. **Keep two on the
way.** Here two tasks take turns, and share the tone. A frame is one sample for each side,
and a buffer holds whole frames. The memory must outlive the controller that reads it.

What is on the way is also the delay: these two buffers are 20 ms. A sound that ends does
so by itself: stop writing, and the last `write` returns when its last sample has been
played. The last buffer may be shorter.

Nothing is allocated for a buffer. `play` and the two tasks in it have a frame each from
the heap, for as long as it plays. Link `vtr::i2s` and `vtr::executor`, and for the
simulated time `vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Listen to a microphone

A reading works the same way, with `read(buffer, frames)`. Many microphones for I2S send
24 bits in a place for 32, which is `{.sample_bits = 24, .slot_bits = 32}`. `load_sample`
makes a number of them, with its sign:

<!-- example: examples/i2s_meter.cpp#loudness -->
```cpp
constexpr std::uint32_t frames = 4800; // 100 ms at 48 kHz
using sound_memory = std::array<std::byte, frames * 2 * 4>;

// Shows the loudest sample of either side, until the port is stopped or fails.
vtr::task<void> watch_into(sound_memory& memory, i2s::port auto& port) {
  const std::uint8_t bits = port.config().sample_bits;
  const std::uint32_t samples = frames * port.config().channels;
  for (;;) {
    const auto got = co_await port.read(vtr::lease::borrow(memory), frames);
    if (!got.status) {
      std::puts(describe(got.status.error()));
      co_return;
    }
    std::int64_t peak = 0;
    for (std::uint32_t i = 0; i < samples; ++i)
      peak = std::max(peak, std::abs(std::int64_t{i2s::load_sample(got.buffer.bytes(), i, bits)}));
    std::printf("%3d %%%s\n", static_cast<int>(peak * 100 >> (bits - 1)),
                got.discontinuity ? ", after a gap" : "");
  }
}

// With two memories in turn: one waits for sound while the other is looked at.
vtr::task<void> watch(i2s::port auto& port, sound_memory& one, sound_memory& two) {
  co_await vtr::when_all(watch_into(one, port), watch_into(two, port));
}
```

The capture starts with the first `read` and goes on by itself. What arrives while no
`read` waits is lost, and the next one has `discontinuity`.

One microphone fills one side of the frame, the left or the right one, as its L/R pin
says. The other side is silent or noise.

## Put it on a board

The same `play`, on a Raspberry Pi 3 with no operating system and an amplifier such as the
MAX98357A. Its BCLK goes to pin 12 of the header (GPIO 18), LRC to pin 35 (GPIO 19) and
DIN to pin 40 (GPIO 21). It needs its supply and ground too, and stays silent while its SD
pin is low.

<!-- example: examples/i2s_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Plays until something fails, and returns what did.
vtr::i2s::error tone_on_pi() try {
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  for (const std::uint32_t pin : {18u, 19u, 21u})
    if (!pins.select(vtr::gpio::dynamic_index{pin}, pi::gpio_function::alt0))
      return vtr::i2s::error::fault;

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);
  auto port = controller.open({.frame_rate = 48'000, .channels = 2, .sample_bits = 16});
  if (!port)
    return port.error();

  tone a440(440, port->frame_rate());
  static std::array<std::byte, 480 * 4> one, two; // 10 ms each
  return vtr::exec::run(play(*port, a440, one, two), controller);
} catch (const vtr::failure&) { // something else uses the clock
  return vtr::i2s::error::in_use;
}
```

**This has not run**, on a Pi or in QEMU, which has no I2S for this board. The driver is
tested against a model of its registers, and
[its first comment](../../../hal/bcm2835/include/vtr/bcm2835/pcm.hpp) lists what only a
real one can settle.

The Pi's I2S holds 1.3 ms of this sound, and the loop has to refill it, at most
`controller.service_slack()` after `next_due()`: 0.98 ms here, and 0.48 ms for samples of
more than 16 bits. Filling a buffer is part of that time. A program that is busy for
longer needs a controller that takes the samples from memory by itself, and this driver
does not. To do something else beside the sound, give `exec::run` an executor and the
other controllers too, as [the gpio guide](../gpio/USAGE.md) does with its pins.

The start-up maps the memory from 0x3f00'0000 on as device memory. Link `vtr::bcm2835`
too. A microphone's data goes to pin 38 of the header (GPIO 20), which needs `alt0` like
the others.

Many other sound chips want a fourth clock and are told by I2C what to do first. There is
no driver for one here yet. The Pi 5's controller is in
[hal/rp1](../../../hal/rp1/README.md). There is none for the sound that Linux gives a
program (ALSA).

## When it goes wrong

Nothing on an open port throws; the Pi's controller can when it is made. Each buffer comes
back with an `i2s::error` in `status`. `describe` has a text for each to show, and they
mean:

- `stopped`: somebody called `stop()`, or the port has ended. This is how `play` ends.
- `timeout`: no clock came. One of the two ends makes the clock, and here you said that it
  is the other one (`role::target`).
- `invalid_argument`: the buffer is empty, or does not hold whole frames.
- `no_buffer_space`: too many buffers are waiting; a controller takes 8 as it comes.
- `fault`: the controller failed in another way. It ends only what was playing, and a
  buffer behind it goes on. That is why `play` stops the port.
- `canceled`: its token was requested.

`open` returns `invalid_argument` for a format that is not one, `unsupported` for one that
this controller cannot do, and `in_use` while somebody has the port. `frame_rate()` is
what the clock really runs at, which can be a little off.

What no error tells you: a wire that is off, or two ends that do not agree on the format.
The first is silence and the second is noise.

## Testing your program

The other end is a class that gives a frame or takes one. This is a microphone:

<!-- example: examples/i2s_meter.cpp#bench -->
```cpp
struct microphone final : i2s::sim::source {
  void frame(std::span<std::int32_t> samples) noexcept override {
    up = !up;
    samples[0] = up ? level : -level;
    samples[1] = 0;
  }
  std::int32_t level = 0;
  bool up = false;
};
```

<!-- example: examples/i2s_meter.cpp#run -->
```cpp
sound_memory one, two; // outlive the controller that writes to them
microphone mic;
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
i2s::sim::controller<> controller;
controller.connect(nullptr, &mic);
auto port = controller.open({.sample_bits = 24, .slot_bits = 32});
if (!port)
  return 1;
// The microphone is asked when 100 ms are full, so each level is set before that.
for (int at = 50; const int percent : {1, 40, 90}) {
  world.after(milliseconds(at), [&mic, percent] { mic.level = percent * (1 << 23) / 100 + 1; });
  at += 100;
}
```

Then the program comes too late once, the port is stopped, and at last no clock comes:

<!-- example: examples/i2s_meter.cpp#faults -->
```cpp
world.after(milliseconds(310), [&] { // as if the program had slept for 250 ms
  controller.advance_to(controller.now() + milliseconds(250));
});
world.after(milliseconds(700), [&] { port->stop(); });
vtr::exec::run(time, watch(*port, one, two), world, controller);

port = {}; // closes it
controller.no_clock = true;
port = controller.open({.sample_bits = 24, .slot_bits = 32, .role = i2s::role::target});
vtr::exec::run(time, watch(*port, one, two), world, controller);
```

<!-- output: examples/i2s_meter.out -->
```text
  1 %
 40 %
 90 %
 90 %
 90 %
 90 %, after a gap
the sound was stopped
the sound was stopped
the sound does not move on in time: does the other end give a clock?
the sound does not move on in time: does the other end give a clock?
```

After the pause two buffers come at once, and they are fine: they were waiting. The gap is
in front of the third. Each of the two tasks says why it ended.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

A gap is never silent, and the same task plays in a test and on a board. But a program has
to know why two buffers, and to arrange them itself.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `co_await vtr::when_all(play_from(one, port, sound, end_one),` breaks 1: two tasks take
  turns so that one buffer is always behind the other. Wanted:
  `co_await i2s::stream(port, memory, fill)`, which keeps them on the way.
- `vtr::i2s::store_sample(room, form.channels * i + side, form.sample_bits, sample);`
  breaks 1: samples go into bytes one by one, and the program counts out their places.
  Wanted: a frame of numbers, `frame = {sample, sample};`.
- `peak = std::max(peak, std::abs(std::int64_t{i2s::load_sample(got.buffer.bytes(), i, bits)}));`
  breaks 1: the same on the way in. Wanted:
  `for (const auto [left, right] : got.frames())`.
- Held by the release check: `vtr/i2s/i2s.hpp stream_config`.

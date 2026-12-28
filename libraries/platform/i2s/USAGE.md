# i2s: sound in and out, without a gap that nobody noticed

Sound does not wait. A loudspeaker takes 48,000 samples a second, and if the next one is
not there it plays silence, which is a click. A microphone sends its samples whether you
take them or not. I2S is the wire for both: a small chip turns the numbers into sound, or
sound into numbers.

Here you write a function that fills frames with numbers, or looks at them. It is called
again and again, always a little ahead of the sound. If it was too late, a later call says
so.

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
  std::array<std::byte, sound_bytes> memory; // outlives the controller, which reads it
  listener ear;
  vtr::sim::world world; // simulated time
  vtr::sim::virtual_clock clock(world);
  vtr::exec::executor time{vtr::time::clock_ref(clock)};
  i2s::sim::controller<> controller;
  controller.connect(&ear, nullptr);
  auto port = controller.open(sound_form);
  if (!port)
    return 1;

  int gaps = 0;
  world.after(vtr::time::milliseconds(1001), [&] { port->stop(); }); // after the hundredth block
  const i2s::error end = vtr::exec::run(time, play_a440(*port, memory, gaps), world, controller);
  std::printf("%d frames, %d periods, %d gaps\n", ear.frames, ear.periods, gaps);
  std::puts(describe(end));
}
```

<!-- output: examples/i2s_first.out -->
```text
48000 frames, 440 periods, 0 gaps
the sound was stopped
```

`play_a440` is a task that ends when the port is stopped. `exec::run` runs it, keeps the
port's clock in step with the simulated one, and gives back what the task returned. This
is all of it:

<!-- example: examples/i2s_tone.hpp#tone -->
```cpp
constexpr vtr::i2s::stream_config sound_form{
    .frame_rate = 48'000, .channels = 2, .sample_bits = 16};
// 20 ms of it: `play` asks for 10 ms at a time, while the 10 ms before it play.
constexpr std::size_t sound_bytes = vtr::i2s::bytes_for(vtr::time::milliseconds(20), sound_form);

// A triangle wave: `next()` is one sample of it, in 32 bits.
struct tone {
  tone(std::uint32_t hz, std::uint32_t frame_rate)
      : step(static_cast<std::uint32_t>((std::uint64_t{hz} << 32) / frame_rate)) {}
  std::int32_t next() {
    phase += step;
    const auto up = static_cast<std::int32_t>(phase >> 1); // rises through one period
    const std::int32_t wave = (up < 1 << 30 ? up : 0x7fff'ffff - up) - (1 << 29);
    return wave / 32; // soft: 42 dB below the loudest that there is. `/ 16` is 6 dB more.
  }
  std::uint32_t step, phase = 0;
};

// Plays 440 Hz until the port is stopped or fails, and returns which. `out_gaps` counts how
// often the listener heard silence in between.
vtr::task<vtr::i2s::error> play_a440(vtr::i2s::output auto& port, std::span<std::byte> memory,
                                     int& out_gaps) {
  tone a440(440, port.frame_rate());
  co_return co_await vtr::i2s::play(port, memory, [&](vtr::i2s::frames block) {
    out_gaps += block.after_gap() ? 1 : 0;
    for (vtr::i2s::stereo& frame : block) {
      const std::int32_t sample = a440.next();
      frame = {sample, sample};
    }
  });
}
```

A frame is one sample for each side. Samples always have 32 bits, whatever goes over the
wire: the port plays as many of the upper ones as it was opened for. A frame that you
leave out is silent. A second loop over the same block finds what the first one left, so a
second voice is added with `+=`.

The tone is soft: its peaks are 42 dB below the loudest that a sample can say. An amplifier
makes much of little, so begin like that, and double the numbers (6 dB) until it is loud
enough.

`play` divides the memory in two. One half plays while your function fills the other, so
it has 10 ms at most for that here, and less on a controller that your program has to
serve ([below](#put-it-on-a-board)). When it took longer, the listener heard silence, and
two calls later `after_gap()` says so. It also tells of the pause between two sounds on
one port. All of the memory is also the delay between your
function and the ear. The memory must outlive the controller that reads it, so declare it
first.

`play` goes on until the port is stopped or fails, or until you request the token that you
gave it last, and returns which. That token leaves the port open for the next sound, and a
`record` that runs beside it on the same port goes on. Your function can end the sound
with it too.

Nothing is allocated for a block. When it starts, `play` takes the frames of five
coroutines from the heap: about 600 bytes on a Cortex-M33, and at most 1.3 KB on a 64-bit
computer. Link `vtr::i2s` and `vtr::executor`, and for the simulated time
`vtr::simulation`.

[In your own program](../../USAGE.md#in-your-own-program): how CMake gets this library.

## Listen to a microphone

`record` works the same way, and gives your function what was heard. Many microphones for
I2S send 24 bits in a place for 32, which is `{.sample_bits = 24, .slot_bits = 32}`. You
get them as numbers of 32 bits too, so full scale is the same for every microphone:

<!-- example: examples/i2s_meter.cpp#loudness -->
```cpp
constexpr i2s::stream_config sound_form{.sample_bits = 24, .slot_bits = 32}; // 48 kHz, 2 channels
using sound_memory = std::array<std::byte, i2s::bytes_for(milliseconds(200), sound_form)>;

// Shows the loudest sample of either side, ten times a second, until the port is stopped or
// fails.
vtr::task<void> watch(i2s::port auto& port, sound_memory& memory) {
  const i2s::error end = co_await i2s::record(port, memory, [](i2s::heard block) {
    std::int64_t peak = 0;
    for (const auto [left, right] : block)
      peak = std::max({peak, std::abs(std::int64_t{left}), std::abs(std::int64_t{right})});
    std::printf("%3d %%%s\n", static_cast<int>(peak * 100 >> 31),
                block.after_gap() ? ", after a gap" : "");
  });
  std::puts(describe(end));
}
```

Your function sees a block when it is full, here every 100 ms. If it is still busy when
the other half is full too, frames are lost, and a later block has `after_gap()`.

One microphone fills one side of the frame, the left or the right one, as its L/R pin
says. The other side is silent or noise.

`play` and `record` are for two channels. A port with another number of them has
`port.write` and `port.read`, which take a buffer of bytes each
([i2s.hpp](include/vtr/i2s/i2s.hpp)).

## Put it on a board

The same `play_a440`, on a Raspberry Pi 3 with no operating system and an amplifier such
as the MAX98357A. Its BCLK goes to pin 12 of the header (GPIO 18), LRC to pin 35 (GPIO 19)
and DIN to pin 40 (GPIO 21). It needs its supply and ground too, and stays silent while
its SD pin is low.

<!-- example: examples/i2s_pi.cpp#board -->
```cpp
namespace pi = vtr::bcm2835;
using registers = vtr::regs::mmio_bus<>;

// Plays until something fails, and says what did.
void tone_on_pi(void (*say)(const char*)) try {
  static std::byte memory[sound_bytes]; // the controller below reads it
  pi::gpio_bank<registers> pins(registers(0x3f20'0000));
  for (const std::uint32_t pin : {18u, 19u, 21u})
    if (!pins.select(vtr::gpio::dynamic_index{pin}, pi::gpio_function::alt0))
      return say("a pin of the amplifier cannot be used");

  pi::system_clock<registers> clock{registers(0x3f00'3000)};
  pi::cprman<registers> clocks(registers(0x3f10'1000), 19'200'000); // the crystal
  pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);
  auto port = controller.open(sound_form);
  if (!port)
    return say(describe(port.error()));

  int gaps = 0;
  say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));
} catch (const vtr::failure&) {
  say("the sound's clock did not start: does something else use it?");
}
```

**This has not run**, on a Pi or in QEMU, which has no I2S for this board. The driver is
tested against a model of its registers, and
[its first comment](../../../hal/bcm2835/include/vtr/bcm2835/pcm.hpp) lists what only a
real one can settle.

The Pi's I2S holds 1.3 ms of this sound, and the loop has to refill it, at most
`controller.service_slack()` after `next_due()`: 0.98 ms here, and 0.48 ms for samples of
more than 16 bits. So that, and not half of the memory, is the time that one call of your
function has here, and so has anything else in the program. More memory makes it worse:
each call then has more frames to fill. A program that is busy for longer needs a
controller that takes the samples from memory by itself, and this driver does not. To do
something else beside the sound, give `exec::run` an executor and the other controllers
too, as [the gpio guide](../gpio/USAGE.md) does with its pins.

The start-up maps the memory from 0x3f00'0000 on as device memory. Link `vtr::bcm2835`
too. A microphone's data goes to pin 38 of the header (GPIO 20), which needs `alt0` like
the others.

Many other sound chips want a fourth clock and are told by I2C what to do first. There is
no driver for one here yet. The Pi 5's controller is in
[hal/rp1](../../../hal/rp1/README.md). There is none for the sound that Linux gives a
program (ALSA).

## When it goes wrong

`play` and `record` return an `i2s::error`, which says what ended them. `describe` has a
text for each to show, and they mean:

- `stopped`: somebody called `port.stop()`.
- `canceled`: the token was requested. The port is still open.
- `timed_out`: the time was over that you gave with
  [`io::within`](../../io/async-io/README.md).
- `timeout`: no clock came. One of the two ends makes the clock, and here you said that it
  is the other one (`role::target`).
- `fault`: the controller failed in another way. The port is stopped.
- `invalid_argument`: the memory is too small for two frames.
- `unsupported`: the port has not two channels.
- `no_buffer_space`: other buffers of your own are waiting in the port already.

They throw when there is no memory for them to start, and pass on what your function
throws, once the port is stopped. The Pi's controller can throw when it is made.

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
sound_memory memory; // outlives the controller, which writes to it
microphone mic;
vtr::sim::world world;
vtr::sim::virtual_clock clock(world);
vtr::exec::executor time{vtr::time::clock_ref(clock)};
i2s::sim::controller<> controller;
controller.connect(nullptr, &mic);
auto port = controller.open(sound_form);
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
vtr::exec::run(time, watch(*port, memory), world, controller);

port = {}; // closes it
controller.no_clock = true;
port = controller.open({.sample_bits = 24, .slot_bits = 32, .role = i2s::role::target});
vtr::exec::run(time, watch(*port, memory), world, controller);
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
the sound does not move on in time: does the other end give a clock?
```

After the pause two blocks come at once, and they are fine: they were waiting. The gap is
in front of the third.

## Where it stands

Grade: **informed demo**, by [five points](../../../plan/phase-12l-usage.md#the-rubric).

Sound is a loop over frames, a gap is told, and the same task plays in a test and on a
board. The board's side is not as good.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);` breaks 1: the
  program looks up where each block of the chip is. Wanted: a board that knows its own.
- `say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));` breaks 4:
  the Pi's controller needs the program about every millisecond, so little else can run
  beside the sound. Wanted: one that takes the samples from memory by itself (DMA).
- Held by the release check: `vtr/i2s/i2s.hpp stream_config`.

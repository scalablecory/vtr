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
serve ([below](#on-a-raspberry-pi-3)). When it took longer, the listener heard silence,
and two calls later `after_gap()` says so. It also tells of the pause between two sounds
on one port. All of the memory is also the delay between your function and the ear. The
memory must outlive the controller that reads it, so declare it first.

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

The same `play_a440`, on a Raspberry Pi Pico 2 with a MAX98357A, an amplifier that makes
its sound from three wires. The program counts by GPIO numbers. The pins of the board have
others, 1 to 40, and its pin 18 is ground:

| Amplifier | Pico 2 | Pin of the board |
| --- | --- | --- |
| DIN | GPIO 20 | 26 |
| BCLK | GPIO 18 | 24 |
| LRC (LRCLK) | GPIO 19 | 25 |
| VDD (Vin) | VBUS, the 5 V of the USB plug | 40 |
| GND | ground | 38 |
| SD (SD_MODE) | 3V3(OUT), 3.3 V | 36 |
| GAIN (GAIN_SLOT) | nothing: 9 dB | |

A loudspeaker of 4 or 8 ohms goes between the amplifier's two outputs, and neither of its
wires to ground. Unplug the board from USB while you wire it.

- The amplifier takes 2.5 to 5.5 V, and 3.3 V on its three wires are enough for it at 5 V.
- SD low switches it off. At 3.3 V it plays the left channel, and the programs here put
  the same on both.

The amplifier's side is from its
[data sheet](https://cdn-shop.adafruit.com/product-files/3006/MAX98357A-MAX98357B.pdf)
(19-6779, revision 7), the board's from [pinout.xyz](https://pico2.pinout.xyz/). The
figure of the pins in Raspberry Pi's own data sheet could not be read for this guide, and
a ready-made amplifier board may have resistors of its own at SD: look at its description.

<!-- example: examples/i2s_tone_pico2.cpp#tone_pico2 -->
```cpp
namespace pico = vtr::pico2;

static std::byte memory[sound_bytes];
// DIN on GPIO 20, BCLK on 18, and LRC on the one after it, 19.
static pico::computer computer(pico::i2s_out<20, 18>);

// Plays for ever, and gives back how often it was late when somebody stops it.
int tone_on_pico2() {
  int gaps = 0;
  auto [sound] = computer.start();
  computer.run(play_a440(sound, memory, gaps));
  return gaps;
}
```

The board sends the samples out of the memory by itself. So the program has all of the 10
ms for the next block, and may do something else beside the sound: a line of 80 characters
of text takes 4 ms of them, one of 160 is a gap. When the program ends or panics, the
wires go low at once, and an amplifier without its clock is silent.
`pico::i2s_out<20, 18, 44'100>` has another rate. The MAX98357A knows 8, 16, 32, 44.1, 48,
88.2 and 96 kHz.

**This has not run on a board yet**: a test runs it on a simulated one, whose amplifier
hears the tone bit by bit as the function made it.

## A timer for tea

A press of the button lights the lamp. Four minutes later a bell rings, softly at first,
and the lamp blinks, until somebody presses again. The amplifier is wired as above, and
the button goes between GPIO 4, the board's pin 6, and ground, its pin 8. This is what the
program uses of a Pico 2:

<!-- example: examples/i2s_tea_pico2.hpp#tea_pico2 -->
```cpp
namespace pico = vtr::pico2;

// An amplifier has DIN on GPIO 20, BCLK on 18 and LRC on 19. The button is between GPIO 4 and
// ground, and the lamp is the board's own.
constexpr auto speaker = pico::i2s_out<20, 18>;
constexpr pico::parts wires(speaker, pico::input<4>, pico::led);

// 20 ms of sound: the program has 10 ms to make the next 10.
inline std::array<std::byte, i2s::bytes_for(vtr::time::milliseconds(20), speaker.form)> memory;

void run(auto& computer) {
  auto [sound, button, lamp] = computer.start(); // in the order of the list
  computer.run(timer(computer.time(), button, lamp, sound, memory, vtr::time::seconds(4 * 60)));
}
```

A [main of three lines](../../../platforms/rp2350-pico2/examples/tea_timer.cpp) makes it a
program, and [rp2350-pico2](../../../platforms/rp2350-pico2/README.md) the file that you
copy onto the board. The rest names no board:

<!-- example: examples/i2s_tea.hpp#ring -->
```cpp
// Full scale is 0x7fff'ffff. The first stroke is 42 dB below it, the loudest 18 dB below.
constexpr std::int32_t softest = 0x7fff'ffff >> 7, loudest = 0x7fff'ffff >> 3;

constexpr auto half_a_second = vtr::time::milliseconds(500);

// The lamp blinks until somebody presses the button, whether or not the bell can be heard.
vtr::task<void> press(auto& time, auto& button, auto& lamp, bool& pressed) {
  while (!pressed) {
    const auto got = co_await vtr::io::within(time, half_a_second,
                                              [&](auto stop) { return button.pressed(stop); });
    pressed = got || got.error() != vtr::gpio::error::timed_out;
    lamp.toggle();
  }
}

// Plays until `over`. A sound that fails begins again, as often as it takes: nobody else calls.
vtr::task<void> keep_playing(auto& time, i2s::output auto& sound, std::span<std::byte> memory,
                             auto& fill, const bool& enough, vtr::io::cancel_token over) {
  while (!enough) {
    (void)co_await i2s::play(sound, memory, fill, over);
    if (!enough)
      co_await vtr::io::pause_until(time, time.now() + half_a_second, over);
  }
}

// Rings softly, then louder with each stroke, until somebody presses the button.
vtr::task<void> ring(auto& time, auto& button, auto& lamp, i2s::output auto& sound,
                     std::span<std::byte> memory) {
  bell one(sound.frame_rate());
  std::int32_t how_loud = softest;
  std::uint32_t frames_left = 0; // to the next stroke
  int silent_blocks = 0;
  bool enough = false;
  vtr::io::cancel_source over;
  const auto fill = [&](i2s::frames block) {
    if (enough) {
      silent_blocks = one.silent() ? silent_blocks + 1 : 0;
      one.hush();
    }
    for (i2s::stereo& frame : block) {
      if (!enough && frames_left == 0) {
        one.strike(how_loud);
        how_loud = std::min(how_loud / 4 * 5, loudest); // 2 dB more
        frames_left = sound.frame_rate();               // one second
      }
      --frames_left;
      const std::int32_t sample = one.next();
      frame = {sample, sample};
    }
    if (silent_blocks == 2) // this one and the one that plays, so nothing is cut off
      over.request_cancel();
  };
  co_await vtr::when_all(keep_playing(time, sound, memory, fill, enough, over.token()),
                         press(time, button, lamp, enough));
}

// A press lights the lamp and begins the time; a second one puts it off.
vtr::task<void> timer(auto& time, auto& pin, auto& lamp, i2s::output auto& sound,
                      std::span<std::byte> memory, vtr::time::duration steep) {
  vtr::gpio::button button(pin, time);
  while (co_await button.pressed()) {
    lamp.write(true);
    const auto put_off =
        co_await vtr::io::within(time, steep, [&](auto stop) { return button.pressed(stop); });
    if (!put_off && put_off.error() == vtr::gpio::error::timed_out)
      co_await ring(time, button, lamp, sound, memory);
    sound.stop(); // the amplifier sleeps without its clock
    lamp.write(false);
    // Whoever silences a bell may press twice. That is no new tea.
    co_await vtr::io::pause_until(time, time.now() + half_a_second, {});
  }
}
```

The first stroke is as soft as the tone above, 42 dB below full scale. Each is 2 dB louder
than the one before, up to 18 dB below it.

`play` gives back why it ended. Here only one thing matters: the tea is ready, and nobody
else says so. So a sound that fails begins again, and the lamp blinks by the clock and not
by the bell.

A sound that starts, stops or changes its loudness from one sample to the next clicks. The
bell never does: a stroke swells within some 10 ms, and after the last press it fades
before `play` ends. `play` cuts off what is still in its memory when its token is
requested, so `ring` waits for two blocks of silence first.

<!-- example: examples/i2s_tea.hpp#bell -->
```cpp
// A sine, nearly: `next()` is one sample of it, from -32768 to 32767.
struct sine {
  sine(std::uint32_t hz, std::uint32_t frame_rate)
      : step(static_cast<std::uint32_t>((std::uint64_t{hz} << 32) / frame_rate)) {}
  std::int32_t next() {
    phase += step;
    const std::int32_t at = static_cast<std::int32_t>(phase) >> 16;
    const std::int32_t wave = at * (32768 - (at < 0 ? -at : at)) >> 13; // two parabolas
    return wave < 32767 ? wave : 32767;
  }
  std::uint32_t step, phase = 0;
};

// It dies away after each stroke, in a second or two. It never jumps: a stroke swells within some
// 10 ms, and hush() lets it fade as fast. A jump would be heard as a click.
struct bell {
  explicit bell(std::uint32_t frame_rate) : low(880, frame_rate), high(2'426, frame_rate) {}
  void strike(std::int32_t how_loud) { aim = how_loud; }
  void hush() { aim = 0; }
  bool silent() const { return loudness < 1 << 16; } // nothing is left of it in 16 bits
  std::int32_t next() {
    aim -= aim >> 14;
    loudness += (aim - loudness) >> 8;
    return (loudness >> 15) * ((3 * low.next() + high.next()) / 4);
  }
  sine low, high; // a bell's second tone is no multiple of its first
  std::int32_t aim = 0, loudness = 0;
};
```

It takes 43,910 bytes of flash, 5,608 bytes of memory besides the stack, of which the
sound has 3,840, and 1,816 bytes of coroutine frames while it rings. It has not run on a
board either; the test presses the button of a simulated one, and listens.

## On a Raspberry Pi 3

The same `play_a440` again, with no operating system and the same amplifier. Its BCLK goes
to pin 12 of the header (GPIO 18), LRC to pin 35 (GPIO 19) and DIN to pin 40 (GPIO 21).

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
no driver for one here yet. A microphone works on a Pi, and not on a Pico 2 yet. The Pi
5's controller is in [hal/rp1](../../../hal/rp1/README.md). There is none for the sound
that Linux gives a program (ALSA).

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
board. On a Pico 2 the board takes two lines. On a Raspberry Pi it is not as good.

The list below is what we want to improve. What comes after "Wanted" does not exist yet.

- `pi::pcm_controller controller(registers(0x3f20'3000), clocks, clock);` breaks 1: the
  program looks up where each block of the chip is. Wanted: sound as a part of the Pi's
  own object, as the Pico 2 has it.
- `say(describe(vtr::exec::run(play_a440(*port, memory, gaps), controller)));` breaks 4:
  the Pi's controller needs the program about every millisecond, so little else can run
  beside the sound. Wanted: one that takes the samples from memory by itself (DMA).
- Held by the release check: `vtr/i2s/i2s.hpp stream_config`.

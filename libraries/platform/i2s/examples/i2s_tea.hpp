// A timer for tea: a button, a lamp and a bell. i2s_tea_pico2.hpp has it for a Raspberry Pi Pico 2.
// Nothing here names a chip.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/gpio/button.hpp>
#include <vtr/gpio/gpio.hpp>
#include <vtr/i2s/stream.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/io/within.hpp>
#include <vtr/time/time.hpp>

namespace tea {

namespace i2s = vtr::i2s;

// guide: bell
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
// guide: end

// guide: ring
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
// guide: end

} // namespace tea

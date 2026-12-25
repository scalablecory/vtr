// A tone for a loudspeaker. i2s_first.cpp plays it on a simulated port, i2s_pi.cpp on a
// Raspberry Pi's.
#pragma once

#include <cstdint>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/i2s/i2s.hpp>

// guide: tone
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
// guide: end

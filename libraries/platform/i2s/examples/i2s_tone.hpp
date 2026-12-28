// A tone for a loudspeaker. i2s_first.cpp plays it on a simulated port, i2s_tone_pico2.cpp on
// a Raspberry Pi Pico 2, and i2s_pi.cpp on a Raspberry Pi 3.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/i2s/stream.hpp>

// guide: tone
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
// guide: end

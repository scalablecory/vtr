// A sound of any number of channels at another sample rate, for `load` (file.hpp).
#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <span>
#include <utility>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/signal_resample/resampler.hpp>
#include <vtr/wav/problem.hpp>

namespace vtr::wav::detail {
// Two channels at a time, or the last one alone: a file may have 65535 of them.
inline std::expected<audio_sample::sound, problem> at_rate(audio_sample::sound from, double rate) {
  if (from.rate == rate)
    return from;
  if (signal_resample::refused(from.rate, rate))
    return std::unexpected(file_error::rate);
  constexpr unsigned most = 2;
  constexpr std::size_t piece = 512; // frames
  signal_resample::resampler<most> convert(from.rate, rate);
  const std::uint64_t frames = convert.length(from.frames());
  audio_sample::sound made;
  if (frames > made.samples.max_size() / from.channels)
    return std::unexpected(error::size_overflow); // no address space, on a small machine
  made.rate = rate;
  made.channels = from.channels;
  made.replaced = from.replaced;
  made.samples.resize(static_cast<std::size_t>(frames) * from.channels);
  std::array<float, piece * most> in, out; // NOLINT: written before they are read
  for (unsigned first = 0; first < from.channels; first += most) {
    const unsigned count = std::min(most, from.channels - first);
    if (count < most || first == 0)
      convert = signal_resample::resampler<most>(from.rate, rate, count);
    const std::size_t come = from.frames();
    std::size_t taken = 0, given = 0;
    const auto keep = [&](std::size_t step) {
      for (std::size_t i = 0; i < step; ++i, ++given)
        std::copy_n(&out[i * count], count, &made.samples[given * made.channels + first]);
    };
    while (taken < come) {
      const std::size_t now = std::min(piece, come - taken);
      for (std::size_t i = 0; i < now; ++i)
        std::copy_n(&from.samples[(taken + i) * from.channels + first], count, &in[i * count]);
      const auto step =
          convert.process(std::span(in).first(now * count), std::span(out).first(piece * count));
      taken += step.taken;
      keep(step.given);
    }
    while (const std::size_t step = convert.end(std::span(out).first(piece * count)))
      keep(step);
  }
  return made;
}
} // namespace vtr::wav::detail

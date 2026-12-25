// Any two rates, settings and bits for samples through a chain that changes the rate, with a
// limiter on both sides of it where the rate allows one: a whole sound by `apply`, and the same
// in pieces, must give the same finite samples, as many as `length` and `needed` say, and none
// above the ceiling. The memory for a new sound ends at a million samples: more is a refusal,
// and the sound is as it was.
//
// The input: the two rates, the channels, the sizes of the pieces and of the room for them, the
// ceiling, and how often the samples behind them are repeated; then four bytes for each sample.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <span>
#include <vector>
#include <vtr/audio/limiter.hpp>
#include <vtr/audio/rate.hpp>

namespace audio = vtr::audio;

namespace {
struct input {
  std::span<const std::uint8_t> left;
  std::uint8_t byte() noexcept {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  }
  // One of the usual rates by a byte, or the eight bytes of any `double`.
  double rate() noexcept {
    constexpr std::array<double, 10> usual{8000,  11025, 16000, 22050,  32000,
                                           44100, 48000, 96000, 192000, 47999.999};
    if (const auto which = byte(); which < 0xc0)
      return usual[which % usual.size()];
    std::uint64_t bits = 0;
    for (int i = 0; i < 8; ++i)
      bits = bits << 8 | byte();
    return std::bit_cast<double>(bits);
  }
};
template <class T>
struct bounded {
  using value_type = T;
  bounded() = default;
  template <class U>
  bounded(const bounded<U>&) {}
  T* allocate(std::size_t count) {
    if (count > 1'000'000)
      throw std::bad_alloc();
    return std::allocator<T>().allocate(count);
  }
  void deallocate(T* memory, std::size_t count) { std::allocator<T>().deallocate(memory, count); }
  friend bool operator==(const bounded&, const bounded&) { return true; }
};
struct sound {
  std::vector<float, bounded<float>> samples;
  double rate;
  unsigned channels;
  audio::form form() const noexcept { return {rate, channels}; }
};
void must(bool holds) noexcept {
  if (!holds)
    __builtin_trap();
}
bool same(std::span<const float> one, std::span<const float> other) noexcept {
  return one.size() == other.size() &&
         (one.empty() || std::memcmp(one.data(), other.data(), one.size() * sizeof(float)) == 0);
}

template <class... Effects>
void check(const sound& from, std::size_t piece, std::size_t room, double ceiling,
           Effects... effects) {
  auto whole = from;
  const auto done = audio::apply(whole, effects...);
  auto made = audio::chain_for(from, effects...);
  if (!done) {
    must(*describe(done.error()) != 0 && same(whole.samples, from.samples));
    must(done.error().why == audio::error::memory || !made);
    return;
  }
  must(made.has_value() &&
       whole.samples.size() == made->length(from.samples.size() / from.channels) * from.channels);
  std::vector<float> block(room * from.channels);
  std::span<const float> right(whole.samples);
  const auto next = [&](std::size_t frames) {
    must(frames * from.channels <= right.size() &&
         same(std::span(block).first(frames * from.channels), right.first(frames * from.channels)));
    right = right.subspan(frames * from.channels);
  };
  for (std::span<const float> left(from.samples); !left.empty();) {
    const auto need = made->needed(room);
    const auto part = left.first(std::min(left.size(), piece * from.channels));
    const auto step = made->process(part, block);
    must((step.given == room) == (part.size() / from.channels >= need));
    left = left.subspan(step.taken * from.channels);
    next(step.given);
  }
  while (const auto given = made->end(block))
    next(given);
  must(right.empty() && made->replaced() == done->replaced);
  for (const float sample : whole.samples)
    must(vtr::fmath::fabs(static_cast<double>(sample)) <= ceiling);
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input in{{data, size}};
  const double from = in.rate(), to = in.rate();
  const unsigned channels = in.byte() % 2u + 1u;
  const std::size_t piece = in.byte() + 1u, room = in.byte() + 1u;
  const audio::limiter last{.ceiling = audio::decibels(-static_cast<double>(in.byte() % 100u))};
  const std::size_t times = in.byte() + 1u;
  sound song{{}, from, channels};
  std::vector<float> samples(std::min<std::size_t>(in.left.size() / 4 / channels, 500) * channels);
  if (!samples.empty())
    std::memcpy(samples.data(), in.left.data(), samples.size() * sizeof(float));
  // So that no input takes long: up to 4000 frames on either side, but for a sound that has no
  // memory at its new rate.
  const double grows = to > from ? to / from : 1;
  const bool too_long = grows * static_cast<double>(samples.size() * times) > 1.1e6;
  for (std::size_t n = 0; n < times; ++n)
    if (too_long || grows * static_cast<double>(song.samples.size() / channels) < 4000)
      song.samples.insert(song.samples.end(), samples.begin(), samples.end());
  constexpr double most = 3.5e38;
  const bool before = from >= 10000 && from <= 192000, after = to >= 10000 && to <= 192000;
  if (before && after)
    check(song, piece, room, last.ceiling.factor(), audio::limiter{},
          audio::to_rate(audio::hertz(to)), last);
  else if (after)
    check(song, piece, room, last.ceiling.factor(), audio::to_rate(audio::hertz(to)), last);
  else
    check(song, piece, room, most, audio::gain(audio::decibels(3)),
          audio::to_rate(audio::hertz(to)));
  return 0;
}

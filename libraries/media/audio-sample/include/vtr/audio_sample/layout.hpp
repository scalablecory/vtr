// How a sound is laid out: how many samples a second, and how many channels. Samples of
// several channels lie side by side: left, right, left, right.
//
// There are two kinds, so that a program cannot take one for the other (decision 0247 item
// 13). A `form` is what a file or a sound says of itself, and may be anything. A `layout<N>`
// is what the program wrote, `mono(48000)` or `stereo(48000)`, and N is how many channels
// the object that is made of it has room for.
#pragma once

namespace vtr::audio_sample {
// What a sound that came from somewhere says of itself. Nothing is checked.
struct form {
  double rate;
  unsigned channels;
  friend constexpr bool operator==(const form&, const form&) = default;
};

// What the program asks for: `channels` of them, with room for `Room`.
template <unsigned Room>
struct layout {
  double rate;
  unsigned channels = Room;
  friend constexpr bool operator==(const layout&, const layout&) = default;
};

constexpr layout<1> mono(double rate) noexcept { return {rate, 1}; }
constexpr layout<2> stereo(double rate) noexcept { return {rate, 2}; }
} // namespace vtr::audio_sample

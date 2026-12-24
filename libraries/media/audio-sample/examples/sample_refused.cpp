// Four blocks that are refused, and what the output holds afterwards.
#include <array>
#include <cmath>
#include <cstdio>
#include <span>
#include <vtr/audio_sample/convert.hpp>

namespace audio = vtr::audio_sample;

// guide: why
const char* why(audio::error e) {
  switch (e) {
  case audio::error::out_of_range:
    return "too loud for this format";
  case audio::error::nonfinite:
    return "infinite, or not a number";
  case audio::error::malformed_size:
    return "it ends inside a sample";
  case audio::error::short_output:
    return "the output is too small";
  default:
    return "a mistake in the call";
  }
}
// guide: end

int main() {
  using enum audio::format;
  std::array<std::byte, 8> bytes{};
  std::array<float, 4> samples{};

  const auto show = [](const char* what, const auto& result) {
    std::printf("%-18s %s\n", what, result ? "fine" : why(result.error()));
  };
  show("a sample of 1.2", audio::encode(pcm_s16, std::array{0.5f, 1.2f}, bytes));
  show("  as float32", audio::encode(float32, std::array{0.5f, 1.2f}, bytes));
  show("a sample of 0/0", audio::encode(pcm_s16, std::array{0.5f, std::nanf("")}, bytes));
  show("5 bytes of 16 bit", audio::decode(pcm_s16, std::span(bytes).first(5), samples));
  show("5 samples into 8", audio::encode(pcm_s16, std::array<float, 5>{}, bytes));
}

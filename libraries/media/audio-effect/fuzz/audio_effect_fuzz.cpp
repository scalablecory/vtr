// What comes from outside to an effect: the bytes that describe a sound, numbers of any kind
// for its knobs, and samples of any bits. What comes out is finite, in every block; a sound
// that is not taken comes out as it went in; and a format that is read can be written.
//
// The input: 40 bytes of a format, how many of them count, and then steps, each a byte that
// says what to do and what it needs.
#include <algorithm>
#include <array>
#include <bit>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <span>
#include <tuple>
#include <vector>
#include <vtr/audio_effect/effect.hpp>
#include <vtr/audio_effect/wave_format.hpp>

namespace audio = vtr::audio;
namespace fx = vtr::audio_effect;

namespace {
struct both {
  static constexpr fx::about about{
      .id = "0b6f7c1e-52a4-4d0e-9d0a-3f1f6a2f8c11", .name = "Both", .maker = "Fuzz"};
  double at = 200, louder = 0;
  bool deep = false;
  static constexpr auto knobs =
      fx::knobs(&both::at, "at", 20, 20000, &both::louder, "louder", -24, 24, &both::deep, "deep");
  auto effects() const {
    return std::tuple{audio::high_pass(audio::hertz(deep ? 20 : at)),
                      audio::gain(audio::decibels(louder))};
  }
};
constexpr fx::detail::table table = fx::detail::table_of<both>(1, 0);

struct input {
  std::span<const std::uint8_t> left;
  std::uint8_t byte() noexcept {
    if (left.empty())
      return 0;
    const auto value = left.front();
    left = left.subspan(1);
    return value;
  }
  template <class T, class Bits>
  T any() noexcept {
    Bits bits = 0;
    for (std::size_t i = 0; i < sizeof bits; ++i)
      bits = static_cast<Bits>(bits << 8 | byte());
    return std::bit_cast<T>(bits);
  }
  // A byte for its size, or eight for any `double`.
  double number(double least, double most) noexcept {
    if (const auto size = byte(); size < 0xf0)
      return least + (most - least) * size / 0xef;
    return any<double, std::uint64_t>();
  }
};
void require(bool good) {
  if (!good)
    std::abort();
}
struct running {
  alignas(table.align) std::array<std::byte, table.bytes> room;
  running(audio::form like, const fx::detail::standing& first) {
    table.make(room.data(), like, first);
  }
  ~running() { table.end(room.data()); }
  running(const running&) = delete;
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  input from{{data, size}};
  std::vector<std::byte> bytes(fx::wave_format_most_bytes);
  for (std::byte& each : bytes)
    each = static_cast<std::byte>(from.byte());
  bytes.resize(from.byte() % (bytes.size() + 1));
  bytes.shrink_to_fit(); // so that AddressSanitizer sees a step too far
  const auto format = fx::read_wave_format(bytes);
  if (!format)
    return 0;
  auto as_float = *format;
  as_float.float32 = true;
  if (bytes.size() == fx::wave_format_most_bytes) {
    const auto again = fx::read_wave_format(fx::float32_format(*format));
    require(again == as_float);
  }

  std::array<double, 3> knobs{200, 0, 0};
  const auto turned = [&] {
    knobs = {from.number(0, 24000), from.number(-30, 30), from.number(0, 1)};
    const bool on = from.byte() % 4 != 0;
    return fx::detail::standing{.on = on, .strength = from.number(-0.1, 1.1), .knobs = knobs};
  };
  running effect(format->form(), turned());
  const bool refused = table.refused(effect.room.data()) != nullptr;
  const std::size_t channels = format->channels;
  std::vector<float> block, before;
  while (!from.left.empty()) {
    const auto what = from.byte();
    if (what % 4 == 0) {
      (void)table.turn(effect.room.data(), turned());
      continue;
    }
    block.assign(std::min<std::size_t>(what, 65536 / channels) * channels, 0.0F);
    const std::size_t given = std::min(block.size(), from.left.size() / 4);
    for (std::size_t i = 0; i < given; ++i)
      block[i] = from.any<float, std::uint32_t>();
    before = block;
    const bool silent = table.process(effect.room.data(), block, what % 4 == 1);
    if (refused)
      require(what % 4 == 1 || std::ranges::equal(before, block, [](float a, float b) {
                return std::bit_cast<std::uint32_t>(a) == std::bit_cast<std::uint32_t>(b);
              }));
    else
      require(std::ranges::all_of(block, [](float x) { return std::isfinite(x); }));
    require(!silent || std::ranges::all_of(block, [](float x) { return x == 0; }));
  }
  return 0;
}

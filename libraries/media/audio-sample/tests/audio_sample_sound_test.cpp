// Units, sounds in memory, bytes in pieces and dither.
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <vector>
#include <vtr/audio_sample/decoder.hpp>
#include <vtr/audio_sample/dither.hpp>
#include <vtr/audio_sample/name.hpp>
#include <vtr/audio_sample/sound.hpp>
#include <vtr/audio_sample/units.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_sample;

namespace {
constexpr std::array formats{format::pcm_u8,  format::pcm_s16, format::pcm_s24,
                             format::pcm_s32, format::float32, format::float64};
constexpr double not_a_number = std::numeric_limits<double>::quiet_NaN();
constexpr double inf = std::numeric_limits<double>::infinity();
constexpr float loudest = std::numeric_limits<float>::max();

// `value` as a file of 64-bit floats has it.
std::array<std::byte, 8> wide(double value) {
  std::array<std::byte, 8> bytes;
  vtr::store_le64(bytes.data(), std::bit_cast<std::uint64_t>(value));
  return bytes;
}
int code16(std::span<const std::byte> bytes, std::size_t at) {
  return static_cast<std::int16_t>(vtr::load_le16(bytes.data() + 2 * at));
}
// A format that there is not, as a program's mistake gives it.
constexpr auto unknown = static_cast<format>(99);
} // namespace

TEST_CASE("units: decibels agree with the logarithm and its inverse") {
  for (const double size : {1e-9, 0.001, 0.1, 0.5, 1.0, 2.0, 1e6}) {
    const auto exact = static_cast<double>(20 * std::log10(static_cast<long double>(size)));
    CHECK(std::fabs(decibels::of(size).value - exact) <= 1e-13 * (1 + std::fabs(exact)));
    CHECK(std::fabs(decibels::of(size).factor() - size) <= 1e-13 * size);
  }
  CHECK(decibels::of(0).value == -inf);
  CHECK(decibels(-inf).factor() == 0);
  CHECK(decibels(0).factor() == 1);
}
TEST_CASE("units: loudnesses differ by decibels, and a time is of any clock's unit") {
  using namespace std::chrono_literals;
  using namespace vtr::audio_sample::literals;
  CHECK((-16_LUFS - -23_LUFS) == 7_dB);
  CHECK((-23_LUFS + 7_dB) == -16_LUFS);
  CHECK((-23_LUFS - 7_dB) == -30_LUFS);
  CHECK((3_dB - 10_dB) == -7_dB);
  CHECK((3_dB + 10_dB) == 13.0_dB);
  CHECK(1.5_kHz == 1500_Hz && 2_kHz == 2000.0_Hz && 80_Hz < 80.5_Hz);
  CHECK(duration(20ms).seconds == 0.02);
  CHECK(duration(2min).seconds == 120);
  CHECK(duration(0.25).seconds == 0.25);
  // A bare number says nothing of its unit, and takes a word to become one.
  CHECK(!std::is_convertible_v<double, decibels> && !std::is_convertible_v<double, hertz> &&
        !std::is_convertible_v<double, lufs> && !std::is_convertible_v<double, duration>);
  CHECK(!std::is_convertible_v<lufs, decibels>);
}
TEST_CASE("sound: silence of a length has whole frames of every channel") {
  const sound none;
  CHECK(none.samples.empty() && none.frames() == 0 && none.seconds() == 0);
  const sound two(stereo(8000), 0.25);
  CHECK(two.channels == 2 && two.rate == 8000);
  CHECK(two.samples == std::vector<float>(4000));
  CHECK(two.frames() == 2000 && two.seconds() == 0.25);
  CHECK(two.form() == form{8000, 2});
  CHECK(sound(mono(44100), 0.00006).frames() == 3);         // 2.6 of them
  CHECK(sound(stereo(44100), 0.00006).samples.size() == 6); // and not the 5 nearest samples
  CHECK(sound(mono(48000), -1).samples.empty());
  CHECK(sound(mono(48000), not_a_number).samples.empty());
  sound odd;
  odd.channels = 0;
  odd.rate = 0;
  CHECK(odd.frames() == 0 && odd.seconds() == 0);
}
TEST_CASE("decoder: pieces of every size give the samples of the whole") {
  const std::array<float, 5> input{-1, -.3F, 0, .7F, 1};
  for (const auto f : formats) {
    const auto width = bytes_per_sample(f);
    std::vector<std::byte> bytes(5 * width);
    std::array<float, 5> whole;
    REQUIRE(encode(f, input, bytes) && decode(f, bytes, whole));
    for (std::size_t piece = 1; piece <= bytes.size(); ++piece) {
      decoder in(f);
      std::vector<float> got;
      for (std::size_t at = 0; at < bytes.size(); at += piece) {
        const auto some =
            std::span<const std::byte>(bytes).subspan(at).first(std::min(piece, bytes.size() - at));
        std::vector<float> room(in.samples_of(some.size()));
        const auto block = in.feed(some, room);
        REQUIRE(block);
        CHECK(block->size() == room.size() && block->data() == room.data());
        got.insert(got.end(), block->begin(), block->end());
        CHECK(in.pending() == (at + some.size()) % width);
      }
      CHECK(std::equal(got.begin(), got.end(), whole.begin(), whole.end()));
      CHECK(in.replaced() == 0);
    }
  }
}
TEST_CASE("decoder: a sample that is no number is silence, one too large the largest") {
  decoder in(format::float64);
  std::array<float, 1> room;
  const auto sample = [&](double value) { return (*in.feed(wide(value), room))[0]; };
  CHECK(sample(not_a_number) == 0 && in.replaced() == 1);
  CHECK(sample(inf) == 0 && sample(-inf) == 0 && in.replaced() == 3);
  CHECK(sample(1e300) == loudest && sample(-1e300) == -loudest && in.replaced() == 5);
  CHECK(sample(double{loudest}) == loudest && sample(1.5) == 1.5F && in.replaced() == 5);
}
TEST_CASE("decoder: a refused call takes nothing") {
  decoder in(format::pcm_s16);
  std::array<std::byte, 5> bytes{std::byte{0}, std::byte{0x40}, std::byte{0}, std::byte{0xc0},
                                 std::byte{7}};
  std::array<float, 2> room{9, 9};
  CHECK(in.samples_of(5) == 2);
  CHECK(in.feed(bytes, std::span(room).first(1)) == std::unexpected(error::short_output));
  CHECK(in.pending() == 0 && room == std::array<float, 2>{9, 9});
  CHECK(in.feed(std::as_bytes(std::span(room).first(1)), room) == std::unexpected(error::alias));
  REQUIRE(in.feed(bytes, room));
  CHECK(room == std::array<float, 2>{.5F, -.5F} && in.pending() == 1);
  CHECK(decoder(unknown).feed(bytes, room) == std::unexpected(error::invalid_format));
  CHECK(decoder(unknown).samples_of(100) == 0);
}

TEST_CASE("dither: the error has the same mean and power whatever the sound is") {
  // In steps of 16 bits; the triangular noise's own 1/6, and 1/12 from the rounding.
  for (const double steps : {0.0, 0.3, 0.5, 100.9, -7.25}) {
    dither noise;
    constexpr int count = 200000;
    std::vector<float> input(count, float(steps / 32768));
    input[0] = 0.3F / 32768; // the noise begins here
    std::vector<std::byte> bytes(2 * count);
    REQUIRE(encode(format::pcm_s16, input, bytes, noise));
    double mean = 0, power = 0;
    for (int i = 1; i < count; ++i) {
      const double off = code16(bytes, i) - double{input[i]} * 32768;
      mean += off / count;
      power += off * off / count;
    }
    CHECK(std::fabs(mean) < 0.006); // five times what chance gives
    CHECK(std::fabs(power - 0.25) < 0.006);
  }
}
TEST_CASE("dither: neighbours in the noise know nothing of each other") {
  dither noise;
  double last = noise.next(), product = 0, low = 0, high = 0;
  constexpr int count = 200000;
  for (int i = 0; i < count; ++i) {
    const double value = noise.next();
    product += value * last / count;
    last = value;
    low = std::min(low, value);
    high = std::max(high, value);
  }
  CHECK(std::fabs(product) < 0.002);
  CHECK(low > -1 && low < -0.98 && high < 1 && high > 0.98);
}
TEST_CASE("dither: a sound that fits the format keeps its bits, until one does not") {
  std::vector<float> input(65536);
  for (int i = 0; i < 65536; ++i)
    input[i] = float((i - 32768) / 32768.0);
  std::vector<std::byte> bytes(2 * input.size());
  dither noise;
  const auto done = encode(format::pcm_s16, input, bytes, noise);
  REQUIRE(done);
  CHECK(done->bytes == bytes.size() && done->clipped == 0 && done->replaced == 0);
  int changed = 0;
  for (int i = 0; i < 65536; ++i)
    changed += code16(bytes, i) != i - 32768;
  CHECK(changed == 0 && !noise.started());

  REQUIRE(encode(format::pcm_s16, std::array{0.3F / 32768}, bytes, noise));
  CHECK(noise.started());
  REQUIRE(encode(format::pcm_s16, input, bytes, noise)); // and it stays on
  for (int i = 0; i < 65536; ++i)
    changed += code16(bytes, i) != i - 32768;
  CHECK(changed > 1000);
}
TEST_CASE("dither: the bytes do not depend on the blocks, and are the same each time") {
  std::vector<float> input(1000);
  for (int i = 0; i < 1000; ++i)
    input[i] = float(0.3 * std::sin(0.1 * i));
  std::vector<std::byte> whole(1000), pieces(1000);
  dither one, two;
  REQUIRE(encode(format::pcm_u8, input, whole, one));
  for (std::size_t at = 0; at < 1000; at += 40)
    REQUIRE(encode(format::pcm_u8, std::span(input).subspan(at, 40),
                   std::span(pieces).subspan(at, 40), two));
  CHECK(whole == pieces);
}
TEST_CASE("dither: 24 bits and more get none, and are what the plain call writes") {
  std::array<float, 200> input;
  for (int i = 0; i < 200; ++i)
    input[i] = float(std::sin(0.7 * i));
  for (const auto f : {format::pcm_s24, format::pcm_s32, format::float32, format::float64}) {
    std::vector<std::byte> plain(200 * bytes_per_sample(f)), other(plain.size());
    dither noise;
    REQUIRE(encode(f, input, plain) && encode(f, input, other, noise));
    CHECK(plain == other && !noise.started());
  }
}
TEST_CASE("dither: no sample is refused, and each kind is counted") {
  const std::array<float, 6> input{float(not_a_number), float(inf), -float(inf), 1.5F, -2, 1};
  std::array<std::byte, 18> bytes;
  dither noise;
  const auto done = encode(format::pcm_s24, input, bytes, noise);
  REQUIRE(done);
  CHECK(done->replaced == 3 && done->clipped == 2 && done->bytes == 18);
  std::array<float, 6> back;
  REQUIRE(decode(format::pcm_s24, bytes, back));
  CHECK(back[0] == 0 && back[1] == 0 && back[2] == 0);
  CHECK(back[3] == 8388607.F / 8388608 && back[4] == -1 && back[5] == back[3]);
  // Floats hold what is too loud, and not what is no number.
  std::array<std::byte, 24> floats;
  const auto wide = encode(format::float32, input, floats, noise);
  REQUIRE(wide && decode(format::float32, floats, back));
  CHECK(wide->clipped == 0 && wide->replaced == 3 && back[3] == 1.5F && back[4] == -2);
  // The loudest codes stay in their format under the noise.
  std::vector<float> full(2000, 1.F);
  full.insert(full.end(), 2000, -1.F);
  std::vector<std::byte> small(4000);
  dither loud;
  REQUIRE(encode(format::pcm_u8, full, small, loud));
  bool in_range = true;
  for (int i = 0; i < 4000; ++i)
    in_range = in_range && (i < 2000 ? small[i] >= std::byte{253} : small[i] <= std::byte{1});
  CHECK(in_range && loud.started());
}
TEST_CASE("dither: a refused block uses none of the noise") {
  dither noise, fresh;
  std::array<float, 2> input{.1F, .2F};
  std::array<std::byte, 4> bytes{};
  CHECK(encode(format::pcm_s16, input, std::span(bytes).first(3), noise) ==
        std::unexpected(error::short_output));
  CHECK(encode(unknown, input, bytes, noise) == std::unexpected(error::invalid_format));
  CHECK(encode(format::pcm_s16, input, std::as_writable_bytes(std::span(input)), noise) ==
        std::unexpected(error::alias));
  CHECK(bytes == std::array<std::byte, 4>{} && !noise.started() && noise.next() == fresh.next());
}
TEST_CASE("name: every format has words of its own") {
  for (const auto one : formats)
    for (const auto other : formats)
      CHECK((std::string_view(name(one)) == name(other)) == (one == other));
  CHECK(std::string_view(name(format::pcm_s24)) == "24 bits");
  CHECK(std::string_view(name(format::float32)) == "32-bit float");
  CHECK(std::string_view(name(unknown)) == "an unknown format");
}
TEST_CASE("sound path: no call can throw, and nothing owns memory") {
  std::array<float, 1> samples{};
  std::array<std::byte, 8> bytes{};
  decoder in(format::pcm_s16);
  dither noise;
  CHECK(noexcept(in.feed(bytes, samples)) && noexcept(noise.next()));
  CHECK(noexcept(encode(format::pcm_s16, samples, bytes, noise)));
  CHECK(std::is_trivially_copyable_v<decoder> && std::is_trivially_copyable_v<dither>);
}

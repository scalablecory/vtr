#include <array>
#include <cmath>
#include <limits>
#include <vtr/audio_sample/convert.hpp>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
using namespace vtr::audio_sample;
TEST_CASE("audio-sample: every PCM16 code decodes against exact rational scale") {
  std::array<std::byte, 2> bytes{};
  std::array<float, 1> out{};
  for (std::int32_t i = -32768; i < 32768; ++i) {
    vtr::store_le16(bytes.data(), static_cast<std::uint16_t>(i));
    REQUIRE(decode(format::pcm_s16, bytes, out));
    CHECK(static_cast<long double>(out[0]) == static_cast<long double>(i) / 32768);
    std::array<std::byte, 2> encoded{};
    REQUIRE(encode(format::pcm_s16, out, encoded));
    CHECK(encoded == bytes);
  }
}
TEST_CASE("audio-sample: all encodings roundtrip endpoints and signed PCM24") {
  const std::array<float, 5> input{-1, -.5f, 0, .5f, 1};
  for (auto f : {format::pcm_u8, format::pcm_s16, format::pcm_s24, format::pcm_s32, format::float32,
                 format::float64}) {
    std::array<std::byte, 40> bytes{};
    std::array<float, 5> out{};
    const auto n = encode(f, input, bytes);
    REQUIRE(n);
    REQUIRE(decode(f, std::span(bytes).first(*n), out));
    CHECK(out[0] == -1 && out[1] == -.5f && out[2] == 0 && out[3] == .5f);
    CHECK(out[4] <= 1 && out[4] > .99f);
  }
  std::array<std::byte, 3> tiny{std::byte{0xff}, std::byte{0xff}, std::byte{0xff}};
  std::array<float, 1> out{};
  REQUIRE(decode(format::pcm_s24, tiny, out));
  CHECK(out[0] == -1.f / 8388608);
}
TEST_CASE("audio-sample: rejects block faults before any output and clips only explicitly") {
  std::array<float, 2> input{.25f, 2}, output{7, 7};
  std::array<std::byte, 8> bytes{};
  bytes.fill(std::byte{77});
  const auto before = bytes;
  CHECK(encode(format::pcm_s16, input, bytes).error() == error::out_of_range);
  CHECK(bytes == before);
  REQUIRE(encode(format::pcm_s16, input, bytes, clipping::hard));
  CHECK(vtr::load_le16(bytes.data() + 2) == 32767);
  input[1] = std::numeric_limits<float>::infinity();
  CHECK(!encode(format::float32, input, bytes));
  vtr::store_le32(bytes.data(), std::bit_cast<std::uint32_t>(.25f));
  vtr::store_le32(bytes.data() + 4, 0x7fc00000);
  CHECK(decode(format::float32, bytes, output).error() == error::nonfinite);
  CHECK(output == std::array<float, 2>{7, 7});
  CHECK(decode(format::pcm_s24, bytes, output).error() == error::malformed_size);
  CHECK(decode(format::pcm_s16, bytes, output).error() == error::short_output);
  CHECK(!encode(static_cast<format>(999), input, bytes));
}
TEST_CASE("audio-sample: half steps and zero polarity have declared quantization") {
  std::array<float, 4> input{.5f / 32768, -.5f / 32768, 0.f, -0.f};
  std::array<std::byte, 16> bytes{};
  REQUIRE(encode(format::pcm_s16, input, bytes));
  CHECK(vtr::load_le16(bytes.data()) == 1 && vtr::load_le16(bytes.data() + 2) == 65535);
  REQUIRE(encode(format::float32, input, bytes));
  CHECK(vtr::load_le32(bytes.data() + 12) == 0x80000000u);
  CHECK(!encode(format::float64, input, std::span(bytes).first(1)));
  std::array<float, 4> storage{};
  CHECK(decode(format::float32, std::as_bytes(std::span(storage)), storage).error() ==
        error::alias);
  std::array<std::byte, 8> wide{};
  vtr::store_le64(wide.data(), std::bit_cast<std::uint64_t>(1e300));
  CHECK(decode(format::float64, wide, std::span(storage).first(1)).error() == error::out_of_range);
}

TEST_CASE("audio-sample: unknown clipping policy cannot silently enable hard clipping") {
  std::array<float, 1> input{2};
  std::array<std::byte, 2> out{std::byte{7}, std::byte{7}};
  const auto before = out;
  CHECK(encode(format::pcm_s16, input, out, static_cast<clipping>(99)).error() ==
        error::invalid_policy);
  CHECK(out == before);
}
TEST_CASE("audio-sample: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::invalid_format, error::out_of_range), "");
}

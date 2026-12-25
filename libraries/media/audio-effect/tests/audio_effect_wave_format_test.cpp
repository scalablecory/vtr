// WAVEFORMATEX and WAVEFORMATEXTENSIBLE as bytes (vtr/audio_effect/wave_format.hpp).
#include <algorithm>
#include <memory>
#include <vtr/audio_effect/wave_format.hpp>
#include <vtr/testing/testing.hpp>

namespace fx = vtr::audio_effect;

namespace {
using bytes = std::array<std::byte, fx::wave_format_most_bytes>;
constexpr fx::wave_format surround{.rate = 96000, .channels = 6, .float32 = true, .speakers = 0x3f};

// Read from memory that ends with the bytes, where AddressSanitizer sees a step too far.
std::optional<fx::wave_format> read(const bytes& from, std::size_t size = 40) {
  const auto copy = std::make_unique<std::byte[]>(size);
  std::copy_n(from.begin(), size, copy.get());
  return fx::read_wave_format({copy.get(), size});
}
bytes with(std::size_t at, std::uint16_t value) {
  bytes made = fx::float32_format(surround);
  vtr::store_le16(made.data() + at, value);
  return made;
}
// The short structure: a tag of its own, and nothing behind its 18 bytes.
bytes plain(std::uint16_t tag, std::uint16_t extra = 0) {
  bytes made = with(0, tag);
  vtr::store_le16(made.data() + 16, extra);
  return made;
}
} // namespace

TEST_CASE("wave format: what is written is read again, and is the structure of the SDK") {
  const bytes made = fx::float32_format(surround);
  const auto is = read(made);
  REQUIRE(is.has_value());
  CHECK(*is == surround);
  CHECK(is->form() == vtr::audio::form{96000, 6});
  // WAVE_FORMAT_EXTENSIBLE, 6 channels, 96000, 2304000 bytes a second, 24 for a frame, 32 bits,
  // 22 bytes more, 32 valid ones, 5.1, and KSDATAFORMAT_SUBTYPE_IEEE_FLOAT.
  const std::array<unsigned, 40> want{0xfe, 0xff, 6,    0, 0x00, 0x77, 1,  0,    0x00, 0x28,
                                      0x23, 0,    24,   0, 32,   0,    22, 0,    32,   0,
                                      0x3f, 0,    0,    0, 3,    0,    0,  0,    0,    0,
                                      0x10, 0,    0x80, 0, 0,    0xaa, 0,  0x38, 0x9b, 0x71};
  for (std::size_t i = 0; i < want.size(); ++i)
    CHECK_EQ(std::to_integer<unsigned>(made[i]), want[i]);
}

TEST_CASE("wave format: the short structure is float32 by its tag, whatever its size field says") {
  for (const auto extra : std::array<std::uint16_t, 3>{0, 22, 0xffff}) {
    const auto real = read(plain(3, extra), 18);
    REQUIRE(real.has_value());
    CHECK(real->float32);
    CHECK_EQ(real->speakers, 0u);
    const auto whole = read(plain(1, extra), 18);
    REQUIRE(whole.has_value());
    CHECK(!whole->float32);
    CHECK_EQ(whole->channels, 6);
  }
}

TEST_CASE("wave format: anything that is not plain 32-bit floats is told apart") {
  CHECK(!read(with(14, 64))->float32);    // 64 bits
  CHECK(!read(with(18, 24))->float32);    // 24 of them valid
  CHECK(!read(with(12, 48))->float32);    // a frame of another size
  CHECK(!read(with(24, 1))->float32);     // integers
  CHECK(!read(with(38, 0))->float32);     // the end of the subtype
  CHECK(!read(plain(0xff), 18)->float32); // a tag for compressed sound
}

TEST_CASE("wave format: bytes that describe no sound are none") {
  CHECK(!fx::read_wave_format({}));
  CHECK(!read(plain(3), 17));
  CHECK(!read(with(2, 0)));     // no channels
  CHECK(!read(with(2, 16384))); // a frame that its size field cannot say
  CHECK(read(with(2, 16383)).has_value());
  bytes still = with(4, 0);
  vtr::store_le16(still.data() + 6, 0);
  CHECK(!read(still)); // no rate
  // The long structure that is cut off, or says that it is shorter.
  CHECK(!read(fx::float32_format(surround), 39));
  CHECK(!read(with(16, 21)));
}

TEST_CASE("wave format: how many bytes to read is told by the first 18") {
  const auto size = [](const bytes& from) {
    return fx::wave_format_size(std::span(from).first<fx::wave_format_bytes>());
  };
  CHECK_EQ(size(fx::float32_format(surround)), 40u);
  CHECK_EQ(size(with(16, 21)), 18u);
  CHECK_EQ(size(plain(1, 0xffff)), 18u);
}

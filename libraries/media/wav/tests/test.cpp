#include <array>
#include <vector>
#include <vtr/testing/error_texts.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/wav/wav.hpp>
using namespace vtr::wav;
TEST_CASE("wav: all output formats parse in every split with bounded windows") {
  for (auto f : {format::pcm_u8, format::pcm_s16, format::pcm_s24, format::pcm_s32, format::float32,
                 format::float64}) {
    for (std::uint16_t channels : std::array<std::uint16_t, 3>{1, 2, 8}) {
      description d{f, channels, 48000};
      std::array<std::byte, 80> bytes{};
      auto n = write_header(d, 3, bytes);
      REQUIRE(n);
      for (std::size_t split = 0; split <= *n; ++split) {
        reader r;
        auto first = r.feed(std::span(bytes).first(split));
        REQUIRE(first && *first == split);
        auto second = r.feed(std::span(bytes).subspan(split, *n - split));
        REQUIRE(second);
        REQUIRE(r.ready() && r.finish());
        CHECK(r.info().channels == channels && r.info().encoding == f);
        CHECK(r.data_bytes() == 3 * d.frame_bytes());
        CHECK(r.trailing_bytes() == (r.data_bytes() & 1u));
      }
      reader r;
      for (std::size_t i = 0; i < *n; ++i)
        REQUIRE(r.feed(std::span(bytes).subspan(i, 1)));
      CHECK(r.ready() && r.window() == 0);
    }
  }
}
TEST_CASE("wav: unknown odd chunks and following payload are not consumed") {
  std::array<std::byte, 60> b{};
  REQUIRE(write_header({format::pcm_s16, 1, 44100}, 2, b));
  // Insert odd JUNK before fmt; RIFF length includes its pad.
  std::copy_backward(b.begin() + 12, b.begin() + 44, b.begin() + 54);
  put_id(b.data() + 12, "JUNK");
  vtr::store_le32(b.data() + 16, 1);
  b[20] = std::byte{99};
  b[21] = std::byte{};
  vtr::store_le32(b.data() + 4, 50);
  reader r;
  auto n = r.feed(b);
  REQUIRE(n);
  CHECK(*n == 54 && r.ready() && r.data_bytes() == 4);
}
TEST_CASE("wav: truncation chunk overflow and invalid formats are rejected") {
  std::array<std::byte, 80> b{};
  auto size = write_header({format::pcm_s16, 2, 48000}, 2, b);
  REQUIRE(size);
  for (std::size_t i = 0; i < *size; ++i) {
    reader r;
    (void)r.feed(std::span(b).first(i));
    CHECK(!r.finish());
  }
  auto bad = b;
  bad[0] = std::byte{'X'};
  reader r;
  CHECK(r.feed(bad) == std::unexpected(error::signature));
  bad = b;
  vtr::store_le32(bad.data() + 40, 0xffffffffu);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::chunk_bounds));
  bad = b;
  vtr::store_le16(bad.data() + 32, 1);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::malformed_format));
  bad = b;
  vtr::store_le16(bad.data() + 20, 6);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::unsupported));
  bad = b;
  vtr::store_le32(bad.data() + 40, 3);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::malformed_data));
  r = {};
  put_id(bad.data() + 12, "data");
  vtr::store_le32(bad.data() + 16, 0);
  CHECK(r.feed(bad) == std::unexpected(error::missing_format));
  CHECK(!validate({format::pcm_s16, 0, 48000}));
  CHECK(!validate({format::pcm_s16, 2, 0}));
  CHECK(!write_header({format::float64, 2, 48000}, 0xffffffffu, b));
  CHECK(!write_header({format::float64, 2, 48000}, 0, std::span(b).first(10)));
}
TEST_CASE("wav: extensible GUID valid bits mask and empty unknown chunks are bounded") {
  std::array<std::byte, 80> b{};
  REQUIRE(write_header({format::pcm_s24, 2, 48000, 3}, 0, b));
  auto bad = b;
  bad[58] = std::byte{};
  reader r;
  CHECK(!r.feed(bad));
  bad = b;
  vtr::store_le16(bad.data() + 38, 20);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::unsupported));
  bad = b;
  vtr::store_le32(bad.data() + 40, 1);
  r = {};
  CHECK(r.feed(bad) == std::unexpected(error::malformed_format));
  std::array<std::byte, 20> no_format{};
  put_id(no_format.data(), "RIFF");
  vtr::store_le32(no_format.data() + 4, 12);
  put_id(no_format.data() + 8, "WAVE");
  put_id(no_format.data() + 12, "JUNK");
  r = {};
  CHECK(!r.feed(no_format));
}

TEST_CASE("wav: payload handoff validates trailer bounds padding and duplicates") {
  std::array<std::byte, 56> bytes{};
  REQUIRE(write_header({format::pcm_s16, 1, 48000}, 1, bytes));
  reader empty;
  REQUIRE(empty.feed(std::span(bytes).first(44)));
  CHECK(empty.trailing_bytes() == 0);
  REQUIRE(empty.resume_after_data());
  CHECK(empty.trailing_bytes() == 0);
  REQUIRE(empty.feed({}));
  CHECK(empty.complete() && empty.trailing_bytes() == 0);
  vtr::store_le32(bytes.data() + 4, 48);
  put_id(bytes.data() + 46, "JUNK");
  vtr::store_le32(bytes.data() + 50, 1);
  reader r;
  REQUIRE(r.feed(std::span(bytes).first(44)));
  CHECK(r.trailing_bytes() == 10);
  REQUIRE(r.resume_after_data());
  REQUIRE(r.feed(std::span(bytes).subspan(46)));
  CHECK(r.complete() && r.trailing_bytes() == 0);
  reader short_trailer;
  REQUIRE(short_trailer.feed(std::span(bytes).first(44)));
  REQUIRE(short_trailer.resume_after_data());
  REQUIRE(short_trailer.feed(std::span(bytes).subspan(46, 8)));
  CHECK(!short_trailer.finish());
  reader no_pad; // nothing is missing but the last pad byte
  REQUIRE(no_pad.feed(std::span(bytes).first(44)));
  REQUIRE(no_pad.resume_after_data());
  REQUIRE(no_pad.feed(std::span(bytes).subspan(46, 9)));
  CHECK(!no_pad.complete() && no_pad.finish());
  auto bad = bytes;
  put_id(bad.data() + 46, "data");
  vtr::store_le32(bad.data() + 50, 0);
  r = {};
  REQUIRE(r.feed(std::span(bad).first(44)));
  REQUIRE(r.resume_after_data());
  CHECK(r.feed(std::span(bad).subspan(46)) == std::unexpected(error::malformed_data));
  bad = bytes;
  vtr::store_le32(bad.data() + 50, 0xffffffffu);
  r = {};
  REQUIRE(r.feed(std::span(bad).first(44)));
  REQUIRE(r.resume_after_data());
  CHECK(r.feed(std::span(bad).subspan(46)) == std::unexpected(error::chunk_bounds));
}

TEST_CASE("wav: independent trailer search covers 2160 split and chunk cases") {
  // Retained independent review harness; payload remains caller-managed.
  for (unsigned payload : {0u, 1u, 2u, 257u})
    for (unsigned length : {0u, 1u, 2u, 4097u})
      for (const char* kind : {"JUNK", "data", "fmt "}) {
        std::array<std::byte, 80> header{};
        auto n = write_header({format::pcm_u8, 1, 48000}, payload, header);
        REQUIRE(n);
        std::vector<std::byte> file(header.begin(),
                                    header.begin() + static_cast<std::ptrdiff_t>(*n));
        file.resize(file.size() + payload + (payload & 1u));
        const auto tail = file.size();
        file.resize(tail + 8 + length + (length & 1u));
        put_id(file.data() + tail, kind);
        vtr::store_le32(file.data() + tail + 4, length);
        vtr::store_le32(file.data() + 4, static_cast<std::uint32_t>(file.size() - 8));
        for (std::size_t split = 0; split <= 44; ++split) {
          reader r;
          REQUIRE(r.feed(std::span(file).first(split)));
          auto used = r.feed(std::span(file).subspan(split));
          REQUIRE(used && r.ready());
          REQUIRE(split + *used == 44);
          REQUIRE(r.resume_after_data());
          auto trailer = std::span(file).subspan(44 + payload);
          bool failed = false;
          for (unsigned steps = 0; !r.complete() && steps < 10000; ++steps) {
            const auto take = std::min({trailer.size(), r.window(), std::size_t{1}});
            auto progress = r.feed(trailer.first(take));
            if (!progress) {
              failed = true;
              break;
            }
            trailer = trailer.subspan(*progress);
          }
          if (std::string_view(kind) == "JUNK")
            CHECK(!failed && r.complete() && trailer.empty());
          else
            CHECK(failed);
        }
      }
}
TEST_CASE("wav: each error has a text of its own") {
  CHECK_EQ(vtr::testing::error_text_fault(error::signature, error::short_output), "");
}

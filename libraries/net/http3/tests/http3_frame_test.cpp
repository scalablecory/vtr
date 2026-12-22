// HTTP/3's frame codecs (RFC 9114 7): frame headers split at every octet, SETTINGS written
// and applied (duplicates and HTTP/2's identifiers refused, unknown ones ignored), and the
// one-integer frames.
#include <string>
#include <vector>
#include <vtr/http3/frame.hpp>
#include <vtr/testing/testing.hpp>

namespace h3 = vtr::http3;

namespace {

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> out;
  for (int b : v)
    out.push_back(static_cast<std::byte>(b));
  return out;
}

// Every piece the reader finds in `in`, fed `step` octets at a time.
struct read_all {
  std::vector<h3::frame_piece> pieces;
  std::vector<std::byte> payload;
  read_all(std::span<const std::byte> in, std::size_t step) {
    h3::frame_reader r;
    std::size_t at = 0;
    while (at < in.size()) {
      std::span<const std::byte> chunk = in.subspan(at, std::min(step, in.size() - at));
      at += chunk.size();
      while (!chunk.empty()) {
        const h3::frame_piece p = r.next(chunk);
        chunk = chunk.subspan(p.used);
        if (p.what == h3::frame_piece::kind::more)
          break;
        pieces.push_back(p);
        payload.insert(payload.end(), p.bytes.begin(), p.bytes.end());
      }
    }
  }
};

} // namespace

TEST_CASE("http3 frames: headers and payloads are found however the bytes are cut") {
  // DATA "abc"; an unknown type 0x21 (a two-octet type) with an empty payload; HEADERS
  // with a two-octet length of 2.
  const auto in = bytes({0x00, 0x03, 'a', 'b', 'c', 0x40, 0x21, 0x00, 0x01, 0x40, 0x02, 'x', 'y'});
  for (std::size_t step : {std::size_t{1}, std::size_t{2}, std::size_t{5}, in.size()}) {
    read_all r(in, step);
    std::vector<h3::frame_piece> headers;
    for (const auto& p : r.pieces)
      if (p.what == h3::frame_piece::kind::header)
        headers.push_back(p);
    REQUIRE(headers.size() == 3u);
    CHECK_EQ(headers[0].type, h3::frame_type::data);
    CHECK_EQ(headers[0].length, 3u);
    CHECK(!headers[0].last);
    CHECK_EQ(headers[1].type, 0x21u);
    CHECK(headers[1].last); // an empty payload ends at its header
    CHECK_EQ(headers[2].type, h3::frame_type::headers);
    CHECK_EQ(headers[2].length, 2u);
    CHECK_EQ(std::string(reinterpret_cast<const char*>(r.payload.data()), r.payload.size()),
             std::string("abcxy"));
    CHECK(r.pieces.back().last);
  }
}

TEST_CASE("http3 frames: a header cut by the input is held, not reported") {
  h3::frame_reader r;
  const auto first = bytes({0x80}); // a four-octet type, one octet of it
  const h3::frame_piece p = r.next(first);
  CHECK(p.what == h3::frame_piece::kind::more);
  CHECK_EQ(p.used, 1u);
  CHECK_EQ(r.held(), 1u);
  const auto rest = bytes({0x00, 0x00, 0x04, 0x00, 'z'}); // type 4 (SETTINGS), length 0
  const h3::frame_piece q = r.next(rest);
  REQUIRE(q.what == h3::frame_piece::kind::header);
  CHECK_EQ(q.type, h3::frame_type::settings);
  CHECK_EQ(q.length, 0u);
  CHECK_EQ(q.used, 4u);
  CHECK_EQ(r.held(), 0u);
  CHECK(!r.in_payload());
}

TEST_CASE("http3 settings: written as the defaults allow, applied once each") {
  const h3::settings s{.max_field_section_size = 16384,
                       .qpack_max_table_capacity = 4096,
                       .qpack_blocked_streams = 16};
  std::vector<std::byte> out(h3::settings_frame_size(s));
  CHECK_EQ(h3::write_settings(out.data(), s), out.size());
  // Type 4, length 10; 0x01 = 4096 (two octets), 0x06 = 16384 (four), 0x07 = 16 (one).
  CHECK(out == bytes({0x04, 0x0a, 0x01, 0x50, 0x00, 0x06, 0x80, 0x00, 0x40, 0x00, 0x07, 0x10}));
  const h3::settings none{};
  std::vector<std::byte> empty(h3::settings_frame_size(none));
  CHECK_EQ(h3::write_settings(empty.data(), none), 2u);
  CHECK(empty == bytes({0x04, 0x00}));

  h3::settings got;
  std::uint32_t seen = 0;
  CHECK(h3::apply_setting(got, 0x01, 100, seen) == h3::error_code::no_error);
  CHECK(h3::apply_setting(got, 0x06, 200, seen) == h3::error_code::no_error);
  CHECK(h3::apply_setting(got, 0x07, 3, seen) == h3::error_code::no_error);
  CHECK(h3::apply_setting(got, 0x21, 9, seen) == h3::error_code::no_error); // unknown
  CHECK_EQ(got.qpack_max_table_capacity, 100u);
  CHECK_EQ(got.max_field_section_size, 200u);
  CHECK_EQ(got.qpack_blocked_streams, 3u);
  for (std::uint64_t id : {0x01u, 0x06u, 0x07u})
    CHECK(h3::apply_setting(got, id, 1, seen) == h3::error_code::settings_error); // twice
  for (std::uint64_t id : {0x00u, 0x02u, 0x03u, 0x04u, 0x05u}) {
    std::uint32_t fresh = 0;
    CHECK(h3::apply_setting(got, id, 1, fresh) == h3::error_code::settings_error); // HTTP/2's
  }
}

TEST_CASE("http3 frames: a one-integer payload is exactly one integer") {
  std::byte out[h3::max_frame_header_size + 8];
  const std::size_t n = h3::write_integer_frame(out, h3::frame_type::goaway, 400);
  CHECK(std::vector<std::byte>(out, out + n) == bytes({0x07, 0x02, 0x41, 0x90}));
  std::uint64_t v = 0;
  CHECK(h3::read_integer_payload(std::span<const std::byte>(out + 2, 2), v));
  CHECK_EQ(v, 400u);
  CHECK(!h3::read_integer_payload(std::span<const std::byte>(out + 2, 1), v)); // cut
  const auto extra = bytes({0x01, 0x00});
  CHECK(!h3::read_integer_payload(extra, v)); // an octet past it
  CHECK(!h3::read_integer_payload({}, v));
  CHECK(h3::reserved_http2_frame(0x02) && h3::reserved_http2_frame(0x06) &&
        h3::reserved_http2_frame(0x08) && h3::reserved_http2_frame(0x09));
  CHECK(!h3::reserved_http2_frame(0x07) && !h3::reserved_http2_frame(0x21));
}

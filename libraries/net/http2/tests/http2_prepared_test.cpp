// Prepared HPACK header sets: the images decode to the fields given (lowercased), static
// matches are indexed, nothing touches the dynamic table, and refused fields are refused at
// run time as at compile time (http2_prepared_refused.cpp).
#include <vtr/http2/connection.hpp>
#include <vtr/http2/prepared.hpp>
#include <vtr/testing/testing.hpp>

#include <string>
#include <vector>

using namespace vtr::http2;
using vtr::http::field;

namespace {

constexpr auto common = prepare([] {
  return std::array{field{"Server", "vtr"}, field{"Cache-Control", "no-store"},
                    field{"X-Frame-Options", "DENY"}};
});
constexpr auto ok_html = prepare_response<200>(
    [] { return std::array{field{"Content-Type", "text/html; charset=utf-8"}}; });
constexpr auto req = prepare_request_fields([] {
  return std::array{field{"Host", "example.com"}, field{"Accept-Encoding", "gzip, deflate"}};
});

std::vector<std::string> decode(std::span<const std::byte> b, std::uint32_t& table_count) {
  static char tb[4096];
  static hpack::dynamic_table::slot slots[128];
  hpack::dynamic_table t(tb, slots, 4096);
  hpack::decoder d(t, 4096);
  static char out[8192];
  static field fields[32];
  const auto r = d.decode(b, {out, fields, 8192});
  std::vector<std::string> v;
  if (!r)
    return {"error"};
  for (std::size_t i = 0; i < r->count; ++i)
    v.push_back(std::string(fields[i].name) + ": " + std::string(fields[i].value));
  table_count = t.count();
  return v;
}

} // namespace

TEST_CASE("h2 prepared: compile-time sets decode to their lowercased fields") {
  std::uint32_t n = 99;
  CHECK(decode(common.view().image, n) == std::vector<std::string>{"server: vtr",
                                                                   "cache-control: no-store",
                                                                   "x-frame-options: DENY"});
  CHECK_EQ(n, 0u); // never indexed
  CHECK(common.view().has(vtr::http::has_server));
  CHECK_EQ(common.count, 3);
  CHECK(decode(ok_html.view().image, n) ==
        std::vector<std::string>{":status: 200", "content-type: text/html; charset=utf-8"});
  CHECK_EQ(ok_html.status, 200);
  CHECK_EQ(ok_html.status_bytes, 1); // static index 8
  CHECK_EQ(static_cast<unsigned>(ok_html.bytes[0]), 0x88u);
  CHECK(ok_html.view().has(vtr::http::has_content_type));
  // A whole static match is one octet: accept-encoding "gzip, deflate" is index 16.
  CHECK_EQ(static_cast<unsigned>(req.bytes[req.bytes.size() - 1]), 0x90u);
  CHECK(decode(req.view().image, n) ==
        std::vector<std::string>{"host: example.com", "accept-encoding: gzip, deflate"});
}

TEST_CASE("h2 prepared: run-time sets refuse what compile-time sets refuse") {
  std::byte buf[256];
  const field good[] = {{"X-A", "1"}};
  auto v = prepare_into(good, buf);
  REQUIRE(v.has_value());
  std::uint32_t n = 0;
  CHECK(decode(v->image, n) == std::vector<std::string>{"x-a: 1"});
  const field bad[][1] = {
      {{"Bad Name", "x"}},   {{"Content-Length", "1"}}, {{"Connection", "close"}},
      {{"Keep-Alive", "1"}}, {{"Upgrade", "h2c"}},      {{"TE", "trailers"}},
      {{"X", "a\rb"}},       {{"X", " lead"}},          {{"Transfer-Encoding", "chunked"}}};
  for (const auto& b : bad)
    CHECK(!prepare_into(b, buf).has_value());
  // Too small storage.
  std::byte tiny[2];
  CHECK(prepare_into(good, tiny).error() == vtr::http::prepare_error::no_room);
}

TEST_CASE("h2 prepared: a connection sends the image inside a response block") {
  connection_storage<4> st;
  stats s;
  config c;
  connection conn(c, st.view(), s);
  // Drive a request in: preface, SETTINGS, HEADERS (GET /).
  std::vector<std::byte> in;
  for (char ch : client_preface)
    in.push_back(static_cast<std::byte>(ch));
  std::byte h[9];
  write_frame_header(h, {0, frame_type::settings, 0, 0});
  in.insert(in.end(), h, h + 9);
  const std::byte blk[] = {std::byte{0x82}, std::byte{0x86}, std::byte{0x84}};
  write_frame_header(h, {3, frame_type::headers, flags::end_headers | flags::end_stream, 1});
  in.insert(in.end(), h, h + 9);
  in.insert(in.end(), blk, blk + 3);
  std::size_t at = 0;
  bool got = false;
  for (;;) {
    const auto r = conn.receive(std::span(in).subspan(at));
    at += r.consumed;
    if (r.ev.kind == event_kind::none)
      break;
    got = got || r.ev.kind == event_kind::headers;
  }
  REQUIRE(got);
  std::byte out[512];
  const field extra[] = {{"X-Req", "7"}};
  auto w = conn.write_headers(1, {{}, ok_html.view().image, extra}, true, out);
  REQUIRE(w.has_value());
  std::uint32_t n = 0;
  CHECK(decode(std::span<const std::byte>(out + 9, *w - 9), n) ==
        std::vector<std::string>{":status: 200", "content-type: text/html; charset=utf-8",
                                 "x-req: 7"});
}

// The ALTSVC frame (RFC 7838 4) a server connection sends for a handler that names
// alternative services (http2::alt_svc_handler): once per connection, on stream 0, before the
// response's HEADERS, its origin "https://" and the first announceable request's :authority in
// lower case without a default port; none for an authority it cannot name, an empty value, a
// frame over the peer's frame size, an output buffer without room for it and a response head,
// or a handler without alt_svc(). Over simulated streams (adapter_fixture.hpp), the client
// writing its requests through an http2::connection and reading the server's frames raw.
#include "adapter_fixture.hpp"
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;
using namespace std::string_view_literals;

namespace {

// Answers "ok" and names `value` as its alternative services.
struct announcing {
  std::string value = R"(h3=":443"; ma=86400)";
  void operator()(const http::request&, http2::response& rs) { rs.write("ok"); }
  [[nodiscard]] std::string_view alt_svc() const noexcept { return value; }
};
// Answers "ok" and names none.
struct silent {
  void operator()(const http::request&, http2::response& rs) { rs.write("ok"); }
};

// A frame the server sent, its payload copied.
struct frame {
  http2::frame_type type;
  std::uint8_t flags;
  std::uint32_t stream;
  std::string payload;
};

// One GET of / per authority in `authorities`, sent at once; records every frame the server
// sends until each stream has ended (END_STREAM or RST_STREAM), or the stream closes.
task<void> gets(raw_peer& p, std::vector<std::string> authorities, io::cancel_token stop,
                std::vector<frame>* out) {
  p.used += p.c.write_control(p.spare()); // the preface and SETTINGS
  for (const std::string& authority : authorities) {
    const http::field pseudo[] = {
        {":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {":authority", authority}};
    std::uint32_t id = 0;
    auto w = p.c.write_request({pseudo, {}, {}}, true, p.spare(), id);
    REQUIRE(w.has_value());
    p.used += *w;
  }
  std::size_t ended = 0;
  if (!co_await flush(p))
    co_return;
  while (ended < authorities.size()) {
    if (!co_await read_some(p, stop))
      break;
    while (p.have >= http2::frame_header_size) {
      const http2::frame_header h = http2::read_frame_header(p.in.data());
      const std::size_t size = http2::frame_header_size + h.length;
      if (p.have < size)
        break;
      out->push_back(
          {h.type, h.flags, h.stream,
           std::string(reinterpret_cast<const char*>(p.in.data()) + http2::frame_header_size,
                       h.length)});
      const bool data_or_head =
          h.type == http2::frame_type::data || h.type == http2::frame_type::headers;
      if (h.stream != 0 && ((data_or_head && (h.flags & http2::flags::end_stream)) ||
                            h.type == http2::frame_type::rst_stream))
        ++ended;
      p.take(size);
    }
  }
}

// The ALTSVC frames in `frames`, each as "origin|value" (stream 0) or "#N|value" (stream N).
std::vector<std::string> altsvc(const std::vector<frame>& frames) {
  std::vector<std::string> out;
  for (const frame& f : frames) {
    if (f.type != http2::frame_type::altsvc)
      continue;
    REQUIRE(f.payload.size() >= 2);
    const std::size_t length =
        static_cast<unsigned char>(f.payload[0]) << 8 | static_cast<unsigned char>(f.payload[1]);
    REQUIRE(f.payload.size() >= 2 + length);
    const std::string origin =
        f.stream == 0 ? f.payload.substr(2, length) : "#" + std::to_string(f.stream);
    out.push_back(origin + "|" + f.payload.substr(2 + length));
  }
  return out;
}

// The index in `frames` of the first frame of `type` on `stream`, or frames.size().
std::size_t first(const std::vector<frame>& frames, http2::frame_type type, std::uint32_t stream) {
  for (std::size_t i = 0; i < frames.size(); ++i)
    if (frames[i].type == type && frames[i].stream == stream)
      return i;
  return frames.size();
}

// The ALTSVC frames a connection of a server with handler `H` (its value `value` when it has
// one, its connection buffers `ConnBuffer` octets) sends for GETs of `authorities`; every
// GET must be answered 200 "ok". `frames` gets every frame.
template <class H, std::size_t ConnBuffer = 32768>
std::vector<std::string> announced(std::vector<std::string> authorities, std::vector<frame>& frames,
                                   std::string value = {}) {
  fixture_t<H, ConnBuffer> f;
  if constexpr (requires { f.h.value; })
    if (!value.empty())
      f.h.value = value;
  auto s = f.serve();
  raw_peer p(s, http2::role::client);
  const std::size_t requests = authorities.size();
  REQUIRE(f.run(gets(p, std::move(authorities), f.stop.token(), &frames), seconds(30)));
  std::size_t answered = 0;
  for (const frame& x : frames)
    answered += x.type == http2::frame_type::data && x.payload == "ok" ? 1 : 0;
  CHECK_EQ(answered, requests);
  return altsvc(frames);
}

} // namespace

TEST_CASE("h2 altsvc: one ALTSVC frame on stream 0 names the first request's origin, in lower "
          "case without the default port, before its response's HEADERS") {
  std::vector<frame> frames;
  const auto got = announced<announcing>({"Example.COM:443", "other.example"}, frames);
  REQUIRE(got.size() == 1u);
  CHECK_EQ(got[0], R"(https://example.com|h3=":443"; ma=86400)"sv);
  const std::size_t settings = first(frames, http2::frame_type::settings, 0);
  const std::size_t frame_at = first(frames, http2::frame_type::altsvc, 0);
  CHECK(settings < frame_at);
  CHECK(frame_at < first(frames, http2::frame_type::headers, 1));
  CHECK_EQ(frames[frame_at].flags, 0u);
}

TEST_CASE("h2 altsvc: a port other than 443 stays in the origin, and an IPv6 literal keeps its "
          "brackets") {
  std::vector<frame> frames;
  CHECK_EQ(announced<announcing>({"h.example:8443"}, frames)[0],
           R"(https://h.example:8443|h3=":443"; ma=86400)"sv);
  frames.clear();
  CHECK_EQ(announced<announcing>({"[2001:DB8::1]:443"}, frames)[0],
           R"(https://[2001:db8::1]|h3=":443"; ma=86400)"sv);
}

// An authority with userinfo is not here: the connection refuses its request as malformed
// (RFC 9113 8.3.1), so it never reaches the announcement.
TEST_CASE("h2 altsvc: an empty authority or one with another octet is not announced, the next "
          "request's is") {
  std::vector<frame> frames;
  const auto got = announced<announcing>({"", ":443", "h.example%41", "h.example"}, frames);
  REQUIRE(got.size() == 1u);
  CHECK_EQ(got[0], R"(https://h.example|h3=":443"; ma=86400)"sv);
}

TEST_CASE("h2 altsvc: an authority of max_altsvc_authority octets is announced, one longer is "
          "not") {
  const std::string longest(http2::max_altsvc_authority, 'a');
  std::vector<frame> frames;
  const auto got = announced<announcing>({longest + "a", longest}, frames);
  REQUIRE(got.size() == 1u);
  CHECK_EQ(got[0], "https://" + longest + R"(|h3=":443"; ma=86400)");
}

TEST_CASE("h2 altsvc: a handler without alt_svc, or with an empty value, sends none") {
  std::vector<frame> frames;
  CHECK(announced<silent>({"h.example"}, frames).empty());
  CHECK(http2::alt_svc_handler<announcing>);
  CHECK(!http2::alt_svc_handler<silent>);
  struct empty_value : announcing {
    empty_value() { value.clear(); }
  };
  frames.clear();
  CHECK(announced<empty_value>({"h.example"}, frames).empty());
}

TEST_CASE("h2 altsvc: a frame over the peer's SETTINGS_MAX_FRAME_SIZE is not sent") {
  // The payload: the origin length, "https://h" and the value.
  const std::size_t fits = http2::min_max_frame_size - 2 - "https://h"sv.size();
  std::vector<frame> frames;
  CHECK_EQ(announced<announcing>({"h"}, frames, std::string(fits, 'v')).size(), 1u);
  frames.clear();
  CHECK(announced<announcing>({"h"}, frames, std::string(fits + 1, 'v')).empty());
}

TEST_CASE("h2 altsvc: an output buffer without room for the frame and a response head sends "
          "none, and the request is answered") {
  using server = http2::server_connection<sim::legacy::stream, exec::executor, announcing>;
  // The room a response head needs after the frame, and the frame: its header, the origin
  // length, "https://h" and the value's 19 octets.
  constexpr std::size_t head_room = server::response_room + 64;
  constexpr std::size_t frame_size = http2::frame_header_size + 2 + 9 + 19;
  CHECK_EQ(announcing{}.value.size(), 19u);
  std::vector<frame> frames;
  CHECK(announced<announcing, head_room + frame_size - 1>({"h"}, frames).empty());
  frames.clear();
  const std::size_t sent = announced<announcing, head_room + frame_size>({"h"}, frames).size();
  CHECK_EQ(sent, 1u);
}

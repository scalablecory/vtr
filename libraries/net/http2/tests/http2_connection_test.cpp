// The HTTP/2 connection core (RFC 9113) in both roles: the preface and SETTINGS sync, every
// frame type with its error codes (connection or stream errors, 5.4), flow control at
// 2^31-1 and past it, CONTINUATION, the abuse limits (CONTINUATION floods, rapid reset,
// PING/SETTINGS/control floods, oversized lists), GOAWAY, request and response validation,
// and RFC 9218 priorities. A scripted peer (harness.hpp) drives each case; the client and
// server cases also run against each other.
#include "harness.hpp"

#include <algorithm>
#include <memory>
#include <vtr/http2/detail/fields.hpp>
#include <vtr/testing/testing.hpp>

using namespace h2t;

namespace {

// The helpers below are mirrored in http2_edges_test.cpp: change both.
using server = endpoint;
using client = endpoint;

// A server past the preface and the SETTINGS exchange.
struct ready {
  explicit ready(config c = server::make(role::server)) : s(c) {
    p.preface();
    p.settings();
    s.feed(p);
    s.out();
    p.settings_ack();
    s.feed(p);
  }
  peer p;
  server s;
};

// An error event: its kind (connection or stream), code and stream.
struct outcome {
  event_kind kind = event_kind::none;
  error_code code = error_code::no_error;
  std::uint32_t stream = 0;
};

// Feeds what `p` built and returns the error event (connection or stream) it caused.
outcome run(server& s, peer& p) {
  outcome o;
  for (const auto& e : s.feed(p))
    if (e.kind == event_kind::connection_error || e.kind == event_kind::stream_error)
      o = {e.kind, e.code, e.stream};
  return o;
}
bool conn_error(const outcome& o, error_code c) {
  return o.kind == event_kind::connection_error && o.code == c;
}
bool stream_error(const outcome& o, error_code c) {
  return o.kind == event_kind::stream_error && o.code == c;
}

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> b;
  for (int x : v)
    b.push_back(static_cast<std::byte>(x));
  return b;
}

} // namespace

TEST_CASE("h2 preface: the server answers SETTINGS, a window update and an ACK") {
  server s;
  peer p;
  p.preface();
  p.settings();
  CHECK(s.feed(p).empty());
  const auto f = s.out();
  REQUIRE(f.size() == 3u);
  CHECK(f[0].h.type == frame_type::settings);
  CHECK_EQ(f[0].h.flags, 0);
  // Its settings: the stream table's size, the list limit, RFC 7540 priorities off.
  bool streams = false, nopri = false, list = false;
  for (std::size_t i = 0; i < f[0].payload.size(); i += 6) {
    const auto id = static_cast<unsigned>(f[0].payload[i + 1]);
    const auto v = read_u32(f[0].payload.data() + i + 2);
    streams = streams || (id == 3 && v == 8);
    list = list || (id == 6 && v == 16384);
    nopri = nopri || (id == 9 && v == 1);
  }
  CHECK(streams);
  CHECK(list);
  CHECK(nopri);
  CHECK(f[1].h.type == frame_type::window_update);
  CHECK_EQ(f[1].u32(), (1u << 20) - 65535);
  CHECK(f[2].h.type == frame_type::settings);
  CHECK_EQ(f[2].h.flags, flags::ack);
  CHECK(s.out().empty());
}

TEST_CASE("h2 preface: a wrong preface or a first frame other than SETTINGS is PROTOCOL_ERROR") {
  {
    server s;
    peer p;
    p.raw("GET / HTTP/1.1\r\n\r\n");
    CHECK(conn_error(run(s, p), error_code::protocol_error));
    const auto f = s.out();
    REQUIRE(!f.empty());
    CHECK(f.back().h.type == frame_type::goaway);
    CHECK(f.back().code() == error_code::protocol_error);
  }
  {
    server s;
    peer p;
    p.preface();
    p.ping();
    CHECK(conn_error(run(s, p), error_code::protocol_error));
  }
  {
    server s;
    peer p;
    p.preface();
    p.settings_ack();
    CHECK(conn_error(run(s, p), error_code::protocol_error));
  }
  {
    // A preface split anywhere is waited for.
    server s;
    peer p;
    p.raw(client_preface.substr(0, 7));
    CHECK(s.feed(p).empty());
    CHECK(!s.c.failed());
    p.raw(client_preface.substr(7));
    p.settings();
    CHECK(s.feed(p).empty());
    CHECK(!s.c.failed());
  }
}

TEST_CASE("h2 request: a GET is one headers event with its pseudo and regular fields") {
  ready r;
  r.p.headers(1, {{":method", "GET"},
                  {":scheme", "https"},
                  {":authority", "example.org"},
                  {":path", "/a?b"},
                  {"accept", "*/*"},
                  {"cookie", "a=1"},
                  {"cookie", "b=2"}});
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::headers);
  CHECK_EQ(ev[0].stream, 1u);
  CHECK(ev[0].end_stream);
  CHECK(r.s.heads[0] == std::vector<std::string>{"GET", "/a?b", "example.org", "https"});
  // Cookie crumbs are joined into one field (8.2.3).
  CHECK(r.s.fields[0] == std::vector<std::string>{"accept: */*", "cookie: a=1; b=2"});
  CHECK_EQ(r.s.c.active_streams(), 1u);
  CHECK_EQ(r.s.counts.streams_opened, 1u);
}

TEST_CASE("h2 request: a body arrives as DATA events and windows are returned at half") {
  config c = server::make(role::server);
  c.connection_window = 65535; // no initial connection WINDOW_UPDATE
  ready r(c);
  r.p.get(1, "/up", false);
  r.p.data(1, "hello ");
  r.p.data(1, "world", true);
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 3u);
  CHECK(ev[1].kind == event_kind::data);
  CHECK(!ev[1].end_stream);
  CHECK(ev[2].end_stream);
  CHECK(r.s.data == std::vector<std::string>{"hello ", "world"});
  r.s.c.consume(1, 11);
  CHECK(r.s.out().empty()); // far from half of either window
  // 40000 octets on stream 3: past half of the stream's and the connection's windows.
  r.p.get(3, "/big", false);
  std::string big(16000, 'x');
  r.p.data(3, big);
  r.p.data(3, big);
  r.p.data(3, std::string(8000, 'y'));
  r.s.feed(r.p);
  r.s.c.consume(3, 40000);
  const auto f = r.s.out();
  CHECK(has(f, frame_type::window_update, 0));
  CHECK(has(f, frame_type::window_update, 3));
}

TEST_CASE("h2 response: HEADERS then DATA, ending the stream; a client decodes it") {
  client cl(role::client);
  server sv;
  // The client's preface and request go to the server.
  std::vector<std::byte> b(65536);
  std::size_t n = cl.c.write_control(b);
  const field pseudo[] = {
      {":method", "GET"}, {":scheme", "http"}, {":authority", "h"}, {":path", "/"}};
  std::uint32_t id = 0;
  auto w = cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), id);
  REQUIRE(w.has_value());
  CHECK_EQ(id, 1u);
  n += *w;
  auto& ev = sv.feed(std::span(b).first(n));
  REQUIRE(ev.size() == 1u);
  CHECK(sv.heads[0] == std::vector<std::string>{"GET", "/", "h", "http"});
  // The server's SETTINGS, ACK and response go back.
  n = sv.c.write_control(b);
  const field status[] = {{":status", "200"}};
  const field fields[] = {{"Content-Type", "text/plain"}, {"content-length", "5"}};
  auto h = sv.c.write_headers(1, {status, {}, fields}, false, std::span(b).subspan(n));
  REQUIRE(h.has_value());
  n += *h;
  const std::byte body[] = {std::byte{'h'}, std::byte{'e'}, std::byte{'l'}, std::byte{'l'},
                            std::byte{'o'}};
  const auto d = sv.c.write_data(1, body, true, std::span(b).subspan(n));
  CHECK(d.ended);
  CHECK_EQ(d.taken, 5u);
  n += d.written;
  CHECK_EQ(sv.c.active_streams(), 0u);
  auto& ce = cl.feed(std::span(b).first(n));
  REQUIRE(ce.size() == 2u);
  CHECK(ce[0].kind == event_kind::headers);
  CHECK_EQ(ce[0].status, 200);
  CHECK(cl.fields[0] == std::vector<std::string>{"content-type: text/plain", "content-length: 5"});
  CHECK(ce[1].kind == event_kind::data);
  CHECK(ce[1].end_stream);
  CHECK(cl.data[0] == "hello");
  CHECK_EQ(cl.c.active_streams(), 0u);
  CHECK(!cl.c.failed());
  CHECK(!sv.c.failed());
}

TEST_CASE("h2 frames: errors of every frame type are connection or stream errors (5.4)") {
  struct row {
    const char* name;
    void (*build)(peer&);
    bool connection;
    error_code code;
  };
  static const row rows[] = {
      {"DATA on stream 0", [](peer& p) { p.data(0, "x"); }, true, error_code::protocol_error},
      {"DATA on an idle stream", [](peer& p) { p.data(5, "x"); }, true, error_code::protocol_error},
      {"DATA padding over the payload",
       [](peer& p) {
         p.get(1, "/", false);
         p.frame_of(0x0, flags::padded, 1, bytes({2, 'a'})); // pad length 2 + 1: one over
       },
       true, error_code::protocol_error},
      {"DATA on a half-closed (remote) stream",
       [](peer& p) {
         p.get(1);
         p.data(1, "x");
       },
       false, error_code::stream_closed},
      {"DATA over Content-Length",
       [](peer& p) {
         p.headers(1,
                   {{":method", "POST"},
                    {":scheme", "http"},
                    {":path", "/"},
                    {":authority", "h"},
                    {"content-length", "1"}},
                   false);
         p.data(1, "xy", true);
       },
       false, error_code::protocol_error},
      {"END_STREAM short of Content-Length",
       [](peer& p) {
         p.headers(1,
                   {{":method", "POST"},
                    {":scheme", "http"},
                    {":path", "/"},
                    {":authority", "h"},
                    {"content-length", "3"}},
                   false);
         p.data(1, "xy", true);
       },
       false, error_code::protocol_error},
      {"HEADERS on stream 0", [](peer& p) { p.get(0); }, true, error_code::protocol_error},
      {"HEADERS on an even stream", [](peer& p) { p.get(2); }, true, error_code::protocol_error},
      {"HEADERS depending on itself",
       [](peer& p) {
         auto b = p.block({{":method", "GET"}, {":scheme", "http"}, {":path", "/"}});
         std::vector<std::byte> pl = bytes({0, 0, 0, 1, 16});
         pl.insert(pl.end(), b.begin(), b.end());
         p.frame_of(0x1, flags::end_headers | flags::end_stream | flags::priority, 1, pl);
       },
       false, error_code::protocol_error},
      {"HEADERS padding over the payload",
       [](peer& p) { p.frame_of(0x1, flags::end_headers | flags::padded, 1, bytes({9, 0x82})); },
       true, error_code::protocol_error},
      {"HEADERS with a bad HPACK index",
       [](peer& p) { p.frame_of(0x1, flags::end_headers, 1, bytes({0xff, 0x7f})); }, true,
       error_code::compression_error},
      {"HEADERS on a stream below the last that was never used",
       [](peer& p) {
         p.get(5);
         p.get(3);
       },
       true, error_code::protocol_error},
      {"HEADERS on a closed stream",
       [](peer& p) {
         p.get(1, "/", false);
         p.rst(1, error_code::cancel);
         p.get(1);
       },
       true, error_code::stream_closed},
      {"HEADERS (not trailers) without END_STREAM after the request",
       [](peer& p) {
         p.get(1, "/", false);
         p.headers(1, {{"x", "y"}}, false);
       },
       false, error_code::protocol_error},
      {"PRIORITY on stream 0", [](peer& p) { p.priority(0, 1); }, true, error_code::protocol_error},
      {"PRIORITY of length 4", [](peer& p) { p.priority(1, 0, 4); }, false,
       error_code::frame_size_error},
      {"PRIORITY depending on itself", [](peer& p) { p.priority(3, 3); }, false,
       error_code::protocol_error},
      {"RST_STREAM on stream 0", [](peer& p) { p.rst(0, error_code::cancel); }, true,
       error_code::protocol_error},
      {"RST_STREAM on an idle stream", [](peer& p) { p.rst(1, error_code::cancel); }, true,
       error_code::protocol_error},
      {"RST_STREAM of length 3",
       [](peer& p) {
         p.get(1, "/", false);
         p.frame_of(0x3, 0, 1, bytes({0, 0, 8}));
       },
       true, error_code::frame_size_error},
      {"SETTINGS on stream 1", [](peer& p) { p.frame_of(0x4, 0, 1, {}); }, true,
       error_code::protocol_error},
      {"SETTINGS of length 5", [](peer& p) { p.frame_of(0x4, 0, 0, bytes({0, 1, 0, 0, 0})); }, true,
       error_code::frame_size_error},
      {"SETTINGS ACK with a payload",
       [](peer& p) { p.frame_of(0x4, flags::ack, 0, bytes({0, 1, 0, 0, 0, 0})); }, true,
       error_code::frame_size_error},
      {"SETTINGS_ENABLE_PUSH 2", [](peer& p) { p.settings({{setting_id::enable_push, 2}}); }, true,
       error_code::protocol_error},
      {"SETTINGS_INITIAL_WINDOW_SIZE 2^31",
       [](peer& p) { p.settings({{setting_id::initial_window_size, 0x80000000u}}); }, true,
       error_code::flow_control_error},
      {"SETTINGS_MAX_FRAME_SIZE 2^14-1",
       [](peer& p) { p.settings({{setting_id::max_frame_size, 16383}}); }, true,
       error_code::protocol_error},
      {"SETTINGS_MAX_FRAME_SIZE 2^24",
       [](peer& p) { p.settings({{setting_id::max_frame_size, 1u << 24}}); }, true,
       error_code::protocol_error},
      {"SETTINGS_NO_RFC7540_PRIORITIES 2",
       [](peer& p) { p.settings({{setting_id::no_rfc7540_priorities, 2}}); }, true,
       error_code::protocol_error},
      {"SETTINGS_NO_RFC7540_PRIORITIES changed",
       [](peer& p) { p.settings({{setting_id::no_rfc7540_priorities, 1}}); }, true,
       error_code::protocol_error},
      {"PUSH_PROMISE from a client",
       [](peer& p) { p.frame_of(0x5, flags::end_headers, 1, bytes({0, 0, 0, 2})); }, true,
       error_code::protocol_error},
      {"PING of length 7", [](peer& p) { p.frame_of(0x6, 0, 0, bytes({0, 0, 0, 0, 0, 0, 0})); },
       true, error_code::frame_size_error},
      {"PING on stream 1", [](peer& p) { p.frame_of(0x6, 0, 1, bytes({0, 0, 0, 0, 0, 0, 0, 0})); },
       true, error_code::protocol_error},
      {"GOAWAY on stream 1",
       [](peer& p) { p.frame_of(0x7, 0, 1, bytes({0, 0, 0, 0, 0, 0, 0, 0})); }, true,
       error_code::protocol_error},
      {"GOAWAY of length 7", [](peer& p) { p.frame_of(0x7, 0, 0, bytes({0, 0, 0, 0, 0, 0, 0})); },
       true, error_code::frame_size_error},
      {"WINDOW_UPDATE of length 3", [](peer& p) { p.frame_of(0x8, 0, 0, bytes({0, 0, 1})); }, true,
       error_code::frame_size_error},
      {"WINDOW_UPDATE of 0 on the connection", [](peer& p) { p.window_update(0, 0); }, true,
       error_code::protocol_error},
      {"WINDOW_UPDATE of 0 on a stream",
       [](peer& p) {
         p.get(1, "/", false);
         p.window_update(1, 0);
       },
       false, error_code::protocol_error},
      {"WINDOW_UPDATE on an idle stream", [](peer& p) { p.window_update(7, 1); }, true,
       error_code::protocol_error},
      {"CONTINUATION without HEADERS",
       [](peer& p) { p.frame_of(0x9, flags::end_headers, 1, bytes({0x82})); }, true,
       error_code::protocol_error},
      {"a PING inside a field block",
       [](peer& p) {
         p.frame_of(0x1, 0, 1, bytes({0x82}));
         p.ping();
       },
       true, error_code::protocol_error},
      {"CONTINUATION on another stream",
       [](peer& p) {
         p.frame_of(0x1, 0, 1, bytes({0x82}));
         p.frame_of(0x9, flags::end_headers, 3, bytes({0x84}));
       },
       true, error_code::protocol_error},
      {"a frame over SETTINGS_MAX_FRAME_SIZE",
       [](peer& p) { p.frame_of(0x0, 0, 1, std::vector<std::byte>(16385)); }, true,
       error_code::frame_size_error},
      {"PRIORITY_UPDATE on stream 1", [](peer& p) { p.priority_update(1, 1, "u=1"); }, true,
       error_code::protocol_error},
      {"PRIORITY_UPDATE of stream 0", [](peer& p) { p.priority_update(0, 0, "u=1"); }, true,
       error_code::protocol_error},
      {"PRIORITY_UPDATE of a push stream", [](peer& p) { p.priority_update(0, 2, "u=1"); }, true,
       error_code::protocol_error},
  };
  for (const auto& x : rows) {
    ready r;
    if (std::string_view(x.name) == "SETTINGS_NO_RFC7540_PRIORITIES changed") {
      r.p.settings({{setting_id::no_rfc7540_priorities, 0}}); // differs from the first (absent)
      r.s.feed(r.p);
    }
    x.build(r.p);
    const outcome o = run(r.s, r.p);
    const bool ok = x.connection ? conn_error(o, x.code) : stream_error(o, x.code);
    if (!ok) {
      vtr::testing::write("  case: ");
      vtr::testing::write(x.name);
      vtr::testing::write(" code ");
      vtr::testing::write_int(static_cast<long long>(o.code));
      vtr::testing::write("\n");
    }
    CHECK(ok);
    // What is sent: GOAWAY with the code, or RST_STREAM on the stream and no GOAWAY.
    const auto f = r.s.out();
    if (x.connection) {
      const frame* g = find(f, frame_type::goaway);
      CHECK(g != nullptr && g->code() == x.code);
    } else {
      const frame* rs = find(f, frame_type::rst_stream);
      CHECK(rs != nullptr && rs->code() == x.code);
      CHECK(find(f, frame_type::goaway) == nullptr);
      CHECK(!r.s.c.failed());
    }
  }
}

TEST_CASE("h2 frames: unknown types and settings are ignored; PRIORITY is accepted") {
  ready r;
  r.p.frame_of(0x42, 0xff, 0, bytes({1, 2, 3}));
  r.p.settings({{static_cast<setting_id>(0x99), 7}});
  r.p.priority(1, 0); // RFC 7540 tree signals: ignored (5.3.2)
  r.p.get(1);
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::headers);
  CHECK(!r.s.c.failed());
}

TEST_CASE("h2 frames: the reserved bit is ignored and unknown error codes are reported") {
  ready r;
  // HEADERS on 0x80000001: stream 1 with the reserved bit set (4.1).
  auto blk = r.p.block({{":method", "GET"}, {":scheme", "http"}, {":path", "/"}});
  r.p.frame_of(frame_type::headers, flags::end_headers, 1, blk);
  r.p.bytes[r.p.bytes.size() - blk.size() - 4] |=
      std::byte{0x80};                         // written raw: the writer masks it
  r.p.rst(1, static_cast<error_code>(0xabcd)); // an unknown code: nothing special (7)
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 2u);
  CHECK_EQ(ev[0].stream, 1u);
  CHECK(ev[1].kind == event_kind::reset);
  CHECK_EQ(static_cast<std::uint32_t>(ev[1].code), 0xabcdu);
  CHECK(!r.s.c.failed());
  // What we send has it unset (raw octets: the parser masks it).
  CHECK((write_frame_header(blk.data(), {0, frame_type::data, 0, 0xffffffffu}),
         static_cast<unsigned>(blk[5]) == 0x7fu));
}

TEST_CASE("h2 requests: malformed requests are stream errors (8.1.1, 8.2, 8.3)") {
  struct row {
    const char* name;
    std::vector<field> f;
  };
  const row rows[] = {
      {"no :method", {{":scheme", "http"}, {":path", "/"}}},
      {"no :path", {{":method", "GET"}, {":scheme", "http"}}},
      {"empty :path", {{":method", "GET"}, {":scheme", "http"}, {":path", ""}}},
      {"no :scheme", {{":method", "GET"}, {":path", "/"}}},
      {"a repeated :path",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":path", "/"}}},
      {"an unknown pseudo field",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":x", "1"}}},
      {"a response pseudo field",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":status", "200"}}},
      {"a pseudo field after a regular one",
       {{":method", "GET"}, {":scheme", "http"}, {"a", "b"}, {":path", "/"}}},
      {"a connection-specific field",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"connection", "close"}}},
      {"keep-alive",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"keep-alive", "1"}}},
      {"transfer-encoding",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"transfer-encoding", "chunked"}}},
      {"upgrade", {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"upgrade", "h2c"}}},
      {"te other than trailers",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"te", "gzip"}}},
      {"a value with a newline",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", "b\nc"}}},
      {"a value with leading space",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", " b"}}},
      {"a name with a space",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a b", "c"}}},
      {"CONNECT with :path", {{":method", "CONNECT"}, {":authority", "h:1"}, {":path", "/"}}},
      {"CONNECT without :authority", {{":method", "CONNECT"}}},
      {"a nonzero Content-Length with END_STREAM",
       {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}, {"content-length", "4"}}},
      {"a bad Content-Length",
       {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}, {"content-length", "4x"}}},
      {"Host and :authority differing",
       {{":method", "GET"},
        {":scheme", "http"},
        {":path", "/"},
        {":authority", "a"},
        {"host", "b"}}},
      {"an empty name", {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"", "x"}}},
      {"a colon inside a name",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a:b", "c"}}},
      {"a value with CR alone",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", "b\rc"}}},
      {"a value with NUL",
       {{":method", "GET"},
        {":scheme", "http"},
        {":path", "/"},
        {"a", std::string_view("b\0c", 3)}}},
      {"a value with trailing space",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", "b "}}},
      {"a value with trailing HTAB",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", "b\t"}}},
      {"a value with leading HTAB",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"a", "\tb"}}},
      {":path with a space", {{":method", "GET"}, {":scheme", "http"}, {":path", "/a b"}}},
      {":path with a control", {{":method", "GET"}, {":scheme", "http"}, {":path", "/\x01"}}},
      {":path with a high octet", {{":method", "GET"}, {":scheme", "http"}, {":path", "/\x80"}}},
      {":authority with a space",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "a b"}}},
      {":scheme with a space", {{":method", "GET"}, {":scheme", "ht tp"}, {":path", "/"}}},
      {"an empty :scheme", {{":method", "GET"}, {":scheme", ""}, {":path", "/"}}},
      {":scheme starting with a digit", {{":method", "GET"}, {":scheme", "1x"}, {":path", "/"}}},
      {":scheme with an underscore", {{":method", "GET"}, {":scheme", "h_s"}, {":path", "/"}}},
      {":authority with a quote",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "x\"y"}}},
      {":authority with a percent cut off",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "x%4"}}},
      {":authority with a percent and a non-hex digit",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "x%4g"}}},
      {"CONNECT to an authority with a brace", {{":method", "CONNECT"}, {":authority", "x{y"}}},
      {"te trailers with another coding",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"te", "trailers, gzip"}}},
      {":path * with GET", {{":method", "GET"}, {":scheme", "http"}, {":path", "*"}}},
      {":authority with userinfo, http",
       {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "u@h"}}},
      {":authority with userinfo, https",
       {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {":authority", "u:p@h"}}},
      {"CONNECT to an authority with userinfo", {{":method", "CONNECT"}, {":authority", "u@h:1"}}},
      {"two Content-Length fields that differ",
       {{":method", "POST"},
        {":scheme", "http"},
        {":path", "/"},
        {"content-length", "1"},
        {"content-length", "0"}}},
  };
  for (const auto& x : rows) {
    ready r;
    r.p.headers(1, x.f, true);
    const outcome o = run(r.s, r.p);
    if (!stream_error(o, error_code::protocol_error)) {
      vtr::testing::write("  case: ");
      vtr::testing::write(x.name);
      vtr::testing::write("\n");
    }
    CHECK(stream_error(o, error_code::protocol_error));
    CHECK(!r.s.c.failed());
    // The HPACK state stays in step: the next request on the connection decodes.
    r.p.get(3);
    auto& ev = r.s.feed(r.p);
    CHECK(ev.size() == 1u && ev[0].kind == event_kind::headers);
  }
  {
    // An uppercase name (8.2.1), written raw (our encoder lowercases): 0x82 0x86 0x84, then
    // a literal without indexing, new name "Accept", value "x".
    ready r;
    r.p.frame_of(0x1, flags::end_headers | flags::end_stream, 1,
                 bytes({0x82, 0x86, 0x84, 0x00, 6, 'A', 'c', 'c', 'e', 'p', 't', 1, 'x'}));
    CHECK(stream_error(run(r.s, r.p), error_code::protocol_error));
  }
  {
    // Accepted: te: trailers, CONNECT with only :authority, Host without :authority.
    ready r;
    r.p.headers(1, {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"te", "trailers"}});
    r.p.headers(3, {{":method", "CONNECT"}, {":authority", "h:443"}}, false);
    r.p.headers(5, {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"host", "x.y"}});
    auto& ev = r.s.feed(r.p);
    REQUIRE(ev.size() == 3u);
    for (const auto& e : ev)
      CHECK(e.kind == event_kind::headers);
    CHECK_EQ(r.s.heads[2][2], std::string("x.y"));
  }
  {
    // Accepted: OPTIONS *, an authority with no userinfo, an at sign in another scheme's
    // authority, and two equal Content-Length fields (one length).
    ready r;
    r.p.headers(1, {{":method", "OPTIONS"}, {":scheme", "http"}, {":path", "*"}});
    r.p.headers(3,
                {{":method", "GET"}, {":scheme", "https"}, {":path", "/"}, {":authority", "h:1"}});
    r.p.headers(5, {{":method", "GET"}, {":scheme", "x"}, {":path", "/"}, {":authority", "u@h"}});
    r.p.headers(7, {{":method", "POST"},
                    {":scheme", "http"},
                    {":path", "/"},
                    {"content-length", "0"},
                    {"content-length", "0"}});
    auto& ev = r.s.feed(r.p);
    REQUIRE(ev.size() == 4u);
    for (const auto& e : ev)
      CHECK(e.kind == event_kind::headers);
    CHECK_EQ(r.s.heads[0][1], std::string("*"));
    CHECK(!r.s.c.failed());
  }
}

TEST_CASE("h2 requests: TE's trailers in any case, and every character RFC 3986 lets a "
          ":scheme or :authority hold, are accepted") {
  // The twins of the malformed table's TE, :scheme and :authority rows (RFC 9110 10.1.4,
  // RFC 3986 3.1 and 3.2): an authority with an IP literal, a port, percent-encoded octets
  // in either case, and every sub-delim.
  ready r;
  r.p.headers(1, {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"te", "Trailers"}});
  r.p.headers(3, {{":method", "GET"}, {":scheme", "z9+.-a"}, {":path", "/"}});
  r.p.headers(5, {{":method", "GET"},
                  {":scheme", "https"},
                  {":path", "/"},
                  {":authority", "[2001:db8::1]:8443"}});
  r.p.headers(7, {{":method", "GET"},
                  {":scheme", "https"},
                  {":path", "/"},
                  {":authority", "a%4A%4a-._~!$&'()*+,;=b:1"}});
  r.p.headers(9, {{":method", "GET"}, {":scheme", "Https"}, {":path", "/"}, {"te", "TRAILERS"}});
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 5u);
  for (const auto& e : ev)
    CHECK(e.kind == event_kind::headers);
  CHECK(!r.s.c.failed());
}

TEST_CASE("h2 requests: a percent-encoded octet cut off by an authority's end is refused") {
  // Exact-size heap copies: a read past the view's end is ASan's to see (a decoded value is
  // a view into a longer buffer, whose next bytes could be hex digits).
  for (const std::string_view text : {std::string_view("x%4"), std::string_view("x%")}) {
    const auto copy = std::make_unique<char[]>(text.size());
    std::copy(text.begin(), text.end(), copy.get());
    CHECK(!vtr::http2::detail::authority_syntax({copy.get(), text.size()}));
  }
  CHECK(vtr::http2::detail::authority_syntax("x%4A"));
  CHECK(vtr::http2::detail::scheme_syntax("a"));
  CHECK(!vtr::http2::detail::scheme_syntax("+"));
}

TEST_CASE("h2 trailers: an invalid character in a trailer field is a stream error") {
  ready r;
  r.p.headers(1, {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}}, false);
  r.p.data(1, "abc");
  r.p.headers(1, {{"x-sum", "b\rc"}}, true);
  CHECK(stream_error(run(r.s, r.p), error_code::protocol_error));
  CHECK(!r.s.c.failed());
  ready ok; // its twin, a valid trailer: received
  ok.p.headers(1, {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}}, false);
  ok.p.headers(1, {{"x-sum", "bc"}}, true);
  auto& ev = ok.s.feed(ok.p);
  REQUIRE(ev.size() == 2u);
  CHECK(ev[1].trailers);
}

TEST_CASE("h2 trailers: a second field section ends the stream; one without END_STREAM is not") {
  ready r;
  r.p.headers(1, {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}}, false);
  r.p.data(1, "abc");
  r.p.headers(1, {{"x-sum", "1"}}, true);
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 3u);
  CHECK(ev[2].trailers);
  CHECK(ev[2].end_stream);
  CHECK(r.s.fields[1] == std::vector<std::string>{"x-sum: 1"});
  ready q;
  q.p.headers(1, {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}}, false);
  q.p.headers(1, {{":path", "/x"}}, true);
  CHECK(stream_error(run(q.s, q.p), error_code::protocol_error));
}

TEST_CASE("h2 flow control: windows reach 2^31-1 and one more octet is FLOW_CONTROL_ERROR") {
  {
    ready r;
    r.p.window_update(0, max_window - 65535);
    CHECK(r.s.feed(r.p).empty());
    CHECK_EQ(r.s.c.connection_send_window(), static_cast<std::int64_t>(max_window));
    r.p.window_update(0, 1);
    CHECK(conn_error(run(r.s, r.p), error_code::flow_control_error));
  }
  {
    ready r;
    r.p.get(1, "/", false);
    r.p.window_update(1, max_window - 65535);
    r.s.feed(r.p);
    CHECK(!r.s.c.failed());
    r.p.window_update(1, 1);
    const outcome o = run(r.s, r.p);
    CHECK(stream_error(o, error_code::flow_control_error));
    CHECK_EQ(o.stream, 1u);
  }
  {
    // A SETTINGS change that takes a stream's window past 2^31-1 (6.9.2).
    ready r;
    r.p.get(1, "/", false);
    r.p.window_update(1, max_window - 65535);
    r.p.settings({{setting_id::initial_window_size, 65536}});
    CHECK(conn_error(run(r.s, r.p), error_code::flow_control_error));
  }
  {
    // ... or below zero: legal, and nothing is sent until it is positive again.
    ready r;
    r.p.get(1, "/", false);
    r.p.settings({{setting_id::initial_window_size, 0}});
    r.s.feed(r.p);
    CHECK_EQ(r.s.c.send_window(1), 0);
    const field st[] = {{":status", "200"}};
    std::vector<std::byte> b(4096);
    REQUIRE(r.s.c.write_headers(1, {st, {}, {}}, false, b).has_value());
    const std::byte x[4] = {};
    r.s.c.set_pending(1, 4, true);
    CHECK_EQ(r.s.c.next_stream(), 0u);
    CHECK_EQ(r.s.c.write_data(1, x, true, b).written, 0u);
    r.p.window_update(1, 4);
    r.s.feed(r.p);
    CHECK_EQ(r.s.c.next_stream(), 1u);
    const auto w = r.s.c.write_data(1, x, true, b);
    CHECK(w.ended);
    CHECK_EQ(w.taken, 4u);
  }
  {
    // DATA past a stream's receive window: a stream error; past the connection's: fatal.
    config c = server::make(role::server);
    c.initial_window_size = 100;
    ready r(c);
    r.p.get(1, "/", false);
    r.p.data(1, std::string(101, 'x'));
    CHECK(stream_error(run(r.s, r.p), error_code::flow_control_error));
    config d = server::make(role::server);
    d.connection_window = 65535;
    ready q(d);
    q.p.get(1, "/", false);
    q.p.window_update(0, 1); // (our send window; irrelevant to receiving)
    for (int i = 0; i < 4; ++i)
      q.p.data(1, std::string(16384, 'x'));
    CHECK(conn_error(run(q.s, q.p), error_code::flow_control_error));
  }
}

TEST_CASE("h2 settings: ours take effect when acknowledged, the peer's at once") {
  config c = server::make(role::server);
  c.initial_window_size = 1000;
  server s(c);
  peer p;
  p.preface();
  p.settings({{setting_id::max_frame_size, 20000}, {setting_id::header_table_size, 0}});
  p.get(1, "/", false);
  p.data(1, std::string(5000, 'x')); // the default 65535 holds until our SETTINGS are acked
  const outcome o = run(s, p);
  CHECK(o.kind == event_kind::none);
  CHECK_EQ(s.c.peer_max_frame_size(), 20000u);
  s.out();
  p.settings_ack();
  p.get(3, "/", false);
  p.data(3, std::string(1001, 'x'));
  CHECK(stream_error(run(s, p), error_code::flow_control_error));
  // The peer's SETTINGS_HEADER_TABLE_SIZE of 0: a size update starts our next block
  // (only when our encoder has a table: this one has none, so nothing to announce).
  std::vector<std::byte> b(4096);
  const field st[] = {{":status", "200"}};
  auto w = s.c.write_headers(1, {st, {}, {}}, true, b);
  REQUIRE(w.has_value());
  CHECK_EQ(static_cast<unsigned>(b[9]), 0x88u); // :status 200, indexed
}

TEST_CASE("h2 settings: a stream window we raise takes DATA under it from when it is sent") {
  // RFC 9113 6.5.3: the peer may send under our larger window before its ACK reaches us.
  // Not yet sent, the default 65535 holds: the same DATA is past it.
  for (const bool sent : {false, true}) {
    config c = server::make(role::server);
    c.initial_window_size = 1u << 20;
    server s(c);
    peer p;
    p.preface();
    p.settings();
    s.feed(p);
    if (sent)
      s.out(); // our SETTINGS (and the connection's WINDOW_UPDATE), not acknowledged
    p.get(1, "/", false);
    for (int i = 0; i < 5; ++i)
      p.data(1, std::string(16000, 'x')); // 80000 octets: past 65535
    const outcome o = run(s, p);
    CHECK_EQ(o.kind == event_kind::none, sent);
    if (!sent)
      continue;
    CHECK_EQ(s.data.size(), 5u);
    p.settings_ack(); // the ACK changes nothing: the window was in effect
    p.data(1, std::string(16000, 'x'));
    CHECK(run(s, p).kind == event_kind::none);
  }
}

TEST_CASE("h2 settings: an encoder table is resized by the peer and announced") {
  config with_table = server::make(role::server);
  with_table.encoder_table_size = 4096;
  server s(with_table);
  peer p;
  p.preface();
  p.settings({{setting_id::header_table_size, 256}});
  p.get(1, "/", false);
  s.feed(p);
  std::vector<std::byte> b(4096);
  const field st[] = {{":status", "200"}};
  const field f[] = {{"x-a", "1"}};
  auto w = s.c.write_headers(1, {st, {}, f}, true, b);
  REQUIRE(w.has_value());
  // 0x3f 0xe1 0x01: a size update to 256, then :status 200.
  CHECK_EQ(static_cast<unsigned>(b[9]), 0x3fu);
  CHECK_EQ(static_cast<unsigned>(b[10]), 0xe1u);
  CHECK_EQ(static_cast<unsigned>(b[11]), 0x01u);
  CHECK_EQ(static_cast<unsigned>(b[12]), 0x88u);
}

TEST_CASE("h2 continuation: a block split over CONTINUATION frames is one event") {
  ready r;
  auto blk = r.p.block({{":method", "GET"},
                        {":scheme", "http"},
                        {":path", "/long"},
                        {"x-a", std::string(100, 'a')}});
  const std::size_t third = blk.size() / 3;
  r.p.frame_of(frame_type::headers, flags::end_stream, 1, std::span(blk).first(third));
  r.p.frame_of(frame_type::continuation, 0, 1, std::span(blk).subspan(third, third));
  r.p.frame_of(frame_type::continuation, 0, 1, std::span<const std::byte>{});
  r.p.frame_of(frame_type::continuation, flags::end_headers, 1, std::span(blk).subspan(2 * third));
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].end_stream);
  CHECK_EQ(r.s.heads[0][1], std::string("/long"));
}

TEST_CASE("h2 continuation: floods and blocks over max_field_block end the connection") {
  {
    config c = server::make(role::server);
    c.max_continuations = 4;
    ready r(c);
    r.p.frame_of(frame_type::headers, 0, 1, bytes({0x82}));
    for (int i = 0; i < 5; ++i)
      r.p.frame_of(frame_type::continuation, 0, 1, std::span<const std::byte>{});
    CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
    CHECK_EQ(r.s.counts.continuation_floods, 1u);
  }
  {
    // A block may have 64 octets here: more is COMPRESSION_ERROR (it is not decoded, so the
    // table would fall out of step), counted.
    config small = server::make(role::server);
    small.max_field_block = 64;
    server s(small);
    peer p;
    p.preface();
    p.settings();
    p.frame_of(frame_type::headers, 0, 1, std::vector<std::byte>(40, std::byte{0x82}));
    p.frame_of(frame_type::continuation, flags::end_headers, 1,
               std::vector<std::byte>(40, std::byte{0x82}));
    bool failed = false;
    for (const auto& e : s.feed(p))
      failed = failed ||
               (e.kind == event_kind::connection_error && e.code == error_code::compression_error);
    CHECK(failed);
    CHECK_EQ(s.counts.oversized_blocks, 1u);
    // ... and a HEADERS fragment alone over it.
    server s2(small);
    peer p2;
    p2.preface();
    p2.settings();
    p2.frame_of(frame_type::headers, flags::end_headers, 1,
                std::vector<std::byte>(65, std::byte{0x82}));
    bool failed2 = false;
    for (const auto& e : s2.feed(p2))
      failed2 = failed2 ||
                (e.kind == event_kind::connection_error && e.code == error_code::compression_error);
    CHECK(failed2);
    CHECK_EQ(s2.counts.oversized_blocks, 1u);
  }
}

TEST_CASE("h2 limits: a list over max_header_list_size is reported, not stored") {
  config c = server::make(role::server);
  c.max_header_list_size = 200;
  ready r(c);
  r.p.headers(
      1,
      {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"x-big", std::string(300, 'b')}});
  r.p.get(3);
  auto& ev = r.s.feed(r.p);
  REQUIRE(ev.size() == 2u);
  CHECK(ev[0].too_large);
  CHECK(ev[0].fields.empty());
  CHECK(!ev[1].too_large); // the table stayed in step
  CHECK_EQ(r.s.counts.too_large_lists, 1u);
}

TEST_CASE("h2 limits: an HPACK bomb is decoded at bounded cost and reported too large") {
  // One 4000-octet entry referenced 2000 times: 8 MB of list from 6 KB of frames.
  ready r;
  // The request's pseudo fields (8.3.1), the entry, then index 62 (the entry) repeated.
  std::vector<std::byte> blk = bytes({0x82, 0x86, 0x84});
  {
    std::vector<std::byte> b(8192);
    std::size_t n =
        r.p.enc.encode(b.data(), "x-bomb", std::string(4000, 'b'), hpack::indexing::incremental);
    blk.insert(blk.end(), b.begin(), b.begin() + static_cast<std::ptrdiff_t>(n));
  }
  for (int i = 0; i < 2000; ++i)
    blk.push_back(std::byte{0xbe});
  const std::size_t half = blk.size() / 2;
  r.p.frame_of(frame_type::headers, flags::end_stream, 1, std::span(blk).first(half));
  r.p.frame_of(frame_type::continuation, flags::end_headers, 1, std::span(blk).subspan(half));
  auto& ev = r.s.feed(r.p);
  // The block itself (~6 KB) fits the storage; its list does not fit the limit.
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].too_large);
  CHECK(!r.s.c.failed());
}

TEST_CASE("h2 abuse: rapid reset (CVE-2023-44487) is bounded by a budget earned back") {
  config c = server::make(role::server);
  c.reset_budget = 3;
  ready r(c);
  std::uint32_t id = 1;
  for (int i = 0; i < 3; ++i, id += 2) {
    r.p.get(id, "/", false);
    r.p.rst(id, error_code::cancel);
  }
  CHECK(run(r.s, r.p).kind == event_kind::none);
  CHECK(!r.s.c.failed());
  // A stream answered in full earns one back.
  r.p.get(id);
  r.s.feed(r.p);
  std::vector<std::byte> b(4096);
  const field st[] = {{":status", "204"}};
  REQUIRE(r.s.c.write_headers(id, {st, {}, {}}, true, b).has_value());
  id += 2;
  r.p.get(id, "/", false);
  r.p.rst(id, error_code::cancel);
  CHECK(run(r.s, r.p).kind == event_kind::none);
  id += 2;
  r.p.get(id, "/", false);
  r.p.rst(id, error_code::cancel);
  CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
  CHECK_EQ(r.s.counts.rapid_resets, 1u);
}

TEST_CASE("h2 abuse: resets the peer's frames make us send (CVE-2025-8671) spend the reset "
          "budget its own resets spend") {
  config c = server::make(role::server);
  c.reset_budget = 5;
  ready r(c);
  // Two of each kind the attack uses on an open request: a WINDOW_UPDATE of 0, DATA after
  // END_STREAM; then a reset of the peer's own: the budget, all spent.
  std::uint32_t id = 1;
  for (int i = 0; i < 2; ++i, id += 4) {
    r.p.get(id, "/", false);
    r.p.window_update(id, 0);
    r.p.get(id + 2);
    r.p.data(id + 2, "x");
  }
  r.p.get(id, "/", false);
  r.p.rst(id, error_code::cancel);
  id += 2;
  const outcome four = run(r.s, r.p);
  CHECK(stream_error(four, error_code::stream_closed));
  CHECK(!r.s.c.failed());
  CHECK_EQ(r.s.counts.stream_errors, 4u);
  CHECK_EQ(r.s.counts.resets_received, 1u);
  r.p.get(id, "/", false);
  r.p.window_update(id, 0);
  CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
  CHECK_EQ(r.s.counts.rapid_resets, 1u);
}

TEST_CASE("h2 abuse: resets we send on streams answered or refused spend no budget, and "
          "streams answered in full earn it back") {
  config c = server::make(role::server);
  c.reset_budget = 2;
  ready r(c);
  std::vector<std::byte> b(4096);
  const field st[] = {{":status", "204"}};
  std::uint32_t id = 1;
  for (int round = 0; round < 50; ++round) {
    // One the peer makes us reset, then one answered in full: the budget comes back.
    r.p.get(id, "/", false);
    r.p.window_update(id, 0);
    id += 2;
    r.p.get(id);
    REQUIRE(stream_error(run(r.s, r.p), error_code::protocol_error));
    REQUIRE(r.s.c.write_headers(id, {st, {}, {}}, true, b).has_value());
    id += 2;
    r.s.out();
  }
  CHECK(!r.s.c.failed());
  CHECK_EQ(r.s.counts.rapid_resets, 0u);
  CHECK_EQ(r.s.counts.stream_errors, 50u);
  // A response sent in full and then a frame that makes us reset its stream: no spend.
  for (int i = 0; i < 4; ++i, id += 2) {
    r.p.get(id, "/", false);
    r.s.feed(r.p);
    REQUIRE(r.s.c.write_headers(id, {st, {}, {}}, true, b).has_value());
    r.p.window_update(id, 0);
    CHECK(stream_error(run(r.s, r.p), error_code::protocol_error));
  }
  CHECK(!r.s.c.failed());
  // Past SETTINGS_MAX_CONCURRENT_STREAMS: refused, never opened, no spend.
  for (int i = 0; i < 12; ++i, id += 2)
    r.p.get(id, "/", false);
  run(r.s, r.p);
  r.s.out();
  CHECK(!r.s.c.failed());
  CHECK_EQ(r.s.counts.rapid_resets, 0u);
}

TEST_CASE("h2 abuse: a client's resets of the server's responses spend no reset budget") {
  config k = client::make(role::client);
  k.reset_budget = 1;
  client cl(k);
  std::vector<std::byte> b(65536);
  std::size_t n = cl.c.write_control(b);
  const field pseudo[] = {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}};
  peer sp;
  sp.settings();
  for (int i = 0; i < 3; ++i) {
    std::uint32_t id = 0; // its body still to come: the stream open on both sides
    n += *cl.c.write_request({pseudo, {}, {}}, false, std::span(b).subspan(n), id);
    sp.headers(id, {{":status", "200"}}, false);
    sp.window_update(id, 0); // a stream error of ours on an unfinished response
  }
  int errors = 0;
  for (const auto& e : cl.feed(sp.bytes))
    errors += e.kind == event_kind::stream_error ? 1 : 0;
  CHECK_EQ(errors, 3);
  CHECK(!cl.c.failed());
  CHECK_EQ(cl.counts.rapid_resets, 0u);
}

TEST_CASE("h2 abuse: PING, SETTINGS and control-frame floods end the connection") {
  {
    ready r;
    for (int i = 0; i < 4; ++i)
      r.p.ping(static_cast<std::uint8_t>(i));
    CHECK(run(r.s, r.p).kind == event_kind::none);
    // Answered with the same opaque data, in order.
    const auto f = r.s.out();
    REQUIRE(f.size() == 4u);
    CHECK_EQ(f[3].h.flags, flags::ack);
    CHECK_EQ(static_cast<unsigned>(f[3].payload[0]), 3u);
    for (int i = 0; i < 5; ++i)
      r.p.ping();
    CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
    CHECK_EQ(r.s.counts.ping_floods, 1u);
  }
  {
    ready r;
    for (int i = 0; i < 5; ++i)
      r.p.settings();
    CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
    CHECK_EQ(r.s.counts.settings_floods, 1u);
  }
  {
    config c = server::make(role::server);
    c.control_frame_budget = 20;
    ready r(c);
    for (int i = 0; i < 25; ++i)
      r.p.priority(1, 0);
    CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
    CHECK_EQ(r.s.counts.control_floods, 1u);
  }
  {
    // Empty DATA frames without END_STREAM count against the same budget.
    config c = server::make(role::server);
    c.control_frame_budget = 20;
    ready r(c);
    r.p.get(1, "/", false);
    for (int i = 0; i < 25; ++i)
      r.p.data(1, "");
    CHECK(conn_error(run(r.s, r.p), error_code::enhance_your_calm));
  }
}

TEST_CASE("h2 streams: past SETTINGS_MAX_CONCURRENT_STREAMS a stream is refused") {
  ready r;
  for (std::uint32_t i = 0; i < 8; ++i)
    r.p.get(1 + 2 * i, "/", false);
  CHECK(run(r.s, r.p).kind == event_kind::none);
  r.p.get(17);
  const outcome o = run(r.s, r.p);
  CHECK(stream_error(o, error_code::refused_stream));
  CHECK_EQ(o.stream, 17u);
  CHECK_EQ(r.s.counts.streams_refused, 1u);
  CHECK(!r.s.c.failed());
}

TEST_CASE("h2 streams: a configured limit is announced and kept, and each stream's end gives its "
          "place back") {
  config cfg = server::make(role::server);
  cfg.max_concurrent_streams = 3;
  server fresh(cfg);
  peer hello;
  hello.preface();
  hello.settings();
  CHECK(fresh.feed(hello).empty());
  const auto sent = fresh.out();
  REQUIRE(!sent.empty());
  std::uint32_t announced = 0;
  for (std::size_t i = 0; i < sent[0].payload.size(); i += 6)
    if (static_cast<unsigned>(sent[0].payload[i + 1]) == 3)
      announced = read_u32(sent[0].payload.data() + i + 2);
  CHECK_EQ(announced, 3u);

  ready r(cfg);
  std::uint32_t id = 1;
  for (int round = 0; round < 10; ++round) { // more often than there are places
    const std::uint32_t oldest = id;
    for (int i = 0; i < 3; ++i, id += 2)
      r.p.get(id, "/", false);
    CHECK(run(r.s, r.p).kind == event_kind::none);
    r.p.get(id);
    const outcome o = run(r.s, r.p);
    CHECK(stream_error(o, error_code::refused_stream));
    CHECK_EQ(o.stream, id);
    CHECK_EQ(r.s.c.active_streams(), 3u);
    id += 2;
    for (int i = 0; i < 3; ++i)
      r.p.rst(oldest + 2 * static_cast<std::uint32_t>(i), error_code::cancel);
    (void)run(r.s, r.p);
    (void)r.s.out();
    CHECK_EQ(r.s.c.active_streams(), 0u);
  }
  CHECK(!r.s.c.failed());
}

TEST_CASE("h2 goaway: a graceful shutdown finishes open streams and refuses new ones") {
  // RFC 9113 6.8: a GOAWAY of 2^31-1 and a PING; a stream opened before the PING's ACK is
  // served; at the ACK the final GOAWAY names it, and a stream above it is refused.
  ready conn;
  conn.p.get(1, "/", false);
  conn.s.feed(conn.p);
  conn.s.c.shutdown();
  CHECK(!conn.s.c.going_away()); // the final GOAWAY is still to come
  CHECK(conn.s.c.shutting_down());
  auto f = conn.s.out();
  const frame* g = find(f, frame_type::goaway);
  REQUIRE(g != nullptr);
  CHECK_EQ(g->u32(), 0x7fffffffu);
  CHECK(g->code() == error_code::no_error);
  const frame* ping = find(f, frame_type::ping);
  REQUIRE(ping != nullptr);
  CHECK_EQ(ping->h.flags & flags::ack, 0);
  CHECK(g < ping); // the PING after the GOAWAY: its ACK comes after the peer read it
  const std::vector<std::byte> opaque = ping->payload;
  conn.p.get(3);        // in flight when the first GOAWAY went: taken
  conn.p.ping(2, true); // an ACK of another PING changes nothing
  CHECK_EQ(conn.s.feed(conn.p).size(), 1u);
  CHECK(!conn.s.c.going_away());
  CHECK_EQ(conn.s.counts.streams_refused, 0u);
  conn.p.frame_of(frame_type::ping, flags::ack, 0, opaque);
  conn.s.feed(conn.p);
  CHECK(conn.s.c.going_away());
  f = conn.s.out();
  g = find(f, frame_type::goaway);
  REQUIRE(g != nullptr);
  CHECK_EQ(g->u32(), 3u);
  CHECK(g->code() == error_code::no_error);
  // Stream 1 continues; stream 5, above the last, is ignored (refused).
  conn.p.data(1, "x", true);
  conn.p.get(5);
  auto& ev = conn.s.feed(conn.p);
  REQUIRE(!ev.empty());
  CHECK(ev[0].kind == event_kind::data);
  CHECK(!conn.s.c.failed());
  CHECK_EQ(conn.s.counts.streams_refused, 1u);
}

TEST_CASE("h2 goaway: a second shutdown sends the final GOAWAY without waiting for the ACK") {
  ready r;
  r.p.get(1, "/", false);
  r.s.feed(r.p);
  r.s.c.shutdown();
  (void)r.s.out();
  r.s.c.shutdown(); // a peer that never acknowledges
  CHECK(r.s.c.going_away());
  auto f = r.s.out();
  const frame* g = find(f, frame_type::goaway);
  REQUIRE(g != nullptr);
  CHECK_EQ(g->u32(), 1u);
  CHECK(find(f, frame_type::ping) == nullptr);
  r.s.c.shutdown(); // after the final: nothing more
  CHECK(r.s.out().empty());
}

TEST_CASE("h2 goaway: a client's shutdown is one GOAWAY") {
  client cl(role::client);
  std::vector<std::byte> b(65536);
  (void)cl.c.write_control(b);
  cl.c.shutdown();
  CHECK(cl.c.going_away());
  const std::size_t n = cl.c.write_control(b);
  const auto f = parse_frames(std::span(b).first(n));
  const frame* g = find(f, frame_type::goaway);
  REQUIRE(g != nullptr);
  CHECK_EQ(g->u32(), 0u);
  CHECK(find(f, frame_type::ping) == nullptr);
}

TEST_CASE("h2 goaway: a client's streams above the server's last end as not processed") {
  client cl(role::client);
  std::vector<std::byte> b(65536);
  std::size_t n = cl.c.write_control(b);
  CHECK(std::string_view(reinterpret_cast<const char*>(b.data()), 24) == client_preface);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t a = 0, z = 0;
  n += *cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), a);
  n += *cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), z);
  CHECK_EQ(a, 1u);
  CHECK_EQ(z, 3u);
  peer sp;
  sp.settings();
  sp.goaway(1, error_code::no_error);
  auto& ev = cl.feed(sp.bytes);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::goaway);
  CHECK_EQ(ev[0].last_stream, 1u);
  CHECK(cl.c.find(1) != nullptr);
  CHECK(cl.c.find(3) == nullptr);
  CHECK(cl.c.peer_going_away());
  std::uint32_t id = 0;
  CHECK(cl.c.write_request({pseudo, {}, {}}, true, b, id).error() == send_error::refused);
}

TEST_CASE("h2 client: responses are validated (8.3.2, 8.1.1, 8.6)") {
  struct row {
    const char* name;
    std::vector<field> f;
    bool end;
    bool ok;
  };
  const row rows[] = {
      {"200", {{":status", "200"}}, true, true},
      {"no :status", {{"a", "b"}}, true, false},
      {"a two-digit :status", {{":status", "20"}}, true, false},
      {"101", {{":status", "101"}}, true, false},
      {"a request pseudo field", {{":status", "200"}, {":path", "/"}}, true, false},
      {"1xx with END_STREAM", {{":status", "103"}}, true, false},
      {"Content-Length with no content",
       {{":status", "200"}, {"content-length", "3"}},
       true,
       false},
      {"204 with Content-Length", {{":status", "204"}, {"content-length", "3"}}, true, true},
      {"304 with Content-Length", {{":status", "304"}, {"content-length", "3"}}, true, true},
      {"two :status", {{":status", "200"}, {":status", "200"}}, true, false},
      {":status after a regular field",
       {{":status", "200"}, {"a", "b"}, {":status", "204"}},
       true,
       false},
  };
  for (const auto& x : rows) {
    client cl(role::client);
    std::vector<std::byte> b(65536);
    std::size_t n = cl.c.write_control(b);
    const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
    std::uint32_t id = 0;
    n += *cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), id);
    peer sp;
    sp.settings();
    sp.headers(1, x.f, x.end);
    bool bad = false, good = false;
    for (const auto& e : cl.feed(sp.bytes)) {
      bad = bad || e.kind == event_kind::stream_error || e.kind == event_kind::connection_error;
      good = good || (e.kind == event_kind::headers && e.end_stream);
    }
    if (good != x.ok || bad == x.ok) {
      vtr::testing::write("  case: ");
      vtr::testing::write(x.name);
      vtr::testing::write("\n");
    }
    CHECK_EQ(good, x.ok);
    CHECK_EQ(bad, !x.ok);
  }
  {
    // An interim 103, then the final response; a HEAD response keeps its Content-Length.
    client cl(role::client);
    std::vector<std::byte> b(65536);
    std::size_t n = cl.c.write_control(b);
    const field head[] = {{":method", "HEAD"}, {":scheme", "http"}, {":path", "/"}};
    std::uint32_t id = 0;
    n += *cl.c.write_request({head, {}, {}}, true, std::span(b).subspan(n), id);
    peer sp;
    sp.settings();
    sp.headers(1, {{":status", "103"}, {"link", "</a>"}}, false);
    sp.headers(1, {{":status", "200"}, {"content-length", "100"}}, true);
    auto& ev = cl.feed(sp.bytes);
    REQUIRE(ev.size() == 2u);
    CHECK(ev[0].interim);
    CHECK_EQ(ev[1].status, 200);
    CHECK(ev[1].end_stream);
  }
  {
    // PUSH_PROMISE to a client that disabled push: PROTOCOL_ERROR.
    client cl(role::client);
    peer sp;
    sp.settings();
    sp.frame_of(0x5, flags::end_headers, 1, bytes({0, 0, 0, 2, 0x82}));
    bool fatal = false;
    for (const auto& e : cl.feed(sp.bytes))
      fatal =
          fatal || (e.kind == event_kind::connection_error && e.code == error_code::protocol_error);
    CHECK(fatal);
  }
}

TEST_CASE("h2 client: SETTINGS_MAX_CONCURRENT_STREAMS limits new streams") {
  client cl(role::client);
  std::vector<std::byte> b(65536);
  cl.c.write_control(b);
  peer sp;
  sp.settings({{setting_id::max_concurrent_streams, 1}});
  cl.feed(sp.bytes);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t id = 0;
  CHECK(cl.c.write_request({pseudo, {}, {}}, false, b, id).has_value());
  CHECK(cl.c.write_request({pseudo, {}, {}}, false, b, id).error() == send_error::refused);
  // Invalid fields are refused before anything is written.
  client c2(role::client);
  c2.c.write_control(b);
  const field bad[] = {{"x", "a\r\nb"}};
  CHECK(c2.c.write_request({pseudo, {}, bad}, true, b, id).error() == send_error::invalid_field);
  CHECK(c2.c.write_request({pseudo, {}, {}}, true, std::span(b).first(5), id).error() ==
        send_error::no_room);
}

TEST_CASE("h2 headers: what we send is validated as what we receive (8.2.1, 8.2.2)") {
  ready r;
  r.p.get(1, "/", false);
  r.s.feed(r.p);
  std::vector<std::byte> b(4096);
  const field st[] = {{":status", "200"}};
  const std::vector<std::vector<field>> bad = {{{"Upgrade", "h2c"}},
                                               {{"Connection", "close"}},
                                               {{"keep-alive", "1"}},
                                               {{"Transfer-Encoding", "x"}},
                                               {{"proxy-connection", "a"}},
                                               {{"TE", "gzip"}},
                                               {{"x", " lead"}},
                                               {{"x", "trail\t"}},
                                               {{"x", "a\nb"}},
                                               {{"bad name", "x"}}};
  for (const auto& f : bad)
    CHECK(r.s.c.write_headers(1, {st, {}, f}, true, b).error() == send_error::invalid_field);
  const field ok[] = {{"X-Mixed-Case", "inner space ok"}};
  CHECK(r.s.c.write_headers(1, {st, {}, ok}, true, b).has_value());
}

TEST_CASE("h2 goaway: a connection error after a graceful GOAWAY keeps its last stream") {
  ready r;
  r.p.get(1, "/", false);
  r.s.feed(r.p);
  r.s.c.shutdown();
  (void)r.s.out(); // the first GOAWAY, of 2^31-1
  r.s.c.shutdown();
  auto f = r.s.out();
  REQUIRE(find(f, frame_type::goaway) != nullptr);
  CHECK_EQ(find(f, frame_type::goaway)->u32(), 1u);
  r.p.get(3); // above the last: refused
  r.p.ping();
  r.p.frame_of(frame_type::ping, 0, 0, bytes({1})); // FRAME_SIZE_ERROR
  run(r.s, r.p);
  f = r.s.out();
  const frame* g = find(f, frame_type::goaway);
  REQUIRE(g != nullptr);
  CHECK(g->code() == error_code::frame_size_error);
  CHECK_EQ(g->u32(), 1u); // not 3 (6.8: never increased)
}

TEST_CASE("h2 headers: a block over the peer's frame size goes out as CONTINUATION frames") {
  client cl(role::client);
  server sv;
  std::vector<std::byte> b(1 << 17);
  std::size_t n = cl.c.write_control(b);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  const std::string big(15000, 'v');
  const field f[] = {{"x-1", big}, {"x-2", big}};
  std::uint32_t id = 0;
  auto w = cl.c.write_request({pseudo, {}, f}, true, std::span(b).subspan(n), id);
  REQUIRE(w.has_value());
  const auto frames = parse_frames(std::span(b).subspan(n, *w));
  REQUIRE(frames.size() == 2u);
  CHECK(frames[0].h.type == frame_type::headers);
  CHECK_EQ(frames[0].h.flags & flags::end_headers, 0);
  CHECK(frames[1].h.type == frame_type::continuation);
  CHECK_EQ(frames[1].h.flags, flags::end_headers);
  n += *w;
  config c = server::make(role::server);
  c.max_header_list_size = 65536;
  c.max_field_block = 65536;
  server s2(c);
  auto& ev = s2.feed(std::span(b).first(n));
  REQUIRE(ev.size() == 1u);
  CHECK(!ev[0].too_large);
  CHECK_EQ(s2.fields[0][1].size(), 5 + big.size());
  (void)sv;
}

TEST_CASE("h2 priority: the Priority field and PRIORITY_UPDATE order DATA (RFC 9218)") {
  ready r;
  r.p.headers(1, {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"priority", "u=5"}},
              true);
  r.p.get(3); // u=3
  r.p.headers(5, {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {"priority", "u=1"}},
              true);
  // Stream 7 is reprioritized before it opens (buffered, 7.1).
  r.p.priority_update(0, 7, "u=0");
  r.p.get(7);
  r.s.feed(r.p);
  std::vector<std::byte> b(65536);
  const field st[] = {{":status", "200"}};
  for (std::uint32_t id : {1u, 3u, 5u, 7u}) {
    REQUIRE(r.s.c.write_headers(id, {st, {}, {}}, false, b).has_value());
    r.s.c.set_pending(id, 10, true);
  }
  std::vector<std::uint32_t> order;
  const std::byte ten[10] = {};
  for (std::uint32_t id; (id = r.s.c.next_stream()) != 0;) {
    order.push_back(id);
    CHECK(r.s.c.write_data(id, ten, true, b).ended);
  }
  CHECK(order == std::vector<std::uint32_t>{7, 5, 3, 1});
}

TEST_CASE("h2 priority: incremental streams take turns; non-incremental go in ID order") {
  ready r;
  for (std::uint32_t id : {1u, 3u, 5u})
    r.p.headers(id,
                {{":method", "GET"},
                 {":scheme", "http"},
                 {":path", "/"},
                 {"priority", id == 5 ? "u=3" : "u=3, i"}},
                true);
  r.s.feed(r.p);
  std::vector<std::byte> b(65536);
  const field st[] = {{":status", "200"}};
  for (std::uint32_t id : {1u, 3u, 5u}) {
    REQUIRE(r.s.c.write_headers(id, {st, {}, {}}, false, b).has_value());
    r.s.c.set_pending(id, 3, true);
  }
  std::vector<std::uint32_t> order;
  const std::byte one[1] = {};
  for (int i = 0; i < 9; ++i) {
    const std::uint32_t id = r.s.c.next_stream();
    REQUIRE(id != 0);
    order.push_back(id);
    (void)r.s.c.write_data(id, one, r.s.c.find(id)->pending == 1, b);
  }
  CHECK_EQ(r.s.c.next_stream(), 0u);
  // The non-incremental stream 5 alternates with the round robin of 1 and 3.
  CHECK(order == std::vector<std::uint32_t>{5, 1, 5, 3, 5, 1, 3, 1, 3});
}

TEST_CASE("h2 config: valid refuses settings outside RFC 9113 6.5.2 and empty budgets") {
  const auto with = [](auto set) {
    config c;
    set(c);
    return c.valid();
  };
  CHECK(config{}.valid());
  CHECK(with([](config& c) { c.initial_window_size = max_window; }));
  CHECK(with([](config& c) { c.max_frame_size = max_max_frame_size; }));
  CHECK(with([](config& c) { c.connection_window = default_window; }));
  CHECK(with([](config& c) { c.max_continuations = 0; })); // one frame per block: strict
  CHECK(with([](config& c) { c.reset_budget = 0; }));
  CHECK(!with([](config& c) { c.initial_window_size = max_window + 1u; }));
  CHECK(!with([](config& c) { c.max_frame_size = min_max_frame_size - 1; }));
  CHECK(!with([](config& c) { c.max_frame_size = max_max_frame_size + 1; }));
  CHECK(!with([](config& c) { c.connection_window = default_window - 1; }));
  CHECK(!with([](config& c) { c.connection_window = max_window + 1u; }));
  CHECK(!with([](config& c) { c.max_header_list_size = 0; }));
  CHECK(with([](config& c) { c.max_concurrent_streams = 1; }));
  CHECK(!with([](config& c) { c.max_concurrent_streams = 0; }));
  CHECK(!with([](config& c) { c.control_frame_budget = 0; }));
  CHECK(!with([](config& c) { c.max_pending_pings = 0; }));
  CHECK(!with([](config& c) { c.max_pending_settings_acks = 0; }));
}

TEST_CASE("h2 config: a connection built with an invalid config is failed and writes nothing") {
  for (const role r : {role::server, role::client}) {
    config c = server::make(r);
    c.max_frame_size = 1000;
    server s(c);
    CHECK(s.c.failed());
    CHECK_EQ(s.counts.connection_errors, 1u);
    CHECK(!s.c.wants_control());
    CHECK(s.out().empty()); // no preface, SETTINGS or GOAWAY
    peer p;
    p.preface();
    p.settings();
    CHECK(s.feed(p).empty());
    CHECK(s.out().empty());
  }
}

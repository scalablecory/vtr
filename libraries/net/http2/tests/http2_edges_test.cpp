// Edge cases of the HTTP/2 connection core (RFC 9113) that other implementations' suites
// test (research/protocols/compliance/surveys/rfc9113.md): HEADERS too short for its
// prefixes, an unknown frame inside a field block, a zero-length Huffman value, RST_STREAM
// never answered with RST_STREAM and owed past its bound; and in the client role, a server's
// SETTINGS_ENABLE_PUSH, a response over CONTINUATION frames, HEADERS after a response ended,
// DATA after a 1xx, and frames read after the client's GOAWAY. A scripted peer (harness.hpp)
// drives each case, as in http2_connection_test.cpp.
#include "harness.hpp"

#include <vtr/testing/testing.hpp>

using namespace h2t;

namespace {

// The helpers below mirror http2_connection_test.cpp's: change both.
using server = endpoint<connection_storage<8>>;
using client = endpoint<connection_storage<8>>;

// A server (`srv`) past the preface and the SETTINGS exchange with its scripted client
// (`from`).
struct ready {
  explicit ready(config c = server::make(role::server)) : srv(c) {
    from.preface();
    from.settings();
    srv.feed(from);
    srv.out();
    from.settings_ack();
    srv.feed(from);
  }
  peer from;
  server srv;
};

// An error event: its kind (connection or stream), code and stream.
struct outcome {
  event_kind kind = event_kind::none;
  error_code code = error_code::no_error;
  std::uint32_t stream = 0;
};

// The last error event among `ev`.
outcome failure_of(const std::vector<event>& ev) {
  outcome o;
  for (const auto& e : ev)
    if (e.kind == event_kind::connection_error || e.kind == event_kind::stream_error)
      o = {e.kind, e.code, e.stream};
  return o;
}

// Feeds what `r`'s client built and returns the error event (connection or stream) it caused.
outcome run(ready& r) { return failure_of(r.srv.feed(r.from)); }

bool conn_error(const outcome& o, error_code c) {
  return o.kind == event_kind::connection_error && o.code == c;
}

std::vector<std::byte> bytes(std::initializer_list<int> v) {
  std::vector<std::byte> b;
  for (int x : v)
    b.push_back(static_cast<std::byte>(x));
  return b;
}

// A client that sent one GET (its stream 1), its body still to come unless `end`.
void ask(client& cl, bool end = true) {
  std::vector<std::byte> b(65536);
  std::size_t n = cl.c.write_control(b);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t id = 0;
  n += *cl.c.write_request({pseudo, {}, {}}, end, std::span(b).subspan(n), id);
  REQUIRE(id == 1u);
}

} // namespace

TEST_CASE("h2 client: SETTINGS_ENABLE_PUSH of 1 from a server is PROTOCOL_ERROR, 0 is not") {
  for (const std::uint32_t v : {0u, 1u}) {
    client cl(role::client);
    peer sp;
    sp.settings({{setting_id::enable_push, v}});
    const outcome o = failure_of(cl.feed(sp.bytes));
    CHECK_EQ(conn_error(o, error_code::protocol_error), v == 1);
    CHECK_EQ(cl.c.failed(), v == 1);
  }
}

TEST_CASE("h2 frames: a HEADERS frame too short for its pad length or priority fields is "
          "FRAME_SIZE_ERROR") {
  {
    ready r; // PADDED with no octet for the pad length
    r.from.frame_of(frame_type::headers, flags::end_headers | flags::padded, 1, {});
    CHECK(conn_error(run(r), error_code::frame_size_error));
  }
  {
    ready r; // PRIORITY with four of its five octets
    r.from.frame_of(0x1, flags::end_headers | flags::priority, 1, bytes({0, 0, 0, 0}));
    CHECK(conn_error(run(r), error_code::frame_size_error));
  }
  {
    ready r; // PADDED and PRIORITY: six octets needed, five given
    r.from.frame_of(0x1, flags::end_headers | flags::padded | flags::priority, 1,
                    bytes({0, 0, 0, 0, 0}));
    CHECK(conn_error(run(r), error_code::frame_size_error));
  }
  {
    ready r; // the twin: both prefixes whole (no padding, stream 0 at weight 16), the block
    r.from.frame_of(frame_type::headers,
                    flags::end_headers | flags::end_stream | flags::padded | flags::priority, 1,
                    bytes({0, 0, 0, 0, 0, 16, 0x82, 0x86, 0x84}));
    auto& ev = r.srv.feed(r.from);
    REQUIRE(ev.size() == 1u);
    CHECK(ev[0].kind == event_kind::headers);
  }
}

TEST_CASE("h2 continuation: a frame of an unknown type inside a field block is PROTOCOL_ERROR") {
  ready r;
  const std::vector<std::byte> blk =
      r.from.block({{":method", "GET"}, {":scheme", "http"}, {":path", "/"}, {":authority", "e"}});
  const std::size_t half = blk.size() / 2;
  r.from.frame_of(frame_type::headers, flags::end_stream, 1, std::span(blk).first(half));
  r.from.frame_of(0x20, 0, 1, bytes({1, 2}));
  r.from.frame_of(frame_type::continuation, flags::end_headers, 1, std::span(blk).subspan(half));
  CHECK(conn_error(run(r), error_code::protocol_error));
  ready ok; // its twin: the same frame outside a block is ignored
  ok.from.frame_of(0x20, 0, 1, bytes({1, 2}));
  ok.from.get(1);
  auto& ev = ok.srv.feed(ok.from);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::headers);
}

TEST_CASE("h2 client: a response whose field block spans CONTINUATION frames is received") {
  client cl(role::client);
  ask(cl);
  peer sp;
  sp.settings();
  const std::vector<std::byte> blk =
      sp.block({{":status", "200"}, {"x-long", std::string(300, 'v')}});
  const std::size_t third = blk.size() / 3;
  sp.frame_of(frame_type::headers, flags::end_stream, 1, std::span(blk).first(third));
  sp.frame_of(frame_type::continuation, 0, 1, std::span(blk).subspan(third, third));
  sp.frame_of(frame_type::continuation, flags::end_headers, 1, std::span(blk).subspan(2 * third));
  auto& ev = cl.feed(sp.bytes);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::headers);
  CHECK_EQ(ev[0].status, 200);
  CHECK(ev[0].end_stream);
  REQUIRE(cl.fields.size() == 1u && cl.fields[0].size() == 1u);
  CHECK_EQ(cl.fields[0][0], "x-long: " + std::string(300, 'v'));
}

TEST_CASE("h2 client: HEADERS on a stream whose response ended is STREAM_CLOSED") {
  client cl(role::client);
  ask(cl);
  peer sp;
  sp.settings();
  sp.headers(1, {{":status", "204"}}, true);
  CHECK(failure_of(cl.feed(sp.bytes)).kind == event_kind::none); // the twin: received
  sp.bytes.clear();
  sp.headers(1, {{":status", "200"}}, true);
  const outcome o = failure_of(cl.feed(sp.bytes));
  CHECK_EQ(o.code, error_code::stream_closed);
  CHECK(o.kind != event_kind::none);
}

TEST_CASE("h2 hpack: a zero-length Huffman-coded value decodes to an empty value") {
  // GET http / (static 2, 6, 4), then a literal without indexing: new name "a", its value
  // Huffman-coded (H set) and zero octets long.
  ready r;
  r.from.frame_of(0x1, flags::end_headers | flags::end_stream, 1,
                  bytes({0x82, 0x86, 0x84, 0x00, 1, 'a', 0x80}));
  auto& ev = r.srv.feed(r.from);
  REQUIRE(ev.size() == 1u);
  CHECK(ev[0].kind == event_kind::headers);
  REQUIRE(r.srv.fields.size() == 1u && r.srv.fields[0].size() == 1u);
  CHECK_EQ(r.srv.fields[0][0], std::string("a: "));
}

TEST_CASE("h2 client: DATA after a 1xx and before the final response is malformed") {
  client cl(role::client);
  ask(cl);
  peer sp;
  sp.settings();
  sp.headers(1, {{":status", "103"}}, false);
  sp.data(1, "x");
  const outcome o = failure_of(cl.feed(sp.bytes));
  CHECK_EQ(o.code, error_code::protocol_error);
  CHECK(o.kind != event_kind::none);
}

TEST_CASE("h2 frames: a RST_STREAM received is not answered with RST_STREAM") {
  const auto resets = [](const std::vector<frame>& out) {
    int n = 0;
    for (const frame& f : out)
      n += f.h.type == frame_type::rst_stream ? 1 : 0;
    return n;
  };
  ready r;
  r.from.get(1, "/", false);
  r.from.rst(1, error_code::cancel);
  r.from.get(3, "/", false);
  r.from.window_update(3, 0); // the twin: a stream error of ours sends one
  r.srv.feed(r.from);
  const auto out = r.srv.out();
  CHECK_EQ(resets(out), 1);
  for (const frame& f : out)
    if (f.h.type == frame_type::rst_stream)
      CHECK_EQ(f.h.stream, 3u);
}

TEST_CASE("h2 client: after its GOAWAY a client still reads the frames of its streams") {
  client cl(role::client);
  ask(cl);
  cl.c.shutdown();
  const auto sent = cl.out();
  REQUIRE(!sent.empty());
  CHECK(sent.back().h.type == frame_type::goaway);
  peer sp;
  sp.settings();
  sp.headers(1, {{":status", "200"}}, false);
  sp.data(1, "body", true);
  auto& ev = cl.feed(sp.bytes);
  REQUIRE(ev.size() == 2u);
  CHECK(ev[0].kind == event_kind::headers);
  CHECK(ev[1].kind == event_kind::data);
  CHECK(ev[1].end_stream);
  CHECK(!cl.c.failed());
}

TEST_CASE("h2 abuse: RST_STREAM frames owed past their bound end the connection") {
  for (const int n : {16, 17}) {
    ready r;
    for (int i = 0; i < n; ++i) {
      const auto id = static_cast<std::uint32_t>(2 * i + 1);
      r.from.get(id, "/", false);
      r.from.window_update(id, 0); // a stream error each, its RST_STREAM owed: none written
    }
    const outcome o = run(r);
    CHECK_EQ(conn_error(o, error_code::enhance_your_calm), n == 17);
    CHECK_EQ(r.srv.counts.reset_floods, n == 17 ? 1u : 0u);
  }
}

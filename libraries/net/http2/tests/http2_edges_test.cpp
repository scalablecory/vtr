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
using server = endpoint;
using client = endpoint;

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

namespace vtr::http2 {
// connection.hpp's friend: starts a client's stream IDs near their end.
struct connection_test_access {
  static void next_stream(connection& c, std::uint32_t id) { c.next_local_stream_ = id; }
};
} // namespace vtr::http2

TEST_CASE("h2 client: out of stream IDs, a client opens no more streams on the connection") {
  // RFC 9113 5.1.1: 2^31-3 and 2^31-1 open, and the server takes both; nothing after.
  client cl(role::client);
  vtr::http2::connection_test_access::next_stream(cl.c, max_stream_id - 2);
  std::vector<std::byte> b(65536);
  std::size_t n = cl.c.write_control(b);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t id = 0;
  for (const std::uint32_t want : {max_stream_id - 2, max_stream_id}) {
    const auto w = cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), id);
    REQUIRE(w.has_value());
    CHECK_EQ(id, want);
    n += *w;
  }
  const auto past = cl.c.write_request({pseudo, {}, {}}, true, std::span(b).subspan(n), id);
  REQUIRE(!past.has_value());
  CHECK(past.error() == send_error::refused);
  CHECK(!cl.c.failed());
  server srv(server::make(role::server));
  const auto& ev = srv.feed(std::span<const std::byte>(b).first(n));
  CHECK(failure_of(ev).kind == event_kind::none);
  REQUIRE(srv.heads.size() == 2u);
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
  // Reading stops at resets_owed_bound owed; an endpoint that reads on without writing them
  // fails at one more than resets_before_ping.
  constexpr int most = static_cast<int>(resets_before_ping);
  for (const int n : {most, most + 1}) {
    ready r;
    for (int i = 0; i < n; ++i) {
      const auto id = static_cast<std::uint32_t>(2 * i + 1);
      r.from.get(id, "/", false);
      r.from.window_update(id, 0); // a stream error each, its RST_STREAM owed: none written
    }
    const outcome o = run(r);
    CHECK_EQ(conn_error(o, error_code::enhance_your_calm), n == most + 1);
    CHECK_EQ(r.srv.counts.reset_floods, n == most + 1 ? 1u : 0u);
    CHECK(r.srv.control_stops > 0u); // receive() stopped for them first
  }
}

TEST_CASE("h2 abuse: receive stops before the frame past an owed answer's bound, once") {
  // Each bound in turn: at it, receive() stops before the next frame (control_due) and
  // takes nothing; written, the frame is taken; not written, the next call takes it.
  for (const int kind : {0, 1, 2}) {
    for (const bool write : {false, true}) {
      config k = server::make(role::server);
      ready r(k);
      const int bound = kind == 0   ? static_cast<int>(k.max_pending_pings)
                        : kind == 1 ? static_cast<int>(k.max_pending_settings_acks)
                                    : static_cast<int>(resets_owed_bound);
      for (int i = 0; i < bound; ++i) {
        const auto id = static_cast<std::uint32_t>(2 * i + 1);
        if (kind == 0)
          r.from.ping(static_cast<std::uint8_t>(i));
        else if (kind == 1)
          r.from.settings();
        else
          r.from.priority(id, 0, 4); // a stream error (FRAME_SIZE_ERROR): a reset owed
      }
      r.from.ping(0xee); // the frame after the bound
      std::vector<std::byte> in = r.from.bytes;
      r.from.bytes.clear();
      receive_result got;
      for (int i = 0; i < 2 * bound + 2; ++i) {
        got = r.srv.c.receive(in);
        in.erase(in.begin(), in.begin() + static_cast<std::ptrdiff_t>(got.consumed));
        if (got.control_due || (got.ev.kind == event_kind::none && got.consumed == 0))
          break;
      }
      REQUIRE(got.control_due);
      CHECK(got.ev.kind == event_kind::none);
      CHECK(r.srv.c.control_due());
      CHECK_EQ(in.size(), 17u); // the PING after the bound is still there
      if (write)
        r.srv.out();
      const receive_result next = r.srv.c.receive(in);
      CHECK(!next.control_due);
      CHECK_EQ(next.consumed, 17u);
      CHECK_EQ(r.srv.c.failed(), !write && kind == 0); // only a PING past its bound fails
    }
  }
}

TEST_CASE("h2 hpack: a peer that fills a header_table_size past 4096, the size it was offered, "
          "is decoded") {
  config k = server::make(role::server);
  k.header_table_size = 8192; // the decoder's table grows to it
  ready r(k);
  REQUIRE(!r.srv.c.failed());
  // The client's encoder, over a table as large as the server offered.
  static char bytes_8k[8192];
  static hpack::dynamic_table::slot slots_8k[256];
  hpack::dynamic_table table(bytes_8k, slots_8k, 4096);
  hpack::encoder enc(&table);
  enc.set_peer_max(8192); // the server's SETTINGS_HEADER_TABLE_SIZE, acknowledged
  const std::string a(2000, 'a'), b(2000, 'b'), c(2000, 'c');
  const field fs[] = {{":method", "GET"}, {":scheme", "http"}, {":authority", "e"}, {":path", "/"},
                      {"x-a", a},         {"x-b", b},          {"x-c", c}};
  for (std::uint32_t stream : {1u, 3u}) {
    std::vector<std::byte> blk(hpack::encoder::max_begin_size + 7 * 2100);
    std::size_t n = enc.begin_block(blk.data());
    for (const field& f : fs)
      n += enc.encode(blk.data() + n, f.name, f.value,
                      f.name[0] == ':' ? hpack::indexing::without : hpack::indexing::incremental);
    blk.resize(n);
    r.from.frame_of(frame_type::headers,
                    static_cast<std::uint8_t>(flags::end_headers | flags::end_stream), stream,
                    std::span<const std::byte>(blk));
  }
  REQUIRE(table.size() > 4096); // the second block refers to entries past 4096 octets
  const outcome o = run(r);
  CHECK(!conn_error(o, error_code::compression_error)); // a desynchronized table
  CHECK(!r.srv.c.failed());
  CHECK_EQ(r.srv.counts.connection_errors, 0u);
  REQUIRE(r.srv.fields.size() == 2u);
  CHECK_EQ(r.srv.fields[1].size(), 3u);
}

TEST_CASE("h2 hpack: before our smaller header_table_size is acknowledged, a peer filling the "
          "initial 4096 octets is decoded") {
  config k = server::make(role::server);
  k.header_table_size = 1024; // offered, but the peer may use 4096 until it applies it
  server srv(k);
  peer from;
  from.preface();
  from.settings();
  srv.feed(from);
  srv.out(); // our SETTINGS, not acknowledged
  static char bytes_4k[4096];
  static hpack::dynamic_table::slot slots_4k[128];
  hpack::dynamic_table table(bytes_4k, slots_4k, 4096);
  hpack::encoder enc(&table); // the initial size, RFC 7541 4.2
  const std::string a(1500, 'a'), b(1500, 'b');
  const field fs[] = {{":method", "GET"}, {":scheme", "http"}, {":authority", "e"},
                      {":path", "/"},     {"x-a", a},          {"x-b", b}};
  for (std::uint32_t stream : {1u, 3u}) {
    std::vector<std::byte> blk(hpack::encoder::max_begin_size + 6 * 1600);
    std::size_t n = enc.begin_block(blk.data());
    for (const field& f : fs)
      n += enc.encode(blk.data() + n, f.name, f.value,
                      f.name[0] == ':' ? hpack::indexing::without : hpack::indexing::incremental);
    blk.resize(n);
    from.frame_of(frame_type::headers,
                  static_cast<std::uint8_t>(flags::end_headers | flags::end_stream), stream,
                  std::span<const std::byte>(blk));
  }
  REQUIRE(table.size() > 1024); // each entry is past what we offered
  const outcome o = failure_of(srv.feed(from));
  CHECK(!conn_error(o, error_code::compression_error));
  CHECK(!srv.c.failed());
  REQUIRE(srv.fields.size() == 2u);
  CHECK_EQ(srv.fields[1].size(), 2u);
}

TEST_CASE("h2 client: it opens a hundred streams before the server's SETTINGS, and more when they "
          "name no limit") {
  config cfg = client::make(role::client);
  cfg.max_concurrent_streams = no_limit;
  client cl(cfg);
  std::vector<std::byte> b(65536);
  cl.c.write_control(b);
  const field pseudo[] = {{":method", "GET"}, {":scheme", "http"}, {":path", "/"}};
  std::uint32_t id = 0;
  for (std::uint32_t k = 0; k < 100; ++k)
    REQUIRE(cl.c.write_request({pseudo, {}, {}}, false, b, id).has_value());
  const auto over = cl.c.write_request({pseudo, {}, {}}, false, b, id);
  REQUIRE(!over);
  CHECK(over.error() == send_error::refused);
  peer unlimited;
  unlimited.settings();
  cl.feed(unlimited.bytes);
  CHECK(cl.c.write_request({pseudo, {}, {}}, false, b, id).has_value());
}

TEST_CASE("h2 streams: DATA in flight on each of 40 open streams the server reset at once is "
          "ignored (RFC 9113 5.1), the connection kept") {
  config forty = server::make(role::server);
  forty.max_concurrent_streams = 40;
  server srv(forty);
  peer from;
  from.preface();
  from.settings();
  srv.feed(from);
  srv.out();
  from.settings_ack();
  for (std::uint32_t i = 0; i < 40; ++i)
    from.get(1 + 2 * i, "/u", false); // each with a body still to come
  REQUIRE(srv.feed(from).size() == 40u);
  // The server answers each early and stops its body (RST_STREAM NO_ERROR, 8.1).
  for (std::uint32_t i = 0; i < 40; ++i) {
    srv.c.reset(1 + 2 * i, error_code::no_error);
    srv.out(); // written at once: no more than the core's bound of owed resets
  }
  REQUIRE(!srv.c.failed());
  from.data(1, "in flight", true); // sent before the client saw the reset
  srv.feed(from);
  CHECK(!srv.c.failed());
  CHECK_EQ(srv.counts.ignored_frames, 1u);
}

namespace {
// `count` streams from `next` on, each opened with a body to come and reset NO_ERROR, eight at a
// time (the limit), every RST_STREAM written. What was written beside them.
std::vector<frame> resets(ready& r, std::uint32_t& next, std::uint32_t count) {
  std::vector<frame> others;
  while (count != 0) {
    const std::uint32_t round = std::min<std::uint32_t>(8, count);
    for (std::uint32_t i = 0; i < round; ++i)
      r.from.get(next + 2 * i, "/u", false);
    REQUIRE(r.srv.feed(r.from).size() == round);
    for (std::uint32_t i = 0; i < round; ++i)
      r.srv.c.reset(next + 2 * i, error_code::no_error);
    for (frame& f : r.srv.out())
      if (f.h.type != frame_type::rst_stream)
        others.push_back(std::move(f));
    next += 2 * round;
    count -= round;
  }
  return others;
}
// What DATA on the long-gone `stream` does.
bool is_forgotten(ready& r, std::uint32_t stream) {
  const std::uint64_t before = r.srv.counts.ignored_frames;
  r.from.data(stream, "late", true);
  const bool closed = conn_error(run(r), error_code::stream_closed);
  CHECK_EQ(r.srv.counts.ignored_frames, before + (closed ? 0u : 1u));
  return closed;
}
} // namespace

TEST_CASE("h2 streams: past resets_kept + resets_before_ping streams that we reset the peer is "
          "asked, and at its answer all but the newest resets_kept are forgotten") {
  for (const bool newest_gone : {false, true}) {
    ready r;
    std::uint32_t next = 1;
    CHECK(resets(r, next, resets_kept + resets_before_ping).empty());
    const std::vector<frame> asked = resets(r, next, 1);
    REQUIRE(asked.size() == 1u);
    CHECK(asked[0].h.type == frame_type::ping);
    CHECK_EQ(asked[0].h.flags & flags::ack, 0);
    CHECK(!is_forgotten(r, 1));        // whoever has not answered may have sent it before
    CHECK(resets(r, next, 7).empty()); // after the question: these are not meant by it
    r.from.ping(9, true);              // not ours
    (void)r.srv.feed(r.from);
    CHECK(!is_forgotten(r, 1));
    r.from.frame_of(frame_type::ping, flags::ack, 0, asked[0].payload);
    (void)r.srv.feed(r.from);
    CHECK(r.srv.out().empty()); // and isn't asked again for those that stay
    // Those that it was asked about, but for what resets_kept keeps with the 7 after them.
    const std::uint32_t gone = resets_before_ping + 1 + 7;
    CHECK_EQ(is_forgotten(r, 1 + 2 * (newest_gone ? gone - 1 : gone)), newest_gone);
  }
  // More than resets_kept after the question: the answer says nothing of them.
  ready r;
  std::uint32_t next = 1;
  const std::vector<frame> asked = resets(r, next, resets_kept + resets_before_ping + 1);
  REQUIRE(asked.size() == 1u);
  const std::uint32_t after = next;
  CHECK(resets(r, next, resets_kept + 1).empty());
  r.from.frame_of(frame_type::ping, flags::ack, 0, asked[0].payload);
  (void)r.srv.feed(r.from);
  CHECK(!is_forgotten(r, after));
}

TEST_CASE("h2 streams: of a peer that does not answer that question, a reset stream is remembered "
          "for max_concurrent_streams + resets_kept + resets_before_ping later ones") {
  constexpr std::uint32_t most = 8 + resets_kept + resets_before_ping;
  for (const std::uint32_t later : {most - 1, most}) {
    ready r;
    std::uint32_t next = 1;
    (void)resets(r, next, later + 1);
    REQUIRE(!r.srv.c.failed());
    CHECK_EQ(is_forgotten(r, 1), later == most);
  }
}

TEST_CASE("h2 requests: Host and :authority are compared after RFC 3986 6.2's normalization, "
          "and an http or https :path is path-absolute or *") {
  struct row {
    const char* scheme;
    const char* authority;
    const char* host; // "" for none
    const char* path;
    bool accepted;
  };
  const row rows[] = {
      {"https", "a.example", "A.Example", "/", true},      // the host in any case
      {"https", "a.example", "a.example:443", "/", true},  // the default port
      {"https", "a.example:", "a.example", "/", true},     // an empty port
      {"https", "a.example:0443", "a.example", "/", true}, // leading zeros
      {"https", "a.example", "%61.example", "/", true},    // an unreserved octet encoded
      {"https", "a%2Cb", "a%2cb", "/", true},              // hex digits in either case
      {"https", "[2001:db8::1]", "[2001:DB8::1]:443", "/", true},
      {"http", "a.example:80", "a.example", "/", true},
      {"https", "a.example", "b.example", "/", false},    // another host
      {"https", "a.example", "a.example:80", "/", false}, // http's port, not https's
      {"http", "a.example", "a.example:443", "/", false},
      {"https", "a.example:8443", "a.example", "/", false}, // another port
      {"https", "a,b", "a%2Cb", "/", false},                // a reserved octet encoded
      {"https", "[2001:db8::1]", "[2001:db8::2]", "/", false},
      {"x", "U@h", "u@h", "/", false}, // userinfo keeps its case
      {"x", "u@h", "h", "/", false},
      {"x", "@h", "h", "/", false},                        // an empty userinfo is one
      {"https", "a.example", "a.example.org", "/", false}, // a longer host
      {"https", "a.example", "", "x", false},              // not path-absolute
      {"http", "a.example", "", "?q", false},
      {"https", "a.example", "", "//x", true}, // an empty first segment
      {"x", "a.example", "", "x", true},       // another scheme's path
  };
  for (const row& w : rows) {
    ready r;
    std::vector<field> f = {
        {":method", "GET"}, {":scheme", w.scheme}, {":path", w.path}, {":authority", w.authority}};
    if (*w.host != '\0')
      f.push_back({"host", w.host});
    r.from.headers(1, std::span<const field>(f));
    const outcome o = run(r);
    CHECK_EQ(o.kind == event_kind::none, w.accepted);
    CHECK_EQ(r.srv.heads.size(), w.accepted ? 1u : 0u);
    if (!w.accepted)
      CHECK(o.kind == event_kind::stream_error && o.code == error_code::protocol_error);
  }
}

TEST_CASE("h2 input: hold_new_streams stops before a HEADERS that opens a stream, and before "
          "nothing else") {
  ready r;
  r.from.headers(1, {{":method", "POST"}, {":scheme", "http"}, {":path", "/"}}, false);
  r.srv.feed(r.from);
  r.srv.c.hold_new_streams(true);
  r.from.ping();
  r.from.data(1, "abc");
  r.from.headers(1, {{"x-sum", "1"}}); // trailers
  r.from.get(3);
  r.from.ping();
  const auto& before = r.srv.feed(r.from);
  REQUIRE(before.size() == 2u); // DATA and the trailers
  CHECK(before[1].trailers);
  CHECK_EQ(r.srv.counts.streams_opened, 1u);
  const receive_result held = r.srv.c.receive(r.srv.in);
  CHECK(held.stream_held);
  CHECK_EQ(held.consumed, 0u);
  r.srv.c.hold_new_streams(false);
  const auto& after = r.srv.feed(r.from);
  REQUIRE(after.size() == 1u);
  CHECK_EQ(after[0].stream, 3u);
  CHECK(r.srv.in.empty());
}

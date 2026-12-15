// Frames longer than the caller's input (connection.hpp, "Input": receive's in_full): a
// caller whose buffer is smaller than SETTINGS_MAX_FRAME_SIZE + 9 still takes every frame,
// each type as the header comment says, with the same checks a whole frame gets. The
// endpoint's `buffer` (harness.hpp) plays such a caller.
#include "harness.hpp"

#include <string>
#include <vtr/testing/testing.hpp>

using namespace h2t;

namespace {

using server = endpoint<connection_storage<8>>;

// A server past the preface and the SETTINGS exchange, whose input buffer holds `buffer`
// octets.
struct ready {
  explicit ready(std::size_t buffer) {
    client.preface();
    client.settings();
    srv.feed(client);
    srv.out();
    client.settings_ack();
    srv.feed(client);
    srv.buffer = buffer;
  }
  peer client;
  server srv;
};

void post(peer& p, std::uint32_t stream, std::string_view length = {}) {
  if (length.empty())
    p.headers(stream,
              {{":method", "POST"}, {":scheme", "http"}, {":authority", "a"}, {":path", "/"}},
              false);
  else
    p.headers(stream,
              {{":method", "POST"},
               {":scheme", "http"},
               {":authority", "a"},
               {":path", "/"},
               {"content-length", length}},
              false);
}

std::vector<std::byte> text(std::string_view s) {
  const auto b = std::as_bytes(std::span(s.data(), s.size()));
  return {b.begin(), b.end()};
}

std::string joined(const server& s) {
  std::string out;
  for (const auto& d : s.data)
    out += d;
  return out;
}

std::size_t count(const std::vector<event>& events, event_kind kind) {
  std::size_t n = 0;
  for (const auto& e : events)
    n += e.kind == kind ? 1 : 0;
  return n;
}

} // namespace

TEST_CASE("h2 pieces: a DATA frame longer than the input comes as data events, END_STREAM on "
          "the last") {
  ready r(100);
  post(r.client, 1);
  r.srv.feed(r.client);
  const std::string body(1000, 'x');
  r.client.data(1, body, true);
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  REQUIRE(events.size() >= 10u);
  for (std::size_t i = 0; i + 1 < events.size(); ++i) {
    CHECK(events[i].kind == event_kind::data);
    CHECK(!events[i].end_stream);
  }
  CHECK(events.back().end_stream);
  CHECK_EQ(joined(r.srv), body);
  CHECK(r.srv.c.find(1)->state == stream_state::half_closed_remote);
  CHECK_EQ(r.srv.counts.frames_received, 4u); // two SETTINGS, the HEADERS and the one DATA
}

TEST_CASE("h2 pieces: a padded DATA frame's padding is dropped and its windows charged once") {
  ready r(64);
  post(r.client, 1);
  r.srv.feed(r.client);
  std::vector<std::byte> payload{std::byte{100}}; // 100 octets of padding
  const auto body = text(std::string(300, 'y'));
  payload.insert(payload.end(), body.begin(), body.end());
  payload.resize(payload.size() + 100, std::byte{0});
  const std::int64_t window = r.srv.c.find(1)->recv_window;
  r.client.frame_of(frame_type::data, flags::padded | flags::end_stream, 1, payload);
  r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  CHECK_EQ(joined(r.srv), std::string(300, 'y'));
  CHECK_EQ(window - r.srv.c.find(1)->recv_window, 401); // the whole frame, padding included
  CHECK(r.srv.c.find(1)->state == stream_state::half_closed_remote);
}

TEST_CASE("h2 pieces: padding as long as a DATA frame's payload is a PROTOCOL_ERROR") {
  ready r(64);
  post(r.client, 1);
  r.srv.feed(r.client);
  std::vector<std::byte> payload(200, std::byte{0});
  payload[0] = std::byte{199}; // the pad length and 199 octets: no room for data, nor itself
  r.client.frame_of(frame_type::data, flags::padded, 1, payload);
  const auto& events = r.srv.feed(r.client);
  REQUIRE(!events.empty());
  CHECK(events.back().kind == event_kind::connection_error);
  CHECK(events.back().code == error_code::protocol_error);
}

TEST_CASE("h2 pieces: a DATA frame past Content-Length is refused at its start, the rest "
          "dropped, and the next frame taken") {
  ready r(64);
  post(r.client, 1, "10");
  r.srv.feed(r.client);
  r.client.data(1, std::string(500, 'z'), true);
  r.client.get(3);
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  REQUIRE(events.size() == 2u);
  CHECK(events[0].kind == event_kind::stream_error);
  CHECK_EQ(events[0].stream, 1u);
  CHECK(events[0].code == error_code::protocol_error);
  CHECK(events[1].kind == event_kind::headers);
  CHECK_EQ(events[1].stream, 3u);
  CHECK(r.srv.data.empty());
}

TEST_CASE("h2 pieces: a stream the caller resets mid-frame gets no more of it") {
  ready r(64);
  post(r.client, 1);
  r.srv.feed(r.client);
  r.client.data(1, std::string(600, 'w'), false);
  // Feed only part of the frame: what fits the buffer and a little more.
  std::vector<std::byte> all = r.client.bytes;
  r.client.bytes.clear();
  r.srv.feed(std::span(all).first(150));
  CHECK(!r.srv.data.empty());
  r.srv.c.reset(1, error_code::cancel);
  const std::size_t before = r.srv.data.size();
  r.srv.feed(std::span(all).subspan(150));
  CHECK_EQ(r.srv.data.size(), before);
  CHECK(!r.srv.c.failed());
  CHECK_EQ(count(r.srv.events, event_kind::data), 0u);
}

TEST_CASE("h2 pieces: what a reset stream's frame still brings goes back to the connection "
          "window") {
  config cfg = server::make(role::server);
  cfg.connection_window = default_window; // a WINDOW_UPDATE once half of it is returned
  server srv(cfg);
  peer client;
  client.preface();
  client.settings();
  srv.feed(client);
  srv.out();
  srv.buffer = 64;
  std::size_t delivered = 0;
  for (const std::uint32_t id : {1u, 3u, 5u}) {
    post(client, id);
    srv.feed(client);
    client.data(id, std::string(16384, 'r'), false);
    std::vector<std::byte> all = client.bytes;
    client.bytes.clear();
    srv.data.clear();
    srv.feed(std::span(all).first(150));
    for (const auto& piece : srv.data)
      delivered += piece.size(); // the caller never consumes these
    srv.c.reset(id, error_code::cancel);
    srv.feed(std::span(all).subspan(150));
  }
  const auto out = srv.out();
  const frame* update = nullptr;
  for (const auto& f : out)
    if (f.h.type == frame_type::window_update && f.h.stream == 0)
      update = &f;
  REQUIRE(update != nullptr);
  CHECK_EQ(update->u32(), 3 * 16384 - delivered);
}

TEST_CASE("h2 pieces: a HEADERS frame longer than the input, padded and prioritized, is one "
          "headers event") {
  ready r(64);
  const std::string value(400, 'v');
  const auto block = r.client.block(
      {{":method", "GET"}, {":scheme", "http"}, {":authority", "a"}, {":path", "/"}, {"x", value}});
  std::vector<std::byte> payload{std::byte{20}, std::byte{0}, std::byte{0},
                                 std::byte{0},  std::byte{0}, std::byte{16}};
  payload.insert(payload.end(), block.begin(), block.end());
  payload.resize(payload.size() + 20, std::byte{0});
  r.client.frame_of(frame_type::headers,
                    flags::end_headers | flags::end_stream | flags::padded | flags::priority, 1,
                    payload);
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  REQUIRE(events.size() == 1u);
  CHECK(events[0].kind == event_kind::headers);
  REQUIRE(r.srv.fields.size() == 1u);
  REQUIRE(r.srv.fields[0].size() == 1u);
  CHECK_EQ(r.srv.fields[0][0], "x: " + value);
}

TEST_CASE("h2 pieces: a field block over HEADERS and a CONTINUATION, each longer than the "
          "input, is one headers event") {
  ready r(64);
  const std::string value(500, 'c');
  const auto block = r.client.block(
      {{":method", "GET"}, {":scheme", "http"}, {":authority", "a"}, {":path", "/"}, {"y", value}});
  const std::size_t half = block.size() / 2;
  r.client.frame_of(frame_type::headers, flags::end_stream, 1, std::span(block).first(half));
  r.client.frame_of(frame_type::continuation, flags::end_headers, 1,
                    std::span(block).subspan(half));
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  REQUIRE(events.size() == 1u);
  REQUIRE(r.srv.fields.size() == 1u);
  CHECK_EQ(r.srv.fields[0][0], "y: " + value);
}

TEST_CASE("h2 pieces: a field block over the block storage is a COMPRESSION_ERROR at its "
          "header") {
  endpoint<connection_storage<8, 4096, 0, 1024>> small; // a block of 1024 octets
  peer client;
  client.preface();
  client.settings();
  small.feed(client);
  small.buffer = 64;
  client.frame_of(frame_type::headers, flags::end_headers, 1,
                  std::vector<std::byte>(1025, std::byte{0}));
  small.feed(client);
  CHECK(small.c.failed());
  CHECK_EQ(small.counts.oversized_blocks, 1u);
  CHECK_EQ(small.counts.frames_received, 2u); // refused at its header, before its payload
}

TEST_CASE("h2 pieces: a SETTINGS frame longer than the input is applied whole, one "
          "acknowledgement owed") {
  ready r(64);
  std::vector<setting> many;
  for (int i = 0; i < 30; ++i)
    many.push_back({setting_id::header_table_size, 4096});
  many.push_back({setting_id::initial_window_size, 1000});
  std::vector<std::byte> payload;
  for (auto x : many) {
    payload.push_back(static_cast<std::byte>(static_cast<std::uint16_t>(x.id) >> 8));
    payload.push_back(static_cast<std::byte>(static_cast<std::uint16_t>(x.id)));
    std::byte v[4];
    write_u32(v, x.value);
    payload.insert(payload.end(), v, v + 4);
  }
  r.client.frame_of(frame_type::settings, 0, 0, payload);
  post(r.client, 1); // a stream opened after it takes the new window
  r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  CHECK_EQ(r.srv.c.send_window(1), 1000);
  const auto out = r.srv.out();
  std::size_t acks = 0;
  for (const auto& f : out)
    acks += f.h.type == frame_type::settings && f.h.flags == flags::ack ? 1 : 0;
  CHECK_EQ(acks, 1u);
}

TEST_CASE("h2 pieces: a SETTINGS frame whose length is not entries, or an acknowledgement with "
          "a payload, is a FRAME_SIZE_ERROR") {
  {
    ready r(64);
    r.client.frame_of(frame_type::settings, 0, 0, std::vector<std::byte>(100, std::byte{0}));
    r.srv.feed(r.client);
    REQUIRE(r.srv.c.failed());
    CHECK(r.srv.events.back().code == error_code::frame_size_error);
  }
  {
    ready r(64);
    r.client.frame_of(frame_type::settings, flags::ack, 0,
                      std::vector<std::byte>(102, std::byte{0}));
    r.srv.feed(r.client);
    REQUIRE(r.srv.c.failed());
    CHECK(r.srv.events.back().code == error_code::frame_size_error);
  }
}

TEST_CASE("h2 pieces: a long frame out of order is a PROTOCOL_ERROR at its header") {
  ready r(64);
  r.client.frame_of(frame_type::headers, 0, 1, r.client.block({{":method", "GET"}})); // open block
  r.client.frame_of(0x21, 0, 0, std::vector<std::byte>(300, std::byte{0})); // ignored elsewhere
  r.srv.feed(r.client);
  REQUIRE(r.srv.c.failed());
  CHECK(r.srv.events.back().code == error_code::protocol_error);
}

TEST_CASE("h2 pieces: long frames of an unknown type spend the control frame budget") {
  config cfg = server::make(role::server);
  cfg.control_frame_budget = 2;
  server srv(cfg);
  peer client;
  client.preface();
  client.settings();
  srv.feed(client);
  srv.buffer = 64;
  for (int i = 0; i < 3; ++i)
    client.frame_of(0x21, 0, 0, std::vector<std::byte>(300, std::byte{7}));
  srv.feed(client);
  REQUIRE(srv.c.failed());
  CHECK(srv.events.back().code == error_code::enhance_your_calm);
  CHECK_EQ(srv.counts.control_floods, 1u);
}

TEST_CASE("h2 pieces: GOAWAY's long debug data and an unknown type's payload are dropped") {
  ready r(64);
  r.client.frame_of(0x21, 0, 0, std::vector<std::byte>(300, std::byte{7}));
  std::vector<std::byte> goaway(8 + 300, std::byte{'d'});
  write_u32(goaway.data(), 0);
  write_u32(goaway.data() + 4, 0);
  r.client.frame_of(frame_type::goaway, 0, 0, goaway);
  r.client.ping();
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  CHECK_EQ(count(events, event_kind::goaway), 1u);
  CHECK(r.srv.c.peer_going_away());
  CHECK(has(r.srv.out(), frame_type::ping)); // the PING after them was answered
}

TEST_CASE("h2 pieces: a long PING, RST_STREAM or WINDOW_UPDATE is a FRAME_SIZE_ERROR, a long "
          "PRIORITY a stream error") {
  for (const auto type : {frame_type::ping, frame_type::rst_stream, frame_type::window_update}) {
    ready r(64);
    r.client.frame_of(type, 0, type == frame_type::ping ? 0u : 1u,
                      std::vector<std::byte>(100, std::byte{0}));
    r.srv.feed(r.client);
    REQUIRE(r.srv.c.failed());
    CHECK(r.srv.events.back().code == error_code::frame_size_error);
  }
  ready r(64);
  r.client.frame_of(frame_type::priority, 0, 3, std::vector<std::byte>(100, std::byte{0}));
  r.client.get(1);
  const auto& events = r.srv.feed(r.client);
  CHECK(!r.srv.c.failed());
  REQUIRE(events.size() == 2u);
  CHECK(events[0].kind == event_kind::stream_error);
  CHECK(events[0].code == error_code::frame_size_error);
  CHECK(events[1].kind == event_kind::headers);
}

TEST_CASE("h2 pieces: a PRIORITY_UPDATE too long to hold is ignored once its stream is checked") {
  {
    ready r(64);
    r.client.get(1, "/", false);
    r.client.priority_update(0, 1, "u=1" + std::string(200, ' '));
    r.client.ping();
    r.srv.feed(r.client);
    CHECK(!r.srv.c.failed());
    CHECK_EQ(r.srv.c.find(1)->prio.urgency, 3); // the default: the update was not applied
    CHECK(has(r.srv.out(), frame_type::ping));  // the frame after it was taken whole
  }
  {
    ready r(64);
    r.client.priority_update(0, 0, std::string(200, ' '));
    r.srv.feed(r.client);
    REQUIRE(r.srv.c.failed());
    CHECK(r.srv.events.back().code == error_code::protocol_error);
  }
}

TEST_CASE("h2 pieces: a frame that fits the input is taken whole, and without in_full a long "
          "one is waited for") {
  {
    ready r(256);
    post(r.client, 1);
    r.client.data(1, std::string(200, 'a'), true);
    const auto& events = r.srv.feed(r.client);
    REQUIRE(events.size() == 2u);
    CHECK(events[1].end_stream);
    CHECK_EQ(r.srv.data.size(), 1u);
  }
  {
    ready r(0); // the whole input seen, never full
    post(r.client, 1);
    r.srv.feed(r.client);
    r.client.data(1, std::string(200, 'a'), true);
    std::vector<std::byte> all = r.client.bytes;
    r.client.bytes.clear();
    CHECK(r.srv.feed(std::span(all).first(100)).empty());
    CHECK(r.srv.data.empty());
    r.srv.feed(std::span(all).subspan(100));
    CHECK_EQ(r.srv.data.size(), 1u);
  }
}

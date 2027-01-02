// Stream and flow-control bookkeeping against a peer's frames (RFC 9000 2 to 4, 19): which
// frames open, which are refused and with what error, which are ignored, what each counts
// against the connection's credit, and which control frames are sent again when lost.
#include <algorithm>
#include <vtr/quic/testing/harness.hpp>
#include <vtr/testing/testing.hpp>

#include "peer.hpp"

using namespace vtr;
using namespace vtr::quic;
using namespace vtr::quic::testing;
using namespace quic_test;

namespace {

std::vector<event> events_of(harness& h, connection& c) { return h.events(c); }

bool opened(const std::vector<event>& es, stream_id id) {
  for (const auto& e : es)
    if (e.kind == event_kind::stream_opened && e.stream == id)
      return true;
  return false;
}

// Drains what `c` has in order on `id`.
std::size_t drain(connection& c, stream_id id) {
  std::size_t n = 0;
  std::array<std::byte, 4096> b{};
  for (;;) {
    bool fin = false;
    auto r = c.read(id, b, fin);
    if (!r || *r == 0)
      return n;
    n += *r;
  }
}

// An established pair whose server has `max_data` of its connection window left: the
// window is one byte more, for the byte the established exchange sent.
established<> small_window(std::uint64_t max_data) {
  return established<>({}, [max_data](harness& h) {
    h.scfg->max_data = max_data + 1;
    h.reconfigure_server();
  });
}

} // namespace

TEST_CASE("quic streams: STREAM_DATA_BLOCKED for our send-only stream is STREAM_STATE_ERROR") {
  {
    established<> e;
    // Stream 3 is the server's first unidirectional stream: the client only receives on it.
    e.to_server(frames([](writer& w) { write_stream_data_blocked(w, 3, 0); }));
    CHECK(e.server_failed(transport_error::stream_state_error));
    CHECK_EQ(e.h.server.close_reason().frame, 0x15u);
    CHECK(e.client_told(transport_error::stream_state_error));
  }
  {
    // On a stream the client may send on, it is answered with MAX_STREAM_DATA.
    established<> e;
    auto s = sniff(e, dir::to_client);
    e.h.tap = std::ref(s);
    e.to_server(frames([](writer& w) { write_stream_data_blocked(w, 0, 8192); }));
    CHECK(e.h.server.state() == conn_state::established);
    REQUIRE(e.h.settle(time::milliseconds(100)));
    REQUIRE(!s.of(frame_type::max_stream_data).empty());
    CHECK_EQ(s.of(frame_type::max_stream_data)[0].second.stream, 0u);
  }
}

TEST_CASE("quic streams: STOP_SENDING for a local stream not yet opened is STREAM_STATE_ERROR") {
  established<> e;
  // Stream 1: the server's first bidirectional stream, which it has not opened.
  e.to_server(frames([](writer& w) { write_stop_sending(w, 1, 7); }));
  CHECK(e.server_failed(transport_error::stream_state_error));
  CHECK_EQ(e.h.server.close_reason().frame, 0x05u);
}

TEST_CASE("quic streams: a STOP_SENDING that comes again is told once, and with its own code") {
  established<> e;
  (void)events_of(e.h, e.h.server);
  const auto stop = frames([](writer& w) { write_stop_sending(w, 0, 8); });
  e.to_server(frames([](writer& w) {
    write_stop_sending(w, 0, 8);
    write_reset_stream(w, 0, 7, 1);
  }));
  std::vector<std::uint64_t> reset, stopped;
  const auto look = [&] {
    for (const event& one : events_of(e.h, e.h.server)) {
      if (one.kind == event_kind::stream_reset)
        reset.push_back(one.code);
      if (one.kind == event_kind::stop_sending)
        stopped.push_back(one.code);
    }
  };
  look();
  e.to_server(stop); // its packet's ACK was lost, or a frame of it found no memory
  look();
  CHECK(reset == std::vector<std::uint64_t>{7});
  CHECK(stopped == std::vector<std::uint64_t>{8});
}

TEST_CASE("quic streams: STOP_SENDING for a peer stream not yet opened opens it and resets it") {
  established<> e;
  auto s = sniff(e, dir::to_client);
  e.h.tap = std::ref(s);
  (void)events_of(e.h, e.h.server);
  // Stream 4: the client's second bidirectional stream; the server may send on it.
  e.to_server(frames([](writer& w) { write_stop_sending(w, 4, 7); }));
  CHECK(e.h.server.state() == conn_state::established);
  const auto es = events_of(e.h, e.h.server);
  CHECK(opened(es, 4));
  REQUIRE(e.h.settle(time::milliseconds(100)));
  const auto resets = s.of(frame_type::reset_stream);
  CHECK_EQ(resets.size(), 1u);
  REQUIRE(resets.size() == 1);
  CHECK_EQ(resets[0].second.stream, 4u);
  CHECK_EQ(resets[0].second.error_code, 7u); // 3.5: the code STOP_SENDING gave
  CHECK_EQ(resets[0].second.value, 0u);
}

TEST_CASE("quic streams: an empty STREAM frame without FIN is harmless and counts nothing") {
  auto e = small_window(3000);
  e.to_server(stream_frame(4, 0, 1500, false));
  // Empty frames at the end of what was sent, and at the start: no new credit used.
  e.to_server(stream_frame(4, 1500, 0, false));
  e.to_server(stream_frame(4, 1500, 0, false));
  e.to_server(stream_frame(8, 0, 0, false));
  CHECK(e.h.server.state() == conn_state::established);
  // The window has exactly 1500 left: 1500 more fit, one more byte would not.
  e.to_server(stream_frame(8, 0, 1500, false));
  CHECK(e.h.server.state() == conn_state::established);
  CHECK_EQ(drain(e.h.server, 4), 1500u);
  bool fin = true;
  std::array<std::byte, 8> b{};
  const auto unopened = e.h.server.read(12, b, fin); // stream 12 is not open
  REQUIRE(!unopened);
  CHECK(unopened.error() == stream_error::unknown_stream);
}

TEST_CASE("quic streams: a repeated FIN or RESET_STREAM with the same final size is accepted") {
  established<> e;
  e.to_server(stream_frame(4, 0, 10, true));
  e.to_server(stream_frame(4, 0, 10, true));
  e.to_server(stream_frame(4, 10, 0, true));
  CHECK(e.h.server.state() == conn_state::established);
  const auto resets = [&] {
    std::size_t n = 0;
    for (const event& ev : events_of(e.h, e.h.server))
      n += ev.kind == event_kind::stream_reset && ev.stream == 8 ? 1 : 0;
    return n;
  };
  e.to_server(frames([](writer& w) { write_reset_stream(w, 8, 1, 100); }));
  CHECK_EQ(resets(), 1u);
  // The repeat is told to nobody: the application saw the reset once.
  e.to_server(frames([](writer& w) { write_reset_stream(w, 8, 1, 100); }));
  CHECK_EQ(resets(), 0u);
  CHECK(e.h.server.state() == conn_state::established);
  CHECK_EQ(drain(e.h.server, 4), 10u);
}

TEST_CASE("quic streams: a RESET_STREAM that changes a reset stream's final size is "
          "FINAL_SIZE_ERROR") {
  {
    established<> e;
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 100); }));
    CHECK(e.h.server.state() == conn_state::established);
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 101); }));
    CHECK(e.server_failed(transport_error::final_size_error));
    CHECK_EQ(e.h.server.close_reason().frame, 0x04u);
  }
  {
    // STREAM data past the final size a reset gave is FINAL_SIZE_ERROR too.
    established<> e;
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 100); }));
    e.to_server(stream_frame(4, 90, 10, false));
    CHECK(e.h.server.state() == conn_state::established);
    e.to_server(stream_frame(4, 95, 10, false));
    CHECK(e.server_failed(transport_error::final_size_error));
  }
  {
    // ... and after all of a stream was read, a FIN at another size.
    established<> e;
    e.to_server(stream_frame(4, 0, 10, true));
    CHECK_EQ(drain(e.h.server, 4), 10u);
    e.to_server(stream_frame(4, 0, 12, true));
    CHECK(e.server_failed(transport_error::final_size_error));
  }
}

TEST_CASE("quic streams: a frame for stream N opens the lower-numbered streams of its type") {
  established<> e;
  (void)events_of(e.h, e.h.server);
  e.to_server(stream_frame(12, 0, 1, false)); // the client's fourth bidirectional stream
  e.to_server(stream_frame(10, 0, 1, false)); // its third unidirectional one
  const auto es = events_of(e.h, e.h.server);
  CHECK(opened(es, 12));
  CHECK(opened(es, 10));
  // The lower ones are open too, but nobody hears of one before a frame names it: any frame.
  for (const stream_id id : {4u, 8u, 16u, 2u, 6u, 14u})
    CHECK(!opened(es, id));
  CHECK(!e.h.server.send_acknowledged(8)); // it is still to come
  e.to_server(frames([](writer& w) { write_max_stream_data(w, 8, 100'000); }));
  e.to_server(stream_frame(6, 0, 0, false));
  const auto later = events_of(e.h, e.h.server);
  CHECK(opened(later, 8));
  CHECK(opened(later, 6));
  CHECK_EQ(later.size(), 2u);
  CHECK(*e.h.server.write(8, hex("aa"), io::flush) == 1u);
  const auto uni = e.h.server.write(6, hex("aa"));
  REQUIRE(!uni);
  CHECK(uni.error() == stream_error::wrong_direction);
  CHECK(e.h.server.write(16, hex("aa")).error() == stream_error::unknown_stream);
}

TEST_CASE("quic streams: retransmitted or overlapping data is not counted twice") {
  auto e = small_window(3000);
  e.to_server(stream_frame(4, 0, 1500, false));
  e.to_server(stream_frame(4, 0, 1500, false));
  e.to_server(stream_frame(4, 500, 1000, false));
  e.to_server(stream_frame(4, 200, 100, false));
  e.to_server(stream_frame(8, 0, 1500, false));
  CHECK(e.h.server.state() == conn_state::established);
  // The window is used up exactly: one byte more is FLOW_CONTROL_ERROR.
  e.to_server(stream_frame(8, 1500, 1, false));
  CHECK(e.server_failed(transport_error::flow_control_error));
}

TEST_CASE("quic streams: a RESET_STREAM's final size counts against the connection window") {
  {
    auto e = small_window(3000);
    e.to_server(stream_frame(4, 0, 100, false));
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 3000); }));
    CHECK(e.h.server.state() == conn_state::established);
  }
  {
    auto e = small_window(3000);
    e.to_server(stream_frame(4, 0, 100, false));
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 3001); }));
    CHECK(e.server_failed(transport_error::flow_control_error));
    CHECK_EQ(e.h.server.close_reason().frame, 0x04u);
  }
  {
    // Data on another stream and a reset share the window.
    auto e = small_window(3000);
    e.to_server(stream_frame(8, 0, 1000, false));
    e.to_server(frames([](writer& w) { write_reset_stream(w, 4, 1, 2001); }));
    CHECK(e.server_failed(transport_error::flow_control_error));
  }
}

TEST_CASE("quic streams: a stream we stop gives its unread bytes' credit back at the peer's "
          "reset") {
  auto e = small_window(3000);
  // The client fills most of the window on stream 0, which the server does not read.
  const auto data = pattern(2500);
  std::size_t sent = 0;
  REQUIRE(e.h.run_until([&] {
    if (sent < data.size()) {
      auto r = e.h.client.write(0, std::span(data.data() + sent, data.size() - sent), io::flush);
      if (r)
        sent += *r;
    }
    return sent == data.size() && e.h.client.statistics().packets_sent > 0 &&
           e.h.server.statistics().bytes_received >= 2500;
  }));
  REQUIRE(e.h.settle(time::milliseconds(200)));
  // Another 2500 bytes do not fit the window yet.
  const auto id = *e.h.client.open_stream(stream_kind::bidi);
  const auto more = pattern(2500, 1);
  transfer t{e.h.client, e.h.server, id, more};
  REQUIRE(e.h.settle(time::milliseconds(500), [&] { (void)t.pump(); }));
  CHECK(t.got.size() < 2500);
  // Stopping stream 0 makes the client reset it; its 2500 bytes count as read.
  REQUIRE(e.h.server.stop_sending(0, 9).has_value());
  REQUIRE(e.h.run_until([&] { return t.pump(); }, time::seconds(5)));
  CHECK(t.got == more);
  CHECK(e.h.server.state() == conn_state::established);
}

TEST_CASE(
    "quic streams: stop_sending on a stream that arrived whole drops it unread, and gives its "
    "place and its octets' credit back") {
  constexpr std::size_t size = 2000;
  for (const stream_kind kind : {stream_kind::uni, stream_kind::bidi}) {
    auto pair = small_window(3 * size);
    connection &client = pair.h.client, &server = pair.h.server;
    auto down = sniff(pair, dir::to_client);
    pair.h.tap = std::ref(down);
    for (int i = 0; i < 40; ++i) { // more than may be open, and many windows
      std::optional<stream_id> id;
      const auto opens = [&] {
        if (const auto opened_now = client.open_stream(kind))
          id = *opened_now;
        return id.has_value();
      };
      REQUIRE(pair.h.run_until(opens, time::seconds(5)));
      std::size_t sent = 0;
      const auto data = pattern(size);
      const auto before = server.statistics().bytes_received;
      const auto arrives = [&] {
        const auto r = client.write(*id, std::span(data).subspan(sent), io::flush | io::end);
        sent += r ? *r : 0;
        return sent == size && server.statistics().bytes_received >= before + size;
      };
      REQUIRE(pair.h.run_until(arrives, time::seconds(5)));
      if (kind == stream_kind::bidi)
        REQUIRE(server.write(*id, {}, io::flush | io::end).has_value());
      REQUIRE(pair.h.settle(time::milliseconds(100)));
      if (kind == stream_kind::bidi)
        (void)drain(client, *id); // its end, for the client's own place
      REQUIRE(server.stop_sending(*id, 9).has_value());
      bool fin = false;
      std::array<std::byte, 10> buf{};
      CHECK(server.read(*id, buf, fin).error() == stream_error::unknown_stream); // it is gone
    }
    CHECK(down.of(frame_type::stop_sending).empty()); // there was nothing to stop
    CHECK(server.state() == conn_state::established);
  }
}

TEST_CASE("quic streams: MAX_DATA or MAX_STREAM_DATA below the current limit is ignored") {
  established<> e;
  auto s = sniff(e, dir::to_client);
  e.h.tap = std::ref(s);
  // The server's next packet carries them.
  s.add = frames([](writer& w) {
    write_max_data(w, 10);
    write_max_stream_data(w, 0, 10);
  });
  REQUIRE(e.h.server.write(0, hex("05"), io::flush).has_value());
  REQUIRE(e.h.settle(time::milliseconds(100)));
  REQUIRE(s.add.empty());
  CHECK(e.h.client.state() == conn_state::established);
  // The client still sends past 10 bytes on stream 0, never blocked.
  auto up = sniff(e, dir::to_server);
  e.h.tap = std::ref(up);
  const auto data = pattern(3000);
  transfer t{e.h.client, e.h.server, 0, data};
  REQUIRE(e.h.run_until([&] { return t.pump(); }, time::seconds(5)));
  CHECK(t.got == data);
  CHECK(up.of(frame_type::data_blocked).empty());
  CHECK(up.of(frame_type::stream_data_blocked).empty());
}

TEST_CASE("quic streams: MAX_STREAMS below the current limit is ignored") {
  established<> e({}, [](harness& h) {
    h.scfg->max_streams_bidi = 3;
    h.scfg->max_streams_uni = 2;
    h.reconfigure_server();
    // Fewer slots kept for the server's streams, so the client's own fit.
    h.ccfg->max_streams_bidi = 2;
    h.ccfg->max_streams_uni = 1;
  });
  e.to_client(frames([](writer& w) {
    write_max_streams(w, stream_kind::bidi, 1);
    write_max_streams(w, stream_kind::uni, 1);
  }));
  CHECK(e.h.client.state() == conn_state::established);
  // The server's limits stay 3 bidirectional (one is open) and 2 unidirectional.
  for (int i = 0; i < 2; ++i)
    CHECK(e.h.client.open_stream(stream_kind::bidi).has_value());
  CHECK(!e.h.client.open_stream(stream_kind::bidi).has_value());
  for (int i = 0; i < 2; ++i)
    CHECK(e.h.client.open_stream(stream_kind::uni).has_value());
  CHECK(!e.h.client.open_stream(stream_kind::uni).has_value());
  // A larger one is taken.
  e.to_client(frames([](writer& w) { write_max_streams(w, stream_kind::uni, 3); }));
  CHECK(e.h.client.open_stream(stream_kind::uni).has_value());
}

TEST_CASE("quic streams: a lost MAX_STREAMS is sent again") {
  for (const auto kind : {stream_kind::bidi, stream_kind::uni}) {
    const bool uni = kind == stream_kind::uni;
    established<> e({}, [](harness& h) {
      h.scfg->max_streams_bidi = h.scfg->max_streams_uni = 1; // so that it goes at once
      h.reconfigure_server();
    });
    const frame_type credit = uni ? frame_type::max_streams_uni : frame_type::max_streams_bidi;
    auto s = sniff(e, dir::to_client);
    s.drop = [&](const std::vector<opened_packet>& ps) {
      return has_frame(ps, credit) && s.of(credit).empty();
    };
    e.h.tap = std::ref(s);
    // The client's one stream of the kind ends: the server frees it and owes the client one.
    const auto id = uni ? e.h.client.open_stream(kind) : stream_id{0};
    REQUIRE(id.has_value());
    REQUIRE(e.h.client.write(*id, hex("03"), io::flush | io::end));
    if (!uni)
      REQUIRE(e.h.server.write(*id, hex("04"), io::flush | io::end));
    REQUIRE(e.h.run_until(
        [&] {
          (void)drain(e.h.server, *id);
          if (!uni)
            (void)drain(e.h.client, *id);
          return s.of(credit).size() >= 2;
        },
        time::seconds(5)));
    CHECK_EQ(s.dropped, 1u);
    const auto ms = s.of(credit);
    CHECK_EQ(ms[0].second.value, 2u); // one stream closed: 1 + 1
    CHECK_EQ(ms[1].second.value, 2u);
    CHECK(ms[1].first > ms[0].first);
  }
}

namespace {

// A client whose server lets it have four streams of each kind at once.
struct four_streams : established<> {
  stream_kind kind;
  frame_type credit;
  sniffer down, up;
  explicit four_streams(stream_kind k)
      : established<>({},
                      [](harness& of) {
                        of.scfg->max_streams_bidi = of.scfg->max_streams_uni = 4;
                        of.reconfigure_server();
                        of.ccfg->max_streams_bidi = of.ccfg->max_streams_uni =
                            1; // slots of its own
                      }),
        kind(k),
        credit(k == stream_kind::uni ? frame_type::max_streams_uni : frame_type::max_streams_bidi),
        down(sniff(*this, dir::to_client)), up(sniff(*this, dir::to_server)) {
    h.tap = [this](dir d, std::vector<std::byte>& bytes) {
      return d == dir::to_client ? down(d, bytes) : up(d, bytes);
    };
  }
  four_streams(const four_streams&) = delete;
  four_streams& operator=(const four_streams&) = delete;
  // The client opens a stream and its first octet arrives.
  stream_id open() {
    const auto id = h.client.open_stream(kind);
    REQUIRE(id.has_value());
    REQUIRE(h.client.write(*id, hex("05"), io::flush).has_value());
    rest();
    return *id;
  }
  // `id` ends both ways, and everything about it is acknowledged.
  void end(stream_id id) {
    REQUIRE(h.client.write(id, {}, io::flush | io::end).has_value());
    rest();
    if (kind == stream_kind::bidi)
      REQUIRE(h.server.write(id, hex("06"), io::flush | io::end).has_value());
    for (int i = 0; i < 4; ++i) {
      rest();
      (void)drain(h.server, id);
      if (kind == stream_kind::bidi)
        (void)drain(h.client, id);
    }
  }
  void rest() { REQUIRE(h.settle(time::milliseconds(200))); }
  [[nodiscard]] std::size_t told() const { return down.of(credit).size(); }
};

} // namespace

TEST_CASE("quic streams: an ended stream costs no packet while the peer has half of its streams "
          "left; MAX_STREAMS goes with the next one") {
  for (const auto kind : {stream_kind::bidi, stream_kind::uni}) {
    four_streams e(kind); // stream 0 is open, the other kind's streams are not
    e.end(kind == stream_kind::bidi ? 0 : e.open());
    CHECK_EQ(e.told(), 0u);
    const std::size_t before = e.down.packets.size();
    e.rest();
    CHECK_EQ(e.down.packets.size(), before);
    (void)e.open();
    CHECK_EQ(e.told(), 0u); // an ACK alone does not carry it
    // The server answers on the first stream or on the one that is still open.
    const std::size_t acks = e.down.packets.size();
    REQUIRE(e.h.server.write(kind == stream_kind::bidi ? 4 : 0, hex("07"), io::flush).has_value());
    e.rest();
    REQUIRE(e.told() == 1);
    CHECK_EQ(e.down.of(e.credit)[0].second.value, 5u);
    CHECK_EQ(e.down.packets.size(), acks + 1); // with the answer, not beside it
    // Nothing is owed any more, and the next timer is the idle timeout's.
    CHECK(e.h.server.next_timeout() > e.h.now + time::seconds(20));
    REQUIRE(e.h.settle(time::seconds(15)));
    CHECK_EQ(e.down.packets.size(), acks + 1);
  }
}

TEST_CASE("quic streams: a silent peer that is blocked by streams it has sent nothing on is told "
          "within ten seconds, and with the next ACK after one") {
  // It has opened three streams that the server cannot see, and never says STREAMS_BLOCKED,
  // for which an endpoint must not wait (4.6).
  for (const auto kind : {stream_kind::bidi, stream_kind::uni})
    for (const bool pings : {false, true}) {
      four_streams e(kind);
      const stream_id first = kind == stream_kind::bidi ? 0 : e.open();
      for (int i = 0; i < 3; ++i)
        REQUIRE(e.h.client.open_stream(kind).has_value());
      e.end(first);
      CHECK_EQ(e.told(), 0u);
      const instant from = e.h.now;
      const std::size_t before = e.down.packets.size();
      for (int i = 1; e.told() == 0 && i <= 60; ++i) { // 12 seconds
        if (pings)
          CHECK(e.h.client.ping());
        e.rest();
        e.h.now = std::max(e.h.now, from + time::milliseconds(200) * i);
      }
      const instant told = e.h.now;
      e.rest(); // it arrives
      CHECK_EQ(e.told(), 1u);
      REQUIRE(e.told() != 0);
      CHECK_EQ(e.down.of(e.credit)[0].second.value, 5u);
      CHECK(e.h.client.open_stream(kind).has_value());
      if (pings)
        CHECK(told - from < time::milliseconds(1500));
      else
        CHECK(told - from > time::seconds(8)); // not sooner: who asks again costs no packet
      if (!pings)
        CHECK_EQ(e.down.packets.size(), before + 1);
    }
}

TEST_CASE("quic streams: credit that is due behind a full congestion window waits for it without a "
          "spin") {
  four_streams e(stream_kind::uni);
  const stream_id first = e.open();
  // Everything that the server sends is lost from here, and it has more than may be on its way.
  bool lost = true;
  e.down.drop = [&](const std::vector<opened_packet>&) { return lost; };
  const std::vector<std::byte> much(20'000);
  std::size_t written = 0;
  while (written < much.size()) {
    const auto n = e.h.server.write(0, std::span(much).subspan(written), io::flush);
    REQUIRE(n.has_value());
    if (*n == 0)
      break;
    written += *n;
  }
  e.rest();
  REQUIRE(e.h.client.write(first, {}, io::flush | io::end).has_value());
  e.rest();
  (void)drain(e.h.server, first);
  const instant from = e.h.now;
  REQUIRE(e.h.settle(time::seconds(12), {}, 5'000));
  CHECK(e.h.now - from >= time::seconds(10)); // the credit's timer ran
  CHECK_EQ(e.told(), 0u);                     // no packet of its own could go
  lost = false;
  REQUIRE(e.h.settle(time::seconds(10), [&] { (void)drain(e.h.client, 0); }));
  CHECK(e.told() != 0);
}

TEST_CASE("quic streams: a peer with less than half of its streams left is told at once, also "
          "when it opens them after another ended") {
  for (const auto kind : {stream_kind::bidi, stream_kind::uni}) {
    four_streams e(kind);
    const stream_id first = kind == stream_kind::bidi ? 0 : e.open();
    (void)e.open();
    e.end(first);
    CHECK_EQ(e.told(), 0u); // two of four left: half
    (void)e.open();
    REQUIRE(e.told() == 1); // one left
    CHECK_EQ(e.down.of(e.credit)[0].second.value, 5u);
    (void)e.open();
    CHECK_EQ(e.told(), 1u); // nothing new to tell
    (void)e.open();
    CHECK(!e.h.client.open_stream(kind).has_value());
  }
}

TEST_CASE("quic streams: a peer that is blocked by streams it has sent nothing on is told at "
          "once") {
  for (const auto kind : {stream_kind::bidi, stream_kind::uni}) {
    four_streams e(kind);
    const stream_id first = kind == stream_kind::bidi ? 0 : e.open();
    for (int i = 0; i < 3; ++i)
      REQUIRE(e.h.client.open_stream(kind).has_value());
    CHECK(!e.h.client.open_stream(kind).has_value());
    e.rest();
    CHECK_EQ(e.told(), 0u);
    e.end(first);
    CHECK_EQ(e.told(), 1u);
    CHECK(e.h.client.open_stream(kind).has_value());
    // It is not blocked any more, and a STREAMS_BLOCKED at the old limit, late on its way,
    // does not count: the next credit waits.
    e.up.add = frames([&](writer& w) { write_streams_blocked(w, kind, 4); });
    e.end(first + 4);
    CHECK(e.up.add.empty());
    CHECK_EQ(e.told(), 1u);
    CHECK_EQ(e.h.server.state(), conn_state::established);
  }
}

TEST_CASE("quic streams: a stream past the limit that the peer was told is refused, also when "
          "another has ended") {
  four_streams e(stream_kind::bidi);
  e.end(0);
  CHECK_EQ(e.told(), 0u);
  e.to_server(stream_frame(16, 0, 1, false)); // the fifth
  CHECK(e.server_failed(transport_error::stream_limit_error));
}

TEST_CASE("quic streams: a reset stream stops sending its data; RESET_STREAM goes again "
          "until acknowledged") {
  established<> e;
  auto wire = sniff(e, dir::to_server);
  bool lossy = true;
  wire.drop = [&](const std::vector<opened_packet>& ps) {
    if (lossy)
      return true;
    return has_frame(ps, frame_type::reset_stream) && wire.of(frame_type::reset_stream).empty();
  };
  e.h.tap = std::ref(wire);
  const auto data = pattern(3000);
  REQUIRE(*e.h.client.write(0, data, io::flush) > 0u);
  REQUIRE(e.h.settle(time::milliseconds(50)));
  REQUIRE(!wire.of(frame_type::stream).empty()); // sent, and lost
  REQUIRE(e.h.client.reset_stream(0, 5).has_value());
  lossy = false;
  const std::size_t seen = wire.packets.size();
  REQUIRE(e.h.run_until(
      [&] {
        bool reset = false;
        for (auto ev : events_of(e.h, e.h.server))
          reset |= ev.kind == event_kind::stream_reset && ev.stream == 0;
        return reset;
      },
      time::seconds(5)));
  REQUIRE(e.h.settle(time::seconds(2)));
  // After the reset, no STREAM frame for stream 0; RESET_STREAM twice (the first lost).
  std::size_t stream_frames = 0, resets = 0;
  for (std::size_t i = seen; i < wire.packets.size(); ++i)
    for (const auto& f : wire.packets[i].frames()) {
      stream_frames += f.type == frame_type::stream && f.stream == 0;
      resets += f.type == frame_type::reset_stream;
    }
  CHECK_EQ(stream_frames, 0u);
  CHECK_EQ(resets, 2u);
  CHECK_EQ(wire.of(frame_type::reset_stream)[1].second.error_code, 5u);
}

namespace {

// The client writes the first `size` bytes of a pattern on stream 0, from `already` on,
// for `period` of virtual time, the server draining the stream when `read`; returns the
// bytes written so far.
std::size_t push(established<>& e, std::size_t size, duration period, bool read,
                 std::size_t already = 0) {
  const auto data = pattern(size);
  std::size_t sent = already;
  REQUIRE(e.h.settle(period, [&] {
    if (read)
      (void)drain(e.h.server, 0);
    if (sent < data.size()) {
      auto r = e.h.client.write(0, std::span(data.data() + sent, data.size() - sent), io::flush);
      if (r)
        sent += *r;
    }
  }));
  return sent;
}

// The highest stream 0 offset the client sent up to packet `pn`, which counts.
std::uint64_t sent_before(const sniffer& s, std::uint64_t pn) {
  std::uint64_t highest = 0;
  for (const auto& [at, f] : s.of(frame_type::stream))
    if (at <= pn && f.stream == 0)
      highest = std::max<std::uint64_t>(highest, f.offset + f.data.size());
  return highest;
}

} // namespace

TEST_CASE("quic streams: DATA_BLOCKED goes once per limit, at the limit, never under it") {
  auto e = small_window(3000);
  auto s = sniff(e, dir::to_server);
  e.h.tap = std::ref(s);
  std::size_t sent = push(e, 5000, time::seconds(3), false);
  const auto blocked = s.of(frame_type::data_blocked);
  CHECK_EQ(blocked.size(), 1u);
  REQUIRE(blocked.size() == 1);
  CHECK_EQ(blocked[0].second.value, 3001u); // the window, the established byte's included
  // Never under the limit: the bytes before it reach the limit.
  CHECK_EQ(sent_before(s, blocked[0].first), 3001u);
  CHECK(s.of(frame_type::stream_data_blocked).empty()); // the stream window is larger
  // The server reads: a new limit, the rest goes, and no DATA_BLOCKED at it.
  sent = push(e, 5000, time::seconds(3), true, sent);
  CHECK_EQ(sent, 5000u);
  CHECK_EQ(s.of(frame_type::data_blocked).size(), 1u);
}

TEST_CASE("quic streams: a lost DATA_BLOCKED is sent again, at the same limit") {
  auto e = small_window(3000);
  auto s = sniff(e, dir::to_server);
  s.drop = [&](const std::vector<opened_packet>& ps) {
    return has_frame(ps, frame_type::data_blocked) && s.of(frame_type::data_blocked).empty();
  };
  e.h.tap = std::ref(s);
  (void)push(e, 5000, time::seconds(3), false);
  CHECK_EQ(s.dropped, 1u);
  const auto blocked = s.of(frame_type::data_blocked);
  CHECK(blocked.size() >= 2u); // a PTO's probe and the loss each send it again
  for (const auto& [pn, f] : blocked)
    CHECK_EQ(f.value, 3001u);
}

TEST_CASE("quic streams: STREAM_DATA_BLOCKED goes once per limit, at the limit, never under "
          "it") {
  established<> e;
  auto s = sniff(e, dir::to_server);
  e.h.tap = std::ref(s);
  std::size_t sent = push(e, 20000, time::seconds(3), false);
  auto blocked = s.of(frame_type::stream_data_blocked);
  CHECK_EQ(blocked.size(), 1u);
  REQUIRE(blocked.size() == 1);
  CHECK_EQ(blocked[0].second.stream, 0u);
  CHECK_EQ(blocked[0].second.value, 8192u); // the server's stream window
  CHECK_EQ(sent_before(s, blocked[0].first), 8192u);
  CHECK(sent_before(s, blocked[0].first - 1) < 8192u); // in the packet of the last of them
  CHECK(s.of(frame_type::data_blocked).empty());       // the connection is not blocked
  // The server reads half: a new limit, and at it a second STREAM_DATA_BLOCKED.
  sent = push(e, 20000, time::seconds(3), true, sent);
  CHECK_EQ(sent, 20000u);
  blocked = s.of(frame_type::stream_data_blocked);
  for (std::size_t i = 1; i < blocked.size(); ++i)
    CHECK(blocked[i].second.value > blocked[i - 1].second.value);
}

TEST_CASE("quic streams: a lost STREAM_DATA_BLOCKED is sent again, at the same limit") {
  established<> e;
  auto s = sniff(e, dir::to_server);
  s.drop = [&](const std::vector<opened_packet>& ps) {
    return has_frame(ps, frame_type::stream_data_blocked) &&
           s.of(frame_type::stream_data_blocked).empty();
  };
  e.h.tap = std::ref(s);
  (void)push(e, 20000, time::seconds(3), false);
  CHECK_EQ(s.dropped, 1u);
  const auto blocked = s.of(frame_type::stream_data_blocked);
  CHECK(blocked.size() >= 2u);
  for (const auto& [pn, f] : blocked)
    CHECK_EQ(f.value, 8192u);
}

TEST_CASE("quic streams: Retire Prior To retires the older IDs, also when frames come out of "
          "order") {
  established<> e;
  auto s = sniff(e, dir::to_server);
  e.h.tap = std::ref(s);
  std::array<std::byte, reset_token_size> token{};
  // The server issued sequences 0 to 3; sequence 5 retires those below 3.
  token.fill(std::byte{5});
  e.to_client(
      frames([&](writer& w) { write_new_connection_id(w, 5, 3, hex("0505050505050505"), token); }));
  // Then sequence 4, sent earlier with an older Retire Prior To, arrives: kept.
  token.fill(std::byte{4});
  e.to_client(
      frames([&](writer& w) { write_new_connection_id(w, 4, 2, hex("0404040404040404"), token); }));
  // And sequence 1 again, which Retire Prior To retired: retired again, not used.
  token.fill(std::byte{1});
  e.to_client(
      frames([&](writer& w) { write_new_connection_id(w, 1, 0, hex("0101010101010101"), token); }));
  CHECK(e.h.client.state() == conn_state::established);
  // Sequence 6 makes four live IDs (3 to 6), the limit: sequence 1 holds none of them.
  token.fill(std::byte{6});
  e.to_client(
      frames([&](writer& w) { write_new_connection_id(w, 6, 3, hex("0606060606060606"), token); }));
  CHECK(e.h.client.state() == conn_state::established);
  REQUIRE(e.h.settle(time::milliseconds(100)));
  std::vector<std::uint64_t> retired;
  for (const auto& [pn, f] : s.of(frame_type::retire_connection_id))
    retired.push_back(f.sequence);
  std::sort(retired.begin(), retired.end());
  retired.erase(std::unique(retired.begin(), retired.end()), retired.end());
  CHECK(retired == std::vector<std::uint64_t>{0, 1, 2});
}

TEST_CASE("quic streams: a lost NEW_CONNECTION_ID is sent again") {
  established<> e;
  auto s = sniff(e, dir::to_client);
  s.drop = [&](const std::vector<opened_packet>& ps) {
    return has_frame(ps, frame_type::new_connection_id) &&
           s.of(frame_type::new_connection_id).empty();
  };
  auto c = sniff(e, dir::to_server);
  e.h.tap = [&](dir d, std::vector<std::byte>& b) { return c(d, b) && s(d, b); };
  // The client retires the server's sequence 1: the server issues a replacement.
  c.add = frames([](writer& w) { write_retire_connection_id(w, 1); });
  REQUIRE(e.h.client.write(0, hex("05"), io::flush).has_value());
  REQUIRE(e.h.run_until([&] { return s.of(frame_type::new_connection_id).size() >= 2; },
                        time::seconds(5)));
  const auto ids = s.of(frame_type::new_connection_id);
  CHECK_EQ(s.dropped, 1u);
  CHECK_EQ(ids[0].second.sequence, 4u);
  CHECK_EQ(ids[1].second.sequence, 4u);
  CHECK(ids[0].second.cid == ids[1].second.cid);
}

TEST_CASE("quic streams: a stream whose first packet is declared lost by the ACK of its FIN "
          "is not acknowledged until that packet's data is") {
  established<> e;
  const stream_id id = *e.h.client.open_stream(stream_kind::bidi);
  auto wire = sniff(e, dir::to_server);
  wire.drop = [&](const std::vector<opened_packet>& ps) { // the stream's first datagram
    for (const auto& p : ps)
      for (const auto& f : p.frames())
        if (f.type == frame_type::stream && f.stream == id && f.offset == 0 && wire.dropped == 0)
          return true;
    return false;
  };
  e.h.tap = std::ref(wire);
  const auto data = pattern(6000); // five or more packets: the first is lost by threshold
  REQUIRE(*e.h.client.write(id, data, io::flush | io::end) == data.size());
  CHECK(!e.h.client.send_acknowledged(id));
  CHECK_EQ(e.h.client.unacknowledged(id), data.size());
  const std::uint64_t lost = e.h.client.statistics().lost_packets;
  // The step that brings the ACK of the later packets, the FIN's among them, declares the
  // first lost: looked at before the next step sends it again.
  REQUIRE(
      e.h.run_until([&] { return e.h.client.statistics().lost_packets > lost; }, time::seconds(5)));
  CHECK_EQ(wire.dropped, 1u);
  CHECK(e.h.client.congestion().in_flight() == 0); // what in_flight() == 0 would close on
  CHECK(!e.h.client.send_acknowledged(id));
  CHECK(e.h.client.unacknowledged(id) > 0u);
  CHECK(e.h.client.unacknowledged(id) <= data.size());
  REQUIRE(e.h.run_until([&] { return e.h.client.send_acknowledged(id); }, time::seconds(5)));
  CHECK_EQ(e.h.client.unacknowledged(id), 0u);
  CHECK_EQ(drain(e.h.server, id), data.size());
}

TEST_CASE("quic streams: unsent counts the octets that no packet has had, and one for a FIN that "
          "waits") {
  established<> e;
  quic::connection& client = e.h.client;
  REQUIRE(e.h.settle(time::milliseconds(200)));
  const stream_id id = *client.open_stream(stream_kind::bidi);
  CHECK_EQ(client.unsent(id), 0u);
  REQUIRE(*client.write(id, pattern(300), io::flush) == 300u);
  CHECK_EQ(client.unsent(id), 300u);
  REQUIRE(e.h.settle(time::milliseconds(200)));
  CHECK_EQ(client.unsent(id), 0u);
  REQUIRE(client.write(id, {}, io::flush | io::end).has_value()); // the FIN alone
  CHECK_EQ(client.unsent(id), 1u);
  CHECK_EQ(client.unacknowledged(id), 0u);
  REQUIRE(e.h.settle(time::milliseconds(200)));
  CHECK_EQ(client.unsent(id), 0u);
  const stream_id both = *client.open_stream(stream_kind::bidi);
  REQUIRE(*client.write(both, pattern(300), io::flush | io::end) == 300u);
  CHECK_EQ(client.unsent(both), 301u);
  REQUIRE(client.reset_stream(both, 9).has_value()); // nothing of it goes
  CHECK_EQ(client.unsent(both), 0u);
}

TEST_CASE("quic streams: a stream without its FIN is never acknowledged, though all its "
          "octets are; a reset one is once its RESET_STREAM is; a gone one is") {
  established<> e;
  const stream_id open = *e.h.client.open_stream(stream_kind::bidi);
  const auto data = pattern(1000);
  CHECK(!e.h.client.send_acknowledged(open)); // nothing written yet: Ready
  REQUIRE(*e.h.client.write(open, data, io::flush) == data.size());
  CHECK_EQ(e.h.client.unacknowledged(open), data.size());
  REQUIRE(e.h.settle(time::milliseconds(200)));
  CHECK_EQ(e.h.client.unacknowledged(open), 0u); // all of it arrived
  CHECK(!e.h.client.send_acknowledged(open));    // but no FIN
  // Another: written, then reset before its data goes; acknowledged with its RESET_STREAM.
  const stream_id reset = *e.h.client.open_stream(stream_kind::bidi);
  REQUIRE(e.h.client.write(reset, data, io::more).has_value());
  REQUIRE(e.h.client.reset_stream(reset, 9).has_value());
  CHECK_EQ(e.h.client.unacknowledged(reset), 0u);
  CHECK(!e.h.client.send_acknowledged(reset)); // Reset Sent
  REQUIRE(e.h.run_until([&] { return e.h.client.send_acknowledged(reset); }, time::seconds(5)));
  // An id the connection holds no stream for.
  CHECK(e.h.client.send_acknowledged(400));
  CHECK_EQ(e.h.client.unacknowledged(400), 0u);
}

TEST_CASE("quic streams: streams_acknowledged waits for every octet and FIN written on any "
          "stream of its kind, not for a reset one's nor one with nothing written") {
  established<> pair;
  quic::connection& client = pair.h.client;
  REQUIRE(pair.h.settle(time::milliseconds(200)));
  const auto bidi_acked = [&] { return client.streams_acknowledged(stream_kind::bidi); };
  const auto uni_acked = [&] { return client.streams_acknowledged(stream_kind::uni); };
  CHECK(bidi_acked());
  const stream_id empty = *client.open_stream(stream_kind::bidi);
  CHECK(bidi_acked()); // open, nothing written
  const stream_id sent = *client.open_stream(stream_kind::bidi);
  const auto data = pattern(1000);
  REQUIRE(*client.write(sent, data, io::flush) == data.size());
  CHECK(!bidi_acked()); // octets in flight
  CHECK(uni_acked());   // of the other kind
  REQUIRE(pair.h.settle(time::milliseconds(200)));
  CHECK_EQ(client.unacknowledged(sent), 0u);
  CHECK(bidi_acked());
  // Its FIN alone: every octet acknowledged, the end not yet.
  REQUIRE(client.write(sent, {}, io::flush | io::end).has_value());
  CHECK_EQ(client.unacknowledged(sent), 0u);
  CHECK(!bidi_acked());
  REQUIRE(pair.h.run_until([&] { return bidi_acked(); }, time::seconds(5)));
  CHECK(client.send_acknowledged(sent));
  // Written, not sent, then reset: not asked about, though its octets never went.
  const stream_id reset = *client.open_stream(stream_kind::bidi);
  REQUIRE(*client.write(reset, data, io::more) == data.size());
  CHECK(!bidi_acked());
  REQUIRE(client.reset_stream(reset, 9).has_value());
  CHECK(bidi_acked());
  CHECK(uni_acked());
  CHECK(!client.send_acknowledged(empty)); // Ready: never asked by the sum
}

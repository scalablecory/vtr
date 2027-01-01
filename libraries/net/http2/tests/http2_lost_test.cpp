// Responses whose bytes were thrown away. The client's request turns out to be malformed while its
// response waits for the client's window, and the server resets the stream: what each flush and
// write says then. And a send that ends in the middle of a DATA frame: what follows it on the
// connection. Over simulated streams with a virtual clock and a raw client (ending_fixture.hpp).
#include "ending_fixture.hpp"
#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

using namespace http2_twin;

namespace {

enum class asks : std::uint8_t {
  flush_after,  // reads what is malformed, then flushes
  write_after,  // the same, then writes
  flush_during, // another task flushes while it reads
  write_during, // another task waits in a write while it reads
};

constexpr std::uint32_t window = 1000; // the client's, which it opens no further

struct reader_writer {
  static constexpr bool pulls_body = true;
  exec::executor* ex = nullptr;
  asks way = asks::flush_after;
  std::optional<bool> said{};
  instant at{}, failed_at{};
  bool began = false, failed = false, returned = false;

  bool streams(const http::request_head&) const noexcept { return true; }
  vtr::task<void> operator()(const http::request&, http::response&) { co_return; }

  vtr::task<void> other(auto& out) {
    if (way == asks::flush_during) {
      CHECK(co_await out.write(std::string_view("more")));
      said = co_await out.flush();
    } else {
      said = co_await out.write(std::string(140'000, 'y')); // two buffers and more
    }
    at = ex->now();
  }
  vtr::task<void> stream(const http::request_head&, auto& in, auto& out) {
    CHECK(co_await out.write(std::string(10'000, 'x')));
    CHECK(co_await out.flush()); // as far as the window lets it
    const bool during = way == asks::flush_during || way == asks::write_during;
    if (during)
      ex->spawn(other(out));
    (void)co_await ex->sleep_for(milliseconds(300));
    CHECK(!said);
    began = true;
    for (;;) {
      const auto piece = co_await in.read();
      if (!piece) {
        CHECK_EQ(piece.error(), io::error::connection_reset);
        failed = true;
        break;
      }
      if (piece->empty())
        break;
    }
    failed_at = ex->now();
    if (way == asks::flush_after)
      said = co_await out.flush();
    else if (way == asks::write_after)
      said = co_await out.write(std::string_view("z"));
    if (!during)
      at = ex->now();
    while (!said)
      (void)co_await ex->sleep_for(milliseconds(10));
    CHECK(!co_await out.finish());
    returned = true;
  }
};

// A POST that says that it has 3 bytes.
peer_stream& open_short(pump_state& st) {
  raw_peer& p = *st.peer;
  const http::field pseudo[] = {
      {":method", "POST"}, {":scheme", "http"}, {":path", "/"}, {":authority", "h"}};
  const http::field fields[] = {{"content-length", "3"}};
  std::uint32_t id = 0;
  const auto w = p.c.write_request({pseudo, {}, fields}, false, p.spare(), id);
  CHECK(w.has_value());
  p.used += w.value_or(0);
  peer_stream& s = st.streams.emplace_back();
  s.id = id;
  st.wake();
  return s;
}

// Trailers with a pseudo-header field (RFC 9113 8.1): ":status: 200", HPACK's static entry 8.
void send_bad_trailers(pump_state& st, peer_stream& s) {
  raw_peer& p = *st.peer;
  const std::array<std::uint8_t, 10> frame{
      0, 0, 1, 1, 0x5, 0, 0, 0, static_cast<std::uint8_t>(s.id), 0x88};
  std::memcpy(p.spare().data(), frame.data(), frame.size());
  p.used += frame.size();
  s.end_sent = true;
  st.wake();
}

} // namespace

TEST_CASE("h2 lost: when the client's malformed body ends the stream, no flush and no write says "
          "that its bytes went") {
  for (const asks way :
       {asks::flush_after, asks::write_after, asks::flush_during, asks::write_during})
    for (const bool trailers : {false, true}) {
      ending_fixture<reader_writer> f;
      f.h.way = way;
      http2::config offers;
      offers.initial_window_size = window;
      f.connect_to_end(offers);
      f.start();
      f.st.keeps_shut = true;
      peer_stream& s = open_short(f.st);
      REQUIRE(f.until([&] { return f.h.began; }));
      CHECK_EQ(s.got.size(), window);
      if (trailers) {
        send_bad_trailers(f.st, s);
      } else {
        s.size = 5;
        f.st.wake();
      }
      REQUIRE(f.until([&] { return f.h.returned; }, seconds(100)));
      CHECK(f.h.failed);
      CHECK(f.h.said == false);
      CHECK((f.h.at - f.h.failed_at) < milliseconds(50)); // no time-out's word
      REQUIRE(f.until([&] { return s.ended; }));
      CHECK(s.reset);
      CHECK_EQ(s.got.size(), window);
    }
}

namespace {

struct one_piece {
  exec::executor* ex = nullptr;
  bool streams(const http::request_head&) const noexcept { return true; }
  vtr::task<void> operator()(const http::request&, http::response&) { co_return; }
  vtr::task<void> stream(const http::request_head&, auto&, auto& out) {
    (void)co_await out.write(std::string(8000, 'p'));
  }
};

// The client writes what is queued, and reads nothing for `deaf`; then it counts what comes.
task<void> deaf_client(exec::executor& ex, raw_peer& p, duration deaf, std::size_t& out_came,
                       bool& out_over) {
  CHECK(co_await flush(p));
  (void)co_await ex.sleep_for(deaf);
  while (co_await read_some(p, {})) {
    out_came += p.have;
    p.take(p.have);
  }
  out_over = true;
}

} // namespace

TEST_CASE("h2 lost: nothing follows a DATA frame that a send's time-out cut") {
  for (const std::uint32_t room : {1000u, 4000u, 8000u}) {
    ending_fixture<one_piece> f;
    f.stream_cfg.capacity = room; // what lies on the way to the client
    f.scfg.write_timeout = seconds(2);
    f.connect_to_end();
    f.peer->used += f.peer->c.write_control(f.peer->spare()); // the preface before the request
    open(f.st, "GET", "/", 0);
    std::size_t came = 0;
    bool over = false;
    // It reads again before the time of a second send would be over.
    f.ex.spawn(deaf_client(f.ex, *f.peer, seconds(3), came, over));
    REQUIRE(f.until([&] { return over; }));
    CHECK_EQ(came, room);
    REQUIRE(f.until([&] { return f.over; }));
  }
}

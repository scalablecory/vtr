// A streamed response's writes with a level of their own: which of them wait for more of the
// response, and how what goes reaches the stream. Over simulated streams.
#include "http_fixture.hpp"

#include <string>
#include <vector>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/testing/testing.hpp>

namespace {

struct leveled {
  template <class Body, class Out>
  task<void> stream(const http::request_head&, Body&, Out& out) {
    out.content_length = 5; // so no chunk's frame is among the writes
    (void)co_await out.write("a");
    (void)co_await out.write("b", io::more);
    (void)co_await out.write(std::string("c"), io::write);
    (void)co_await out.write(std::as_bytes(std::span("d", 1)), io::flush);
    (void)co_await out.write("e");
  }
};

// Flushes behind each thing that can stand before one. `flushed` after each: how many writes with
// io::flush the stream got so far.
struct flushing {
  sim::legacy::stream* client = nullptr;
  std::vector<std::uint32_t> flushed;
  bool late = true; // what a flush after finish() said
  void note() { flushed.push_back(client->peer_write_modes().flush); }

  template <class Body, class Out>
  task<void> stream(const http::request_head& head, Body&, Out& out) {
    CHECK(co_await out.flush()); // the head: 1
    note();
    CHECK(co_await out.flush()); // behind a flush: nothing goes
    note();
    CHECK(co_await out.write("a", io::write));
    note();
    CHECK(co_await out.flush()); // behind a write: 2
    note();
    CHECK(co_await out.write("b", io::flush)); // 3
    CHECK(co_await out.flush());
    note();
    CHECK(co_await out.write(std::string(20'000, 'c'))); // two full buffers go with io::write
    CHECK(co_await out.flush());                         // and the rest with it: 4
    note();
    const std::string lent(20'000, '#');
    CHECK(co_await out.write_borrowed(std::as_bytes(std::span(lent))));
    CHECK(co_await out.flush()); // behind lent bytes: 5
    note();
    CHECK(co_await out.write("", io::flush)); // no bytes, behind a flush
    note();
    if (head.target == "/finishes") {
      CHECK(co_await out.finish());
      late = co_await out.flush();
      note();
    }
  }
};

struct whole {
  void operator()(const http::request&, http::response& to) { to.write("abcde"); }
};

// A head with no room in front of the body, and no body.
struct long_and_empty {
  void operator()(const http::request&, http::response& to) {
    static const std::string value(http::response::header_room, 'v');
    CHECK(to.add_field("X-Long", value));
  }
};

template <class Handler>
task<void> serve(fixture_t<Handler>& f, io::testing::scripted_stream<>& stream) {
  alloc::arena_memory memory;
  http::connection c(stream, f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg, f.stats, default_frames,
                     memory);
  co_await c.run(f.stop.token());
}

template <class Handler>
task<void> ends_after_a_pause(fixture_t<Handler>& f, io::testing::scripted_stream<>& stream) {
  (void)co_await f.ex.sleep_for(seconds(1));
  stream.feed_eof();
}

task<void> ask_flushing(fixture_t<flushing>& f, std::string request, std::string& reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.h.client = &client;
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(), request);
  (void)client.shutdown_write();
  co_await read_all(f, client, &reply);
}

task<void> ask(fixture_t<leveled>& f, std::string& reply, sim::stream_mode_counts& writes) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  f.ex.spawn(http::serve_connection(std::move(server), f.ex, f.conn_pool, f.resp_pool, f.h, f.cfg,
                                    f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(), "GET / HTTP/1.1\r\nHost: a\r\n\r\n");
  (void)client.shutdown_write();
  co_await read_all(f, client, &reply);
  writes = client.peer_write_modes();
}

} // namespace

TEST_CASE("http: a write waits for more of its response unless it names io::write or io::flush") {
  fixture_t<leveled> f;
  std::string reply;
  sim::stream_mode_counts writes;
  REQUIRE(f.run(ask(f, reply, writes)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK(reply.ends_with("\r\n\r\nabcde"));
  CHECK_EQ(writes.flush, 1u); // "d"
  CHECK_EQ(writes.write, 2u); // the head with "abc", and "e" at the end
  CHECK_EQ(writes.more, 0u);
  CHECK_EQ(writes.ended, 1u); // without a byte, when the client has ended its side
}

TEST_CASE("http: a flush with nothing to send makes an empty one behind a write, and none behind a "
          "flush") {
  for (const std::string_view version : {"1.1", "1.0"}) { // lent bytes in chunks, and alone
    fixture_t<flushing> f;
    std::string reply;
    REQUIRE(f.run(
        ask_flushing(f, "GET / HTTP/" + std::string(version) + "\r\nHost: a\r\n\r\n", reply)));
    CHECK_EQ(count(reply, "#"), 20'000u);
    CHECK(f.h.flushed == std::vector<std::uint32_t>{1, 1, 1, 2, 3, 4, 5, 5});
  }
}

TEST_CASE("http: a flush behind the end of a response fails nothing, also when it closed") {
  for (const bool closes : {false, true}) {
    fixture_t<flushing> f;
    std::string reply;
    REQUIRE(f.run(ask_flushing(f,
                               "GET /finishes HTTP/1.1\r\nHost: a\r\n" +
                                   std::string(closes ? "Connection: close\r\n" : "") + "\r\n",
                               reply)));
    CHECK(reply.ends_with("\r\n0\r\n\r\n"));
    CHECK(f.h.late);
    CHECK_EQ(f.h.flushed.back(), closes ? 5u : 6u);
  }
}

TEST_CASE("http: an answer leaves with its turn, not by a flush, also when it closes") {
  for (const bool closes : {false, true}) {
    fixture_t<whole> f;
    io::testing::scripted_stream<> stream;
    stream.feed(closes ? "GET / HTTP/1.1\r\nHost: a\r\nConnection: close\r\n\r\n"
                       : "GET / HTTP/1.1\r\nHost: a\r\n\r\n");
    const auto until = [&](auto done) {
      const auto moved = [&] {
        while (stream.poll()) {
        }
        return done();
      };
      return f.run_until(moved, seconds(1));
    };
    f.ex.spawn(serve(f, stream));
    REQUIRE(until([&] { return stream.pending_writes() == 1; }));
    CHECK(stream.pending_bytes().ends_with("\r\n\r\nabcde"));
    CHECK(stream.pending_mode() == (closes ? io::write | io::end : io::write_mode(io::write)));
    stream.complete_write();
    stream.feed_eof();
    if (!closes) { // the end, behind what the stream may still keep of the answer
      REQUIRE(until([&] { return stream.pending_writes() == 1; }));
      CHECK(stream.pending_bytes().empty());
      CHECK(stream.pending_mode() == (io::flush | io::end));
      stream.complete_write();
    }
    CHECK(until([&] { return f.ex.stats().live_tasks == 0; }));
  }
}

TEST_CASE("http: a long head without a body behind it is not held back as if more came") {
  for (const std::string_view method : {"GET", "HEAD"}) {
    fixture_t<long_and_empty> f;
    io::testing::scripted_stream<> stream;
    stream.feed(std::string(method) + " / HTTP/1.1\r\nHost: a\r\n\r\n");
    f.ex.spawn(serve(f, stream));
    io::write_mode last = io::more;
    const auto quiet = [&] { // the answer is out, and the connection waits for a request
      while (stream.poll() || stream.pending_writes() != 0)
        if (stream.pending_writes() != 0) {
          last = stream.pending_mode();
          stream.complete_write();
        }
      return stream.wire().ends_with("\r\n\r\n");
    };
    REQUIRE(f.run_until(quiet, seconds(1)));
    CHECK(stream.wire().size() > http::response::header_room);
    CHECK(last == io::write_mode(io::write));
    f.ex.spawn(ends_after_a_pause(f, stream));
    CHECK(f.run_until([&] { return quiet() && f.ex.stats().live_tasks == 0; }, seconds(5)));
  }
}

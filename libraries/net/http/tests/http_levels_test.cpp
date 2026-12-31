// A streamed response's writes with a level of their own: which of them wait for more of the
// response, and how what goes reaches the stream. Over simulated streams.
#include "http_fixture.hpp"

#include <string>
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
  CHECK_EQ(writes.ended, 0u);
}

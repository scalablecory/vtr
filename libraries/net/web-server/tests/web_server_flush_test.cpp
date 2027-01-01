// What a handler's flush() promises, seen at the card of a net::machine: when it says true, the
// bytes of an earlier write with io::write are there too, which TCP keeps to its turn's end. So a
// handler that computes for long after it holds nobody up. Over HTTP/1.1.
#include "two_machines.hpp"

#include <algorithm>
#include <string_view>
#include <vtr/http/server.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using two_machines::pair;

namespace {

struct says_at_once {
  pair* on;
  bool kept = false; // the card had nothing of the write yet, so the case asks something
  bool gone = false; // it had the bytes when the flush said true
  task<void> stream(const http::request_head&, auto&, auto& out) {
    (void)co_await out.flush(); // the head
    (void)co_await on->server.loop().sleep_for(time::seconds(1));
    on->forget();
    CHECK(co_await out.write(std::string_view("now"), io::write));
    kept = on->at_server.sent.segments.empty();
    CHECK(co_await out.flush());
    gone = !on->at_server.sent.segments.empty();
  }
};

task<void> serves(pair& on, says_at_once& says) {
  paged_buffer_pool<> requests(16384), answers(16384);
  http::server_config config;
  http::server_stats stats;
  auto listener = on.server.listen({io::ipv6_address::any(), 80});
  auto made = co_await listener.accept(on.stop.token());
  REQUIRE(made.has_value());
  co_await http::serve_connection(std::move(*made), on.server.loop(), requests, answers, says,
                                  config, stats, on.stop.token());
}

task<void> asks(pair& on) {
  paged_buffer_pool<> buffers(2048);
  auto way = co_await on.client.connect({on.server_address(), 80});
  REQUIRE(way.has_value());
  constexpr std::string_view text = "GET / HTTP/1.1\r\nHost: x\r\nConnection: close\r\n\r\n";
  lease some = buffers.try_acquire();
  std::ranges::copy(std::as_bytes(std::span(text)), some.append(text.size()).begin());
  (void)co_await io::write_all(*way, std::move(some), {}, io::flush);
  while (true) {
    const auto got = co_await way->read(buffers.try_acquire());
    if (got.status.value_or(0) == 0)
      co_return;
  }
}

} // namespace

TEST_CASE("web server flush: over HTTP/1.1 a flush behind a write has given its bytes to the "
          "card") {
  pair here;
  says_at_once says{&here};
  here.run(serves(here, says), asks(here));
  CHECK(says.kept);
  CHECK(says.gone);
}

// The server over simulated streams that carry the sources of their buffers
// (vtr/http/source_stream.hpp): requests parsed and answered while a source runs out,
// recovers, fails or never does.
#include "http_fixture.hpp"
#include <vtr/http/source_stream.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
using signal_type = io::buffer_release_signal<queue_type>;
using notify_type = io::testing::release_publication<signal_type>;

// A world, its executor and one request and one response source of `Requests` and
// `Responses` buffers. Its tasks are stopped and drained before the sources go.
template <std::uint32_t Requests, std::uint32_t Responses>
struct lab {
  fixture f;
  queue_type queue{&f.ex};
  signal_type signal{queue};
  notifying_fixed_buffer_pool<16384, Requests, notify_type> requests{notify_type{&signal}};
  notifying_fixed_buffer_pool<4096, Responses, notify_type> responses{notify_type{&signal}};
  io::waitable_buffer_source<decltype(requests), queue_type> request_source{requests, signal};
  io::waitable_buffer_source<decltype(responses), queue_type> response_source{responses, signal};

  ~lab() {
    f.stop.request_cancel();
    f.run_until([this] { return f.ex.stats().live_tasks == 0; }, seconds(60));
  }
};

constexpr std::string_view get_and_close =
    "GET /selected HTTP/1.1\r\nHost: example\r\nConnection: close\r\n\r\n";

template <class Lab>
task<void> converse(Lab& l, std::string_view request, std::string* reply) {
  auto [client, server] = sim::legacy::make_stream_pair(l.f.b);
  l.f.ex.spawn(http::serve_connection_sources(
      http::source_stream(std::move(server), l.request_source, l.response_source), l.f.ex, l.f.h,
      l.f.cfg, l.f.stats, l.f.stop.token()));
  co_await send_text(client, l.f.client_pool.try_acquire(), request);
  (void)client.shutdown_write();
  co_await read_all(l.f, client, reply);
}
} // namespace

TEST_CASE("http sources: a request is served from both sources, which get their buffers back") {
  lab<1, 1> l;
  std::string reply;
  REQUIRE(l.f.run(converse(l, get_and_close, &reply)));
  CHECK_EQ(count(reply, "HTTP/1.1 200 OK\r\n"), 1u);
  CHECK_EQ(count(reply, "GET /selected 0 "), 1u);
  CHECK_EQ(l.requests.available(), 1u);
  CHECK_EQ(l.responses.available(), 1u);
}

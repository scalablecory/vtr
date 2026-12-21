// Selected HTTP storage over actual simulated byte-stream parsing and response paths.
#include "http_fixture.hpp"
#include <vtr/http/source_stream.hpp>
#include <vtr/io/testing/source_bound_contract.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/testing/testing.hpp>

namespace {
using queue_type = io::testing::acquire_queue_policy<exec::executor, exec::schedule_node>;
using signal_type = io::buffer_release_signal<queue_type>;
using notify_type = io::testing::release_publication<signal_type>;

template <class Requests, class Responses>
task<void> selected_exchange(fixture& f, Requests& requests, Responses& responses,
                             std::string& reply) {
  auto [client, server] = sim::legacy::make_stream_pair(f.b);
  http::source_stream selected(std::move(server), requests, responses);
  f.ex.spawn(http::serve_connection(std::move(selected), f.ex, requests.provider(),
                                   responses.provider(), f.h, f.cfg, f.stats, f.stop.token()));
  co_await send_text(client, f.client_pool.try_acquire(),
                     "GET /selected HTTP/1.1\r\nHost: example\r\nConnection: close\r\n\r\n");
  (void)client.shutdown_write();
  co_await read_all(f, client, &reply);
}
} // namespace

TEST_CASE("http: selected request storage serves a real simulated request") {
  fixture f;
  queue_type queue{&f.ex};
  signal_type signal(queue);
  notifying_fixed_buffer_pool<16384, 2, notify_type> requests(notify_type{&signal});
  notifying_fixed_buffer_pool<4096, 2, notify_type> responses(notify_type{&signal});
  io::waitable_buffer_source request_source(requests, signal);
  io::waitable_buffer_source response_source(responses, signal);
  std::string reply;
  REQUIRE(f.run(selected_exchange(f, request_source, response_source, reply)));
  CHECK(reply.find("200 OK") != std::string::npos);
  CHECK(reply.find("GET /selected 0 ") != std::string::npos);
}

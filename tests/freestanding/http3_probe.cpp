// Compiled only in the freestanding profiles, beside probe.cpp: instantiates http3::server
// (a header template no library source builds) with a pulling and a streaming handler, so
// the template's code is compiled for every freestanding target, the 32-bit ones
// (qemu-cortex-m, qemu-riscv32) included. Built, never run.
#include <cstddef>
#include <span>
#include <string_view>

#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http3/server.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/quic/endpoint.hpp>

#if __STDC_HOSTED__
#error "http3_probe must be compiled freestanding"
#endif

namespace {

using socket_type = vtr::io::legacy_datagram_socket<vtr::io::testing::failing_datagram_socket>;

// Awaited, its body pulled through request::streamed_body.
struct pulling_handler {
  static constexpr bool pulls_body = true;
  vtr::task<void> operator()(const vtr::http::request& rq, vtr::http::response& rs) {
    if (vtr::http::body_stream* body = rq.streamed_body())
      (void)co_await body->read();
    (void)rs.write(std::string_view("ok"));
  }
};

// Streaming: reads a piece of the body, writes one.
struct streaming_handler {
  template <class Body, class Out>
  vtr::task<void> stream(const vtr::http::request_head& head, Body& body, Out& out) {
    (void)head;
    (void)co_await body.read();
    (void)co_await out.write(std::string_view("ok"));
  }
};

template <class Handler>
vtr::task<void> serve_one(socket_type& socket, vtr::exec::executor& ex, vtr::buffer_pool& pool,
                          Handler& handler, vtr::alloc::arena_memory& memory,
                          vtr::quic::endpoint& ep, vtr::io::cancel_token stop) {
  const vtr::http3::server_config cfg{};
  vtr::http3::server_stats stats{};
  vtr::quic::driver_stats driver_stats{};
  vtr::http3::server<socket_type, vtr::exec::executor, Handler> server(
      socket, ex, pool, pool, handler, memory, cfg, stats, driver_stats);
  co_await server.serve(ep, stop);
}

// A connection with its memory on demand.
void lay_out(vtr::quic::lean_connection_storage<4, 16>& storage, vtr::buffer_pool& rings,
             vtr::buffer_pool& handshakes, vtr::quic::connection_memory& out) {
  static_assert(vtr::quic::handshake_memory(1024) > 4096);
  out = storage.memory(rings, handshakes);
}

} // namespace

// The instantiations' addresses, so none is discarded before it is compiled.
extern "C" std::size_t vtr_freestanding_http3_probe() {
  const auto pulled = &serve_one<pulling_handler>;
  const auto streamed = &serve_one<streaming_handler>;
  return reinterpret_cast<std::size_t>(pulled) ^ reinterpret_cast<std::size_t>(streamed) ^
         reinterpret_cast<std::size_t>(&lay_out);
}

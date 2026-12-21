// The HTTP server waiting for its buffers (vtr/http/sources.hpp), compiled for both pointer
// widths without a hosted library: every handler kind over source streams, and layout
// witnesses beside the ordinary connection's. An array symbol's byte count is the size of
// the type it names, read with nm -S.
#include <vtr/exec/executor.hpp>
#include <vtr/http/source_stream.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/testing/scripted_stream.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>

namespace {
using vtr::exec::executor;

struct ready_queue {
  using node_type = vtr::exec::schedule_node;
  executor* timers;
  void post(node_type& node) noexcept { timers->post(node); }
  void unpost(node_type& node) noexcept { (void)timers->unpost(node); }
};
using signal_type = vtr::io::buffer_release_signal<ready_queue>;
struct publication {
  signal_type* signal;
  void operator()() const noexcept { (*signal)(); }
};
using source_type =
    vtr::io::waitable_buffer_source<vtr::notifying_paged_buffer_pool<publication>, ready_queue>;
using plain_stream = vtr::io::legacy_stream<vtr::io::testing::scripted_stream<false, 2048>>;
using stream_type = vtr::http::source_stream<plain_stream, source_type, source_type>;

struct buffered_handler {
  void operator()(const vtr::http::request&, vtr::http::response& rs) { rs.write("ok"); }
};
struct awaited_handler {
  vtr::task<void> operator()(const vtr::http::request&, vtr::http::response& rs) {
    rs.write("ok");
    co_return;
  }
};
struct streaming_handler {
  vtr::task<void> stream(const vtr::http::request_head&, auto&, auto& out) {
    (void)co_await out.write("ok");
  }
};
template <class Stream, class Handler>
using connection_of = vtr::http::connection<Stream, executor, Handler>;

template <class Handler>
vtr::task<void> serve(stream_type stream, executor& timers, Handler& handler,
                      const vtr::http::server_config& cfg, vtr::http::server_stats& stats) {
  co_await vtr::http::serve_connection_sources(std::move(stream), timers, handler, cfg, stats, {});
}
} // namespace

extern "C" {
char http_layout_plain_stream[sizeof(plain_stream)];
char http_layout_source_stream[sizeof(stream_type)];
char http_layout_source_state[sizeof(vtr::http::source_state)];
char http_layout_plain_connection[sizeof(connection_of<plain_stream, streaming_handler>)];
char http_layout_source_connection[sizeof(connection_of<stream_type, streaming_handler>)];

void vtr_http_sources_probe(plain_stream* inner, executor* timers, source_type* requests,
                            source_type* responses, const vtr::http::server_config* cfg,
                            vtr::http::server_stats* stats) {
  static buffered_handler buffered;
  static awaited_handler awaited;
  static streaming_handler streaming;
  timers->spawn(serve(stream_type(std::move(inner[0]), *requests, *responses), *timers, buffered,
                      *cfg, *stats));
  timers->spawn(serve(stream_type(std::move(inner[1]), *requests, *responses), *timers, awaited,
                      *cfg, *stats));
  timers->spawn(serve(stream_type(std::move(inner[2]), *requests, *responses), *timers, streaming,
                      *cfg, *stats));
}
}

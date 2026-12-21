// The Linux host's part for web::buffer_waits (decision 0123), which
// <vtr/web/buffer_waits.hpp> includes: the plain server that waits for its buffers. With
// web::https the secure server waits instead (<vtr/web_host/host_https.hpp>, over
// waiting_https). The pools are the server's own, made when it starts to serve, and outlive
// every connection; the host's ordinary ones stay empty.
#pragma once

#include <optional>
#include <tuple>
#include <utility>
#include <vtr/web/app.hpp>
#include <vtr/web_host/buffer_waits_option.hpp>

namespace vtr::web::linux_host {

// plain_server whose connections wait for their buffers under `Waits` (web::buffer_waits's
// type).
template <class Waits>
class waiting_server {
public:
  // The option must outlive the server; the others are the run's.
  template <class... Options>
  explicit waiting_server(std::tuple<const Options&...> options) noexcept
      : waits_(&std::get<const Waits&>(options)),
        connections_(web_host::connection_limit_of(options)) {}
  // As plain_server's: nothing more to open, nothing of its own to report.
  bool open(uring::ring&) noexcept { return true; }
  void announce() const noexcept {}
  template <class Reports>
  void report_to(const Reports& /*reports*/) noexcept {}
  template <class Listener, class Router>
  vtr::task<void> serve(uring::ring& ring, exec::executor& ex, Listener& listener, Router& router,
                        alloc::arena_memory& memory, io::cancel_source& stop) {
    buffers_.emplace(ex, conn_pool.buffer_size(), resp_pool.buffer_size(), waits_->connection_pages,
                     waits_->response_pages);
    ex.spawn(watch_signals(ring, stop));
    co_await buffers_->serve(std::move(listener), router, cfg_, stats_, connections_, stop.token(),
                             vtr::default_frames, memory);
  }
  // The server's counters (web::metrics reads them).
  [[nodiscard]] const http::server_stats& server_stats() const noexcept { return stats_; }

private:
  const Waits* waits_;
  unsigned connections_; // served at once (web::connection_limit, or the default)
  web_host::waiting_config cfg_ = web_host::settings_for<Waits>(web_host::server_config());
  http::server_stats stats_{};                          // the server's, while serve runs
  std::optional<typename Waits::buffers_type> buffers_; // from serve
};

// Plain HTTP with web::buffer_waits.
template <bool H2, class Reports, bool V6, web_host::buffer_waits_option Waits>
struct server_for<void, H2, Reports, V6, Waits> {
  using type = waiting_server<Waits>;
};

} // namespace vtr::web::linux_host

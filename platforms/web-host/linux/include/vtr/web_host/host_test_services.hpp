// The Linux host's part for web::test_services (decision 0104), which
// <vtr/web/test_services.hpp> includes: TCP discard on port 9 and chargen on port 19
// (web_host::serve_bulk, bulk.hpp) on kernel listeners over the ring (dual-stack with
// web::ipv6), web_host::bulk_sessions sessions each, their buffers from the host's
// connection pool. Both ports are below 1024: without CAP_NET_BIND_SERVICE the host refuses
// to start, with the reason on stderr, rather than serve without them.
#pragma once

#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <tuple>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/web/app.hpp>
#include <vtr/web_host/bulk.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web::linux_host {

// Discard and chargen on listeners of the run's family (`V6`: dual-stack). Built by
// run_with, opened before the application serves.
template <bool V6>
class test_services_part {
public:
  static constexpr std::uint16_t discard_port = 9;  // RFC 863
  static constexpr std::uint16_t chargen_port = 19; // RFC 864

  // The option carries nothing.
  template <class... Options>
  explicit test_services_part(std::tuple<const Options&...> /*options*/) noexcept {}

  // Listens on both ports; false, with the reason on stderr, when either cannot be.
  bool open(uring::ring& ring) {
    return listen(ring, discard_port, "discard", discard_) &&
           listen(ring, chargen_port, "chargen", chargen_);
  }

  // Spawns both accept loops on `ex` until `stop`.
  void start(exec::executor& ex, io::cancel_token stop) {
    ex.spawn(web_host::serve_bulk(*discard_, ex, ex, conn_pool, discard_stats_, false,
                                  web_host::bulk_sessions, stop));
    ex.spawn(web_host::serve_bulk(*chargen_, ex, ex, conn_pool, chargen_stats_, true,
                                  web_host::bulk_sessions, stop));
  }

  [[nodiscard]] const web_host::bulk_stats& discard_stats() const noexcept {
    return discard_stats_;
  }
  [[nodiscard]] const web_host::bulk_stats& chargen_stats() const noexcept {
    return chargen_stats_;
  }

private:
  // Listens on `port` into `out`; false after the refusal line ("test services: cannot
  // listen on port 9 (discard): ..."; services_linux_test.py reads it: change both).
  static bool listen(uring::ring& ring, std::uint16_t port, const char* service,
                     std::optional<listener_type<V6>>& out) {
    int error = 0;
    try {
      out.emplace(open_listener(ring, port));
      return true;
    } catch (const vtr::failure&) {
      error = errno; // what the failed setsockopt(2), bind(2) or listen(2) left
    }
    std::fprintf(stderr, "test services: cannot listen on port %u (%s): %s%s\n", unsigned{port},
                 service, std::strerror(error),
                 error == EACCES ? " (ports below 1024 need CAP_NET_BIND_SERVICE)" : "");
    return false;
  }
  static listener_type<V6> open_listener(uring::ring& ring, std::uint16_t port) {
    if constexpr (V6)
      return uring::tcp6_listener::listen(ring, io::ipv6_endpoint{io::ipv6_address::any(), port});
    else
      return uring::tcp_listener::listen(ring, io::ipv4_endpoint{io::ipv4_address::any(), port});
  }

  std::optional<listener_type<V6>> discard_, chargen_;     // from open
  web_host::bulk_stats discard_stats_{}, chargen_stats_{}; // the loops and sessions count here
};

// The part for web::test_services, its listeners dual-stack with web::ipv6 (`V6`).
template <bool V6>
struct services_part_for<true, V6> {
  using type = test_services_part<V6>;
};

} // namespace vtr::web::linux_host

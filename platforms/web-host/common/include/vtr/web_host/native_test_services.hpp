// The bulk test services a host on the native stack (UEFI, the twin) runs for
// web::test_services (options.hpp, decision 0104): TCP discard on port 9 and chargen on
// port 19 (bulk.hpp), web_host::bulk_sessions sessions each, their buffers from the host's
// connection pool and their frames from the host's. Each host wraps it in its option part
// (<vtr/web_host/host_test_services.hpp>).
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/core/panic.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/web_host/bulk.hpp>
#include <vtr/web_host/options.hpp>

namespace vtr::web_host {

inline constexpr std::uint16_t discard_port = 9;  // RFC 863
inline constexpr std::uint16_t chargen_port = 19; // RFC 864

// Discard and chargen on the native stack `st`, their sessions' frames from `Frames`.
template <class Frames>
class native_test_services {
public:
  // `ex`, `pool` and `frames` must outlive this. Listens on both ports of `st`; panics when
  // it cannot (the host sized the stack for them: a bug).
  native_test_services(net::stack& st, exec::executor& ex, buffer_pool& pool, Frames& frames)
      : discard_(listen_or_panic(st, discard_port)), chargen_(listen_or_panic(st, chargen_port)),
        ex_(&ex), pool_(&pool), frames_(&frames) {}
  native_test_services(const native_test_services&) = delete;
  native_test_services& operator=(const native_test_services&) = delete;

  // Both accept loops, until `stop`.
  vtr::task<void> run(io::cancel_token stop) {
    co_await when_all(serve_bulk(discard_, *ex_, *ex_, *pool_, discard_stats_, false, bulk_sessions,
                                 stop, *frames_),
                      serve_bulk(chargen_, *ex_, *ex_, *pool_, chargen_stats_, true, bulk_sessions,
                                 stop, *frames_));
  }

  // Closes both listeners, once run has ended: a host whose stack goes before this object
  // (the twin's) calls it while the stack is there.
  void close() noexcept {
    discard_.close();
    chargen_.close();
  }

  [[nodiscard]] const bulk_stats& discard_stats() const noexcept { return discard_stats_; }
  [[nodiscard]] const bulk_stats& chargen_stats() const noexcept { return chargen_stats_; }

private:
  static net::legacy::tcp_listener listen_or_panic(net::stack& st, std::uint16_t port) noexcept {
    auto listener = net::legacy::tcp_listen(st, port);
    if (!listener)
      vtr::panic("web host: a test service cannot listen on its port");
    return std::move(*listener);
  }

  net::legacy::tcp_listener discard_;
  net::legacy::tcp_listener chargen_;
  exec::executor* ex_;
  buffer_pool* pool_;
  Frames* frames_;
  bulk_stats discard_stats_{}, chargen_stats_{}; // the accept loops and sessions count here
};

} // namespace vtr::web_host

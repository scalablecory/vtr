// A web host's connection and response buffers for a server that waits for them instead of
// refusing (decisions 0122 and 0123): two growing pools whose releases publish one signal,
// the two sources over them, and the accept loops of a server whose listeners carry them.
// One signal for both pools: a release of either may give the page heap the pages the other
// was refused. Everything is on `executor`'s core.
//
// What wakes a waiting connection: a buffer of either pool given back, nothing else. Pages
// that anything else gives back to the page heap (TCP buffers, request arenas, coroutine
// frames, TLS slots, another pool) wake nobody. With no buffer of these pools outstanding, a
// waiting connection can stay until its deadline although pages came back.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/allocators/allocator.hpp>
#include <vtr/allocators/pages.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/http/source_stream.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/pools/notifying_buffer_pool.hpp>
#include <vtr/web_host/waiting_config.hpp>

namespace vtr::web_host {

// The pools, their signal and their sources, the pools' pages from `Pages`. Outlives every
// connection and every buffer a handler detached; the executor outlives its last waiter.
template <alloc::allocator Pages = alloc::pages>
class waiting_buffers {
  // The signal's waiters resume from the executor's ready list.
  struct ready_queue {
    using node_type = exec::schedule_node;
    exec::executor* executor;
    void post(node_type& node) noexcept { executor->post(node); }
    void unpost(node_type& node) noexcept { (void)executor->unpost(node); }
  };
  using signal_type = io::buffer_release_signal<ready_queue>;
  // Each pool's notifier: a release publishes.
  struct publish {
    signal_type* signal;
    void operator()() const noexcept { (*signal)(); }
  };
  using pool_type = notifying_paged_buffer_pool<publish, Pages>;

public:
  using source_type = io::waitable_buffer_source<pool_type, ready_queue>;
  // `Listener` with its streams carrying both sources.
  template <class Listener>
  using listener_type = http::source_listener<Listener, source_type, source_type>;

  // Pools of `connection_bytes` and `response_bytes` buffers; nothing is taken before the
  // first connection. Each page source outlives this.
  waiting_buffers(exec::executor& executor, std::uint32_t connection_bytes,
                  std::uint32_t response_bytes, Pages connection_pages = {},
                  Pages response_pages = {}) noexcept
      : queue_{&executor}, signal_(queue_),
        connections_(connection_bytes, publish{&signal_}, connection_pages),
        responses_(response_bytes, publish{&signal_}, response_pages),
        connection_source_(connections_, signal_), response_source_(responses_, signal_) {}
  waiting_buffers(const waiting_buffers&) = delete;
  waiting_buffers& operator=(const waiting_buffers&) = delete;

  [[nodiscard]] buffer_pool& conn_pool() noexcept { return connections_; }
  [[nodiscard]] buffer_pool& resp_pool() noexcept { return responses_; }

  // `inner` with its streams carrying both sources.
  template <class Listener>
  [[nodiscard]] listener_type<Listener> carry(Listener inner) noexcept {
    return listener_type<Listener>(std::move(inner), connection_source_, response_source_);
  }

  // http::serve over `listener`, which closes when the loop ends. The arguments after it are
  // http::serve's, and outlive the connections as they do there.
  template <class Listener, class Handler, class Frames>
  vtr::task<void> serve(Listener listener, Handler& handler, const waiting_config& cfg,
                        http::server_stats& stats, unsigned connections, io::cancel_token stop,
                        Frames& frames, alloc::arena_memory& memory) {
    auto carried = carry(std::move(listener));
    co_await http::serve_sources(carried, *queue_.executor, *queue_.executor, handler, cfg, stats,
                                 connections, stop, frames, memory);
  }
  // `server` (an https_server over listener_type<Listener>) over both listeners, which close
  // when its loops end; the arguments after them are its own.
  template <class Server, class Listener, class Handler, class Frames>
  vtr::task<void> serve(Server& server, Listener plain, Listener secure, Handler& handler,
                        const waiting_config& cfg, http::server_stats& stats, io::cancel_token stop,
                        Frames& frames, alloc::arena_memory& memory) {
    auto carried = carry(std::move(plain));
    auto carried_secure = carry(std::move(secure));
    co_await server.serve(carried, carried_secure, *queue_.executor, *queue_.executor, connections_,
                          responses_, handler, cfg, stats, stop, frames, memory);
  }

private:
  ready_queue queue_;
  signal_type signal_; // both pools' releases
  pool_type connections_;
  pool_type responses_;
  source_type connection_source_;
  source_type response_source_;
};

} // namespace vtr::web_host

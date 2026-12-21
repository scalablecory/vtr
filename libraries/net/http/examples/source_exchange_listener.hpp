// exchange_listener.hpp's listener with every buffer waited for instead of refused: each
// accepted socket is a uring::source_tcp_exchange_stream, which receives through a
// selected_buffer_ring over a source, and `waitable_pool` puts a pool, the signal its
// releases publish and its source together. Used by hello_exchange.cpp and
// tests/integration/http_sources_test.cpp. Hosted only, single core.
#pragma once

#include <utility>
#include <vtr/exec/executor.hpp>
#include <vtr/http/source_stream.hpp>
#include <vtr/io/legacy.hpp>
#include <vtr/io/stream_adapters.hpp>
#include <vtr/io/waitable_buffer_source.hpp>
#include <vtr/uring/selected_exchange.hpp>

namespace vtr::http::examples {

// The queue a release signal resumes its waiters through: the executor's ready list.
struct executor_queue {
  using node_type = exec::schedule_node;
  exec::executor* executor;
  void post(node_type& node) noexcept { executor->post(node); }
  void unpost(node_type& node) noexcept { (void)executor->unpost(node); }
};

// The notifier of a pool: each release publishes the pool's signal.
struct publish_release {
  io::buffer_release_signal<executor_queue>* signal;
  void operator()() const noexcept { (*signal)(); }
};

// One of the notifying pools with its source, on `executor`. It outlives every stream,
// connection and lease using it; the executor outlives it.
template <class Pool>
class waitable_pool {
public:
  using source_type = io::waitable_buffer_source<Pool, executor_queue>;

  // `make(notify)` returns the pool, which publishes through `notify`.
  template <class Make>
  waitable_pool(exec::executor& executor, Make make)
      : queue_{&executor}, signal_(queue_), pool_(make(publish_release{&signal_})),
        source_(pool_, signal_) {}
  explicit waitable_pool(exec::executor& executor)
      : waitable_pool(executor, [](publish_release notify) { return Pool(notify); }) {}
  waitable_pool(const waitable_pool&) = delete;
  waitable_pool& operator=(const waitable_pool&) = delete;

  [[nodiscard]] Pool& pool() noexcept { return pool_; }
  [[nodiscard]] source_type& source() noexcept { return source_; }

private:
  executor_queue queue_;                             // resumes the waiters
  io::buffer_release_signal<executor_queue> signal_; // published by every release
  Pool pool_;                                        // the buffers
  source_type source_;                               // what waits for them
};

// An io::stream_listener: exchange_listener over a selected ring. The ring outlives every
// accepted stream, and is the event loop's blocking source in place of the uring::ring.
template <class Source>
class source_exchange_listener {
public:
  using stream_type = io::stream_as_byte_stream<uring::source_tcp_exchange_stream<Source>>;
  using endpoint_type = io::ipv4_endpoint;

  source_exchange_listener(uring::tcp_listener inner,
                           uring::selected_buffer_ring<Source>& buffers) noexcept
      : inner_(std::move(inner)), buffers_(&buffers) {}

  // The inner listener's accept, its stream made an exchange stream when it resumes.
  class accept_awaiter {
  public:
    accept_awaiter(uring::tcp_listener& inner, io::cancel_token token,
                   uring::selected_buffer_ring<Source>& buffers) noexcept
        : inner_(inner.accept(token)), buffers_(&buffers) {}
    bool await_ready() noexcept { return inner_.await_ready(); }
    template <class H>
    auto await_suspend(H awaiting) noexcept {
      return inner_.await_suspend(awaiting);
    }
    // Throws: what the inner accept throws; std::bad_alloc for the stream's state.
    io::outcome<stream_type> await_resume() {
      io::outcome<uring::tcp_stream> got = inner_.await_resume();
      if (!got)
        return std::unexpected(got.error());
      return stream_type(uring::source_tcp_exchange_stream<Source>(std::move(*got), *buffers_));
    }

  private:
    decltype(std::declval<uring::tcp_listener&>().accept()) inner_;
    uring::selected_buffer_ring<Source>* buffers_; // where the accepted stream receives
  };

  // accept's values are the inner listener's (io::is_accept_outcome).
  accept_awaiter accept(io::cancel_token token = {}) noexcept { return {inner_, token, *buffers_}; }
  [[nodiscard]] endpoint_type local_endpoint() const noexcept { return inner_.local_endpoint(); }
  void close() noexcept { inner_.close(); }

private:
  uring::tcp_listener inner_;
  uring::selected_buffer_ring<Source>* buffers_; // where every accepted stream receives
};

// That listener in the old form the server takes (io::legacy_listener), its streams
// carrying the sources of the server's own buffers.
template <class Receives, class Requests, class Responses>
auto listen_with_sources(uring::ring& ring, io::ipv4_endpoint at,
                         uring::selected_buffer_ring<Receives>& buffers, Requests& requests,
                         Responses& responses) {
  using listener_type = source_exchange_listener<Receives>;
  static_assert(io::stream_listener<listener_type>);
  return source_listener(io::legacy_listener<listener_type>(
                             listener_type(uring::tcp_listener::listen(ring, at), buffers)),
                         requests, responses);
}

} // namespace vtr::http::examples

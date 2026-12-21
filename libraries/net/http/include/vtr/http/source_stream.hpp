// Selects waiting for HTTP buffers (sources.hpp): a stream and a listener that carry the
// request and response sources, and `serve` and `serve_connection` over them, which take
// the pools from the sources, so the two cannot disagree. The sources are referenced:
// they, their providers, release signals and queues outlive the listener, every stream it
// accepted, every connection serving one and every buffer a handler kept (detach), all on
// one core. Closing a stream or a listener ends its own waits, never the shared sources.
#pragma once

#include <coroutine>
#include <expected>
#include <type_traits>
#include <utility>
#include <vtr/http/server.hpp>
#include <vtr/http/sources.hpp>

namespace vtr::http {

// `Stream` carrying the http_sources capability; its reads, writes, close and everything
// else it offers are Stream's own.
template <io::byte_stream Stream, http_storage_source RequestSource,
          http_storage_source ResponseSource>
class source_stream : public Stream {
public:
  // Throws: what Stream's move throws.
  source_stream(Stream&& stream, RequestSource& requests,
                ResponseSource& responses) noexcept(std::is_nothrow_move_constructible_v<Stream>)
      : Stream(std::move(stream)), requests_(&requests), responses_(&responses) {}

  [[nodiscard]] RequestSource& http_request_source() const noexcept { return *requests_; }
  [[nodiscard]] ResponseSource& http_response_source() const noexcept { return *responses_; }
  // For http::connection only.
  [[nodiscard]] source_state& http_source_state() noexcept { return state_; }

private:
  RequestSource* requests_;   // connection buffers, and those a handler detaches
  ResponseSource* responses_; // response buffers, error responses included
  source_state state_;        // the serving connection's
};

// `Listener` whose accepted streams carry the sources. Everything else is Listener's own.
template <io::stream_listener Listener, http_storage_source RequestSource,
          http_storage_source ResponseSource>
class source_listener : public Listener {
public:
  using stream_type = source_stream<typename Listener::stream_type, RequestSource, ResponseSource>;

  // Throws: what Listener's move throws.
  source_listener(Listener&& listener, RequestSource& requests, ResponseSource& responses) noexcept(
      std::is_nothrow_move_constructible_v<Listener>)
      : Listener(std::move(listener)), requests_(&requests), responses_(&responses) {}

  // Listener's accept, its stream given the sources when it resumes.
  class accept_awaiter {
  public:
    accept_awaiter(source_listener& from, io::cancel_token token)
        : accept_(static_cast<Listener&>(from).accept(token)), requests_(from.requests_),
          responses_(from.responses_) {}
    accept_awaiter(const accept_awaiter&) = delete;
    accept_awaiter& operator=(const accept_awaiter&) = delete;

    bool await_ready() noexcept { return accept_.await_ready(); }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> waiter) noexcept {
      return accept_.await_suspend(waiter);
    }
    // The values and throws are those of Listener's accept.
    io::outcome<stream_type> await_resume() {
      auto accepted = accept_.await_resume();
      if (!accepted)
        return std::unexpected(accepted.error());
      return stream_type(std::move(*accepted), *requests_, *responses_);
    }

  private:
    decltype(std::declval<Listener&>().accept(io::cancel_token{})) accept_;
    RequestSource* requests_;   // the listener's, for the stream
    ResponseSource* responses_; // likewise
  };
  accept_awaiter accept(io::cancel_token token = {}) { return {*this, token}; }

  [[nodiscard]] RequestSource& http_request_source() const noexcept { return *requests_; }
  [[nodiscard]] ResponseSource& http_response_source() const noexcept { return *responses_; }

private:
  RequestSource* requests_;   // every accepted stream's
  ResponseSource* responses_; // every accepted stream's, and the over-capacity 503's
};

// serve_connection() for a stream with the capability, its pools the sources' providers.
// `frames_and_memory`: nothing, a frame allocator, or that and an alloc::arena_memory, as
// serve_connection's last arguments (each outlives the connection).
template <http_sources Stream, io::timer_service Timers, class Handler, class... Storage>
vtr::task<void> serve_connection_sources(Stream stream, Timers& timers, Handler& handler,
                                         const server_config& cfg, server_stats& stats,
                                         io::cancel_token stop, Storage&... frames_and_memory) {
  buffer_pool& requests = stream.http_request_source().provider();
  buffer_pool& responses = stream.http_response_source().provider();
  return serve_connection(std::move(stream), timers, requests, responses, handler, cfg, stats, stop,
                          frames_and_memory...);
}

// serve() for a listener whose streams carry the capability (source_listener), the pools
// the providers of its sources. A connection over `max_connections` gets the 503 from one
// try of the response provider, as serve() does; it is never made to wait. Every other
// argument is as serve()'s.
template <io::stream_listener Listener, io::timer_service Timers, class Handler, spawner Spawner,
          class... Storage>
  requires http_sources<typename Listener::stream_type>
vtr::task<void> serve_sources(Listener& listener, Timers& timers, Spawner& sp, Handler& handler,
                              const server_config& cfg, server_stats& stats,
                              unsigned max_connections, io::cancel_token stop,
                              Storage&... frames_and_memory) {
  buffer_pool& requests = listener.http_request_source().provider();
  buffer_pool& responses = listener.http_response_source().provider();
  return serve(listener, timers, sp, requests, responses, handler, cfg, stats, max_connections,
               stop, frames_and_memory...);
}

} // namespace vtr::http

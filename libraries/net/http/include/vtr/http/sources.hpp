// The storage capability a byte stream may carry for the HTTP server (decision 0122, over the
// sources of 0120 and 0121): the sources its request and response buffers come from, which a
// connection waits on when they are exhausted instead of refusing the peer. `server.hpp` asks for
// the whole capability by one concept, `http_sources`; a stream with none of it is served from the
// pools as before, and a stream with only part of it does not compile. `source_stream.hpp` has the
// stream, the listener and the `serve` that select it.
//
// What a selected connection waits for, and for how long:
// - Its request buffer and the first byte share one absolute `idle_timeout` from the
//   connection's start. When it passes, or the server stops, the connection closes without
//   a response. While no request buffer is held the stream is not read, so a peer that
//   closes is noticed only once the wait ends.
// - A buffered or awaited response shares one absolute `write_timeout` across the wait for
//   its buffer, the handler (its stop is requested then) and the sends.
// - Each write a streaming handler makes shares one `write_timeout` across every buffer it
//   waits for and every send it makes.
// - A pipelined response held back to leave with the next one has a budget of its own: it
//   leaves in the next one's send only while that has its whole `write_timeout`, within a
//   millisecond, else in a send before it with a `write_timeout` from there. A response
//   past its deadline is dropped, never held.
// Nothing restarts once a buffer is had. A wait that runs out closes the connection without
// a response, counted in server_stats::timeouts. Detaching a request, an error response,
// the over-capacity 503 and the closing linger never wait: they try the source's provider
// once.
#pragma once

#include <concepts>
#include <cstdint>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/error.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

namespace vtr::http {

// A buffer source a connection can wait on (io::waitable_buffer_source): `provider()` is
// the pool every buffer comes from, also tried without waiting; `acquire(headroom, token)`
// gives a buffer, waits while there is none, and returns `canceled` for the token. An
// `out_of_space` or `io_failure` it throws (its memory or device failed) is a refusal, as
// an empty pool is without a source: 503 where one can still be sent, counted in
// server_stats::no_buffer, which with sources counts nothing else. Any other exception
// leaves the connection, as a contract violation or std::bad_alloc does anywhere in it.
template <class Source>
concept http_storage_source =
    requires(Source& source, std::uint32_t headroom, io::cancel_token token) {
      { source.provider() } -> std::convertible_to<buffer_pool&>;
      { source.acquire(headroom, token) } -> std::same_as<vtr::task<io::outcome<vtr::lease>>>;
    };

// What one connection keeps between its waits: the deadlines that a wait shares with the
// work after it, and the buffer a wait got until its user takes it. Changed only by the
// connection serving the stream that holds it.
class source_state {
public:
  // The wait for the connection's request buffer starts; the first request's idle wait
  // ends at the same instant.
  void begin_idle(time::instant until) noexcept {
    idle_until_ = until;
    idle_pending_ = true;
  }
  // When the next request's first byte is due: the connection's own deadline once, then
  // `otherwise`.
  [[nodiscard]] time::instant idle_deadline(time::instant otherwise) noexcept {
    return std::exchange(idle_pending_, false) ? idle_until_ : otherwise;
  }

  // A buffered or awaited response starts, or a streaming handler's write: every wait and
  // send until it ends is due at `until`.
  void begin_response(time::instant until) noexcept { begin(budget::response, until); }
  void begin_write(time::instant until) noexcept { begin(budget::write, until); }
  void end_response() noexcept { budget_ = budget::none; }
  // A streaming handler's write is over; a response's deadline stays.
  void end_write() noexcept {
    if (budget_ == budget::write)
      budget_ = budget::none;
  }
  // A held response's own send (see may_join_held) is over.
  void end_held() noexcept { held_ = false; }
  // When a send that starts now is due: the deadline under way, else `otherwise`.
  [[nodiscard]] time::instant send_deadline(time::instant otherwise) const noexcept {
    return held_ || budget_ == budget::none ? otherwise : until_;
  }
  [[nodiscard]] bool expired(time::instant now) const noexcept {
    return !held_ && budget_ != budget::none && now >= until_;
  }
  // Whether a held response may leave with bytes sent now: only while that send has the
  // whole of `full`, to a millisecond (its deadline has just begun, or there is none).
  // Otherwise the held response goes alone, in a send that the deadline under way neither
  // shortens nor refuses, until end_held.
  [[nodiscard]] bool may_join_held(time::duration full, time::instant now) noexcept {
    held_ = budget_ != budget::none && now + full > until_ + time::milliseconds(1);
    return !held_;
  }

  vtr::lease storage; // what the last wait got, until its user takes it

private:
  enum class budget : std::uint8_t { none, response, write };
  void begin(budget kind, time::instant until) noexcept {
    budget_ = kind;
    until_ = until;
  }
  time::instant idle_until_{};   // the request buffer's and the first byte's deadline
  time::instant until_{};        // of the response or write under way
  bool idle_pending_ = false;    // idle_until_ still bounds the next first byte
  bool held_ = false;            // the send under way is a held response's own
  budget budget_ = budget::none; // what until_ belongs to
};

// A stream that carries the capability: both sources and the connection's state.
template <class Stream>
concept http_sources = requires(Stream& stream) {
  { stream.http_request_source() } noexcept;
  { stream.http_response_source() } noexcept;
  { stream.http_source_state() } noexcept -> std::same_as<source_state&>;
  requires http_storage_source<std::remove_reference_t<decltype(stream.http_request_source())>>;
  requires http_storage_source<std::remove_reference_t<decltype(stream.http_response_source())>>;
};

namespace detail {
// Whether `Stream` has any member of the capability, whatever its signature: with
// `http_sources` false, a mistake that must not select the ordinary path in silence.
template <class Stream>
concept names_http_sources =
    requires { &Stream::http_request_source; } || requires { &Stream::http_response_source; } ||
    requires { &Stream::http_source_state; } ||
    requires(Stream& stream) { stream.http_request_source(); } ||
    requires(Stream& stream) { stream.http_response_source(); } ||
    requires(Stream& stream) { stream.http_source_state(); };

// How a connection's wait for a buffer ended: with one (in source_state::storage), with
// the source refusing (it threw), or at the deadline or the server's stop.
enum class storage_wait : std::uint8_t { ready, refused, ended };

// Panics unless the pools a connection was given are the providers of its stream's sources.
template <http_sources Stream>
void check_providers(Stream& stream, const buffer_pool& requests,
                     const buffer_pool& responses) noexcept {
  const buffer_pool& request_provider = stream.http_request_source().provider();
  const buffer_pool& response_provider = stream.http_response_source().provider();
  if (&requests != &request_provider)
    vtr::panic("http: the request pool is not the provider of the stream's request source");
  if (&responses != &response_provider)
    vtr::panic("http: the response pool is not the provider of the stream's response source");
}
} // namespace detail

} // namespace vtr::http

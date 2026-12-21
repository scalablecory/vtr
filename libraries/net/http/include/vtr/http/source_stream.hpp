// Optional HTTP storage binding carried by a selected byte stream. Sources, their
// providers, release signals and queues outlive the stream, every connection using
// it, pending operations and delivered/detached leases on their owning core.
// Synchronous detach, rejection, error and close scratch use these same providers;
// they deliberately do not await storage recovery.
#pragma once

#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/pools/buffer_pool.hpp>

namespace vtr::http {

// A byte stream with explicit request and response storage capabilities. Transport
// ownership and terminal-completion behavior remain those of Stream.
template <io::byte_stream Stream, class RequestSource, class ResponseSource>
class source_stream : public Stream {
public:
  // Moving Stream may throw what its move constructor throws. Sources are referenced.
  source_stream(Stream stream, RequestSource& requests, ResponseSource& responses)
      : Stream(std::move(stream)), requests_(&requests), responses_(&responses) {}
  [[nodiscard]] RequestSource& http_request_source() noexcept { return *requests_; }
  [[nodiscard]] ResponseSource& http_response_source() noexcept { return *responses_; }
  // A mismatched independently supplied provider is a composition contract violation.
  void http_validate_pools(buffer_pool& requests, buffer_pool& responses) noexcept {
    VTR_ASSERT(&requests == &requests_->provider());
    VTR_ASSERT(&responses == &responses_->provider());
  }
  // Wait under the initial idle budget. Cancellation/expiration quietly closes HTTP.
  // Throws: what the source acquisition throws. No input bytes have been consumed.
  template <io::timer_service Timers>
  vtr::task<vtr::lease> http_acquire_request(Timers& timers, time::duration idle,
                                             io::cancel_token stop) {
    const auto until = timers.now() + idle;
    initial_deadline_ = until;
    io::linked_cancel_source waiting(stop);
    typename Timers::deadline deadline(timers, waiting.source(), until);
    auto acquired = co_await requests_->acquire(0, waiting.token());
    if (!acquired || waiting.token().requested() || timers.now() >= until)
      co_return vtr::lease{};
    co_return std::move(*acquired);
  }
  // Consume the initial connection budget once; keep-alive requests get normal idle time.
  time::instant http_idle_deadline(time::instant now, time::duration idle) noexcept {
    if (initial_idle_) {
      initial_idle_ = false;
      return initial_deadline_;
    }
    return now + idle;
  }

private:
  RequestSource* requests_;          // actual provider for request storage and detached leases
  ResponseSource* responses_;        // actual provider for buffered and streaming responses
  time::instant initial_deadline_{}; // source wait and first-byte absolute deadline
  bool initial_idle_ = true;         // consumed by the first request's idle phase
};

} // namespace vtr::http

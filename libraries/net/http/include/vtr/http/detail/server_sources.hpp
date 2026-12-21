// The waits of a connection whose stream carries the sources of its buffers (sources.hpp's
// http_sources): for its request buffer, for a response buffer, and an awaited handler's
// stop with the response's deadline. Part of server.hpp, which includes it after the
// class; included first, it includes server.hpp. Instantiated only for such a stream.
#pragma once

#include <vtr/http/server.hpp> // IWYU pragma: keep

namespace vtr::http {

// The server's stop and the peer's drop, as io::linked_cancel_source, and the response's
// deadline once bound() is called.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
class connection<Stream, Timers, Handler, Frames>::bounded_stop {
public:
  explicit bounded_stop(io::cancel_token parent) noexcept : linked_(parent) {}
  void bound(Timers& timers, time::instant until) noexcept {
    deadline_.emplace(timers, linked_.source(), until);
  }
  io::cancel_source& source() noexcept { return linked_.source(); }
  io::cancel_token token() noexcept { return linked_.token(); }

private:
  io::linked_cancel_source linked_;
  std::optional<typename Timers::deadline> deadline_; // disarmed before linked_ goes
};

// Waits for a buffer of `source` until `until` or the server's stop, and leaves it in the
// stream's source_state::storage. A buffer that arrives after either goes straight back:
// the work it was for no longer has the time.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
template <class Source>
auto connection<Stream, Timers, Handler, Frames>::wait_storage(Source& source,
                                                               std::uint32_t headroom,
                                                               time::instant until)
    -> vtr::task<detail::storage_wait> {
  io::linked_cancel_source waiting(stop_);
  typename Timers::deadline due(*t_, waiting.source(), until);
  // A failure of the source's memory or device is a refusal (decision 0096 item 16: nothing
  // above the connection would take the throw), acted on after the catch. Any other throw
  // leaves the connection: a headroom the source's buffers cannot hold is the composition's
  // mistake, and the task's panic says so.
  bool refused = false;
  try {
    auto acquired = co_await source.acquire(headroom, waiting.token());
    if (acquired && !waiting.token().requested() && t_->now() < until) {
      s_->http_source_state().storage = std::move(*acquired);
      co_return detail::storage_wait::ready;
    }
  } catch (const vtr::out_of_space&) {
    refused = true;
  } catch (const vtr::io_failure&) {
    refused = true;
  }
  co_return refused ? detail::storage_wait::refused : detail::storage_wait::ended;
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::wait_request()
    -> vtr::task<detail::storage_wait> {
  const time::instant until = t_->now() + cfg_->idle_timeout;
  s_->http_source_state().begin_idle(until);
  const auto got = co_await wait_storage(s_->http_request_source(), 0, until);
  if (got == detail::storage_wait::ended && !stop_.requested())
    ++stats_->timeouts;
  co_return got; // run() counts a refusal in no_buffer
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
auto connection<Stream, Timers, Handler, Frames>::wait_response(std::uint32_t headroom)
    -> vtr::task<detail::storage_wait> {
  // A held response holds a buffer of the same source, which this wait could then wait
  // for in vain: it goes out first when there is no other.
  if (!held_.empty()) {
    vtr::lease free = resp_pool_->try_acquire(headroom);
    if (!free.empty()) {
      s_->http_source_state().storage = std::move(free);
      co_return detail::storage_wait::ready;
    }
    const bool sent = co_await send_held();
    if (!sent)
      co_return detail::storage_wait::ended;
  }
  const auto got = co_await wait_storage(s_->http_response_source(), headroom, send_deadline());
  if (got == detail::storage_wait::refused)
    ++stats_->no_buffer;
  else if (got == detail::storage_wait::ended && !stop_.requested())
    ++stats_->timeouts;
  co_return got;
}

// A held response was finished in its own time: the deadline under way, the next
// response's, neither shortens this send nor refuses it.
template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
vtr::task<bool> connection<Stream, Timers, Handler, Frames>::send_held() {
  io::linked_cancel_source src(stop_);
  typename Timers::deadline due(*t_, src.source(), t_->now() + cfg_->write_timeout);
  auto&& frames = coroutine_frame_allocator();
  auto sent = co_await io::send_owned(std::allocator_arg, frames, *s_, std::move(held_),
                                      src.token(), io::write_option::none);
  co_return sent.status.has_value();
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::begin_response() noexcept {
  s_->http_source_state().begin_response(t_->now() + cfg_->write_timeout);
}

template <io::byte_stream Stream, io::timer_service Timers, class Handler, class Frames>
void connection<Stream, Timers, Handler, Frames>::begin_write() noexcept {
  s_->http_source_state().begin_write(t_->now() + cfg_->write_timeout);
}

} // namespace vtr::http

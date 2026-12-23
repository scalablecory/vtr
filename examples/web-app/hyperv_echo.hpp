// TCP echo (RFC 862, port 7) for the Hyper-V composition's test image: what a peer sends
// comes back, so the peer can compare every byte that the image received with what it sent.
// Discard only counts them. tools/hyperv/hv_traffic.py is that peer.
#pragma once

#include <cstdint>
#include <utility>
#include <vtr/coro/task.hpp>
#include <vtr/io/accept_gate.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/web_host/bulk.hpp>

namespace web_app::hyperv {

inline constexpr std::uint16_t echo_port = 7;

// One session, until the peer has sent all it has, `stop`, or 30 s in which a read or the
// write of what it read makes no progress (bulk_idle_timeout). It has one buffer of `pool`
// and reads no more until the peer has taken that back: a peer that sends without reading
// is held by its window.
template <vtr::io::byte_stream Stream, vtr::io::timer_service Timers>
vtr::task<void> echo_session(Stream stream, Timers& timers, vtr::buffer_pool& pool,
                             vtr::io::cancel_token stop) {
  vtr::lease buffer = pool.try_acquire();
  while (!buffer.empty()) {
    buffer.clear();
    vtr::io::linked_cancel_source source(stop);
    const typename Timers::deadline deadline(timers, source.source(),
                                             timers.now() + vtr::web_host::bulk_idle_timeout);
    auto got = co_await stream.read(std::move(buffer), source.token());
    if (!got.status || *got.status == 0)
      break;
    auto sent = co_await vtr::io::write_all(stream, std::move(got.buffer), source.token());
    if (!sent.status)
      break;
    buffer = std::move(sent.buffer);
  }
  stream.close();
}

// Serves echo on `listener` until `stop`, one session after another: the next peer waits in
// the listener's queue. All outlive the task.
template <vtr::io::stream_listener Listener, vtr::io::timer_service Timers>
vtr::task<void> serve_echo(Listener& listener, Timers& timers, vtr::buffer_pool& pool,
                           vtr::io::cancel_token stop) {
  vtr::io::accept_gate gate;
  std::uint64_t accept_errors = 0;
  while (!stop.requested()) {
    auto accepted = co_await listener.accept(stop);
    if (accepted) {
      co_await echo_session(std::move(*accepted), timers, pool, stop);
      continue;
    }
    const bool again = co_await gate.after(accepted.error(), timers, vtr::web_host::accept_backoff,
                                           0, accept_errors, stop);
    if (!again)
      co_return;
  }
}

} // namespace web_app::hyperv

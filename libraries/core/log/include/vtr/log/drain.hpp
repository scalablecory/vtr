// The drain task (decision 0108 items 21 and 22): runs on core 0 until `stop`, writing
// each record to every sink in order. It yields to the scheduler after every
// `drain_batch` records, so a burst of records cannot hold the core; with every ring
// empty it sleeps until a record arrives (core 0's records wake it at once; with
// `cores` above 1 it also looks at the other rings every `remote_poll`).
//
// A sending sink's send is awaited; when it throws a vtr::failure the drain counts it,
// sleeps `failure_pause` (a failing sink is not retried in a spin), and goes on: that
// record is lost for that sink only. Records that arrive meanwhile wait in the rings, and
// what does not fit is dropped and reported, so the callers never wait for a sink.
//
// On `stop` it returns at its next suspension or between records; records still in the
// rings stay there (a host that wants them flushes with drain_some).
//
// The scheduler is any io::timer_service with a `yield()` (exec::executor is one).
// Frames: one for drain(), plus a sending sink's own per send.
#pragma once

#include <concepts>
#include <cstddef>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/time/time.hpp>

namespace vtr::log {

inline constexpr std::size_t drain_batch = 8;

// What the drain needs from its scheduler: sleeps and a yield.
template <class S>
concept drain_scheduler = io::timer_service<S> && requires(S& s) {
  { s.yield() } -> io::awaiter_of<void>;
};

namespace detail {

// Registers the drain's wake-up source with the logger for one wait, and takes it back
// however the wait ends (a frame destroyed while waiting included), so a later record
// never wakes a source that is gone.
template <class Logger>
class waker_guard {
public:
  waker_guard(Logger& lg, io::cancel_source& src) noexcept : lg_(&lg) { lg.set_waker(&src); }
  waker_guard(const waker_guard&) = delete;
  waker_guard& operator=(const waker_guard&) = delete;
  ~waker_guard() { lg_->set_waker(nullptr); }

private:
  Logger* lg_;
};

// Delivers `r` to every sink in order, awaiting the sending ones. Returns false when a
// send threw (counted), so the caller pauses.
template <class Logger>
vtr::task<bool> deliver_all(Logger& lg, const record& r, io::cancel_token stop) {
  bool ok = true;
  for (std::size_t i = 0; i < Logger::sinks_type::count; ++i) {
    vtr::task<void> pending = lg.sinks().deliver(i, r, stop);
    if (!pending.valid())
      continue;
    bool failed = false;
    try {
      co_await std::move(pending);
    } catch (const vtr::failure&) {
      failed = true;
    }
    if (failed) {
      lg.count_sink_failure();
      ok = false;
    }
  }
  co_return ok;
}

} // namespace detail

// Drains `lg` until `stop`. Run it as a detached task on core 0.
template <class Logger, drain_scheduler S>
vtr::task<void> drain(Logger& lg, S& sched, io::cancel_token stop) {
  using cfg = typename Logger::config_type;
  std::size_t since_yield = 0;
  while (!stop.requested()) {
    const record* r = lg.next();
    if (r == nullptr) {
      since_yield = 0;
      io::linked_cancel_source wake(stop);
      time::instant until = time::instant::max();
      if constexpr (Logger::cores > 1)
        until = sched.now() + cfg::remote_poll;
      const detail::waker_guard<Logger> guard(lg, wake.source());
      co_await io::pause_until(sched, until, wake.token());
      continue;
    }
    if constexpr (Logger::sinks_type::any_sending) {
      const bool ok = co_await detail::deliver_all(lg, *r, stop);
      lg.consume();
      if (!ok)
        co_await io::pause_until(sched, sched.now() + cfg::failure_pause, stop);
    } else {
      lg.sinks().write_all(*r);
      lg.consume();
    }
    if (++since_yield == drain_batch) {
      since_yield = 0;
      co_await sched.yield();
    }
  }
}

} // namespace vtr::log

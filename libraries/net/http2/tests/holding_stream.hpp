// A layer below the server that holds each byte written with io::more until a write without it, as
// long as io/concepts.hpp permits: what the server forgets to redeem never arrives. It notes each
// write, and each read that began while a promise was open, and tells io::write from io::flush.
#pragma once

#include <coroutine>
#include <cstddef>
#include <cstdint>
#include <span>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/sim/devices.hpp>

namespace http2_twin {

// What a holding_stream was given.
struct layer_log {
  struct one_write {
    std::size_t bytes;
    vtr::io::write_level level;
    vtr::time::instant at;
  };
  const vtr::sim::world* clock = nullptr;
  // Set by a test: a write with io::more takes half of its bytes, and the one that is
  // `refuses_at`-th of them (from 0) fails.
  bool halves = false;
  int refuses_at = -1;
  bool broken = false; // set by a test: every write fails from now on
  // Set by a test: every write with io::flush fails, at once or after the three rounds of `slow`.
  bool fails_flush = false, fails_late = false;
  // Set by a test: a write without io::more takes three rounds of this executor's ready tasks.
  vtr::exec::executor* slow = nullptr;
  bool slow_more = false; // one with io::more too, once it has the bytes
  bool writing = false;   // such a write is under way
  // Set by a test: one with io::write is kept as well, until the next flush or end, and a close
  // drops it. That is TLS above a TCP that takes nothing, whose client reads once it has ended.
  bool keeps_writes = false;
  std::vector<one_write> writes;
  std::vector<std::byte> held; // written with io::more, and not passed on yet
  bool owed = false;           // the last write was io::more
  int waits_while_owed = 0;    // reads that began then: the server waits for its client
  int ends_while_owed = 0;
  // All bytes that were given so far, and how many of them had to be on the wire: those up to the
  // last write with io::flush that has ended. TCP may keep the others until its turn ends, which a
  // task that computes puts off.
  std::uint64_t given = 0, flushed = 0;
  [[nodiscard]] bool on_the_wire() const noexcept { return flushed == given; }
};

class holding_stream {
  using done = vtr::io::completion<std::size_t>;

public:
  holding_stream(vtr::sim::legacy::stream below, layer_log& log) noexcept
      : below_(std::move(below)), log_(&log) {}

  auto read(vtr::lease buffer, vtr::io::cancel_token token = {}) {
    log_->waits_while_owed += log_->owed;
    return below_.read(std::move(buffer), token);
  }

  // A task that is awaited as an awaiter, as the concept asks.
  struct write_op {
    vtr::task<done> task;
    decltype(std::declval<vtr::task<done>>().template operator co_await <0>()) inner {};
    bool await_ready() const noexcept { return false; }
    template <class Promise>
    auto await_suspend(std::coroutine_handle<Promise> caller) {
      inner = std::move(task).template operator co_await <0>();
      return inner.await_suspend(caller);
    }
    done await_resume() { return inner.await_resume(); }
  };
  write_op write(vtr::lease buffer, vtr::io::cancel_token token = {},
                 vtr::io::write_mode mode = vtr::io::write) {
    return {pass(std::move(buffer), token, mode)};
  }
  auto shutdown_write() {
    log_->ends_while_owed += log_->owed;
    return below_.shutdown_write();
  }
  void close() { below_.close(); }

private:
  vtr::task<done> pass(vtr::lease buffer, vtr::io::cancel_token token, vtr::io::write_mode mode) {
    if (log_->broken || (log_->fails_flush && mode.level() == vtr::io::flush)) {
      log_->owed = false;
      co_return done{std::unexpected(vtr::io::error::connection_reset), std::move(buffer)};
    }
    std::span<const std::byte> bytes = buffer.bytes();
    if (mode.level() == vtr::io::more) {
      if (log_->refuses_at >= 0 && log_->refuses_at-- == 0) {
        log_->owed = false; // a stream that failed owes nobody a byte
        co_return done{std::unexpected(vtr::io::error::connection_reset), std::move(buffer)};
      }
      if (log_->halves)
        bytes = bytes.first((bytes.size() + 1) / 2);
    }
    log_->writes.push_back({bytes.size(), mode.level(), log_->clock->now()});
    log_->held.insert(log_->held.end(), bytes.begin(), bytes.end());
    log_->owed = mode.level() == vtr::io::more;
    const std::size_t size = bytes.size();
    log_->given += size;
    if (log_->owed && !log_->slow_more)
      co_return done{size, std::move(buffer)};
    if (log_->slow != nullptr) {
      log_->writing = true;
      for (int i = 0; i < 3; ++i)
        co_await log_->slow->yield();
      log_->writing = false;
    }
    if (log_->fails_late && mode.level() == vtr::io::flush)
      co_return done{std::unexpected(vtr::io::error::connection_reset), std::move(buffer)};
    if (log_->owed || (log_->keeps_writes && mode.level() != vtr::io::flush && !mode.ends()))
      co_return done{size, std::move(buffer)};
    if (mode.ends() && log_->held.empty()) // (write_all writes nothing for no bytes)
      (void)below_.shutdown_write();
    std::vector<std::byte> all = std::exchange(log_->held, {});
    vtr::lease together = vtr::lease::borrow(all);
    together.commit(static_cast<std::uint32_t>(all.size()));
    auto sent = co_await vtr::io::write_all(below_, std::move(together), token, mode);
    if (!sent.status)
      co_return done{std::unexpected(sent.status.error()), std::move(buffer)};
    if (mode.level() == vtr::io::flush)
      log_->flushed = log_->given; // one write at a time: nothing was given meanwhile
    co_return done{size, std::move(buffer)};
  }

  vtr::sim::legacy::stream below_;
  layer_log* log_;
};

} // namespace http2_twin

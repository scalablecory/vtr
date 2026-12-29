// The requests of a set rate, for all threads together: one line of people, and whichever thread
// has a place for the next takes it. So a request waits only while no connection of any thread is
// free, and what is measured does not depend on how many threads measure it.
//
// A thread with an idle connection takes the next moment before it has come, and sleeps until
// then: at that moment no other thread has to be woken. It takes one at a time, so the threads
// take turns. A thread whose connections all have something under way (several requests at once
// on each) takes a moment only when it has come and nobody has a connection with fewer.
#pragma once

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <optional>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/time/time.hpp>

#include "schedule.hpp"

namespace load {

// May be used by several threads at once.
class arrivals {
  using instant = vtr::time::instant;

public:
  // What a thread says that has no place at all.
  static constexpr std::size_t full = std::numeric_limits<std::size_t>::max();
  // How long a thread leaves a moment that has come to one with a better place.
  static constexpr vtr::time::duration courtesy = vtr::time::microseconds(10);

  arrivals(double rate, std::uint64_t seed, std::size_t threads)
      : rate_(rate), seed_(seed), fewest_(threads) {
    for (auto& each : fewest_)
      each.store(full, std::memory_order_relaxed);
  }

  // People come from `start` on, and those before `end` are served. Each thread calls it, with
  // the same times, before it asks for anything.
  void begin(instant start, instant end) {
    const std::lock_guard lock(guard_);
    if (!line_)
      line_.emplace(rate_, start, seed_);
    end_ = end;
  }

  // The thread's best place: so many requests are under way on the connection that has it.
  void best_place(std::size_t thread, std::size_t fewest) noexcept {
    fewest_[thread].store(fewest, std::memory_order_relaxed);
  }

  struct turn {
    enum class kind : std::uint8_t {
      take, // the request that is due at `when`, perhaps still to come, is this thread's
      wait, // ask again at `when`
      over, // nobody comes any more
    } what;
    instant when{};
  };
  // For a thread that has a place, and has said which.
  turn next(std::size_t thread, instant now) {
    const std::size_t mine = fewest_[thread].load(std::memory_order_relaxed);
    VTR_ASSERT(mine != full);
    const std::lock_guard lock(guard_);
    if (line_->next() >= end_)
      return {turn::kind::over};
    if (mine != 0) {
      if (line_->next() > now)
        return {turn::kind::wait, line_->next()};
      if (std::any_of(fewest_.begin(), fewest_.end(), [mine](const auto& each) {
            return each.load(std::memory_order_relaxed) < mine;
          }))
        return {turn::kind::wait, now + courtesy};
    }
    return {turn::kind::take, line_->take()};
  }

  [[nodiscard]] bool over() {
    const std::lock_guard lock(guard_);
    return !line_ || line_->next() >= end_;
  }
  // After the run: one that nobody took.
  std::optional<instant> left_over() {
    const std::lock_guard lock(guard_);
    if (!line_ || line_->next() >= end_)
      return std::nullopt;
    return line_->take();
  }

private:
  double rate_;
  std::uint64_t seed_;
  std::mutex guard_; // of line_ and end_
  std::optional<schedule> line_;
  instant end_{};
  std::vector<std::atomic<std::size_t>> fewest_; // of each thread, as best_place() had it last
};

} // namespace load

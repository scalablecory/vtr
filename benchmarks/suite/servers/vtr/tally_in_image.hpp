// tally.hpp for an image, where no core can wake another one's program (sync::mailbox has no
// doorbell there): each looks from time to time whether one of them asks.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>

#include "in_arena.hpp"
#include "models.hpp"

namespace shop {

using namespace vtr;

// The questions so far, and what each core has said last. One for all cores.
struct notice_board {
  struct answer {
    std::uint64_t question = 0; // and to all before it
    counters said{};
    core_work did{};
  };
  std::uint64_t questions = 0;
  std::array<answer, 64> answers{}; // net::run_on_every_core has no more cores
};
using post_office = sync::guarded<notice_board>;

// A core's part in this.
class tally {
public:
  // `network` is that of net::run_on_every_core, and outlives it. It says besides what its core
  // did, work(), and how many frames went between the cores, frames_between_cores().
  template <class Network>
  explicit tally(Network& network)
      : loop_(&network.loop()), ending_(network.core().stop()), core_(network.core().index()),
        cores_(network.core().count()), network_(&network),
        did_([](void* on) { return static_cast<Network*>(on)->work(); }),
        between_([](void* on) { return static_cast<Network*>(on)->frames_between_cores(); }) {}

  // Answers the other cores, with what `counted` says of this one, until `stop`.
  task<void> answer(post_office& others, auto counted, io::cancel_token stop) {
    const time::duration between = cores_ == 1 ? time::hours(1) : time::milliseconds(10);
    std::uint64_t answered = 0;
    while (co_await loop_->sleep_for(between, stop)) {
      const std::uint64_t asked = others.with([](notice_board& on) { return on.questions; });
      if (asked == answered)
        continue;
      const counters mine = counted();
      const core_work did = did_(network_);
      others.with([&](notice_board& on) { on.answers[core_] = {asked, mine, did}; });
      answered = asked;
    }
  }

  // As tally.hpp's: the sum of all cores, `mine` among them. Throws: io_failure (timed_out).
  task<counters> of_all(post_office& others, counters mine) {
    const std::uint64_t question = others.with([](notice_board& on) { return ++on.questions; });
    const time::instant until = loop_->now() + time::seconds(1);
    while (true) {
      counters sum = mine;
      if (others.with([&](notice_board& on) { return adds(on, question, sum); }))
        co_return sum;
      const auto goes_on = co_await loop_->sleep_for(time::milliseconds(1), ending_);
      if (!goes_on || loop_->now() >= until)
        raise<io_failure>(errc::timed_out);
    }
  }

  // What each core did, right after of_all(): the others until they answered it or a later
  // question, some 10 ms ago at most. Throws: out_of_space.
  [[nodiscard]] std::optional<machine_work> work(post_office& others, alloc::arena& arena) {
    const auto out = list_of<core_work>(arena, cores_);
    others.with([&](notice_board& on) {
      for (std::size_t core = 0; core < cores_; ++core)
        out[core] = on.answers[core].did;
    });
    out[core_] = did_(network_);
    return machine_work{between_(network_), out};
  }

private:
  // Whether all others have answered.
  bool adds(const notice_board& on, std::uint64_t question, counters& sum) const noexcept {
    for (std::size_t core = 0; core < cores_; ++core) {
      if (core == core_)
        continue;
      const notice_board::answer& its = on.answers[core];
      if (its.question < question)
        return false;
      sum.postgres += its.said.postgres;
      sum.memcached += its.said.memcached;
    }
    return true;
  }

  exec::executor* loop_;
  io::cancel_token ending_; // of the program
  std::size_t core_, cores_;
  void* network_;
  core_work (*did_)(void* network);
  std::uint64_t (*between_)(void* network);
};

} // namespace shop

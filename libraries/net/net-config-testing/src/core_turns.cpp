// net::testing::with_cores (with_cores.hpp): whose turn it is.
#include <algorithm>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/net_config/testing/with_cores.hpp>

namespace vtr::net::testing::detail {

struct core_turns::seats {
  struct seat {
    bool runs = false; // a part, or on core 0 the caller
    bool sleeps = false;
    bool rung = false;
    time::instant until{};
    core_part part = nullptr;
    void* with = nullptr;
  };

  std::mutex guard; // of all below; the board itself is of who has the turn
  std::condition_variable turn_changed;
  std::vector<seat> all;
  std::size_t turn = 0; // which core runs
  bool quiet = false;   // core 0, as nobody has anything to do now
  bool over = false;
  std::vector<std::thread> threads;

  void give_turn(std::size_t core, std::unique_lock<std::mutex>& now, time::instant time) {
    pass_on(core, time);
    turn_changed.wait(now, [&] { return turn == core; });
  }
  // The next one that has something to do after `core`. When nobody has, core 0 lets time go by:
  // the board's events are its own.
  void pass_on(std::size_t core, time::instant time) {
    turn = 0;
    quiet = true;
    for (std::size_t i = 1; quiet && i <= all.size(); ++i) {
      const std::size_t next = (core + i) % all.size();
      const seat& it = all[next];
      if (!it.runs || (it.sleeps && !it.rung && it.until > time))
        continue;
      turn = next;
      quiet = false;
    }
    turn_changed.notify_all();
  }
};

core_turns::core_turns(const cores_there& how, time::clock_ref clock)
    : clock_(clock), order_(random::key{how.seed, 0x636f726573}), there_(how.count),
      answering_(std::min(how.count, how.answering.value_or(how.count))), seats_(new seats) {
  seats_->all.resize(there_);
  seats_->all[0].runs = true;
}
core_turns::~core_turns() {
  {
    const std::scoped_lock now(seats_->guard);
    seats_->over = true;
  }
  seats_->turn_changed.notify_all();
  for (std::thread& each : seats_->threads)
    each.join();
  delete seats_;
}

std::size_t core_turns::start(std::size_t most) noexcept {
  const std::size_t count = std::min(most, answering_);
  while (seats_->threads.size() + 1 < count)
    seats_->threads.emplace_back([this, core = seats_->threads.size() + 1] { work(core); });
  return count;
}
void core_turns::begin(std::size_t core, core_part part, void* with) noexcept {
  const std::scoped_lock now(seats_->guard);
  seats_->all[core] = {.runs = true, .part = part, .with = with};
}
void core_turns::rest() noexcept {
  std::unique_lock now(seats_->guard);
  while (std::any_of(seats_->all.begin() + 1, seats_->all.end(),
                     [](const seats::seat& each) { return each.runs; }))
    seats_->give_turn(0, now, clock_.now());
}
void core_turns::ring(std::size_t core) noexcept {
  const std::scoped_lock now(seats_->guard);
  seats_->all[core].rung = true;
}

void core_turns::work(std::size_t core) noexcept {
  std::unique_lock now(seats_->guard);
  while (true) {
    seats_->turn_changed.wait(now, [&] { return seats_->over || seats_->turn == core; });
    if (seats_->over)
      return;
    const seats::seat mine = seats_->all[core];
    now.unlock();
    mine.part(mine.with, core);
    now.lock();
    seats_->all[core] = {};
    seats_->pass_on(core, clock_.now());
  }
}
void core_turns::let_others_run(std::size_t core) noexcept {
  std::unique_lock now(seats_->guard);
  if (order_.below(2) == 0)
    seats_->give_turn(core, now, clock_.now());
}
std::optional<time::instant> core_turns::sleep(std::size_t core, time::instant until) noexcept {
  std::unique_lock now(seats_->guard);
  seats::seat& me = seats_->all[core];
  if (!me.rung) {
    me.sleeps = true;
    me.until = until;
    seats_->give_turn(core, now, clock_.now());
    me.sleeps = false;
    if (std::exchange(seats_->quiet, false)) {
      for (const seats::seat& each : seats_->all)
        if (each.runs)
          until = std::min(until, each.until);
      return until;
    }
  }
  me.rung = false;
  return std::nullopt;
}
void core_turns::awake(std::size_t core) noexcept {
  const std::scoped_lock now(seats_->guard);
  seats_->all[core].rung = false;
}

} // namespace vtr::net::testing::detail

// What all cores have counted together. A database and a cache belong to one core, which alone can
// read what they have counted. So the core that is asked for the counters writes a letter to each
// of the others, and adds up what they answer. Nothing runs, and nothing is counted, until somebody
// asks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <vtr/arena/arena.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/within.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

#include "models.hpp"

namespace shop {

using namespace vtr;

struct letter {
  std::size_t from;               // the core that wrote it
  std::uint64_t number;           // of the question, by the core that asks
  std::optional<counters> answer; // none in a question
};
// Room for a question and an answer of each of 128 others at once.
using letter_box = sync::mailbox<letter, 256>;
// The box of each core that has begun. One for all cores.
using post_office = sync::guarded<std::map<std::size_t, letter_box::sender>>;

// A core's part in this.
class tally {
public:
  // `network` is that of net::run_on_every_core.
  explicit tally(auto& network)
      : box_(network), loop_(&network.loop()), ending_(network.core().stop()),
        core_(network.core().index()), cores_(network.core().count()), one_by_one_(network.loop()),
        complete_(network.loop()) {}

  // Answers the other cores, with what `counted` says of this one, until `stop`.
  task<void> answer(post_office& others, auto counted, io::cancel_token stop) {
    others.with([&](auto& boxes) { boxes.emplace(core_, box_.make_sender()); });
    while (const std::optional<letter> got = co_await box_.receive(stop)) {
      if (!got->answer)
        send(others, got->from, {core_, got->number, counted()});
      else if (got->number == question_) // else it comes too late, for an earlier one
        add(*got->answer);
    }
  }

  // The sum of all cores, `mine` among them. Throws: io_failure (timed_out) when one does not
  // answer for a second, or before the program ends: a sum without it would look like the right
  // one.
  task<counters> of_all(post_office& others, counters mine) {
    const auto sum = co_await io::within(
        *loop_, 1_s, ending_, [&](io::cancel_token end) { return ask(others, mine, end); });
    if (!sum)
      raise<io_failure>(errc::timed_out);
    co_return *sum;
  }
  // A machine tells it (tally_in_image.hpp). Here the operating system is asked instead.
  [[nodiscard]] static std::optional<machine_work> work(post_office&, alloc::arena&) noexcept {
    return std::nullopt;
  }

private:
  // Nothing when `end` comes first, also while others ask.
  task<std::optional<counters>> ask(post_office& others, counters mine, io::cancel_token end) {
    // Whoever has it began earlier, and gives it back before this one's own second is over.
    const auto turn = co_await one_by_one_.lock();
    ++question_;
    sum_ = mine;
    missing_ = cores_ - 1;
    complete_.reset();
    for (std::size_t core = 0; core < cores_; ++core)
      if (core != core_)
        send(others, core, {core_, question_, {}});
    if (missing_ != 0) {
      const auto came = co_await complete_.wait(end);
      if (!came)
        co_return std::nullopt;
    }
    co_return sum_;
  }
  // Nothing comes of it when that core has not begun or has ended, or its box is full: then the
  // one that asks waits for its answer in vain.
  static void send(post_office& others, std::size_t to, const letter& text) {
    others.with([&](auto& boxes) {
      if (const auto box = boxes.find(to); box != boxes.end())
        (void)box->second.try_send(text);
    });
  }
  void add(const counters& more) {
    sum_.postgres += more.postgres;
    sum_.memcached += more.memcached;
    if (--missing_ == 0)
      complete_.set();
  }

  letter_box box_;
  exec::executor* loop_;
  io::cancel_token ending_; // of the program
  std::size_t core_, cores_;
  sync::mutex one_by_one_; // who asks at this core, for all below
  std::uint64_t question_ = 0;
  std::size_t missing_ = 0; // answers
  counters sum_{};
  sync::event complete_;
};

} // namespace shop

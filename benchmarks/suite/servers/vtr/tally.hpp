// What all cores have counted together. A database and a cache belong to one core, which alone can
// read what they have counted. So the core that is asked for the counters writes a letter to each
// of the others, and adds up what they answer. Nothing runs, and nothing is counted, until somebody
// asks.
#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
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
using letter_box = sync::mailbox<letter>;
// The box of each core that is open for letters. One for all cores.
using post_office = sync::guarded<std::map<std::size_t, letter_box::sender>>;

// A core's part in this.
class tally {
public:
  // `network` is that of net::run_on_every_core.
  explicit tally(auto& network)
      : box_(network), loop_(&network.loop()), core_(network.core().index()),
        cores_(network.core().count()), one_by_one_(network.loop()), complete_(network.loop()) {}

  // Answers the other cores, with what `counted` says of this one, until `stop`.
  task<void> answer(post_office& others, auto counted, io::cancel_token stop) {
    struct open_box {
      post_office& at;
      std::size_t core;
      ~open_box() {
        at.with([&](auto& boxes) { boxes.erase(core); });
      }
    };
    others.with([&](auto& boxes) { boxes.emplace(core_, box_.make_sender()); });
    const open_box open{others, core_};
    while (const std::optional<letter> got = co_await box_.receive(stop)) {
      if (!got->answer)
        (void)send(others, got->from, {core_, got->number, counted()});
      else if (got->number == question_)
        add(*got->answer);
    }
  }

  // The sum of all cores, `mine` among them. Throws: io_failure (timed_out) when one does not
  // answer, since a sum without it would look like the right one.
  task<counters> of_all(post_office& others, counters mine) {
    const auto turn = co_await one_by_one_.lock();
    ++question_;
    sum_ = mine;
    missing_ = cores_ - 1;
    complete_.reset();
    for (std::size_t core = 0; core < cores_; ++core)
      if (core != core_ && !send(others, core, {core_, question_, {}}))
        raise<io_failure>(errc::timed_out);
    if (missing_ != 0) {
      const auto came = co_await io::within(
          *loop_, 1_s, [&](io::cancel_token stop) { return complete_.wait(stop); });
      if (!came)
        raise<io_failure>(errc::timed_out);
    }
    co_return sum_;
  }

private:
  // False when that core has not begun or has ended, or its box is full.
  static bool send(post_office& others, std::size_t to, const letter& text) {
    return others.with([&](auto& boxes) {
      const auto box = boxes.find(to);
      return box != boxes.end() && box->second.try_send(text) == sync::send_outcome::sent;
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
  std::size_t core_, cores_;
  sync::mutex one_by_one_; // who asks at this core, for all below
  std::uint64_t question_ = 0;
  std::size_t missing_ = 0; // answers
  counters sum_{};
  sync::event complete_;
};

} // namespace shop

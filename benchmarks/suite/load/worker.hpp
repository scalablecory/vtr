// One thread's part of a run: its connections to the server, and the requests on them.
//
//   load::worker work(net, part);
//   const load::tally seen = co_await work.run(line);
//
// Without a rate (the closed loop) every connection has `at_once` requests under way, and an
// answer brings the next request at once: as much as the server can do. With a rate (the open
// loop) the requests are due at moments that nobody but the schedule decides, and stand in one
// line for all threads (arrivals.hpp). One that finds no place, because all connections of all
// threads have `at_once` under way, waits for one, and its time counts from the moment that it was
// due: a server that stands still for a second has made everybody wait who came in that second,
// not only those whose requests it had.
//
// A run is a time in which it settles, and then the measured time. A request counts when it had not
// ended before the measured time and was due before that was over, so a connection on which nothing
// comes since the run's start is seen. In the closed loop a request is due when its place is free:
// one that the server lets wait for a stream has that wait in its time. Each ends as exactly one of
// the ways that tally.hpp counts. What the server gets done in a second is counted by the moment
// of the answer, so what comes after the measured time is in the times alone: it is waited for as
// long as answers come (quiet_ends).
//
// What the requests speak is the `Wire`: http1, http2 or http3 (the files of these names). Several
// at once on a connection are a pipeline with the first and streams with the others. What is sent
// has to be safe to send twice: when a connection ends before the answers to some, they go out
// again on the next (link.hpp). Those of a scenario that are not (scenario::acts) are lost then,
// but for one that the server said it has not begun with.
//
// Tens of thousands of connections are held at no more work for a request, and at no moment between
// the first one that is due and the end are all of them gone through. An idle one has its
// coroutines, a place for each request that it may have, and first_room bytes to read into, which
// grow to what its answers fill, at most answer_reader::head_room.
//
// Everything runs on the network's loop and by its clock.
#pragma once

#include <algorithm>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <list>
#include <optional>
#include <utility>
#include <vector>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "arrivals.hpp"
#include "http1.hpp"
#include "link.hpp"
#include "tally.hpp"
#include "target.hpp"
#include "warm_up.hpp"

namespace load {

// What one thread does.
struct part {
  vtr::io::ipv6_endpoint to;
  std::size_t addresses = 1; // `to` and those behind it, which the connections take in turn
  target page;               // the same each time, but for what a scenario says
  // Outlives the worker. With a scenario in it that one gives each request, drawn from `seed`.
  const right_answer* right = nullptr;
  std::uint64_t seed = 0; // another one for each thread and run
  std::size_t connections = 1;
  std::size_t at_once = 1; // requests on each connection
  // The requests of a set rate, which all threads of a run share, and this thread's number in it;
  // it outlives the worker. None: the closed loop.
  arrivals* due = nullptr;
  std::size_t thread = 0;
  vtr::time::duration settles{};                        // before the measured time; may be none
  vtr::time::duration measured = vtr::time::seconds(1); // more than none
  vtr::time::duration patience = quiet_ends;            // after the last answer, when all is over
  thread_use (*thread_until_now)() = nullptr;           // what this thread has used so far
  std::size_t pieces = 0; // of the measured time, each with a tally of its own (tally::pieces)
  bool warms = false;     // this run warms the server up (scenario::next)
  // For another thread that watches the run: where each request's end is told, and what ends the
  // run before its time, with nothing in the tally but the pieces. They outlive the worker.
  pulse* beats = nullptr;
  const std::atomic<bool>* enough = nullptr;
  // Set when that thread has looked at the server for the last time: until then, and for no longer
  // than `patience`, the connections stay open, or it would see a server without them.
  const std::atomic<bool>* looked = nullptr;
};

// What a worker needs of a network, plain, secure (secure.hpp) or of QUIC (quic_way.hpp): its
// loop, and connections.
template <class N>
concept connects = requires(N& net, vtr::io::ipv6_endpoint to, vtr::io::cancel_token stop) {
  typename N::stream_type;
  { net.loop() } noexcept -> std::same_as<vtr::exec::executor&>;
  net.connect(to, stop); // a task of a stream_type, or of none when it was stopped
};

// One thread's connections and what they do. It is run once. `net` outlives it.
template <connects Net, class Wire = http1>
class worker {
  using instant = vtr::time::instant;
  using duration = vtr::time::duration;
  using link = basic_link<worker, Net, Wire>;
  friend link;
  template <class, class, class, class>
  friend class carrier;

public:
  worker(Net& net, part what)
      : net_(&net), loop_(&net.loop()), what_(std::move(what)),
        common_(what_.page, *what_.right, what_.at_once), door_(*loop_, connecting_at_once),
        place_freed_(*loop_), random_(what_.seed) {
    VTR_ASSERT(what_.connections != 0 && what_.at_once != 0 && what_.addresses != 0 &&
               what_.measured > duration::zero());
    if (what_.right->of != nullptr)
      for (const std::string_view each : what_.right->of->calls())
        seen_.calls.push_back({.name = each});
    seen_.pieces.resize(what_.pieces);
    if (what_.due != nullptr)
      with_.resize(what_.at_once + 1);
    for (std::size_t i = 0; i < what_.connections; ++i)
      links_.emplace_back(*this, (what_.thread + i) % what_.addresses);
  }
  worker(const worker&) = delete;
  worker& operator=(const worker&) = delete;
  // The other threads do not wait for a place of this one.
  ~worker() {
    if (what_.due != nullptr)
      what_.due->best_place(what_.thread, arrivals::full);
  }

  // Opens the connections, then awaits `line()`, a task that gives the moment at which the
  // run begins (the same one for all threads), and makes the run. Failures of the server and
  // of its connections are in the tally. Throws: std::bad_alloc.
  template <class Line>
  vtr::task<tally> run(Line line) {
    co_await vtr::exec::with_scope(
        [&](vtr::exec::open_scope& scope) { return drive(scope, line); });
    if (is_enough()) {
      tally ended;
      ended.pieces = std::move(seen_.pieces);
      ended.calls = std::move(seen_.calls); // for left_open()
      ended.answered_in_all = seen_.answered_in_all;
      co_return ended;
    }
    for (const link& each : links_)
      each.count_unanswered();
    // Those that never got a place, for all threads: the first one here counts them.
    while (what_.due != nullptr) {
      const std::optional<instant> due = what_.due->left_over();
      if (!due)
        break;
      ++seen_.asked;
      count_due(*due);
      count_unanswered(*due);
    }
    co_return std::move(seen_);
  }

private:
  static constexpr std::size_t connecting_at_once = 64; // more could overrun a server's queue
  static constexpr duration tick = vtr::time::milliseconds(1);
  // The run begins without the connections that the server refuses when each was tried and none
  // more opened for the first time, or when they were tried again for the second.
  static constexpr duration none_opens_for = vtr::time::seconds(3);
  static constexpr duration opens_at_most = vtr::time::seconds(30);

  // Before the load, which is one on open connections: a server that refuses some while many come
  // at once takes them a moment later, and one that is busy with the load does not.
  [[nodiscard]] bool is_opening() noexcept {
    if (tried_ != links_.size())
      return true;
    const instant now = loop_->now();
    all_tried_ = std::min(all_tried_, now);
    return open_ != links_.size() && now < last_opened_ + none_opens_for &&
           now < all_tried_ + opens_at_most;
  }
  // For a link: it has its first connection.
  void opened() noexcept {
    ++open_;
    last_opened_ = loop_->now();
  }

  template <class Line>
  vtr::task<void> drive(vtr::exec::open_scope& scope, Line& line) {
    for (link& each : links_)
      scope.start(each.live(scope));
    last_opened_ = loop_->now();
    while (is_opening())
      (void)co_await loop_->sleep_for(tick);
    if (what_.due != nullptr)
      for (link& each : links_)
        each.listed = with_[0].insert(with_[0].end(), &each);
    const instant start = co_await line();
    from_ = start + what_.settles;
    end_ = from_ + what_.measured;
    if (what_.due != nullptr)
      what_.due->begin(start, end_);
    (void)co_await loop_->sleep_until(start);
    seen_.not_open = links_.size() - open_;
    if (what_.due != nullptr) {
      scope.start(pace(scope.token()));
    } else {
      for (std::size_t i = 0; i < what_.at_once; ++i)
        for (link& each : links_)
          give_next(each, loop_->now());
    }
    (void)co_await loop_->sleep_until(from_);
    counting_ = true; // from now on every request that ends counts
    scope.start(note_stands(scope.token()));
    seen_.asked += under_way_;
    const thread_use before = until_now();
    if (what_.enough != nullptr)
      while (!is_enough() && loop_->now() < end_)
        (void)co_await loop_->sleep_until(
            std::min(end_, loop_->now() + vtr::time::milliseconds(10)));
    if (is_enough()) {
      scope.cancel();
      co_return;
    }
    (void)co_await loop_->sleep_until(end_);
    const thread_use after = until_now();
    seen_.used = {after.computed - before.computed, after.in_line - before.in_line};
    seen_.busiest_thread = seen_.used.computed;
    answered_ = end_;
    while (!all_ended() && loop_->now() < answered_ + what_.patience &&
           loop_->now() < end_ + waits_at_most)
      (void)co_await loop_->sleep_for(tick);
    stopped_ = loop_->now();
    seen_.rest = answered_ - end_;
    seen_.rest_went_on = !all_ended() && stopped_ < answered_ + what_.patience;
    while (what_.looked != nullptr && !what_.looked->load() && loop_->now() < end_ + what_.patience)
      (void)co_await loop_->sleep_for(tick);
    scope.cancel();
  }
  // Wants to be woken every `tick`, and notes how much later than that it was: as late were all
  // answers that came meanwhile, and all requests that were to go out.
  vtr::task<void> note_stands(vtr::io::cancel_token stop) {
    for (instant next = loop_->now();; next = loop_->now() + tick) {
      const auto slept = co_await loop_->sleep_until(next, stop);
      if (!slept)
        co_return;
      seen_.stands.add(loop_->now() - next);
    }
  }
  [[nodiscard]] thread_use until_now() const {
    return what_.thread_until_now != nullptr ? what_.thread_until_now() : thread_use{};
  }
  [[nodiscard]] bool is_enough() const noexcept {
    return what_.enough != nullptr && what_.enough->load(std::memory_order_relaxed);
  }
  [[nodiscard]] bool all_ended() const {
    return under_way_ == 0 && (what_.due == nullptr || what_.due->over());
  }

  // Takes what is due from the line of all threads, and gives it to the connection with the
  // fewest requests at its time.
  vtr::task<void> pace(vtr::io::cancel_token stop) {
    using kind = arrivals::turn::kind;
    while (true) {
      say_best_place();
      if (fewest_ == what_.at_once) {
        place_freed_.reset();
        const auto freed = co_await place_freed_.wait(stop);
        if (!freed)
          co_return;
        continue;
      }
      const arrivals::turn turn = what_.due->next(what_.thread, loop_->now());
      if (turn.what == kind::over)
        co_return;
      if (turn.when > loop_->now()) {
        // A place that is promised so is told as free: until this moment nobody else is due.
        const auto slept = co_await loop_->sleep_until(turn.when, stop);
        if (!slept)
          co_return;
      }
      if (turn.what == kind::take)
        give_due(turn.when);
    }
  }
  void give_due(instant due) {
    link& on = *with_[fewest_].front(); // of those with so many, the one that waits for longest
    count_due(due);
    count_asked();
    const std::size_t had = on.given();
    on.give({.due = due, .could_go = std::max(due, on.free_since), .what = draw()});
    relist(on, had);
  }
  // The connection has another number of requests than `had`.
  void relist(link& on, std::size_t had) noexcept {
    const std::size_t has = on.given();
    with_[has].splice(with_[has].end(), with_[had], on.listed);
    fewest_ = std::min(fewest_, has);
    while (fewest_ < what_.at_once && with_[fewest_].empty())
      ++fewest_;
  }
  void say_best_place() noexcept {
    what_.due->best_place(what_.thread, fewest_ < what_.at_once ? fewest_ : arrivals::full);
  }

  // A link has one request fewer.
  void ended(link& on, const request& one, end how, instant now) {
    if (in_measured(now)) {
      ++seen_.ended_in_time;
      if (how == end::right)
        ++seen_.done_in_time;
      if (how == end::changed)
        ++seen_.changed_in_time;
      if (!seen_.pieces.empty()) {
        const auto count = static_cast<std::int64_t>(seen_.pieces.size());
        piece_tally& its =
            seen_.pieces[static_cast<std::size_t>((now - from_).ns * count / what_.measured.ns)];
        if (how == end::right || how == end::changed)
          its.latency.add(now - one.due);
        else if (how != end::crossed) // of which nobody can say that it went wrong
          ++its.wrong;
      }
    }
    --under_way_;
    if (how != end::lost && how != end::cut_off && how != end::crossed)
      answered_ = now;
    if (what_.beats != nullptr)
      what_.beats->beat(now - one.due);
    if (what_.right->of != nullptr) {
      call_tally& its = seen_.calls[one.what.number];
      if (how != end::lost && how != end::cut_off && how != end::crossed)
        ++seen_.answered_in_all;
      if (how == end::right) {
        ++its.right_in_all;
        its.customers_right += what_.right->of->customer_of(one.what);
        seen_.cold_right += one.what.cold ? 1 : 0;
      }
      if (how == end::right && in_measured(now))
        ++its.done_in_time;
      if (counting_ && how == end::right)
        its.latency.add(now - one.due);
      if (counting_ && how != end::right)
        ++its.not_right;
    }
    if (counting_) {
      switch (how) {
      case end::right:
        ++seen_.right;
        if ((one.had & after_trouble) != 0)
          ++seen_.right_late;
        else if ((one.had & after_idle) != 0)
          ++seen_.right_after_idle;
        seen_.latency.add(now - one.due);
        break;
      case end::wrong_status:
        ++seen_.wrong_status;
        break;
      case end::wrong_content:
        ++seen_.wrong_content;
        break;
      case end::changed:
        ++seen_.changed;
        if ((one.had & after_trouble) != 0)
          ++seen_.changed_late;
        else if ((one.had & after_idle) != 0)
          ++seen_.changed_after_idle;
        seen_.changed_latency.add(now - one.due);
        break;
      case end::malformed:
        ++seen_.malformed;
        break;
      case end::lost:
        ++seen_.lost;
        break;
      case end::cut_off:
        ++seen_.cut_off;
        break;
      case end::crossed:
        ++seen_.idle_lost;
        break;
      }
    }
    if (what_.due != nullptr) {
      const std::size_t had = on.given() + 1;
      if (had == what_.at_once)
        on.free_since = now;
      relist(on, had);
      say_best_place();
      place_freed_.set();
    } else if (now < end_) {
      give_next(on, now);
    }
  }
  // In the closed loop, on a place that is free since `now`.
  void give_next(link& on, instant now) {
    count_asked();
    on.give({.due = now, .could_go = now, .what = draw()});
  }
  // The next request of the scenario; without one they are all the same.
  call draw() noexcept {
    scenario* const of = what_.right->of;
    if (of == nullptr)
      return {};
    const call out = of->next(random_, what_.warms);
    call_tally& its = seen_.calls[out.number];
    ++its.drawn;
    its.customers_drawn += of->customer_of(out);
    return out;
  }

  [[nodiscard]] bool in_measured(instant when) const noexcept {
    return when >= from_ && when < end_;
  }
  void count_due(instant due) noexcept {
    if (due >= from_)
      ++seen_.due_in_time;
  }
  void count_asked() noexcept {
    ++under_way_;
    if (counting_)
      ++seen_.asked;
  }
  void count_unanswered(const request& one) noexcept {
    count_unanswered(one.due);
    if (what_.right->of != nullptr) {
      call_tally& its = seen_.calls[one.what.number];
      ++its.not_right;
      its.latency.add_unfinished(stopped_ - one.due);
    }
  }
  void count_unanswered(instant due) noexcept {
    ++seen_.unanswered;
    seen_.latency.add_unfinished(stopped_ - due);
  }

  Net* net_;
  vtr::exec::executor* loop_;
  part what_;
  typename Wire::common common_;
  vtr::sync::semaphore door_;
  std::deque<link> links_;
  std::size_t tried_ = 0; // the links whose first connection was made, or failed
  std::size_t open_ = 0;  // those that have had one
  instant last_opened_{}, all_tried_ = instant::max(); // for is_opening()
  instant from_ = instant::max(), end_ = instant::max(), stopped_{};
  instant answered_{}; // when the last answer came
  // With a rate: the connections with so many requests under way, for each number. In each list
  // the one that has waited for longest is first.
  std::vector<std::list<link*>> with_;
  std::size_t fewest_ = 0; // the first number of which there is one
  vtr::sync::event place_freed_;
  bool counting_ = false;       // from from_ on
  std::uint64_t under_way_ = 0; // due, and not ended
  draws random_;
  tally seen_;
};

} // namespace load

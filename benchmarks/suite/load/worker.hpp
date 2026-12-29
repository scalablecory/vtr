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
// A run is a warm-up and then the measured time. A request counts when it had not ended before
// the measured time and was due (in the closed loop: was sent) before that was over, so a
// connection on which nothing comes since the warm-up is seen. Each of those ends as exactly one
// of: right, wrong, changed, lost, unanswered (tally.hpp). What the server gets done in a second is
// counted by the moment of the answer.
//
// What the requests speak is the `Wire`: http1 (http1.hpp) or http2 (http2.hpp). Several at once on
// a connection are a pipeline there and streams here. What is sent has to be safe to send twice:
// when a connection ends before the answers to some, they go out again on the next.
//
// Tens of thousands of connections are held at no more work for a request, and at no moment between
// the first one that is due and the end are all of them gone through. An idle one has its
// coroutines, a place for each request that it may have, and first_room bytes to read into, which
// grow to what its answers fill, at most answer_reader::head_room.
//
// Everything runs on the network's loop and by its clock.
#pragma once

#include <algorithm>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <list>
#include <optional>
#include <string>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/panic.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "arrivals.hpp"
#include "http1.hpp"
#include "tally.hpp"
#include "target.hpp"

namespace load {

// The address `number` places behind an IPv4 one, at the same port: 127.0.0.3 is 2 behind
// 127.0.0.1.
[[nodiscard]] inline vtr::io::ipv6_endpoint address_behind(const vtr::io::ipv6_endpoint& at,
                                                           std::size_t number) noexcept {
  if (number == 0)
    return at;
  VTR_ASSERT(at.is_v4());
  const vtr::io::ipv4_address first = at.v4().address();
  return vtr::io::ipv6_endpoint(
      vtr::io::ipv4_endpoint({first.value + static_cast<std::uint32_t>(number)}, at.port()));
}

// What one thread does.
struct part {
  vtr::io::ipv6_endpoint to;
  std::size_t addresses = 1; // `to` and those behind it, which the connections take in turn
  target page;               // the same each time
  const right_answer* right = nullptr; // outlives the worker
  std::size_t connections = 1;
  std::size_t at_once = 1; // requests on each connection
  // The requests of a set rate, which all threads of a run share, and this thread's number in it;
  // it outlives the worker. None: the closed loop.
  arrivals* due = nullptr;
  std::size_t thread = 0;
  vtr::time::duration warm_up{};                        // may be none
  vtr::time::duration measured = vtr::time::seconds(1); // more than none
  vtr::time::duration patience = vtr::time::seconds(2); // for late answers after the measured time
  thread_use (*thread_until_now)() = nullptr;           // what this thread has used so far
};

// What a worker needs of a network, plain or secure (secure.hpp): its loop, and connections.
template <class N>
concept connects = vtr::io::converted_stream<typename N::stream_type> &&
                   requires(N& net, vtr::io::ipv6_endpoint to, vtr::io::cancel_token stop) {
                     { net.loop() } noexcept -> std::same_as<vtr::exec::executor&>;
                     net.connect(to, stop); // a task of a stream, or of none when it was stopped
                   };

// One thread's connections and what they do. It is run once. `net` outlives it.
template <connects Net, class Wire = http1>
class worker {
  using instant = vtr::time::instant;
  using duration = vtr::time::duration;
  using stream = typename Net::stream_type;

public:
  worker(Net& net, part what)
      : net_(&net), loop_(&net.loop()), what_(std::move(what)),
        common_(what_.page, *what_.right, what_.at_once), door_(*loop_, connecting_at_once),
        place_freed_(*loop_) {
    VTR_ASSERT(what_.connections != 0 && what_.at_once != 0 && what_.addresses != 0 &&
               what_.measured > duration::zero());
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
  // warm-up begins (the same one for all threads), and makes the run. Failures of the server and
  // of its connections are in the tally. Throws: std::bad_alloc.
  template <class Line>
  vtr::task<tally> run(Line line) {
    co_await vtr::exec::with_scope(
        [&](vtr::exec::open_scope& scope) { return drive(scope, line); });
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
  static constexpr std::size_t first_room = 1024;       // most answers of an API fit
  static constexpr std::size_t connecting_at_once = 64; // more could overrun a server's queue
  static constexpr duration connect_within = vtr::time::seconds(5);
  static constexpr duration first_pause = vtr::time::milliseconds(1); // after a failed connection
  static constexpr duration longest_pause = vtr::time::seconds(1);
  static constexpr duration tick = vtr::time::milliseconds(1);
  static constexpr duration long_idle = vtr::time::milliseconds(100); // no server waits less

  // A request that has a place on a connection.
  struct request {
    instant due;      // its time counts from here; max(): from when it is sent
    instant could_go; // it was due and had a place; max(): nobody can say, no lateness
    [[no_unique_address]] typename Wire::mark mark{}; // when it is sent
  };
  enum class end : std::uint8_t { right, wrong_status, wrong_content, changed, lost, cut_off };

  // One connection, made anew whenever it ends, and its requests.
  class link {
  public:
    // Where the worker keeps it with a rate: in the list of those with as many requests, since
    // when it has a free place.
    typename std::list<link*>::iterator listed;
    instant free_since{};
    [[nodiscard]] std::size_t given() const noexcept { return given_; }

    link(worker& of, std::size_t address)
        : of_(&of), address_(address), ring_(of.what_.at_once), room_(first_room),
          wire_(of.common_), news_(*of.loop_), written_(*of.loop_) {}

    // Takes a request, on a place that is free.
    void give(request one) noexcept {
      VTR_ASSERT(given_ < ring_.size());
      if (!up_)
        waits_for_connection(one);
      at(given_++) = one;
      news_.set();
    }

    // Until `stop`.
    vtr::task<void> live(vtr::io::cancel_token stop) {
      duration pause = first_pause;
      bool tried = false;
      while (!stop.requested()) {
        std::optional<stream> way = co_await connected(stop);
        if (!std::exchange(tried, true))
          ++of_->tried_;
        answered_ = 0;
        if (way) {
          wire_.begin();
          left_ = false;
          up_ = true;
          write_done_ = quiet_until_ = of_->loop_->now();
          woke_ = instant::max();
          co_await vtr::exec::with_scope(stop, [&](vtr::exec::open_scope& scope) {
            scope.start(write_side(*way, scope.token()));
            return read_side(*way, scope);
          });
          up_ = false;
          way->close();
        }
        if (stop.requested())
          co_return;
        clear_up(way.has_value());
        if (answered_ != 0) {
          pause = first_pause;
          continue;
        }
        (void)co_await of_->loop_->sleep_for(pause, stop);
        pause = std::min(pause * 2, longest_pause);
      }
    }

    // After the run.
    void count_unanswered() const noexcept {
      if ((asked_ || sent_ != 0) && !heard_)
        ++of_->seen_.silent;
      for (std::size_t i = 0; i < given_; ++i)
        if (const request& one = at(i); one.due != instant::max())
          of_->count_unanswered(one.due);
    }

    // For the wire (http1.hpp).
    [[nodiscard]] std::size_t count() const noexcept { return sent_; }
    [[nodiscard]] typename Wire::mark& mark_of(std::size_t i) noexcept { return at(i).mark; }
    void ended(std::size_t i, verdict what, std::uint16_t status) {
      if (what == verdict::wrong_status)
        of_->seen_.other_status = status;
      constexpr end ends[] = {end::right, end::wrong_status, end::wrong_content, end::changed};
      heard(i, ends[static_cast<std::size_t>(what)]);
    }
    void cut_off(std::size_t i) { heard(i, end::cut_off); }

  private:
    request& at(std::size_t i) noexcept { return ring_[(first_ + i) % ring_.size()]; }
    const request& at(std::size_t i) const noexcept { return ring_[(first_ + i) % ring_.size()]; }

    vtr::task<std::optional<stream>> connected(vtr::io::cancel_token stop) {
      const auto turn = co_await of_->door_.acquire(stop);
      if (!turn)
        co_return std::nullopt;
      std::optional<stream> way;
      {
        vtr::io::linked_cancel_source late(stop);
        const vtr::exec::executor::deadline limit(*of_->loop_, late.source(),
                                                  of_->loop_->now() + connect_within);
        try {
          auto made =
              co_await of_->net_->connect(address_behind(of_->what_.to, address_), late.token());
          if (made)
            way.emplace(std::move(*made));
        } catch (const vtr::failure&) { // counted below, and tried again after a pause
          way.reset();
        }
      }
      of_->door_.release();
      if (way && of_->in_measured(of_->loop_->now()))
        ++of_->seen_.connected_in_time;
      if (!way && !stop.requested())
        ++of_->seen_.failed_connects;
      co_return way;
    }

    // Ends the scope when the connection has ended, in whatever way.
    vtr::task<void> read_side(stream& way, vtr::exec::open_scope& scope) {
      vtr::lease in = vtr::lease::borrow(room_);
      try {
        while (true) {
          auto got = co_await way.read(std::move(in), scope.token());
          in = std::move(got.buffer);
          if (!got.status)
            break; // stopped, or no memory for it
          if (*got.status == 0) {
            wire_.closed(*this);
            break;
          }
          bool goes_on = take_all(in);
          while (goes_on && wire_.holds()) { // the other side writes first
            written_.reset();
            const auto written = co_await written_.wait(scope.token());
            goes_on = written && take_all(in);
          }
          if (!goes_on)
            break;
        }
      } catch (const vtr::failure&) { // a reset
        (void)0;
      }
      left_ = in.size() != 0;
      scope.cancel();
    }
    // What has come. False when the connection is of no more use.
    bool take_all(vtr::lease& in) {
      const bool full = in.tailroom() == 0;
      in.trim_front(wire_.feed(in.bytes(), full, *this));
      if (wire_.over())
        return false;
      if (wire_.owes() || sent_ != given_)
        news_.set();
      const std::uint32_t left = in.size(); // the start of a head, or of a frame
      if (full && room_.size() < answer_reader::head_room) {
        std::vector<std::byte> larger(room_.size() * 2);
        std::memcpy(larger.data(), in.bytes().data(), left);
        room_.swap(larger);
        in = vtr::lease::borrow(room_);
      } else if (left != 0 && in.offset() != 0) {
        std::memmove(in.storage(), in.bytes().data(), left);
      }
      in.set_region(0, left);
      return true;
    }
    // The server has said something about a request that is sent, and it ends with that.
    void heard(std::size_t i, end how) {
      VTR_ASSERT(i < sent_);
      const instant now = of_->loop_->now();
      ++answered_;
      heard_ = true;
      quiet_until_ = now;
      woke_ = instant::max();
      finish(i, how, now);
    }
    // A request has ended. The others keep their order.
    void finish(std::size_t i, end how, instant now) {
      const request one = at(i);
      VTR_ASSERT(one.due != instant::max()); // it was sent, or waited for a connection
      for (; i != 0; --i)
        at(i) = at(i - 1);
      first_ = (first_ + 1) % ring_.size();
      --given_;
      if (sent_ != 0)
        --sent_;
      of_->ended(*this, one, how, now);
    }

    vtr::task<void> write_side(stream& way, vtr::io::cancel_token stop) {
      vtr::lease out;
      try {
        while (true) {
          if (out.size() == 0) {
            const outgoing next = wire_.fill(given_ - sent_,
                                             [this](std::size_t i) ->
                                             typename Wire::mark& { return at(sent_ + i).mark; });
            written_.set(); // all that was to be written before is
            if (next.bytes.empty()) {
              news_.reset();
              const auto more = co_await news_.wait(stop);
              if (!more)
                co_return;
              continue;
            }
            send_next(next.requests);
            out = vtr::lease::borrow(next.bytes);
            out.commit(next.bytes.size());
          }
          auto put = co_await way.write(std::move(out), stop);
          out = std::move(put.buffer);
          if (!put.status)
            co_return; // stopped, or no memory for it: the run's end tells of the unanswered
          out.trim_front(*put.status);
          write_done_ = of_->loop_->now();
        }
      } catch (const vtr::failure&) { // the side that reads hears of it too
        co_return;
      }
    }
    void send_next(std::size_t count) noexcept {
      const instant now = of_->loop_->now();
      const bool wakes = sent_ == 0 && now - quiet_until_ >= long_idle;
      if (wakes)
        woke_ = now;
      for (; count != 0; --count, ++sent_) {
        request& one = at(sent_);
        if (one.due == instant::max()) {
          one.due = now;
          of_->count_asked();
        }
        if (of_->counting_) {
          asked_ = true;
          if (wakes)
            ++of_->seen_.idle_sent;
          if (one.could_go != instant::max())
            of_->seen_.lateness.add(now - std::max(one.could_go, write_done_));
        }
        one.could_go = instant::max(); // once, should it go out again
      }
    }

    // A request that has no connection to go out on. In the closed loop its time counts from now,
    // so the time for the new connection is in it; and no delay of it is the tool's.
    void waits_for_connection(request& one) noexcept {
      one.could_go = instant::max();
      if (one.due != instant::max())
        return;
      one.due = of_->loop_->now();
      of_->count_asked();
    }

    // The connection has ended, or there was none. Of the requests on it the wire says which are
    // lost. The others go out again.
    void clear_up(bool was_up) {
      const instant now = of_->loop_->now();
      if (!was_up) {
        for (std::size_t left = given_; left != 0; --left)
          finish(0, end::lost, now);
        return;
      }
      // Servers end a connection that was idle for long, and a request can cross with that.
      const bool may_have_crossed = woke_ != instant::max() && now - woke_ < long_idle;
      const bool any = answered_ != 0;
      const std::size_t sent = sent_;
      for (std::size_t place = 0, i = 0; place < sent; ++place) {
        const fate what = wire_.fate_of(place, at(i).mark, left_, any);
        if (what == fate::lost) {
          finish(i, end::lost, now); // the next one is at i now
          continue;
        }
        std::uint64_t& kind = what == fate::announced ? of_->seen_.sent_again
                              : may_have_crossed      ? of_->seen_.idle_dropped
                                                      : of_->seen_.dropped;
        if (of_->counting_)
          ++kind;
        ++i;
      }
      sent_ = 0;
      for (std::size_t i = 0; i < given_; ++i)
        waits_for_connection(at(i));
    }

    worker* of_;
    std::size_t address_;       // which of the server's, as address_behind() counts them
    std::vector<request> ring_; // from first_: those that are sent, then those that are not yet
    std::size_t first_ = 0;
    std::size_t given_ = 0;    // requests in the ring
    std::size_t sent_ = 0;     // of them, on this connection
    std::size_t answered_ = 0; // on this connection
    std::vector<std::byte> room_;
    Wire wire_;
    vtr::sync::event news_;         // there may be something to write
    vtr::sync::event written_;      // the wire has filled its next write
    instant write_done_{};          // the last write's end: before it none could go out
    instant quiet_until_{};         // when the last answer came, or the connection was made
    instant woke_ = instant::max(); // the first request after a long idle time went out; max():
                                    // there was none, or it is answered
    // In the whole run, on whichever connection: a request that counts was sent, an answer came.
    bool asked_ = false, heard_ = false;
    bool up_ = false;
    bool left_ = false; // the connection ended with bytes that are no whole head or frame
  };

  template <class Line>
  vtr::task<void> drive(vtr::exec::open_scope& scope, Line& line) {
    for (link& each : links_)
      scope.start(each.live(scope.token()));
    while (tried_ != links_.size())
      (void)co_await loop_->sleep_for(tick);
    if (what_.due != nullptr)
      for (link& each : links_)
        each.listed = with_[0].insert(with_[0].end(), &each);
    const instant start = co_await line();
    from_ = start + what_.warm_up;
    end_ = from_ + what_.measured;
    if (what_.due != nullptr)
      what_.due->begin(start, end_);
    (void)co_await loop_->sleep_until(start);
    if (what_.due != nullptr) {
      scope.start(pace(scope.token()));
    } else {
      for (std::size_t i = 0; i < what_.at_once; ++i)
        for (link& each : links_)
          each.give({.due = instant::max(), .could_go = loop_->now()});
    }
    (void)co_await loop_->sleep_until(from_);
    counting_ = true; // from now on every request that ends counts
    seen_.asked += under_way_;
    const thread_use before = until_now();
    (void)co_await loop_->sleep_until(end_);
    const thread_use after = until_now();
    seen_.used = {after.computed - before.computed, after.in_line - before.in_line};
    while (!all_ended() && loop_->now() < end_ + what_.patience)
      (void)co_await loop_->sleep_for(tick);
    stopped_ = loop_->now();
    scope.cancel();
  }
  [[nodiscard]] thread_use until_now() const {
    return what_.thread_until_now != nullptr ? what_.thread_until_now() : thread_use{};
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
    on.give({.due = due, .could_go = std::max(due, on.free_since)});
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

  void ended(link& on, const request& one, end how, instant now) {
    if (in_measured(now)) {
      ++seen_.ended_in_time;
      if (how == end::right)
        ++seen_.done_in_time;
      if (how == end::changed)
        ++seen_.changed_in_time;
    }
    --under_way_;
    if (counting_) {
      switch (how) {
      case end::right:
        ++seen_.right;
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
        seen_.changed_latency.add(now - one.due);
        break;
      case end::lost:
        ++seen_.lost;
        break;
      case end::cut_off:
        ++seen_.cut_off;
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
      on.give({.due = instant::max(), .could_go = now});
    }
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
  instant from_ = instant::max(), end_ = instant::max(), stopped_{};
  // With a rate: the connections with so many requests under way, for each number. In each list
  // the one that has waited for longest is first.
  std::vector<std::list<link*>> with_;
  std::size_t fewest_ = 0; // the first number of which there is one
  vtr::sync::event place_freed_;
  bool counting_ = false;       // from from_ on
  std::uint64_t under_way_ = 0; // due, and not ended
  tally seen_;
};

} // namespace load

// One thread's part of a run: its connections to the server, and the requests on them.
//
//   load::worker work(net, part);
//   const load::tally seen = co_await work.run(line);
//
// Without a rate (the closed loop) every connection has `at_once` requests under way, and an
// answer brings the next request at once: as much as the server can do. With a rate (the open
// loop) the requests are due at moments that nobody but the schedule decides. One that finds no
// place, because all connections have `at_once` under way, waits for one, and its time counts from
// the moment that it was due: a server that stands still for a second has made everybody wait who
// came in that second, not only those whose requests it had.
//
// A run is a warm-up and then the measured time. A request counts when it had not ended before
// the measured time and was due (in the closed loop: was sent) before that was over, so a
// connection on which nothing comes since the warm-up is seen. Each of those ends as exactly one
// of: right, wrong, lost, unanswered. What the server gets done in a second is counted by the
// moment of the answer.
//
// HTTP/1.1 only. Several requests at once on a connection are a pipeline, so what is sent has to
// be safe to send twice (RFC 9112 9.3.2): when a connection ends with requests behind the answer
// that it ended with, they go out again on the next.
//
// Everything runs on the network's loop and by its clock.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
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
#include <vtr/net/network.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "histogram.hpp"
#include "schedule.hpp"

namespace load {

// What one thread does.
struct part {
  vtr::io::ipv6_endpoint to;
  std::string request;                 // its bytes, the same each time
  const right_answer* right = nullptr; // outlives the worker
  std::size_t connections = 1;
  std::size_t at_once = 1;                              // requests on each connection
  double rate = 0;                                      // a second, of this thread; 0: closed loop
  vtr::time::duration warm_up{};                        // may be none
  vtr::time::duration measured = vtr::time::seconds(1); // more than none
  vtr::time::duration patience = vtr::time::seconds(2); // for late answers after the measured time
  std::uint64_t seed = 1;                               // of the schedule
  vtr::time::duration (*thread_time)() noexcept = nullptr; // what this thread has computed so far
};

// What one thread saw, or several together.
struct tally {
  histogram latency;  // of the right answers, and the waits of the unanswered
  histogram lateness; // of the tool: from when a request could go out until it did
  // The requests that count (the top of this file): asked is the sum of the five below it.
  std::uint64_t asked = 0;
  std::uint64_t right = 0;
  std::uint64_t wrong_status = 0;
  std::uint64_t wrong_content = 0;
  std::uint64_t lost = 0;       // the connection failed, or what came was no answer
  std::uint64_t unanswered = 0; // when the patience was over
  // The right answers that came in the measured time, whenever they were asked for.
  std::uint64_t done_in_time = 0;
  std::uint64_t sent_again = 0;      // requests behind an answer with which a connection ended
  std::uint64_t failed_connects = 0; // in the whole run
  vtr::time::duration computed{};    // the thread's time in the measured time
  std::uint16_t other_status = 0;    // the last wrong one; 0: there was none

  void add(const tally& other) noexcept {
    latency.add(other.latency);
    lateness.add(other.lateness);
    asked += other.asked;
    right += other.right;
    wrong_status += other.wrong_status;
    wrong_content += other.wrong_content;
    lost += other.lost;
    unanswered += other.unanswered;
    done_in_time += other.done_in_time;
    sent_again += other.sent_again;
    failed_connects += other.failed_connects;
    computed += other.computed;
    if (other.other_status != 0)
      other_status = other.other_status;
  }
};

// One thread's connections and what they do. It is run once. `net` outlives it.
template <vtr::net::network Net>
class worker {
  using instant = vtr::time::instant;
  using duration = vtr::time::duration;
  using stream = typename Net::stream_type;

public:
  worker(Net& net, part what)
      : net_(&net), loop_(&net.loop()), what_(std::move(what)), door_(*loop_, connecting_at_once),
        place_freed_(*loop_) {
    VTR_ASSERT(what_.right != nullptr && !what_.request.empty() && what_.connections != 0 &&
               what_.at_once != 0 && what_.measured > duration::zero());
    const std::size_t copies =
        std::clamp<std::size_t>(write_most / what_.request.size(), 1, what_.at_once);
    for (std::size_t i = 0; i < copies; ++i)
      batch_ += what_.request;
    for (std::size_t i = 0; i < what_.connections; ++i)
      links_.emplace_back(*this);
  }
  worker(const worker&) = delete;
  worker& operator=(const worker&) = delete;

  // Opens the connections, then awaits `line()`, a task that gives the moment at which the
  // warm-up begins (the same one for all threads), and makes the run. Failures of the server and
  // of its connections are in the tally. Throws: std::bad_alloc.
  template <class Line>
  vtr::task<tally> run(Line line) {
    co_await vtr::exec::with_scope(
        [&](vtr::exec::open_scope& scope) { return drive(scope, line); });
    for (const link& each : links_)
      each.count_unanswered();
    // Those that never got a place.
    while (due_ && due_->next() < end_) {
      ++seen_.asked;
      count_unanswered(due_->take());
    }
    co_return std::move(seen_);
  }

private:
  static constexpr std::size_t write_most = 16 * 1024;  // bytes of requests in one write
  static constexpr std::size_t connecting_at_once = 64; // more could overrun a server's queue
  static constexpr duration connect_within = vtr::time::seconds(5);
  static constexpr duration first_pause = vtr::time::milliseconds(1); // after a failed connection
  static constexpr duration longest_pause = vtr::time::seconds(1);
  static constexpr duration tick = vtr::time::milliseconds(1);

  // A request that has a place on a connection.
  struct request {
    instant due;      // its time counts from here; max(): from when it is sent
    instant could_go; // it was due and had a place; max(): nobody can say, no lateness
    bool counted = false;
  };
  enum class end : std::uint8_t { right, wrong_status, wrong_content, lost };

  // One connection, made anew whenever it ends, and its requests in the order of their answers.
  class link {
  public:
    explicit link(worker& of)
        : of_(&of), ring_(of.what_.at_once), room_(answer_reader::head_room),
          reader_(*of.what_.right), news_(*of.loop_) {}

    // Takes a request, on a place that is free.
    void give(request one) noexcept {
      VTR_ASSERT(given_ < ring_.size());
      if (!up_)
        one.could_go = instant::max();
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
          reader_ = answer_reader(*of_->what_.right);
          mid_answer_ = false;
          up_ = true;
          write_done_ = of_->loop_->now();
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

    // The measured time begins: what is under way counts.
    void begin_counting() noexcept {
      for (std::size_t i = 0; i < given_; ++i)
        if (request& one = at(i); one.due != instant::max()) {
          one.counted = true;
          of_->count_asked();
        }
    }
    void count_unanswered() const noexcept {
      for (std::size_t i = 0; i < given_; ++i)
        if (const request& one = at(i); one.counted)
          of_->count_unanswered(one.due);
    }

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
          auto made = co_await of_->net_->connect(of_->what_.to, late.token());
          if (made)
            way.emplace(std::move(*made));
        } catch (const vtr::failure&) { // counted below, and tried again after a pause
          way.reset();
        }
      }
      of_->door_.release();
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
          const instant now = of_->loop_->now();
          if (*got.status == 0) {
            verdict last{};
            if (reader_.ended_by_close(last))
              take(last, now);
            break;
          }
          if (!take_all(in, now))
            break;
        }
      } catch (const vtr::failure&) { // a reset
        (void)0;
      }
      mid_answer_ = mid_answer_ || reader_.in_content() || reader_.broken() || in.size() != 0;
      scope.cancel();
    }
    // What has come. False when the connection is of no more use.
    bool take_all(vtr::lease& in, instant now) {
      const auto bytes = in.bytes();
      in.trim_front(reader_.feed({reinterpret_cast<char*>(bytes.data()), bytes.size()},
                                 [&](verdict what) { take(what, now); }));
      if (reader_.broken() || mid_answer_)
        return false;
      if (reader_.said_close() && !reader_.in_content())
        return false;
      const std::uint32_t left = in.size(); // the start of a head
      if (left != 0 && in.offset() != 0)
        std::memmove(in.storage(), in.bytes().data(), left);
      in.set_region(0, left);
      return true;
    }
    void take(verdict what, instant now) {
      if (sent_ == 0) { // an answer that nobody asked for
        mid_answer_ = true;
        return;
      }
      ++answered_;
      if (what == verdict::wrong_status)
        of_->seen_.other_status = reader_.status();
      constexpr end ends[] = {end::right, end::wrong_status, end::wrong_content};
      finish(ends[static_cast<std::size_t>(what)], now);
    }
    // The oldest request has ended.
    void finish(end how, instant now) {
      const request one = at(0);
      first_ = (first_ + 1) % ring_.size();
      --given_;
      if (sent_ != 0)
        --sent_;
      of_->ended(*this, one, how, now);
    }

    vtr::task<void> write_side(stream& way, vtr::io::cancel_token stop) {
      const std::size_t size = of_->what_.request.size();
      vtr::lease out;
      try {
        while (true) {
          if (out.size() == 0) {
            if (sent_ == given_) {
              news_.reset();
              const auto more = co_await news_.wait(stop);
              if (!more)
                co_return;
              continue;
            }
            const std::size_t now_sent = std::min(given_ - sent_, of_->batch_.size() / size);
            send_next(now_sent);
            out = vtr::lease::borrow(std::as_writable_bytes(std::span(of_->batch_)));
            out.commit(now_sent * size);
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
      for (; count != 0; --count, ++sent_) {
        request& one = at(sent_);
        if (one.due == instant::max()) {
          one.due = now;
          one.counted = of_->counting_;
          if (one.counted)
            of_->count_asked();
        }
        if (one.counted && one.could_go != instant::max())
          of_->seen_.lateness.add(now - std::max(one.could_go, write_done_));
        one.could_go = instant::max(); // once, should it go out again
      }
    }

    // The connection has ended, or there was none. Of the requests on it the first is lost when its
    // answer had begun, or when this server answers nothing. Those behind it go out again.
    void clear_up(bool was_up) {
      const instant now = of_->loop_->now();
      if (!was_up) {
        for (std::size_t left = given_; left != 0; --left)
          finish(end::lost, now);
        return;
      }
      if (sent_ != 0 && (mid_answer_ || answered_ == 0))
        finish(end::lost, now);
      of_->seen_.sent_again += sent_;
      sent_ = 0;
    }

    worker* of_;
    std::vector<request> ring_; // from first_: those that are sent, then those that are not yet
    std::size_t first_ = 0;
    std::size_t given_ = 0;    // requests in the ring
    std::size_t sent_ = 0;     // of them, on this connection
    std::size_t answered_ = 0; // on this connection
    std::vector<std::byte> room_;
    answer_reader reader_;
    vtr::sync::event news_; // a request was given
    instant write_done_{};  // the last write's end: before it none could go out
    bool up_ = false;
    bool mid_answer_ = false; // the connection ended within an answer, or with a wrong one
  };

  struct place {
    link* on;
    instant since; // when it became free
  };

  template <class Line>
  vtr::task<void> drive(vtr::exec::open_scope& scope, Line& line) {
    for (link& each : links_)
      scope.start(each.live(scope.token()));
    while (tried_ != links_.size())
      (void)co_await loop_->sleep_for(tick);
    const instant start = co_await line();
    from_ = start + what_.warm_up;
    end_ = from_ + what_.measured;
    (void)co_await loop_->sleep_until(start);
    if (what_.rate > 0) {
      due_.emplace(what_.rate, start, what_.seed);
      for (std::size_t i = 0; i < what_.at_once; ++i)
        for (link& each : links_)
          free_.push_back({&each, start});
      scope.start(pace(scope.token()));
    } else {
      for (std::size_t i = 0; i < what_.at_once; ++i)
        for (link& each : links_)
          each.give({.due = instant::max(), .could_go = loop_->now()});
    }
    (void)co_await loop_->sleep_until(from_);
    counting_ = true;
    for (link& each : links_)
      each.begin_counting();
    const duration before = thread_time();
    (void)co_await loop_->sleep_until(end_);
    seen_.computed = thread_time() - before;
    while (!all_ended() && loop_->now() < end_ + what_.patience)
      (void)co_await loop_->sleep_for(tick);
    stopped_ = loop_->now();
    scope.cancel();
  }
  [[nodiscard]] duration thread_time() const noexcept {
    return what_.thread_time != nullptr ? what_.thread_time() : duration{};
  }
  [[nodiscard]] bool all_ended() const noexcept {
    return under_way_ == 0 && (!due_ || due_->next() >= end_);
  }

  // Gives out what is due, at its time.
  vtr::task<void> pace(vtr::io::cancel_token stop) {
    while (due_->next() < end_) {
      const instant now = loop_->now();
      if (due_->next() > now) {
        const auto slept = co_await loop_->sleep_until(due_->next(), stop);
        if (!slept)
          co_return;
        continue;
      }
      give_due(now);
      if (free_.empty()) {
        place_freed_.reset();
        const auto freed = co_await place_freed_.wait(stop);
        if (!freed)
          co_return;
      }
    }
  }
  void give_due(instant now) {
    while (!free_.empty() && due_->next() <= now && due_->next() < end_) {
      const instant due = due_->take();
      const place on = free_.front();
      free_.pop_front();
      if (counting_)
        count_asked();
      on.on->give({.due = due, .could_go = std::max(due, on.since), .counted = counting_});
    }
  }

  void ended(link& on, const request& one, end how, instant now) {
    if (how == end::right && in_measured(now))
      ++seen_.done_in_time;
    if (one.counted) {
      --under_way_;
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
      case end::lost:
        ++seen_.lost;
        break;
      }
    }
    if (due_) {
      free_.push_back({&on, now});
      give_due(now);
      if (!free_.empty())
        place_freed_.set();
    } else if (now < end_) {
      on.give({.due = instant::max(), .could_go = now});
    }
  }

  [[nodiscard]] bool in_measured(instant when) const noexcept {
    return when >= from_ && when < end_;
  }
  void count_asked() noexcept {
    ++seen_.asked;
    ++under_way_;
  }
  void count_unanswered(instant due) noexcept {
    ++seen_.unanswered;
    seen_.latency.add_unfinished(stopped_ - due);
  }

  Net* net_;
  vtr::exec::executor* loop_;
  part what_;
  std::string batch_; // the request, as often as goes into one write; nobody changes it
  vtr::sync::semaphore door_;
  std::deque<link> links_;
  std::size_t tried_ = 0; // the links whose first connection was made, or failed
  instant from_ = instant::max(), end_ = instant::max(), stopped_{};
  std::optional<schedule> due_; // the open loop's; those before next() have been given a place
  std::deque<place> free_;      // the open loop's, the one that is free for longest first
  vtr::sync::event place_freed_;
  bool counting_ = false;       // from from_ on
  std::uint64_t under_way_ = 0; // counted, and not ended
  tally seen_;
};

} // namespace load

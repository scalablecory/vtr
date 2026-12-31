// One of a worker's connections (worker.hpp), made anew whenever it ends, and its requests.
//
// A `link` holds the requests that wait to be sent, and beside them the connections that carry
// the others. There is one, but for a server that says that it takes no more on it while some are
// under way (GOAWAY): the next connection opens at once, and the old one brings the answers that it
// still owes.
//
//   given to the link ---- a connection takes more ----> sent ---- answered, or lost ----> ended
//        ^                                                 |
//        +---- the server will not do it, or has ended ----+
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <list>
#include <optional>
#include <string_view>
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
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

#include "answers.hpp"
#include "http1.hpp"
#include "system.hpp"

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

// A request that has a place on a connection.
struct request {
  vtr::time::instant due;      // its time counts from here; in the closed loop: it got its place
  vtr::time::instant could_go; // it was due and had a place; max(): nobody can say, no lateness
  std::uint8_t had = 0;        // of `again`, why it has gone out again so far, where that counts
  bool went_out = false;       // once at least
  call what{};                 // of a scenario
};
// Why a request goes out again. The first three are wrong of the server.
enum again : std::uint8_t {
  after_refusal = 1,
  after_drop = 2,
  after_error = 4,
  after_goodbye = 8,
  after_idle = 16,
  after_trouble = after_refusal | after_drop | after_error,
};
// How it ended.
enum class end : std::uint8_t {
  right,
  wrong_status,
  wrong_content,
  changed,
  malformed,
  lost,
  cut_off,
  crossed // lost, by the end of an idle connection or by the server's fault: nobody can say
};

// One connection and the requests that are sent on it, which come from a `Link`. The worker counts
// what becomes of them.
template <class Worker, class Link, class Net, class Wire>
class carrier {
  using instant = vtr::time::instant;
  using stream = typename Net::stream_type;

public:
  carrier(Worker& of, Link& on)
      : of_(&of), on_(&on), ring_(of.what_.at_once), room_(first_room), wire_(of.common_),
        news_(*of.loop_), written_(*of.loop_) {}

  [[nodiscard]] bool busy() const noexcept { return busy_; }
  // Whether the server has answered on it.
  [[nodiscard]] bool is_of_use() const noexcept { return answered_ != 0; }
  // There may be something to write.
  void wake() noexcept { news_.set(); }

  // Before serve(), for the connection that serve() is given.
  void begin(stream& way) {
    if constexpr (has_clock)
      wire_.begin(way.end());
    else
      wire_.begin();
    busy_ = true;
    answered_ = 0;
    left_ = told_ = false;
    knows_lost_ = of_->counting_;
    lost_before_ = 0;
    write_done_ = quiet_until_ = of_->loop_->now();
    woke_ = instant::max();
  }
  // Until the connection has ended, or `stop`.
  vtr::task<void> serve(stream way, vtr::io::cancel_token stop) {
    co_await vtr::exec::with_scope(stop, [&](vtr::exec::open_scope& scope) {
      scope.start(write_side(way, scope));
      return read_side(way, scope);
    });
    if constexpr (has_clock) // nothing else tells the server
      co_await way.goodbye();
    if constexpr (counts_datagrams)
      if (knows_lost_)
        of_->seen_.datagrams_lost += way.datagrams_lost() - lost_before_;
    if constexpr (ports_are_few && requires { way.abort(); })
      way.abort();
    else
      way.close();
    if (stop.requested())
      co_return; // what is under way is counted by the worker
    const bool was_current = on_->leaves(*this);
    clear_up();
    busy_ = false;
    if (was_current)
      on_->left();
  }

  // Requests that are sent and not ended, and `each` of them.
  [[nodiscard]] std::size_t count() const noexcept { return sent_; }
  template <class Each>
  void for_each(Each each) const {
    for (std::size_t i = 0; i < sent_; ++i)
      each(at(i).its);
  }

  // For the wire (http1.hpp).
  [[nodiscard]] typename Wire::mark& mark_of(std::size_t i) noexcept { return at(i).mark; }
  [[nodiscard]] const call& call_of(std::size_t i) const noexcept { return at(i).its.what; }
  void ended(std::size_t i, verdict what, std::uint16_t status) {
    if (what == verdict::wrong_status)
      of_->seen_.other_status = status;
    constexpr end ends[] = {end::right, end::wrong_status, end::wrong_content, end::changed};
    heard(i, ends[static_cast<std::size_t>(what)]);
  }
  void cut_off(std::size_t i, std::string_view code) {
    if (of_->counting_ && !code.empty())
      of_->seen_.reset_with = code;
    heard(i, end::cut_off);
  }
  // No answer by which the connection is of use: one that brings nothing else is not made anew at
  // once.
  void malformed(std::size_t i) { finish(i, end::malformed, server_spoke()); }
  void refused(std::size_t i) {
    on_->refused_one(server_spoke());
    auto& seen = of_->seen_;
    send_again(i, after_refusal, seen.refused, seen.refused_requests);
  }

private:
  static constexpr bool counts_datagrams = requires(stream& way) { way.datagrams_lost(); };
  // The wire is a protocol's clock too (http3.hpp), and moves datagrams.
  static constexpr bool has_clock = requires(const Wire& wire) { wire.wakes_at(); };
  static constexpr vtr::time::duration least_wait = vtr::time::microseconds(100);
  static constexpr std::size_t first_room = [] {
    if constexpr (has_clock)
      return Wire::room;
    else
      return std::size_t{1024}; // most answers fit
  }();
  static constexpr vtr::time::duration long_idle = vtr::time::milliseconds(100); // no server waits
                                                                                 // less
  struct sent {
    request its{};
    [[no_unique_address]] typename Wire::mark mark{};
  };

  sent& at(std::size_t i) noexcept { return ring_[(first_ + i) % ring_.size()]; }
  const sent& at(std::size_t i) const noexcept { return ring_[(first_ + i) % ring_.size()]; }

  // Ends the scope when the connection has ended, in whatever way.
  vtr::task<void> read_side(stream& way, vtr::exec::open_scope& scope) {
    vtr::lease in = vtr::lease::borrow(room_);
    try {
      while (true) {
        auto got = co_await way.read(std::move(in), scope.token());
        in = std::move(got.buffer);
        if constexpr (counts_datagrams)
          if (of_->counting_ && !std::exchange(knows_lost_, true))
            lost_before_ = way.datagrams_lost(); // before the measured time
        if constexpr (has_clock) {
          if (scope.token().requested())
            break;
          if (!got.status) { // no memory, or word from the network that anybody can forge
            (void)co_await of_->loop_->sleep_for(vtr::time::milliseconds(1), scope.token());
            continue;
          }
        } else {
          if (!got.status)
            break; // stopped, or no memory for it
          if (*got.status == 0) {
            wire_.closed(*this);
            break;
          }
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
    if (of_->counting_) {
      of_->seen_.least_at_once = std::min(of_->seen_.least_at_once, wire_.most_at_once());
      if (!wire_.broke().empty() && !std::exchange(told_, true)) {
        ++of_->seen_.broke_rules;
        of_->seen_.broke_rule = wire_.broke();
      } else if (!wire_.ended_with().empty() && !std::exchange(told_, true)) {
        ++of_->seen_.broken_off;
        of_->seen_.broken_off_with = wire_.ended_with();
      }
    }
    if (wire_.over())
      return false;
    if (!wire_.takes_more()) {
      retire();
      if (sent_ == 0)
        return false;
    }
    if (wire_.owes() || on_->waits_for(*this) != 0)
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
    ++answered_;
    const instant now = server_spoke();
    on_->answered();
    finish(i, how, now);
  }
  // Something about a request came now, be it an answer or not.
  instant server_spoke() noexcept {
    on_->heard_ = true;
    woke_ = instant::max();
    return quiet_until_ = of_->loop_->now();
  }
  void finish(std::size_t i, end how, instant now) { on_->ended(remove(i), how, now); }
  // The others keep their order.
  request remove(std::size_t i) noexcept {
    const request one = at(i).its;
    for (; i != 0; --i)
      at(i) = std::move(at(i - 1));
    first_ = (first_ + 1) % ring_.size();
    --sent_;
    return one;
  }

  vtr::task<void> write_side(stream& way, vtr::exec::open_scope& scope) {
    const vtr::io::cancel_token stop = scope.token();
    vtr::lease out;
    try {
      while (true) {
        if (out.size() == 0) {
          const bool rests = on_->rests(*this);
          const outgoing next = fill(rests ? 0 : on_->waits_for(*this));
          written_.set(); // all that was to be written before is
          if (rests)
            on_->rest_all();
          else if (on_->waits_for(*this) != 0)
            on_->held_back(next.requests, sent_ + next.requests >= wire_.most_at_once() ||
                                              wire_.waits_for_server());
          if constexpr (!Link::may_refuse)
            of_->seen_.waited_for_acts |= of_->counting_ && wire_.waits_for_server();
          send_next(next.requests);
          if constexpr (has_clock) {
            if (wire_.over()) { // its time was over, and nothing comes that would tell
              scope.cancel();
              co_return;
            }
          }
          if (next.bytes.empty()) {
            news_.reset();
            if constexpr (has_clock) {
              vtr::io::linked_cancel_source late(stop);
              // Not at once, for a moment that is over already: the others run too.
              const instant wakes =
                  std::max(rests ? std::min(wire_.wakes_at(), on_->rests_until_) : wire_.wakes_at(),
                           of_->loop_->now() + least_wait);
              const vtr::exec::executor::deadline limit(*of_->loop_, late.source(), wakes);
              (void)co_await news_.wait(late.token());
              if (stop.requested())
                co_return;
            } else if (rests) {
              co_await news_until(on_->rests_until_, stop);
              if (stop.requested())
                co_return;
            } else {
              const auto more = co_await news_.wait(stop);
              if (!more)
                co_return;
            }
            continue;
          }
          if (!wire_.takes_more())
            retire();
          out = vtr::lease::borrow(next.bytes);
          out.commit(next.bytes.size());
        }
        auto put = co_await way.write(std::move(out), stop);
        out = std::move(put.buffer);
        if constexpr (has_clock) {
          if (stop.requested())
            co_return;
          out = {}; // a datagram that the system did not take is a lost one
        } else {
          if (!put.status)
            co_return; // stopped, or no memory for it: the run's end tells of the unanswered
          out.trim_front(*put.status);
        }
        write_done_ = of_->loop_->now();
      }
    } catch (const vtr::failure&) { // the side that reads a stream hears of it too
      if constexpr (has_clock)
        scope.cancel();
      co_return;
    }
  }
  // A frame of its own, which only a connection has whose server refuses.
  [[gnu::noinline]] vtr::task<void> news_until(instant wakes, vtr::io::cancel_token stop) {
    vtr::io::linked_cancel_source late(stop);
    const vtr::exec::executor::deadline limit(*of_->loop_, late.source(), wakes);
    (void)co_await news_.wait(late.token());
  }
  outgoing fill(std::size_t unsent) {
    const auto mark = [this](std::size_t i) -> typename Wire::mark& { return at(sent_ + i).mark; };
    const auto what = [this](std::size_t i) -> const call& { return on_->waiting(i).what; };
    if constexpr (has_clock)
      return wire_.fill(unsent, mark, sent_, what);
    else
      return wire_.fill(unsent, mark, what);
  }
  void send_next(std::size_t count) noexcept {
    if (count == 0)
      return;
    const instant now = of_->loop_->now();
    const bool wakes = sent_ == 0 && now - quiet_until_ >= long_idle;
    if (wakes)
      woke_ = now;
    for (; count != 0; --count, ++sent_) {
      request one = on_->next();
      if (of_->counting_) {
        on_->asked_ = true;
        if (wakes)
          ++of_->seen_.idle_sent;
        if (one.could_go != instant::max())
          of_->seen_.lateness.add(now - std::max(one.could_go, write_done_));
      }
      one.could_go = instant::max(); // once, should it go out again
      one.went_out = true;
      of_->seen_.cold_sent += one.what.cold ? 1 : 0;
      at(sent_).its = one;
    }
  }

  // No new request goes out here. Those that the server says it will not do go out again on
  // another connection, and the others have their answers still to come.
  void retire() {
    const bool was_current = on_->leaves(*this);
    for (std::size_t i = sent_; i-- != 0;)
      if (wire_.gave_back(at(i).mark))
        send_again(i, wire_.fate_of(i, at(i).mark, false, answered_ != 0));
    if (was_current)
      on_->left();
  }
  // Servers end a connection that was idle for long, and a request can cross with that.
  [[nodiscard]] bool may_have_crossed() const noexcept {
    return woke_ != instant::max() && of_->loop_->now() - woke_ < long_idle;
  }
  void send_again(std::size_t i, fate what) {
    auto& seen = of_->seen_;
    if (what == fate::announced)
      send_again(i, after_goodbye, seen.sent_again, seen.sent_again_requests);
    else if (what == fate::thrown_back)
      send_again(i, after_error, seen.thrown_back, seen.thrown_back_requests);
    else if (may_have_crossed())
      send_again(i, after_idle, seen.idle_dropped, seen.idle_requests);
    else
      send_again(i, after_drop, seen.dropped, seen.dropped_requests);
  }
  // Counted as one more time of that kind, and once as a request of it.
  void send_again(std::size_t i, again why, std::uint64_t& times, std::uint64_t& requests) {
    request one = remove(i);
    if (of_->counting_) {
      ++times;
      if ((one.had & why) == 0)
        ++requests;
      one.had = static_cast<std::uint8_t>(one.had | why);
    }
    on_->put_back(one);
  }
  // Whether the server may have done what the request asks for, and would do it twice.
  [[nodiscard]] bool may_have_acted(const sent& one) const {
    const scenario* const of = of_->what_.right->of;
    return of != nullptr && of->acts(one.its.what) && !wire_.gave_back(one.mark);
  }
  // The connection has ended. Of the requests on it the wire says which are lost. The others go
  // out again, but for those that may not be sent twice.
  void clear_up() {
    const instant now = of_->loop_->now();
    const bool any = answered_ != 0;
    const std::size_t all = sent_;
    for (std::size_t place = 0, i = 0; place < all; ++place) {
      // After each the next one is at i.
      const fate its = wire_.fate_of(place, at(i).mark, left_, any);
      if (its == fate::lost)
        finish(i, end::lost, now);
      else if (its != fate::announced && may_have_acted(at(i)))
        // After an announced end the server does no further request (RFC 9112 9.6).
        finish(i, its == fate::dropped && may_have_crossed() ? end::crossed : end::lost, now);
      else
        ++i;
    }
    while (sent_ != 0) // the last one first, so that they are in their order again; none is lost
      send_again(sent_ - 1, wire_.fate_of(sent_, at(sent_ - 1).mark, false, true));
  }

  Worker* of_;
  Link* on_;
  std::vector<sent> ring_; // from first_, the oldest one
  std::size_t first_ = 0;
  std::size_t sent_ = 0;
  std::size_t answered_ = 0;
  std::vector<std::byte> room_; // to read into
  Wire wire_;
  vtr::sync::event news_;         // there may be something to write
  vtr::sync::event written_;      // the wire has filled its next write
  instant write_done_{};          // the last write's end: before it none could go out
  instant quiet_until_{};         // when the last answer came, or the connection was made
  instant woke_ = instant::max(); // the first request after a long idle time went out; max():
                                  // there was none, or it is answered
  bool busy_ = false;             // from begin() until the connection has ended
  bool left_ = false;             // it ended with bytes that are no whole head or frame
  bool told_ = false;             // the server's error is counted
  bool knows_lost_ = false;       // lost_before_ is known: the measured time has begun here
  std::uint64_t lost_before_ = 0; // of its datagrams, before that
};

// What the worker has for each of its connections.
template <class Worker, class Net, class Wire>
class basic_link {
  using instant = vtr::time::instant;
  using duration = vtr::time::duration;
  using stream = typename Net::stream_type;
  using carrier_type = carrier<Worker, basic_link, Net, Wire>;

public:
  // Where the worker keeps it with a rate: in the list of those with as many requests, since when
  // it has a free place.
  typename std::list<basic_link*>::iterator listed;
  instant free_since{};
  // Its requests, those that wait and those that are sent.
  [[nodiscard]] std::size_t given() const noexcept { return given_; }

  basic_link(Worker& of, std::size_t address)
      : of_(&of), address_(address), ring_(of.what_.at_once), changed_(*of.loop_) {}

  // Takes a request, on a place that is free.
  void give(request one) noexcept {
    VTR_ASSERT(given_ < ring_.size());
    if (now_ == nullptr)
      waits_for_connection(one);
    at(waiting_++) = one;
    ++given_;
    if (now_ != nullptr)
      now_->wake();
  }

  // Until the scope is stopped, in which its connections are.
  vtr::task<void> live(vtr::exec::open_scope& all) {
    const vtr::io::cancel_token stop = all.token();
    duration pause = first_pause;
    bool tried = false, was_open = false;
    while (!stop.requested()) {
      std::optional<stream> way = co_await connected(stop);
      if (!std::exchange(tried, true))
        ++of_->tried_;
      if (way && !std::exchange(was_open, true))
        of_->opened();
      bool was_of_use = false;
      if (way) {
        carrier_type& one = unused();
        one.begin(*way);
        now_ = &one;
        changed_.reset();
        all.start(one.serve(std::move(*way), stop));
        (void)co_await changed_.wait(stop);
        // One that ends and still owes answers was of use too. That is a promise, so it counts once
        // for each answer that comes: a server that never keeps it is asked ever more slowly.
        was_of_use = one.is_of_use() || (one.count() != 0 && std::exchange(promises_count_, false));
      }
      if (stop.requested())
        co_return;
      if (!way)
        lose_waiting();
      if (was_of_use) {
        pause = first_pause;
        continue;
      }
      (void)co_await of_->loop_->sleep_for(pause, stop);
      pause = std::min(pause * 2, longest_pause);
    }
  }

  // After the run.
  void count_unanswered() const noexcept {
    bool any_sent = false;
    for (const carrier_type& each : carriers_) {
      any_sent = any_sent || each.count() != 0;
      each.for_each([this](const request& one) { of_->count_unanswered(one); });
    }
    for (std::size_t i = 0; i < waiting_; ++i) {
      of_->count_unanswered(at(i));
      if (may_refuse && now_ != nullptr && full_ && !at(i).went_out)
        ++of_->seen_.never_sent;
    }
    if ((asked_ || any_sent) && !heard_)
      ++of_->seen_.silent;
  }

private:
  friend carrier_type;
  static constexpr duration connect_within = vtr::time::seconds(5);
  static constexpr duration first_pause = vtr::time::milliseconds(1); // after a failed connection
  static constexpr duration longest_pause = vtr::time::seconds(1);
  // Only what has streams can refuse one request alone.
  static constexpr bool may_refuse = Wire::speaks != protocol::http1;
  static constexpr std::size_t free_refusals = 3; // in a row, before it rests
  static constexpr duration first_rest = vtr::time::milliseconds(1);
  static constexpr duration longest_rest = vtr::time::milliseconds(100);

  request& at(std::size_t i) noexcept { return ring_[(first_ + i) % ring_.size()]; }
  const request& at(std::size_t i) const noexcept { return ring_[(first_ + i) % ring_.size()]; }

  carrier_type& unused() {
    for (carrier_type& each : carriers_)
      if (!each.busy())
        return each;
    return carriers_.emplace_back(*of_, *this);
  }

  vtr::task<std::optional<stream>> connected(vtr::io::cancel_token stop) {
    const auto turn = co_await of_->door_.acquire(stop);
    if (!turn)
      co_return std::nullopt;
    std::optional<stream> way;
    std::string_view why = "no answer in 5 seconds";
    static_assert(connect_within == vtr::time::seconds(5));
    {
      vtr::io::linked_cancel_source late(stop);
      const vtr::exec::executor::deadline limit(*of_->loop_, late.source(),
                                                of_->loop_->now() + connect_within);
      try {
        auto made =
            co_await of_->net_->connect(address_behind(of_->what_.to, address_), late.token());
        if (made)
          way.emplace(std::move(*made));
      } catch (const vtr::failure& e) { // counted below, and tried again after a pause
        why = e.what();
        way.reset();
      }
    }
    of_->door_.release();
    if constexpr (requires { of_->net_->ports(); }) // a secure one, whose streams do not tell
      of_->seen_.ports.add(of_->net_->ports());
    else if (way)
      of_->seen_.ports.note(*way);
    if (way && of_->in_measured(of_->loop_->now()))
      ++of_->seen_.connected_in_time;
    if (!way && !stop.requested()) {
      ++of_->seen_.failed_connects;
      of_->seen_.not_taken_since = why;
    }
    co_return way;
  }
  // Nobody took the connection.
  void lose_waiting() {
    const instant now = of_->loop_->now();
    for (std::size_t left = waiting_; left != 0; --left)
      ended(next(), end::lost, now);
  }

  // For its connections. How many requests wait to go out on this one; and the first of them.
  [[nodiscard]] std::size_t waits_for(const carrier_type& one) const noexcept {
    return &one == now_ ? waiting_ : 0;
  }
  [[nodiscard]] const request& waiting(std::size_t i) const noexcept { return at(i); }
  request next() noexcept {
    VTR_ASSERT(waiting_ != 0);
    const request one = at(0);
    first_ = (first_ + 1) % ring_.size();
    --waiting_;
    return one;
  }
  // One goes out again before all others.
  void put_back(request one) noexcept {
    if (now_ == nullptr)
      waits_for_connection(one);
    first_ = (first_ + ring_.size() - 1) % ring_.size();
    ++waiting_;
    at(0) = one;
    if (now_ != nullptr)
      now_->wake();
  }
  // Of those that wait the first `count` go out now. With `full` the server takes no more at once
  // on the connection than it has, so the others wait for it and not for this program.
  void held_back(std::size_t count, bool full) noexcept {
    full_ = full && count < waiting_;
    for (std::size_t i = count; full && i < waiting_; ++i)
      at(i).could_go = instant::max();
  }
  // The server refuses one request after another and answers none: sent again at once each would
  // go round as fast as the two computers can. So nothing goes out for a while, and for longer
  // each time, until an answer comes. That is in the requests' times, as the server's doing.
  void refused_one(instant now) noexcept {
    if (++refused_in_row_ < free_refusals || now < rests_until_) // of those sent before the rest
      return;
    rests_until_ = now + rest_;
    rest_ = std::min(rest_ * 2, longest_rest);
  }
  // What waits goes out with the bytes that brought the answer (take_all()).
  void answered() noexcept {
    promises_count_ = true;
    if constexpr (may_refuse) {
      refused_in_row_ = 0;
      rest_ = first_rest;
      rests_until_ = {};
    }
  }
  // Whether requests wait for this connection and may not go out yet.
  [[nodiscard]] bool rests(const carrier_type& one) const noexcept {
    if constexpr (may_refuse)
      return waits_for(one) != 0 && of_->loop_->now() < rests_until_;
    else
      return false;
  }
  void rest_all() noexcept {
    full_ = false;
    for (std::size_t i = 0; i < waiting_; ++i)
      at(i).could_go = instant::max();
  }
  // This connection takes no more. False when it had said so before.
  bool leaves(const carrier_type& one) noexcept {
    if (&one != now_)
      return false;
    now_ = nullptr;
    for (std::size_t i = 0; i < waiting_; ++i)
      waits_for_connection(at(i));
    return true;
  }
  // The next one is to be made.
  void left() noexcept { changed_.set(); }
  void ended(const request& one, end how, instant now) {
    --given_;
    of_->ended(*this, one, how, now);
  }

  // A request that has no connection to go out on: no delay of it is the tool's.
  static void waits_for_connection(request& one) noexcept { one.could_go = instant::max(); }

  Worker* of_;
  std::size_t address_;       // which of the server's, as address_behind() counts them
  std::vector<request> ring_; // those that wait to be sent, from first_
  std::size_t first_ = 0;
  std::size_t waiting_ = 0;
  std::size_t given_ = 0;            // these, and those that are sent
  std::list<carrier_type> carriers_; // one for most servers; the first one is made when needed
  carrier_type* now_ = nullptr;      // the one on which requests go out
  vtr::sync::event changed_;         // there is no such one any more
  bool full_ = false;                // the last write left some, for the server takes no more
  // In the whole run, on whichever connection: a request that counts was sent; an answer came, or
  // another word about a request.
  bool asked_ = false, heard_ = false;
  bool promises_count_ = true;     // an answer came since the last connection that only owed some
  std::size_t refused_in_row_ = 0; // requests, since the last answer
  instant rests_until_{};          // nothing goes out before; long ago: it does not rest
  duration rest_ = first_rest;     // the next one's length
};

} // namespace load

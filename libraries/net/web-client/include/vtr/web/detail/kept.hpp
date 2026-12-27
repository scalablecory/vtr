// The connections that a web::client keeps for its next requests (vtr/web/client.hpp), and for
// how long each can still be used.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <new>
#include <optional>
#include <utility>
#include <vtr/allocators/pool.hpp>
#include <vtr/exec/quiet_timer.hpp>
#include <vtr/http/parser.hpp>
#include <vtr/net/network.hpp>
#include <vtr/time/time.hpp>
#include <vtr/tls/connect.hpp>
#include <vtr/web/detail/kept_text.hpp>
#include <vtr/web/detail/open_answer.hpp>
#include <vtr/web/detail/place.hpp>
#include <vtr/web/detail/wire.hpp>

namespace vtr::web::detail {

// A connection between two requests: the line itself, or an answer that the program left before
// its end, which has the line and can read the few bytes that are still to come.
template <class Line>
struct resting {
  resting(Line own, open_answer* left, time::instant made, std::int64_t ends) noexcept
      : line(std::move(own)), unread(left), born(made), certificate_ends(ends) {}
  resting(resting&& other) noexcept
      : line(std::move(other.line)), unread(std::exchange(other.unread, nullptr)), born(other.born),
        certificate_ends(other.certificate_ends) {}
  resting& operator=(resting&&) = delete;
  ~resting() {
    if (unread != nullptr) {
      unread->give_up(error::cut_off);
      unread->go();
    }
    line.say_goodbye();
  }

  Line line;
  open_answer* unread;
  time::instant born;            // when the connection was made
  std::int64_t certificate_ends; // the last second in which it is good, since 1970
};

// The connections, the latest first. Each is there until it is taken, too old, or the list goes;
// a secure one is told goodbye then. The list does not move.
template <net::network Network, bool WithTls>
class kept_connections {
public:
  using line_type = line<typename Network::stream_type, WithTls>;
  using resting_type = resting<line_type>;

  // However busy it is: who answers for a name changes, and so does what a certificate says.
  static constexpr time::duration longest_life = time::minutes(10);
  // For how long after an answer nobody hangs up: servers that wait less than this say so.
  static constexpr time::duration a_moment = time::seconds(1);

  kept_connections(Network& net, time::duration longest_pause, tls::time_source clock) noexcept
      : net_(&net), clock_(clock), longest_pause_(longest_pause),
        tidy_(net.loop(), this,
              [](void* own) noexcept { static_cast<kept_connections*>(own)->close_old(); }) {}
  ~kept_connections() { close_all(); }
  kept_connections(const kept_connections&) = delete;
  kept_connections& operator=(const kept_connections&) = delete;

  [[nodiscard]] bool empty() const noexcept { return first_ == nullptr; }

  // `one` is a connection to `server` whose last answer has just ended; `said` is that answer's
  // Keep-Alive field, or empty. Without memory for it, or when nobody would wait that long, it is
  // closed.
  void keep(const place& server, std::string_view said, resting_type one) noexcept {
    const auto announced = announced_pause(said);
    const time::duration pause = std::min(longest_pause_, announced.value_or(longest_pause_));
    if (pause <= time::duration::zero())
      return;
    kept_text name;
    void* const room = name.add(server.name)
                           ? alloc::default_pool::allocate<sizeof(entry), alignof(entry)>()
                           : nullptr;
    if (room == nullptr)
      return;
    first_ = ::new (room) entry{.next = first_,
                                .name = std::move(name),
                                .port = server.port,
                                .secure = server.secure,
                                .since = net_->loop().now(),
                                .since_by_day = time_of_day(),
                                .pause = pause,
                                .surely = announced ? pause : std::min(pause, a_moment),
                                .kept = std::move(one)};
    set_timer();
  }

  // The latest connection to `server` that can still be used, or nothing. `once_only` is for a
  // request that must not be sent twice: it gets one on which the server surely still waits.
  std::optional<resting_type> take(const place& server, bool once_only) noexcept {
    if (empty())
      return std::nullopt;
    close_old();
    const auto today = time_of_day();
    for (entry** at = &first_; *at != nullptr; at = &(*at)->next) {
      entry& one = **at;
      if (!is_to(one, server) || (once_only && waited(one, today) > one.surely))
        continue;
      std::optional<resting_type> found(std::move(one.kept));
      remove(at);
      set_timer();
      return found;
    }
    return std::nullopt;
  }

  // Closes all to `server`: one of them turned out to be dead without a word.
  void close_all_to(const place& server) noexcept {
    close_if([&](const entry& one) { return is_to(one, server); });
  }
  void close_all() noexcept {
    close_if([](const entry&) { return true; });
  }

private:
  struct entry {
    entry* next;
    kept_text name;
    std::uint16_t port;
    bool secure;
    time::instant since; // the end of its last answer
    // The same in milliseconds since 1970, for a machine that slept meanwhile, whose loop may
    // not know it; empty when nobody here knows the time of day.
    std::optional<std::int64_t> since_by_day;
    time::duration pause;  // for how long it is kept
    time::duration surely; // for how long the server surely waits
    resting_type kept;
  };

  static bool is_to(const entry& one, const place& server) noexcept {
    return one.port == server.port && one.secure == server.secure &&
           http::iequal(one.name.view(), server.name);
  }

  std::optional<std::int64_t> time_of_day() noexcept {
    if (clock_.given())
      return static_cast<std::int64_t>(clock_.given()->unix_ms());
    if constexpr (tls::knows_time<Network>)
      return static_cast<std::int64_t>(net_->wall_clock().unix_ms());
    else
      return std::nullopt;
  }

  // For how long `one` has waited, by the loop's clock or by the time of day when that says more.
  // For ever after that was set back by more than a clock that is kept right ever is.
  time::duration waited(const entry& one, std::optional<std::int64_t> today) noexcept {
    const time::duration by_loop = net_->loop().now() - one.since;
    if (!today || !one.since_by_day)
      return by_loop;
    const time::duration by_day = time::milliseconds(*today - *one.since_by_day);
    return by_day + a_moment < time::duration::zero() ? time::duration::max()
                                                      : std::max(by_loop, by_day);
  }

  void close_old() noexcept {
    const time::instant now = net_->loop().now();
    const auto today = time_of_day();
    close_if([&](const entry& one) {
      return now >= end_of(one) || waited(one, today) >= one.pause ||
             (today && *today / 1000 > one.kept.certificate_ends);
    });
  }
  static time::instant end_of(const entry& one) noexcept {
    return std::min(one.since + one.pause, one.kept.born + longest_life);
  }

  template <class Which>
  void close_if(Which which) noexcept {
    for (entry** at = &first_; *at != nullptr;) {
      if (which(**at))
        remove(at);
      else
        at = &(*at)->next;
    }
    set_timer();
  }
  // Takes the entry out of the list and closes what is left in it.
  static void remove(entry** at) noexcept {
    entry* const one = std::exchange(*at, (*at)->next);
    one->~entry();
    alloc::default_pool::deallocate<sizeof(entry), alignof(entry)>(one);
  }

  void set_timer() noexcept {
    time::instant next = time::instant::max();
    for (const entry* one = first_; one != nullptr; one = one->next)
      next = std::min(next, end_of(*one));
    if (empty())
      tidy_.disarm();
    else if (!tidy_.armed() || tidy_.when != next)
      tidy_.arm(next);
  }

  Network* net_;
  tls::time_source clock_;
  time::duration longest_pause_;
  entry* first_ = nullptr;
  exec::quiet_timer tidy_; // due at the earliest end
};

} // namespace vtr::web::detail

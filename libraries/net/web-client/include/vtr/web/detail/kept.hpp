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

// When a connection was made.
struct birth {
  time::instant at;
  // The same in milliseconds since 1970, for a machine that sleeps meanwhile, whose loop may not
  // know it; empty when nobody here knows the time of day.
  std::optional<std::int64_t> by_day;
};

// A connection between two requests: the line itself, or an answer that the program left before
// its end, which has the line and can read the few bytes that are still to come.
template <class Line>
struct resting {
  resting(Line own, open_answer* left, birth made, time::instant last, std::int64_t ends) noexcept
      : line(std::move(own)), unread(left), born(made), spoke(last), certificate_ends(ends) {}
  resting(resting&& other) noexcept
      : line(std::move(other.line)), unread(std::exchange(other.unread, nullptr)), born(other.born),
        spoke(other.spoke), certificate_ends(other.certificate_ends) {}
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
  birth born;
  time::instant spoke; // when the server surely still sent: it waits since then, or since later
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

  // For a connection that has just been made.
  [[nodiscard]] birth born_now() noexcept { return {net_->loop().now(), time_of_day()}; }

  // `one` is a connection to `server` whose last answer is over, or left by the program; `said` is
  // that answer's Keep-Alive field, or empty. Without memory for it, or when nobody would wait
  // that long, it is closed.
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
    const birth now = born_now();
    for (entry** at = &first_; *at != nullptr; at = &(*at)->next) {
      entry& one = **at;
      if (!is_to(one, server) || (once_only && since(one.kept.spoke, one, now) > one.surely))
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
    time::duration pause;  // for how long it is kept, from `kept.spoke` on
    time::duration surely; // for how long the server surely waits, from then on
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

  // The time from `then`, a moment in the life of `one`, until `now`: by the loop's clock, and all
  // that this machine slept since `one` was made, which the time of day knows. For ever when that
  // was set back behind the birth, by more than a clock that is kept right ever is.
  static time::duration since(time::instant then, const entry& one, const birth& now) noexcept {
    const birth& born = one.kept.born;
    const time::duration by_loop = now.at - then;
    if (!now.by_day || !born.by_day)
      return by_loop;
    const time::duration life = time::milliseconds(*now.by_day - *born.by_day);
    if (life + a_moment < time::duration::zero())
      return time::duration::max();
    return by_loop + std::max(life - (now.at - born.at), time::duration::zero());
  }

  void close_old() noexcept {
    const birth now = born_now();
    close_if([&](const entry& one) {
      return since(one.kept.spoke, one, now) >= one.pause ||
             since(one.kept.born.at, one, now) >= longest_life ||
             (now.by_day && *now.by_day / 1000 > one.kept.certificate_ends);
    });
  }
  // When it goes if this machine does not sleep.
  static time::instant end_of(const entry& one) noexcept {
    return std::min(one.kept.spoke + one.pause, one.kept.born.at + longest_life);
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

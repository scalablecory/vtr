// For the shop in a virtual machine that cannot call its databases: Hyper-V's switch lets the
// computer call the machine, but the computer's firewall stops the way back. So a joiner on the
// computer (beside.exe join) calls the machine and waits there, and a `connect` to a database takes
// one of its waiting connections. The bytes go through the joiner as they are.
//
//   the joiner                                  this machine
//   calls the port, and sends its secret,
//     32 bytes, and 'p' or 'm'            ->    keeps the connection: it waits
//                                         <-    at a connect to PostgreSQL or memcached: the other
//                                               secret, 32 bytes
//   calls the database, and sends 'K'     ->    the connect has its stream
//   its secret and 'e'                    ->    the program ends
//
// Who sends anything else, or not all of it within a second, is hung up on. The joiner's secret is
// asked first, so that a stranger learns nothing, and the machine's tells the joiner that it is the
// right machine that it lets to its databases. Nothing is encrypted: whoever can listen on the
// switch, or stand between the two, gets both.
//
// Who waits, for whom, and how long:
//
//   connect          for a waiting connection and then for 'K', 10 s together; its stop at once;
//                    no longer than `serve` goes on. Several get theirs in the order they came.
//   a new caller     1 s for its 33 bytes; 128 of them at a time, the next ones in the listener
//   a waiting one    until a connect takes it, or it ends, or says something unasked; 256 of them
//   until_deserted   as long as connections wait at the machine, and 10 s more (60 s for the first)
//
// A machine with several cores has all this once for each, and a port for each: a connection that
// waits at a core is for that core's databases (parked_port). Only the patience is the machine's.
#pragma once

#include <algorithm>
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <expected>
#include <optional>
#include <span>
#include <string_view>
#include <utility>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/failure.hpp>
#include <vtr/core/intrusive.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/bytes.hpp>
#include <vtr/crypto/hex.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/concepts.hpp>
#include <vtr/io/error.hpp>
#include <vtr/io/stream_util.hpp>
#include <vtr/sync/sync.hpp>
#include <vtr/time/time.hpp>

namespace shop {

using namespace vtr;

// By what the two know each other. New ones for each start, as they cross the network in the open.
struct joining_secrets {
  using secret = std::array<std::byte, 32>;
  secret joiner, machine;

  // 128 hexadecimal digits, the joiner's first. Nothing for anything else.
  [[nodiscard]] static std::optional<joining_secrets> from_text(std::string_view text) noexcept {
    constexpr std::size_t digits = 2 * std::tuple_size_v<secret>;
    if (text.size() != 2 * digits)
      return {};
    const auto first = crypto::from_hex<32>(text.substr(0, digits));
    const auto second = crypto::from_hex<32>(text.substr(digits));
    if (!first || !second)
      return {};
    return joining_secrets{*first, *second};
  }
};

// The joiner opens a set of connections for each core, and PostgreSQL takes some 100 in all.
inline constexpr std::size_t most_parked_cores = 8;
inline constexpr std::size_t first_steered_port = 49152;

// Whether so many cores can each have a port from `first` on.
constexpr bool has_parked_ports(std::uint16_t first, std::size_t cores) noexcept {
  return cores == 1 ||
         (cores <= most_parked_cores && first >= first_steered_port && first + cores - 1 <= 0xffff);
}
// The port at which `core` listens for the joiner: one of the `cores` numbers from `first` on. A
// connection to a number from 49152 on goes to the core `number % cores` (vtr/net/steering.hpp),
// which alone could have it for a connection of its own, and does not while it listens there.
constexpr std::uint16_t parked_port(std::uint16_t first, std::size_t core,
                                    std::size_t cores) noexcept {
  return static_cast<std::uint16_t>(first + (core + cores - first % cores) % cores);
}

// How long the machine still waits for the joiner: one for all its cores, whose loops have one
// clock.
class joiner_patience {
public:
  using shared_by_threads = void; // for net::run_on_every_core
  static constexpr time::duration at_first = time::seconds(60), later = time::seconds(10);

  // From when the joiner can know the machine's address. Before it nothing is over.
  void begins(time::instant now) noexcept { until_ns_ = (now + at_first).ns; }
  // One of its connections waits at some core.
  void goes_on(time::instant now) noexcept { until_ns_ = (now + later).ns; }
  [[nodiscard]] bool is_over(time::instant now) const noexcept { return now.ns >= until_ns_; }

private:
  std::atomic<std::int64_t> until_ns_ = time::instant::max().ns;
};

// The connections of the joiner that wait here. It outlives every task that it has given.
template <io::byte_stream Stream>
class waiting_connections {
public:
  static constexpr std::size_t most_unproven = 128, most_waiting = 256;
  static constexpr time::duration to_prove = time::seconds(1), to_connect = time::seconds(10);

  waiting_connections(exec::executor& loop, const joining_secrets& secrets) noexcept
      : loop_(&loop), secrets_(secrets), unproven_(loop, most_unproven), told_to_end_(loop) {}

  // Takes the joiner's calls at `listener` until `stop`; then every waiting connection is closed,
  // and who waits in `take` gets a connection_failure.
  template <class Listener>
  task<void> serve(Listener& listener, io::cancel_token stop) {
    co_await exec::with_scope(stop,
                              [&](exec::open_scope& scope) { return let_in(listener, scope); });
    over_ = true;
    for (line* each : {&postgres_, &memcached_})
      while (taker* next = each->takers.pop_front())
        next->served.set();
  }

  // A connection to the database 'p' or 'm'. Values: the stream, and `canceled`. Throws:
  // connection_failure (`timed_out`, `connection_refused`) when the joiner has none, or cannot
  // reach the database.
  task<io::outcome<Stream>> take(char which, io::cancel_token stop) {
    line& from = which == 'p' ? postgres_ : memcached_;
    io::linked_cancel_source both(stop);
    const exec::executor::deadline limit(*loop_, both.source(), loop_->now() + to_connect);
    taker mine(*loop_);
    if (!over_) {
      from.takers.push_back(mine);
      ask_for_one(from);
      (void)co_await mine.served.wait(both.token());
    }
    bool open = false;
    if (mine.stream)
      open = co_await answers(*mine.stream, both.token());
    if (stop.requested())
      co_return std::unexpected(io::error::canceled);
    if (!open)
      raise<connection_failure>(limit.expired() ? errc::timed_out : errc::connection_refused);
    co_return std::move(*mine.stream);
  }

  // Until the joiner has said 'e' here, or nobody waits any more at any core: they all run this
  // with the same `patience`.
  task<void> until_deserted(joiner_patience& patience, io::cancel_token stop) {
    while (!told_to_end_.is_set() && !stop.requested()) {
      if (waiting_ != 0)
        patience.goes_on(loop_->now());
      if (patience.is_over(loop_->now()))
        co_return;
      io::linked_cancel_source look(stop);
      const exec::executor::deadline soon(*loop_, look.source(), loop_->now() + time::seconds(1));
      (void)co_await told_to_end_.wait(look.token());
    }
  }

  [[nodiscard]] std::size_t waiting() const noexcept { return waiting_; }

private:
  // In the frame of a `take`; off its list when it has been given something, or given up.
  struct taker : auto_unlink_hook {
    explicit taker(exec::executor& loop) noexcept : served(loop) {}
    sync::event served;
    std::optional<Stream> stream;
  };
  // In the frame of a waiting connection, and on its list until it is asked for its stream: then
  // its read is stopped, which says whether it is still there.
  struct waiter : auto_unlink_hook {
    explicit waiter(io::cancel_token end) noexcept : reading(end) {}
    io::linked_cancel_source reading;
  };
  // Those of one database. For each taker a waiter was asked, or none was there: then whoever comes
  // goes to a taker at once.
  struct line {
    intrusive_list<taker> takers;
    intrusive_list<waiter> waiters;
  };
  // Counts a waiting connection while it is here.
  struct here {
    explicit here(std::size_t& count) noexcept : count_(&count) { ++count; }
    here(const here&) = delete;
    here& operator=(const here&) = delete;
    ~here() { --*count_; }

  private:
    std::size_t* count_;
  };

  static void ask_for_one(line& in) noexcept {
    if (waiter* longest = in.waiters.pop_front())
      longest->reading.source().request_cancel();
  }

  template <class Listener>
  task<void> let_in(Listener& listener, exec::open_scope& scope) {
    while (true) {
      auto place = co_await unproven_.take(scope.token());
      if (!place)
        co_return;
      auto caller = co_await listener.accept(scope.token());
      if (caller)
        scope.start(keep(std::move(*caller), std::move(place), scope.token()));
      else if (caller.error() == io::error::canceled || caller.error() == io::error::closed)
        co_return;
      else // no room for it now
        (void)co_await loop_->sleep_for(time::milliseconds(10), scope.token());
    }
  }

  // One caller, from its first byte until a taker has it, or it has gone.
  task<void> keep(Stream caller, sync::semaphore::turn place, io::cancel_token end) {
    try {
      const char wish = co_await proven_wish(caller, end);
      place.end();
      if (wish == 'e')
        told_to_end_.set();
      if ((wish != 'p' && wish != 'm') || waiting_ == most_waiting)
        co_return;
      const here counted(waiting_);
      co_await wait_for_a_taker(caller, wish == 'p' ? postgres_ : memcached_, end);
    } catch (const connection_failure&) { // it has gone
    }
  }

  // What comes after the joiner's secret; 0 from anybody else.
  task<char> proven_wish(Stream& caller, io::cancel_token end) {
    std::array<std::byte, sizeof(joining_secrets::secret) + 1> said;
    if (!co_await read_all(caller, said, end, loop_->now() + to_prove))
      co_return '\0';
    const bool known =
        crypto::equal(std::span(said).first(sizeof(joining_secrets::secret)), secrets_.joiner);
    co_return known ? static_cast<char>(said.back()) : '\0';
  }

  task<void> wait_for_a_taker(Stream& caller, line& in, io::cancel_token end) {
    while (in.takers.empty()) {
      waiter mine(end);
      in.waiters.push_back(mine);
      const bool is_there = co_await silent_until(caller, mine.reading.token());
      if (end.requested())
        co_return;
      if (!is_there) {
        if (!in.takers.empty())
          ask_for_one(in);
        co_return;
      }
    }
    taker* const first = in.takers.pop_front();
    first->stream.emplace(std::move(caller));
    first->served.set();
  }

  // Whether a waiting connection neither ended nor said anything until `stop`.
  static task<bool> silent_until(Stream& caller, io::cancel_token stop) {
    try {
      std::array<std::byte, 1> unasked;
      const auto heard = co_await caller.read(lease::borrow(unasked), stop);
      co_return !heard.status && heard.status.error() == io::error::canceled;
    } catch (const connection_failure&) {
      co_return false;
    }
  }

  // Tells the joiner that this one is wanted; whether it has reached the database.
  task<bool> answers(Stream& joiner, io::cancel_token stop) {
    try {
      co_return co_await agrees(joiner, stop);
    } catch (const connection_failure&) { // it hung up in the middle
      co_return false;
    }
  }
  task<bool> agrees(Stream& joiner, io::cancel_token stop) {
    joining_secrets::secret mine = secrets_.machine;
    auto text = lease::borrow(mine);
    text.commit(sizeof mine);
    const auto sent =
        co_await io::write_all(joiner, std::move(text), stop, io::write_option::flush);
    std::array<std::byte, 1> said{};
    if (!sent.status || !co_await read_all(joiner, said, stop, loop_->now() + to_connect))
      co_return false;
    co_return said[0] == std::byte{'K'};
  }

  // Whether `out` was filled, by `until` and before `stop`.
  task<bool> read_all(Stream& from, std::span<std::byte> out, io::cancel_token stop,
                      time::instant until) {
    io::linked_cancel_source both(stop);
    const exec::executor::deadline limit(*loop_, both.source(), until);
    for (std::size_t filled = 0; filled < out.size();) {
      const auto got = co_await from.read(lease::borrow(out.subspan(filled)), both.token());
      if (!got.status || *got.status == 0)
        co_return false;
      filled += *got.status;
    }
    co_return true;
  }

  exec::executor* loop_;
  joining_secrets secrets_;
  sync::semaphore unproven_;
  sync::event told_to_end_;
  line postgres_, memcached_;
  std::size_t waiting_ = 0;
  bool over_ = false;
};

// Where the two databases are for the machine: addresses that no network has (RFC 5737), and the
// same as text for a program.
struct joined_places {
  static constexpr io::ipv6_endpoint postgres{
      io::ipv6_address::mapped(*io::parse_ipv4("192.0.2.1")), 5432};
  static constexpr io::ipv6_endpoint memcached{
      io::ipv6_address::mapped(*io::parse_ipv4("192.0.2.2")), 11211};
  static constexpr std::string_view postgres_text = "192.0.2.1:5432",
                                    memcached_text = "192.0.2.2:11211";
};

// A machine's network on which a connect to one of these places takes a waiting connection. All
// else is the machine's, and everything is without the secrets, for one that has no joiner.
template <class Machine>
class joined_network : public Machine, public joined_places {
public:
  using stream_type = typename Machine::stream_type;

  template <class... Args>
  explicit joined_network(const std::optional<joining_secrets>& secrets, Args&&... machine)
      : Machine(std::forward<Args>(machine)...) {
    if (secrets)
      waiting_.emplace(this->loop(), *secrets);
  }

  task<io::outcome<stream_type>> connect(io::ipv6_endpoint to, io::cancel_token stop = {}) {
    if (waiting_ && to == postgres)
      return waiting_->take('p', stop);
    if (waiting_ && to == memcached)
      return waiting_->take('m', stop);
    return Machine::connect(to, stop);
  }

  // Only with the secrets.
  [[nodiscard]] waiting_connections<stream_type>& waiting() noexcept { return *waiting_; }

private:
  std::optional<waiting_connections<stream_type>> waiting_;
};

} // namespace shop

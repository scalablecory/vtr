// What the cores of one net::run_on_every_core share (vtr/net/every_core.hpp, decision 0289): the
// ports that they listen at, the seats and bells of each core, the stop, and the first failure;
// and the door keeper, the one thread that accepts, and deals the connections out
// (vtr/net/detail/dealing.hpp).
//
// `System` is what each system has of its own (net-linux, or a test's made-up one):
//
//   passed                   an accepted connection on its way to a core: a value that is copied
//   door                     a listening socket, of the keeper's thread but for its making:
//     door(at)               listens; throws as a network's listen
//     accept()               std::expected<passed, io::error>, at once; System::would_wait, an
//                            io::error that no accept fails with, when nobody is there
//     local_endpoint()
//     close()                nobody new; at most once
//   bell                     wakes a core's loop: ring() from any thread, any number of times
//   ear                      how a core hears its bell, made and gone on its thread while it has
//                            its network:
//     ear(network, bell)     may throw; it is tried again
//     wait(stop)             an awaitable, one at a time: until the bell was rung since the last
//                            one, or the stop. A throw is as the constructor's
//   sleep                    what the keeper waits in:
//     ring()                 from any thread
//     wait(doors, room, timeout)  until a ring, somebody at one of these doors, or the time is over
//   watched                  what `wait` may write for each door, and one for itself: `room` has
//                            one more than there are doors, or many
//   shared_socket            a core's part of a UDP port that all cores have: an
//                            io::datagram_socket. Without it the cores have no such port
//     bind_shared(network, at, core, cores)  that core's; with one core it has the port alone.
//                            Throws as the network's bind
//   drop(passed)             closes what no core took
//   now()                    a time::instant for the keeper's pauses
//   tell_still_runs(core)    a line for the person who runs the program: this core does not end
//   tell_dropped(count, at)  another: so many connections at that port were closed unanswered,
//                            because the program ended while they were on their way to a core
//
// All of it lives until every core's thread and the keeper's have ended. The keeper asks for no
// memory: it could tell nobody that there is none.
#pragma once

#include <array>
#include <atomic>
#include <concepts>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <expected>
#include <list>
#include <new>
#include <optional>
#include <span>
#include <string_view>
#include <type_traits>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/error.hpp>
#include <vtr/net/detail/dealing.hpp>
#include <vtr/net/together.hpp>
#include <vtr/sync/guarded.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

// How many connections may wait at one core and port. When all are full, the system's own queue
// holds the rest.
inline constexpr std::size_t seat_room = 1024;
// After an accept that failed for want of room, and before a wait for a core that computes.
inline constexpr time::duration accept_pause = time::milliseconds(100);
inline constexpr time::duration look_again = time::milliseconds(1);
// How long after the stop a core that still runs is named.
inline constexpr time::duration patience_at_the_end = time::seconds(5);

// See the top of this file.
template <class System>
class doors {
public:
  using passed = typename System::passed;
  // On its way to a core.
  struct arrival {
    passed connection{};
    bool one_too_many = false; // over the port's limit: to be told so, and in no count
  };
  using seat_type = seat<arrival, seat_room>;
  using dealer_type = dealer<arrival, seat_room>;

  // One port that cores listen at.
  class port {
    friend class doors;

  public:
    port(std::size_t cores, const io::ipv6_endpoint& at, std::size_t nth)
        : door_(at), asked_(at), local_(door_.local_endpoint()), nth_(nth), seats_(cores),
          listens_(cores) {}
    // Where it listens, and listened once it is closed. Any core.
    [[nodiscard]] const io::ipv6_endpoint& local_endpoint() const noexcept { return local_; }
    [[nodiscard]] seat_type& seat_of(std::size_t core) noexcept { return seats_[core]; }
    // From now on at most so many connections, of all cores together; what comes beyond them is
    // marked. The last core that says it counts; they all say the same.
    void most(std::uint64_t connections) noexcept {
      most_.store(connections, std::memory_order_relaxed);
    }
    // Why an accept got no connection, once for each time, for the one core that asks first.
    [[nodiscard]] std::optional<io::error> take_failure() noexcept {
      if (!failed_.load(std::memory_order_relaxed) ||
          !failed_.exchange(false, std::memory_order_acquire))
        return {};
      return why_.load(std::memory_order_relaxed);
    }
    // How many connections were open there, on all cores, when the last accept failed.
    [[nodiscard]] std::uint64_t open_then() const noexcept {
      return open_then_.load(std::memory_order_relaxed);
    }
    // Connections that were accepted and that no program got, because their core or all left.
    [[nodiscard]] std::uint64_t dropped() const noexcept {
      return dropped_.load(std::memory_order_relaxed);
    }
    void count_dropped() noexcept { dropped_.fetch_add(1, std::memory_order_relaxed); }

  private:
    typename System::door door_;
    const io::ipv6_endpoint asked_;
    const io::ipv6_endpoint local_;
    const std::size_t nth_; // with port 0: which of a core's; else 0
    std::vector<seat_type> seats_;
    std::atomic<std::uint64_t> most_{UINT64_MAX};
    std::atomic<bool> failed_{false};
    std::atomic<io::error> why_{};
    std::atomic<std::uint64_t> open_then_{0};
    std::atomic<std::uint64_t> dropped_{0};
    // Under the guard of `ports_`.
    held_together* held_ = nullptr; // what its cores have together; the last of them ends it
    std::vector<bool> listens_;
    std::size_t listeners_ = 0;
    enum class datagrams : std::uint8_t { not_tried, ours, refused };
    datagrams beside_ = datagrams::not_tried; // the UDP port of the same number (open_datagrams)
    bool beside_failed_ = false;              // for one of the cores, whatever is there now
    bool closed_ = false;                     // all have left, and the keeper closes it
    bool gone_ = false;                       // it has; the keeper writes this, under the guard
    // The keeper's alone.
    port* next_ = nullptr; // that the keeper knows
    std::optional<dealer_type> dealer_;
    bool listened_ = false;      // some core has a listener there, which may not accept yet
    std::optional<passed> hand_; // accepted, and no core had room
    time::instant pause_{};      // no accept before it
  };

  // Throws: std::bad_alloc, and what the system's bells throw.
  explicit doors(std::size_t cores) : dealt_(cores), bells_(cores), finished_(cores) {
    room_.watched.resize(1);
    ports_.with([&](port_list& all) {
      for (refused& one : all.refusals)
        one.heard.resize(cores);
    });
  }
  doors(const doors&) = delete;
  doors& operator=(const doors&) = delete;

  [[nodiscard]] std::size_t cores() const noexcept { return dealt_.size(); }

  // --- a core, on its own thread

  [[nodiscard]] typename System::bell& bell_of(std::size_t core) noexcept { return bells_[core]; }
  [[nodiscard]] typename dealer_type::core_type& dealt(std::size_t core) noexcept {
    return dealt_[core];
  }
  // The port at `at`, which the first core that asks opens; with port 0, the `nth` of each core
  // are one. What the first one's try throws, the others' first call for that port throws too, so
  // that no core goes without a port that the rest have; who calls once more tries it anew.
  // `not_the_first` is set when another core has heard of what this throws.
  // Throws: state_conflict (address_in_use) when this core listens there already; out_of_space
  // (no_buffer_space) without memory; what the system's door throws.
  port& listen(std::size_t core, const io::ipv6_endpoint& at, std::size_t nth,
               bool* not_the_first = nullptr) {
    struct found {
      port* it;
    };
    const found one = ports_.with([&](port_list& all) {
      for (port& there : all.ports) {
        if (there.gone_ || there.asked_ != at || there.nth_ != nth)
          continue;
        if (there.listens_[core])
          io::raise_failure(io::error::address_in_use);
        if (there.listeners_ == 0)
          hear_refusal(all, core, at, nth, not_the_first); // of its UDP port
        there.closed_ = false; // all had left, and the keeper has not closed it yet
        if (there.listeners_ == 0) {
          there.beside_ = port::datagrams::not_tried;
          there.beside_failed_ = false;
          there.most(UINT64_MAX); // that was the limit of those, and what they had together
          if (held_together* const theirs = std::exchange(there.held_, nullptr))
            theirs->its_port = nullptr;
        }
        there.listens_[core] = true;
        ++there.listeners_;
        return found{&there};
      }
      return found{&open(all, core, at, nth, not_the_first)};
    });
    news();
    return *one.it;
  }
  // The core's socket at the UDP port of the same number, which `shared()` opens and this returns.
  // Before the first of them `alone()` binds one there that shares it with nobody, and closes it,
  // since sockets that share a port let another program's in. Throws: what these two throw. When
  // the first core failed, another one that listens there already tries it anew, and the first
  // `listen` of one that comes when all have left throws the same. `not_the_first` is set for each
  // core that fails after another.
  auto open_datagrams(std::size_t core, port& there, auto&& alone, auto&& shared,
                      bool* not_the_first) {
    return ports_.with([&](port_list& all) {
      using is = port::datagrams;
      const is was = there.beside_;
      refused* const before = was == is::ours ? nullptr : refusal_of(all, there.asked_, there.nth_);
      if (was == is::refused && before != nullptr)
        before->heard[core] = true;
      try {
        if (was != is::ours)
          alone();
        auto its = shared();
        if (before != nullptr)
          before->why = nullptr;
        there.beside_ = is::ours;
        return its;
      } catch (...) {
        *not_the_first = std::exchange(there.beside_failed_, true);
        if (was == is::not_tried) {
          there.beside_ = is::refused;
          note_refusal(all, core, there.asked_, there.nth_);
        }
        throw;
      }
    });
  }
  // The T of all who listen there, which the first makes (net::together). Throws: as that.
  template <class T>
  held_as<T>* hold(port& there) {
    struct found {
      held_as<T>* it;
    };
    return ports_
        .with([&](port_list&) {
          if (there.held_ == nullptr) {
            auto* const made = new held_as<T>(cores());
            made->its_port = &there;
            there.held_ = made;
            return found{made};
          }
          if (there.held_->type != &held_as<T>::tag)
            raise<invalid_argument>(errc::invalid_argument);
          ++there.held_->users;
          return found{static_cast<held_as<T>*>(there.held_)};
        })
        .it;
  }
  // Whether nobody has it any more.
  bool let_go(held_together& it) noexcept {
    return ports_.with([&](port_list&) {
      if (--it.users != 0)
        return false;
      if (it.its_port != nullptr)
        static_cast<port*>(it.its_port)->held_ = nullptr;
      return true;
    });
  }
  // The core has left its seat there.
  void leave(std::size_t core, port& there) noexcept {
    ports_.with([&](port_list&) {
      there.listens_[core] = false;
      there.closed_ = --there.listeners_ == 0;
    });
    news();
  }
  // Something for the keeper to look at.
  void news() noexcept { sleep_.ring(); }

  // Somebody pressed Ctrl-C, and a core heard of it. Any thread, before end_all.
  void key_pressed() noexcept { by_key_.store(true, std::memory_order_relaxed); }
  [[nodiscard]] bool by_key() const noexcept { return by_key_.load(std::memory_order_relaxed); }
  // True once, for who asks first.
  bool tells_mistake() noexcept { return !mistake_told_.exchange(true, std::memory_order_relaxed); }
  // Calls `use()` while no other core is in one. It is short, and calls nothing of this class.
  void in_turn(auto&& use) noexcept {
    turns_.with([&](char&) { use(); });
  }
  // Any thread: everybody's stop, once for all.
  void end_all() noexcept {
    if (ending_.exchange(true, std::memory_order_acq_rel))
      return;
    ring_all();
    news();
  }
  [[nodiscard]] bool ending() const noexcept { return ending_.load(std::memory_order_acquire); }
  // What a core's program threw, or its network. The first counts, and all end.
  void failed(std::exception_ptr why) noexcept {
    first_.with([&](std::exception_ptr& first) {
      if (!first)
        // Microsoft's has no move, and is copied.
        // NOLINTNEXTLINE(bugprone-move-forwarding-reference,performance-move-const-arg)
        first = std::move(why);
    });
    end_all();
  }
  void finished(std::size_t core) noexcept {
    finished_[core].store(true, std::memory_order_release);
  }
  // Once all threads have ended. Throws: what `failed` was told first.
  void rethrow() {
    std::exception_ptr first =
        first_.with([](std::exception_ptr& it) { return std::exchange(it, nullptr); });
    if (first)
      std::rethrow_exception(std::move(first)); // NOLINT(performance-move-const-arg)
  }

  // --- the keeper, on its thread

  // Until quit().
  void keep() noexcept {
    while (!quit_.load(std::memory_order_acquire)) {
      const std::optional<time::duration> most = round(); // first: it writes `room_`
      sleep_.wait(room_.asked, room_.watched, most);
    }
    close_all();
  }
  // Any thread, once no core runs any more.
  void quit() noexcept {
    quit_.store(true, std::memory_order_release);
    news();
  }
  // All that is due now. How long the keeper may then sleep, if nobody rings and nobody comes to
  // one of the doors in `asked()`; nothing for as long as it likes.
  std::optional<time::duration> round() noexcept {
    room_.asked.clear();
    std::optional<time::duration> until;
    const auto within = [&](time::duration span) {
      if (!until || span < *until)
        until = span;
    };
    take_note();
    const time::instant now = System::now();
    for (port* one = known_; one != nullptr; one = one->next_) {
      if (one->gone_)
        continue;
      if (now >= one->pause_)
        accept_some(*one);
      const auto drop = [&](const arrival& thing) noexcept {
        System::drop(thing.connection);
        one->count_dropped();
      };
      const bool waits = one->dealer_->look(ring_core(), drop, one->listened_);
      if (waits)
        within(look_again);
      if (one->hand_)
        continue; // until there is room, or a core that takes part
      if (now < one->pause_)
        within(one->pause_ - now);
      else
        room_.asked.push_back(&one->door_); // there is room for all
    }
    if (ending() && !told_) {
      if (!since_)
        since_ = now;
      if (now - *since_ >= patience_at_the_end)
        tell_who_runs();
      else
        within(patience_at_the_end - (now - *since_));
    }
    return until;
  }
  // The doors at which it waits after a round.
  [[nodiscard]] std::span<typename System::door* const> asked() const noexcept {
    return room_.asked;
  }
  // When the keeper has ended.
  void close_all() noexcept {
    take_note();
    ports_.with([&](port_list& all) {
      for (port& one : all.ports)
        close(one);
    });
  }

private:
  // What the keeper writes in each round. A core that opens a port makes a larger one.
  struct keepers_room {
    std::vector<typename System::door*> asked; // where it waits for somebody
    std::vector<typename System::watched> watched;
  };
  // A port that could not be opened.
  struct refused {
    io::ipv6_endpoint asked{};
    std::size_t nth = 0;
    std::exception_ptr why;  // null when there is none
    std::vector<bool> heard; // which cores it was thrown to
  };
  // Under the guard of `ports_`.
  struct port_list {
    std::list<port> ports;
    keepers_room next;               // the keeper takes it when it is larger than its own
    std::array<refused, 8> refusals; // the last ones, in a ring
    std::size_t next_refusal = 0;
  };

  // As `listen`, for a port that is not open.
  port& open(port_list& all, std::size_t core, const io::ipv6_endpoint& at, std::size_t nth,
             bool* not_the_first) {
    hear_refusal(all, core, at, nth, not_the_first);
    try {
      return make(all, core, at, nth);
    } catch (...) {
      note_refusal(all, core, at, nth);
      throw;
    }
  }
  static refused* refusal_of(port_list& all, const io::ipv6_endpoint& at, std::size_t nth) {
    for (refused& one : all.refusals)
      if (one.why && one.asked == at && one.nth == nth)
        return &one;
    return nullptr;
  }
  // Throws what another core's try threw, once for each core.
  static void hear_refusal(port_list& all, std::size_t core, const io::ipv6_endpoint& at,
                           std::size_t nth, bool* not_the_first) {
    refused* const one = refusal_of(all, at, nth);
    if (one == nullptr)
      return;
    if (one->heard[core]) {
      one->why = nullptr; // what comes of this try is what counts
      return;
    }
    one->heard[core] = true;
    if (not_the_first != nullptr)
      *not_the_first = true;
    std::rethrow_exception(one->why);
  }
  // For a handler: the others are to hear of what was thrown.
  void note_refusal(port_list& all, std::size_t core, const io::ipv6_endpoint& at,
                    std::size_t nth) {
    refused& one = all.refusals[all.next_refusal++ % all.refusals.size()];
    one.asked = at;
    one.nth = nth;
    one.why = std::current_exception();
    one.heard.assign(cores(), false);
    one.heard[core] = true;
  }
  port& make(port_list& all, std::size_t core, const io::ipv6_endpoint& at, std::size_t nth) try {
    const std::size_t count = all.ports.size() + 1;
    keepers_room larger;
    larger.asked.reserve(count);
    larger.watched.resize(count + 1);
    port& made = all.ports.emplace_back(cores(), at, nth);
    all.next = std::move(larger);
    made.listens_[core] = true;
    ++made.listeners_;
    return made;
  } catch (const std::bad_alloc&) {
    raise<out_of_space>(errc::no_buffer_space);
  }

  auto ring_core() noexcept {
    return [this](std::size_t core) noexcept { bells_[core].ring(); };
  }
  void ring_all() noexcept {
    for (auto& bell : bells_)
      bell.ring();
  }

  // Which ports there are, and which are to be closed.
  void take_note() noexcept {
    ports_.with([&](port_list& all) {
      if (all.next.watched.size() > room_.watched.size())
        std::swap(all.next, room_);
      for (port& one : all.ports) {
        if (!one.dealer_) {
          one.dealer_.emplace(one.seats_, dealt_);
          one.next_ = std::exchange(known_, &one);
        }
        one.listened_ = one.listeners_ != 0;
        if (one.closed_)
          close(one);
      }
    });
  }
  void close(port& one) noexcept {
    if (std::exchange(one.gone_, true))
      return;
    one.door_.close();
    const auto drop = [&](const arrival& thing) noexcept {
      System::drop(thing.connection);
      one.count_dropped();
    };
    if (one.hand_)
      drop({.connection = *std::exchange(one.hand_, std::nullopt)});
    (void)one.dealer_->look([](std::size_t) noexcept {}, drop);
    if (one.dropped() != 0)
      System::tell_dropped(one.dropped(), one.local_);
  }

  // Those who wait at the door, until nobody does or no core has room.
  void accept_some(port& one) noexcept {
    for (int count = 0; count < 256; ++count) { // then the other ports
      if (!one.hand_) {
        const std::expected<passed, io::error> got = one.door_.accept();
        if (!got) {
          no_connection(one, got.error());
          return;
        }
        one.hand_ = *got;
      }
      const bool one_too_many = one.dealer_->held() >= one.most_.load(std::memory_order_relaxed);
      const arrival thing{.connection = *one.hand_, .one_too_many = one_too_many};
      if (one.dealer_->deal(thing, !one_too_many, ring_core()) != dealt::given)
        return;
      one.hand_.reset();
    }
    news(); // there may be more
  }
  void no_connection(port& one, io::error why) noexcept {
    if (why == System::would_wait)
      return;
    if (why == io::error::connection_aborted || why == io::error::connection_reset) {
      news(); // gone before it was taken: the next one
      return;
    }
    one.pause_ = System::now() + accept_pause;
    one.why_.store(why, std::memory_order_relaxed);
    one.open_then_.store(one.dealer_->held(), std::memory_order_relaxed);
    one.failed_.store(true, std::memory_order_release);
    ring_all(); // whoever asks first tells it
  }

  void tell_who_runs() noexcept {
    told_ = true;
    for (std::size_t core = 0; core < cores(); ++core)
      if (!finished_[core].load(std::memory_order_acquire))
        System::tell_still_runs(core);
  }

  std::vector<typename dealer_type::core_type> dealt_;
  std::vector<typename System::bell> bells_;
  std::vector<std::atomic<bool>> finished_;
  sync::guarded<port_list> ports_;
  sync::guarded<std::exception_ptr> first_;
  sync::guarded<char> turns_; // of in_turn, with nothing in it
  std::atomic<bool> by_key_{false};
  std::atomic<bool> mistake_told_{false};
  std::atomic<bool> ending_{false};
  std::atomic<bool> quit_{false};
  typename System::sleep sleep_;
  // The keeper's alone.
  port* known_ = nullptr; // the newest, before the others
  keepers_room room_;
  std::optional<time::instant> since_; // when it saw the stop
  bool told_ = false;
};

} // namespace vtr::net::detail

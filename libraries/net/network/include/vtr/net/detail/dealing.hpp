// How one thread deals things out to several cores (decision 0289): connections that it has
// accepted, each as a value that is copied.
//
// A port has a `dealer`, with a `seat` in it for each core, and all dealers are one thread's. A
// thing goes to the core that has the fewest over all ports, by the dealing thread's count of what
// it gave and the core's of what has ended. What a core has not taken by the second look goes to
// one whose loop sleeps, if there is one: a core that computes keeps nobody waiting whom another
// could serve, and gets nothing more until it has looked. A thing moves so twice at most. What
// waits at a core that has left goes to the others, and with nobody left back to the caller. So
// each thing is taken once, or handed back once.
//
//   the dealing thread                             a core
//     dealer.deal(thing, counts, ring)               while (seat.take(thing)) ...
//     while it is true, each millisecond:            seat.ended()   // for each that counts, once
//       dealer.look(ring, drop)                      seat.leave()   // then ring the dealing thread
//
// `ring(i)` wakes core i, which has said with prepare_sleep() that it does not look by itself.
// Nothing here waits, allocates or fails. The atomics are a policy, `A`, as in vtr/sync/rings.hpp;
// a test runs this code under a model.
#pragma once

#include <array>
#include <atomic>
#include <bit>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <vtr/sync/rings.hpp>

namespace vtr::net::detail {

template <class T, std::size_t N, class A>
class dealer;
template <class T, std::size_t N, class A>
class seat;

// What the dealing thread knows of a core beside its seats. It outlives them.
template <class T, std::size_t N, class A = sync::std_atomics>
class dealt_core {
public:
  // The core: its loop goes to sleep, or has woken. A hint, which may be late.
  void idle(bool is) noexcept { idle_.store(is ? 1 : 0, std::memory_order_relaxed); }

private:
  friend dealer<T, N, A>;
  alignas(sync::cache_line) typename A::template atomic<std::uint32_t> idle_{0};
  // The dealing thread's alone: this core's seats, one for each port.
  alignas(sync::cache_line) seat<T, N, A>* first_ = nullptr;
};

// One core's place at one port. N things may wait in it.
template <class T, std::size_t N, class A = sync::std_atomics>
class seat {
  static_assert(N >= 2 && std::has_single_bit(N), "a power of two, at least 2");
  static_assert(std::is_trivially_copyable_v<T>);
  // A cell with `given` changes once: the core takes the thing, or the dealer withdraws it. The
  // core alone frees cells, in their order, so none is used again before it has seen it.
  enum class cell_state : std::uint32_t { free, given, taking, withdrawn };

public:
  seat() noexcept = default;
  seat(const seat&) = delete;
  seat& operator=(const seat&) = delete;

  // --- the core
  // Takes part from now on: when it first looks for something.
  void join() noexcept { here_.store(1, std::memory_order_release); }
  // The next thing; false when there is none.
  bool take(T& into) noexcept {
    for (;;) {
      cell& at = cells_[taken_ & (N - 1)];
      cell_state now = at.state.load(std::memory_order_acquire);
      if (now == cell_state::free)
        return false;
      if (now == cell_state::given &&
          !at.state.compare_exchange_weak(now, cell_state::taking, std::memory_order_acquire))
        continue; // withdrawn meanwhile, or the exchange failed for nothing
      const bool mine = now == cell_state::given;
      if (mine)
        into = at.thing.thing;
      at.state.store(cell_state::free, std::memory_order_release);
      ++taken_;
      if (mine)
        return true;
    }
  }
  // Before the core waits for its bell. False when there is something to look at after all.
  [[nodiscard]] bool prepare_sleep() noexcept {
    flag_.prepare_sleep();
    if (cells_[taken_ & (N - 1)].state.load(std::memory_order_acquire) == cell_state::free)
      return true;
    flag_.awake();
    return false;
  }
  void awake() noexcept { flag_.awake(); }
  // One of those that it took and that count is over.
  void ended() noexcept {
    ended_.store(ended_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
  }
  // Takes nothing more. The caller then wakes the dealing thread, whose next look finds what
  // is left here.
  void leave() noexcept { here_.store(2, std::memory_order_release); }

private:
  friend dealer<T, N, A>;
  template <class V>
  using word = typename A::template atomic<V>;
  // Written by the dealer before the cell is given.
  struct what {
    T thing{};
    bool counts = false;
    std::uint8_t moves = 0; // from cores that did not look
  };
  struct cell {
    word<cell_state> state{cell_state::free};
    what thing{};
  };

  // What the core writes and the dealer reads.
  alignas(sync::cache_line) word<std::uint32_t> ended_{0};
  word<std::uint32_t> here_{0}; // 0: not yet, 1: takes part, 2: has left
  std::size_t taken_ = 0;       // the core's alone
  sync::wake_flag<A> flag_;
  // The dealer's alone.
  alignas(sync::cache_line) std::size_t put_ = 0; // cells that it has filled
  std::size_t looked_ = 0;                        // those before it are taken or withdrawn
  std::size_t old_ = 0;                           // those before it were there at the last look
  std::size_t missed_ = 0;                        // the one after the last withdrawn; 0: none
  std::uint32_t given_ = 0;                       // of those that count, less the withdrawn
  seat* beside_ = nullptr;                        // the same core's at another port
  alignas(sync::cache_line) std::array<cell, N> cells_{};
};

enum class dealt : std::uint8_t {
  given,
  full,   // every core that takes part has N waiting
  nobody, // no core takes part
};

// One port's seats, for the dealing thread. The seats and the cores outlive it, and there are as
// many of the one as of the other.
template <class T, std::size_t N, class A = sync::std_atomics>
class dealer {
public:
  using seat_type = seat<T, N, A>;
  using core_type = dealt_core<T, N, A>;
  dealer(std::span<seat_type> seats, std::span<core_type> cores) noexcept
      : seats_(seats), cores_(cores) {
    for (std::size_t i = 0; i < seats_.size(); ++i) {
      seats_[i].beside_ = cores_[i].first_;
      cores_[i].first_ = &seats_[i];
    }
  }
  dealer(const dealer&) = delete;
  dealer& operator=(const dealer&) = delete;

  // Gives `thing` to the core with the fewest, and wakes it with `ring` if it sleeps. One that
  // does not count is in no core's number, and nobody says that it has ended.
  template <class Ring>
  dealt deal(const T& thing, bool counts, Ring ring) noexcept {
    bool any = false;
    const std::size_t to = fewest(none(), false, any);
    if (to == none())
      return any ? dealt::full : dealt::nobody;
    give(to, {.thing = thing, .counts = counts}, ring);
    return dealt::given;
  }

  // Moves what waited at the last look already, and all that waits at a core that has left.
  // `drop(thing)` gets what no core is there for. True while something waits: look again soon.
  template <class Ring, class Drop>
  bool look(Ring ring, Drop drop) noexcept {
    bool waits = false;
    for (std::size_t from = 0; from < seats_.size(); ++from) {
      seat_type& one = seats_[from];
      const bool left = one.here_.load(std::memory_order_acquire) == 2;
      const std::size_t old = left ? one.put_ : one.old_;
      next_waiting(one);
      for (std::size_t place = one.looked_; static_cast<std::ptrdiff_t>(old - place) > 0; ++place) {
        if (state_at(one, place) != state::given)
          continue;
        what moved = one.cells_[place & (N - 1)].thing;
        if (!left && moved.moves == most_moves)
          continue; // it stays, so that it does not go round between cores that wake slowly
        bool any = false;
        const std::size_t to = fewest(from, !left, any);
        if (to == none() && (!left || any))
          break; // nobody has time for it, or room
        if (!withdraw(one, place))
          continue; // taken meanwhile
        if (to == none()) {
          drop(moved.thing);
        } else {
          if (!left)
            ++moved.moves;
          give(to, moved, ring);
          waits = true; // there, maybe at a seat that this look has passed
        }
      }
      one.old_ = one.put_;
      waits |= next_waiting(one);
    }
    return waits;
  }

  // How many of this port the cores have now: given, that count, and not ended.
  [[nodiscard]] std::uint64_t held() const noexcept {
    std::uint64_t all = 0;
    for (const seat_type& one : seats_)
      all += load_of(one);
    return all;
  }

private:
  using state = typename seat_type::cell_state;
  using what = typename seat_type::what;
  static constexpr std::uint8_t most_moves = 2;

  [[nodiscard]] std::size_t none() const noexcept { return seats_.size(); }
  static std::uint32_t load_of(const seat_type& one) noexcept {
    return one.given_ - one.ended_.load(std::memory_order_acquire);
  }
  [[nodiscard]] std::uint32_t load_of_core(std::size_t i) const noexcept {
    std::uint32_t all = 0;
    for (const seat_type* one = cores_[i].first_; one != nullptr; one = one->beside_)
      all += load_of(*one);
    return all;
  }
  static state state_at(const seat_type& one, std::size_t place) noexcept {
    return one.cells_[place & (N - 1)].state.load(std::memory_order_acquire);
  }
  // It has not looked since something was taken away from it again.
  static bool stands_still(const seat_type& one) noexcept {
    return one.missed_ != 0 && state_at(one, one.missed_ - 1) == state::withdrawn;
  }
  // The core with the fewest that has room, and is not `but`; none() when there is no such one.
  // One that stands still is chosen when all do, and never for what another has kept waiting
  // (`quick`), which takes a core whose loop sleeps. `any`: whether another takes part at all.
  std::size_t fewest(std::size_t but, bool quick, bool& any) const noexcept {
    std::size_t best = none();
    std::uint32_t least = 0;
    bool best_still = false;
    // Among equals the one after the last.
    for (std::size_t k = 1; k <= seats_.size(); ++k) {
      const std::size_t i = (last_ + k) % seats_.size();
      const seat_type& one = seats_[i];
      if (i == but || one.here_.load(std::memory_order_acquire) != 1)
        continue;
      any = true;
      const bool still = stands_still(one);
      if (quick && (still || cores_[i].idle_.load(std::memory_order_relaxed) == 0))
        continue;
      if (state_at(one, one.put_) != state::free)
        continue;
      const std::uint32_t load = load_of_core(i);
      if (best == none() || (still == best_still ? load < least : best_still)) {
        best = i;
        least = load;
        best_still = still;
      }
    }
    return best;
  }
  template <class Ring>
  void give(std::size_t to, const what& thing, Ring& ring) noexcept {
    seat_type& one = seats_[to];
    auto& at = one.cells_[one.put_ & (N - 1)];
    at.thing = thing;
    ++one.put_;
    one.given_ += thing.counts ? 1 : 0;
    last_ = to;
    cores_[to].idle_.store(0, std::memory_order_relaxed); // until it sleeps the next time
    at.state.store(state::given, std::memory_order_release);
    if (one.flag_.should_ring())
      ring(to);
  }
  // Goes on to the oldest one that the core has not taken; false when there is none.
  static bool next_waiting(seat_type& one) noexcept {
    // The cells of those before the last N have been filled again.
    if (one.put_ - one.looked_ > N)
      one.looked_ = one.put_ - N;
    for (; one.looked_ != one.put_; ++one.looked_)
      if (state_at(one, one.looked_) == state::given)
        return true;
    return false;
  }
  static bool withdraw(seat_type& one, std::size_t place) noexcept {
    auto& at = one.cells_[place & (N - 1)];
    state now = state::given;
    while (!at.state.compare_exchange_weak(now, state::withdrawn, std::memory_order_acq_rel))
      if (now != state::given)
        return false;
    one.given_ -= at.thing.counts ? 1 : 0;
    one.missed_ = place + 1;
    return true;
  }

  std::span<seat_type> seats_;
  std::span<core_type> cores_;
  std::size_t last_ = seats_.size() - 1; // who got the last one: the first core is the next
};

} // namespace vtr::net::detail

// How one thread deals things out to several cores (decision 0289): connections that it has
// accepted, each as a value that is copied.
//
// A port has a `dealer`, with a `seat` in it for each core, and all dealers are one thread's. A
// thing goes to the core that has the fewest over all ports, by the dealing thread's count of what
// it gave and the core's of what has ended. What a core has not taken by the second look goes to
// one whose loop sleeps, if there is one: a core that computes keeps nobody waiting whom another
// could serve, and gets nothing more, at any port, until it has looked. One that slept, was rung
// and has not run yet does not compute: on a busy machine all of them are late, and a thing that
// went from one to the next would end where the most are. It keeps its things for 16 looks more. A
// thing that keeps coming to cores that do not look waits twice as long before each further move,
// so that it does not go round between cores that wake slowly. What waits at a core that has left
// goes to the others, and with nobody left back to the caller. So each thing is taken once, or
// handed back once.
//
//   the dealing thread                             a core
//     dealer.deal(thing, counts, ring)               seat.join()
//     each millisecond, for every dealer             while (seat.take(thing, counts)) ...
//     until look() is false for all:                 seat.ended()   // once for each that counts
//       dealer.look(ring, drop)                      seat.leave()   // then ring the dealing thread
//
// `ring(i)` wakes core i. A core with several seats sleeps when prepare_sleep() was true at each
// of them; when one says false it calls awake() at those before, and looks at all again. Only
// then it says idle(true), and idle(false) before it does anything else. A bell takes any number
// of rings: one may come for a thing that is taken already, and only wakes.
//
// A core that goes to sleep and takes nothing at a seat meanwhile says away() there, and join()
// when it looks again. What waits for it then goes to one that has time.
//
// A core that joins rings the dealing thread, which may hold a thing that nobody was there for;
// so does one that ends a thing when the caller compares held() with a limit.
//
// What a core has taken stays there. So it takes one, lets that begin, and takes the next: else
// all of them wait behind the first that computes.
//
// The cores, all seats at all ports and the bells live until the dealing thread and all cores have
// ended, a port that is closed included: the number of a core counts what is still open there. A
// dealer is made on the dealing thread, before the cores join.
//
// Nothing here waits, allocates or fails. The atomics are a policy, `A`, as in vtr/sync/rings.hpp;
// a test runs this code under a model.
#pragma once

#include <algorithm>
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

// What the dealing thread knows of a core beside its seats.
template <class T, std::size_t N, class A = sync::std_atomics>
class dealt_core {
public:
  // The core: its loop goes to sleep, or has woken. A hint, which may be late.
  void idle(bool is) noexcept {
    loop_.store(is ? loop_state::sleeps : loop_state::awake, std::memory_order_relaxed);
  }

private:
  friend dealer<T, N, A>;
  // `rung` is the dealing thread's word for one that slept: it has been given something, and has
  // not run since.
  enum class loop_state : std::uint32_t { awake, sleeps, rung };
  alignas(sync::cache_line) typename A::template atomic<loop_state> loop_{loop_state::awake};
  // The dealing thread's alone.
  alignas(sync::cache_line) seat<T, N, A>* first_ = nullptr; // its seats, one for each port
  bool helps_ = false; // it slept, and this look has given it something: it may have more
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
  // Its counters begin at `start`: for a test of their wrap.
  explicit seat(std::size_t start) noexcept
      : ended_(static_cast<std::uint32_t>(start)), taken_(start), put_(start), looked_(start),
        given_(static_cast<std::uint32_t>(start)) {}
  seat(const seat&) = delete;
  seat& operator=(const seat&) = delete;

  // --- the core
  // Takes part from now on: when it first looks for something.
  void join() noexcept { here_.store(1, std::memory_order_release); }
  // Goes to sleep and does not look here meanwhile, as one that has enough to do. It gets what
  // comes when all do so, and keeps nothing that another has time for. Undone by join(), after
  // which it wakes the dealing thread.
  void away() noexcept { here_.store(3, std::memory_order_release); }
  // The next thing, and whether it counts; false when there is none.
  bool take(T& into, bool& out_counts) noexcept {
    for (;;) {
      cell& at = cells_[taken_ & (N - 1)];
      cell_state now = at.state.load(std::memory_order_acquire);
      if (now == cell_state::free)
        return false;
      if (now == cell_state::given &&
          !at.state.compare_exchange_weak(now, cell_state::taking, std::memory_order_acquire))
        continue; // withdrawn meanwhile, or the exchange failed for nothing
      const bool mine = now == cell_state::given;
      if (mine) {
        into = at.thing;
        out_counts = at.counts;
      }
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
  // One of those that it took here and that count is over.
  void ended() noexcept {
    ended_.store(ended_.load(std::memory_order_relaxed) + 1, std::memory_order_release);
  }
  // Takes nothing more. The caller then wakes the dealing thread, whose next look finds what
  // is left here. What it took still ends with ended().
  void leave() noexcept { here_.store(2, std::memory_order_release); }

private:
  friend dealer<T, N, A>;
  template <class V>
  using word = typename A::template atomic<V>;
  struct cell {
    word<cell_state> state{cell_state::free};
    // Written before the cell is given, and then only read.
    T thing{};
    bool counts = false;
    // The dealer's alone.
    std::uint8_t moves = 0;    // from cores that did not look
    std::uint8_t patience = 0; // looks that it waits here before it may move
    std::uint8_t excused = 0;  // looks after those that found its core rung
  };

  // What the core writes and the dealer reads.
  alignas(sync::cache_line) word<std::uint32_t> ended_{0};
  word<std::uint32_t> here_{0}; // 0: not yet, 1: takes part, 2: has left, 3: is away
  std::size_t taken_ = 0;       // the core's alone
  sync::wake_flag<A> flag_;
  // The dealer's alone.
  alignas(sync::cache_line) std::size_t put_ = 0; // cells that it has filled
  std::size_t looked_ = 0;                        // those before it are taken or withdrawn
  std::size_t before_ = 0;                        // those before it were there as this look began
  std::size_t missed_ = 0;                        // the last withdrawn, if has_missed_
  bool has_missed_ = false;
  std::uint32_t given_ = 0; // of those that count, less the withdrawn
  seat* beside_ = nullptr;  // the same core's at another port
  alignas(sync::cache_line) std::array<cell, N> cells_{};
};

enum class dealt : std::uint8_t {
  given,
  full,   // every core that takes part has N waiting: again after the next look
  nobody, // no core takes part: again when one has joined
};

// One port's seats, for the dealing thread: as many as there are cores (see the top).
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
    refused_ = to == none() && any;
    if (to == none())
      return any ? dealt::full : dealt::nobody;
    give(to, thing, counts, 0, ring);
    return dealt::given;
  }

  // Moves what has waited too long, and all that waits at a core that has left. `drop(thing)` gets
  // what no core is there for, unless one is to come (`expected`), which rings when it joins: until
  // then it waits, however long, as at a system's listener that nobody accepts at. True while
  // something waits, or the last deal() found all full: look again in a millisecond, and deal
  // again. Not when every core that takes part is away, since the first to join() rings.
  template <class Ring, class Drop>
  bool look(Ring ring, Drop drop, bool expected = false) noexcept {
    for (core_type& one : cores_)
      one.helps_ = false;
    for (seat_type& one : seats_)
      one.before_ = one.put_; // what this look gives has not waited yet
    bool waits = refused_;
    for (std::size_t from = 0; from < seats_.size(); ++from) {
      seat_type& one = seats_[from];
      const std::uint32_t here = one.here_.load(std::memory_order_acquire);
      const bool left = here == 2;
      const bool away = here == 3;
      bool all_busy = false;
      next_waiting(one);
      // By the difference: what this look gave may have carried looked_ past before_.
      for (std::size_t at = one.looked_; static_cast<std::ptrdiff_t>(one.before_ - at) > 0; ++at) {
        cell_type& waiting = one.cells_[at & (N - 1)];
        if (waiting.state.load(std::memory_order_acquire) != state::given)
          continue;
        if (!left && waiting.patience != 0) {
          --waiting.patience;
          continue;
        }
        if (!left && !away && waiting.excused != most_excused &&
            loop_of(from) == loop_state::rung) {
          ++waiting.excused;
          continue;
        }
        if (all_busy)
          continue;
        bool any = false;
        const std::size_t to = fewest(from, !left, any);
        if (to == none() && (!left || any || expected)) {
          all_busy = true; // nobody has time for it, or room, or is there yet
          continue;
        }
        const T thing = waiting.thing;
        const unsigned moves = std::min(waiting.moves + (left ? 0U : 1U), most_moves);
        const bool counts = waiting.counts;
        if (!withdraw(one, at))
          continue; // taken meanwhile
        if (to == none()) {
          drop(thing);
          continue;
        }
        give(to, thing, counts, moves, ring);
        ++moved_;
        waits = true; // there, maybe at a seat that this look has passed
      }
      waits |= next_waiting(one);
    }
    return waits && !only_a_join_helps(expected);
  }

  // How many of this port the cores have now: given, that count, and not ended.
  [[nodiscard]] std::uint64_t held() const noexcept {
    std::uint64_t all = 0;
    for (const seat_type& one : seats_)
      all += load_of(one);
    return all;
  }
  // How often a thing has gone from one core to another.
  [[nodiscard]] std::uint64_t moved() const noexcept { return moved_; }

private:
  using state = typename seat_type::cell_state;
  using cell_type = typename seat_type::cell;
  using loop_state = typename core_type::loop_state;
  static constexpr unsigned most_moves = 8; // counted; the wait grows no more after them
  // How many looks more a core gets that was rung and that its system has not let run yet.
  static constexpr std::uint8_t most_excused = 16;

  [[nodiscard]] loop_state loop_of(std::size_t i) const noexcept {
    return cores_[i].loop_.load(std::memory_order_relaxed);
  }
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
  // Whether every core that takes part is away, or none does and one is to come. As the look ends:
  // one that has left meanwhile may have been given something in it, which is due.
  [[nodiscard]] bool only_a_join_helps(bool expected) const noexcept {
    bool away = false;
    for (const seat_type& one : seats_) {
      const std::uint32_t here = one.here_.load(std::memory_order_acquire);
      if (here == 1)
        return false;
      away |= here == 3;
    }
    return away || expected;
  }
  // Something was taken away from it again, at any port where it takes part, and it has not looked
  // there since. Where it has left or is away it does not look, whatever it has time for.
  [[nodiscard]] bool stands_still(std::size_t i) const noexcept {
    for (const seat_type* one = cores_[i].first_; one != nullptr; one = one->beside_)
      if (one->has_missed_ && one->here_.load(std::memory_order_relaxed) == 1 &&
          state_at(*one, one->missed_) == state::withdrawn)
        return true;
    return false;
  }
  // The core with the fewest that has room, and is not `but`; none() when there is no such one. One
  // that stands still or is away is chosen when all do so, and never for what another has kept
  // waiting (`quick`), which takes a core whose loop slept as this look began. `any`: whether
  // another takes part at all.
  std::size_t fewest(std::size_t but, bool quick, bool& any) const noexcept {
    std::size_t best = none();
    std::uint32_t least = 0;
    bool best_still = false;
    // Among equals the one after the last.
    for (std::size_t k = 1; k <= seats_.size(); ++k) {
      const std::size_t i = (last_ + k) % seats_.size();
      const seat_type& one = seats_[i];
      const std::uint32_t here = one.here_.load(std::memory_order_acquire);
      if (i == but || (here != 1 && here != 3))
        continue;
      any = true;
      const bool still = here == 3 || stands_still(i);
      const bool sleeps = cores_[i].helps_ || loop_of(i) == loop_state::sleeps;
      if (quick && (still || !sleeps))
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
  void give(std::size_t to, const T& thing, bool counts, unsigned moves, Ring& ring) noexcept {
    seat_type& one = seats_[to];
    cell_type& at = one.cells_[one.put_ & (N - 1)];
    at.thing = thing;
    at.counts = counts;
    at.moves = static_cast<std::uint8_t>(moves);
    at.patience = static_cast<std::uint8_t>(moves == 0 ? 1 : 1U << (moves - 1));
    ++one.put_;
    one.given_ += counts ? 1 : 0;
    last_ = to;
    at.excused = 0;
    at.state.store(state::given, std::memory_order_release);
    if (!one.flag_.should_ring())
      return; // one that is away from here sleeps on, and may help at another port
    // Rung until it runs, which it does after ring(); what else this look has may still go there.
    // An exchange, for a core that wakes meanwhile and computes is not to be taken for one that has
    // not run.
    if (loop_state now = loop_of(to); now == loop_state::sleeps) {
      cores_[to].helps_ = true;
      while (!cores_[to].loop_.compare_exchange_weak(now, loop_state::rung,
                                                     std::memory_order_relaxed) &&
             now == loop_state::sleeps) {
      }
    }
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
    cell_type& at = one.cells_[place & (N - 1)];
    state now = state::given;
    while (!at.state.compare_exchange_weak(now, state::withdrawn, std::memory_order_acq_rel))
      if (now != state::given)
        return false;
    one.given_ -= at.counts ? 1 : 0;
    one.missed_ = place;
    one.has_missed_ = true;
    return true;
  }

  std::span<seat_type> seats_;
  std::span<core_type> cores_;
  std::size_t last_ = seats_.size() - 1; // who got the last one: the first core is the next
  std::uint64_t moved_ = 0;
  bool refused_ = false; // the last deal() found every core full
};

} // namespace vtr::net::detail

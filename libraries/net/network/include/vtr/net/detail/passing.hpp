// How a datagram gets from the core whose socket it came to, to the core that it belongs to
// (decision 0289): the ways of a client whose port changes, or that drew a core's number.
//
// Each core has one `passing_ring`, which it alone empties and all others write to. A datagram
// is copied into it with its sender and the time at which it left its socket, and out of it by
// the owner. Nobody waits: one that finds no room is dropped, the newest, and counted.
//
//   the owner                                       any other core
//     ring.open()                                     switch (ring.pass(source, came, octets,
//     wake)) while (room && ring.take(f)) ...                  given:            it is there, or
//     was if (ring.prepare_sleep()) wait for the bell       shut:             the owner has not
//     begun, ring.awake()                                                        or has left
//     ring.shut()                                       full, too_long:   dropped, in refused()
//     while (ring.take(count)) ...
//
// `wake()` rings the owner's bell. It is called after the datagram can be read, and only if the
// owner sleeps: once for each sleep, whoever comes first. A core that sleeps for several things
// calls awake() here when another of them says that there is something to do.
//
// A writer that the system stops between its place in the ring and the end of its copy holds up
// what came behind it, until it goes on. Then it wakes the owner, so nothing is lost by that
// but what finds the ring full meanwhile.
//
// What is passed while the owner shuts the ring may still land in it, after the owner's last
// look. Whoever frees the ring, when no core uses it any more, takes that out to count it.
//
// Nothing here allocates or fails. The object has the datagrams in it, 390 KiB for 256 of them:
// not for a stack. Two cores may shut and open their rings at any time, each its own.
#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <span>
#include <type_traits>
#include <utility>
#include <vtr/sync/rings.hpp>
#include <vtr/time/time.hpp>

namespace vtr::net::detail {

enum class passed : std::uint8_t {
  given,
  shut,     // nobody takes anything there: not begun, or left
  full,     // dropped
  too_long, // dropped
};

// Endpoint: who sent it. Largest: the octets of the longest datagram. N: how many fit.
template <class Endpoint, std::size_t Largest = 1500, std::size_t N = 256,
          class A = sync::std_atomics>
class passing_ring {
  static_assert(std::is_trivially_copyable_v<Endpoint>);

public:
  static constexpr std::size_t largest = Largest;

  passing_ring() noexcept = default;
  passing_ring(const passing_ring&) = delete;
  passing_ring& operator=(const passing_ring&) = delete;

  // --- any core but the owner
  // Whether the owner takes what is passed. It may end at any moment.
  [[nodiscard]] bool is_open() const noexcept { return open_.load(std::memory_order_acquire); }
  // Copies a datagram that came at `came`.
  template <class Wake>
    requires std::is_nothrow_invocable_v<Wake&>
  [[nodiscard]] passed pass(const Endpoint& source, time::instant came,
                            std::span<const std::byte> octets, Wake wake) noexcept {
    if (!is_open())
      return passed::shut;
    if (octets.size() > Largest) {
      refused_.fetch_add(1, std::memory_order_relaxed);
      return passed::too_long;
    }
    const bool fits = ring_.try_push_with([&](datagram& to) noexcept {
      to.source = source;
      to.came = came;
      to.size = static_cast<std::uint32_t>(octets.size());
      if (!octets.empty())
        __builtin_memcpy(to.octets.data(), octets.data(), octets.size());
    });
    if (!fits) {
      refused_.fetch_add(1, std::memory_order_relaxed);
      return passed::full;
    }
    if (flag_.should_ring())
      wake();
    return passed::given;
  }

  // --- the owner
  void open() noexcept { open_.store(true, std::memory_order_release); }
  // The caller then takes what is there. It can still get some of what others pass now.
  void shut() noexcept { open_.store(false, std::memory_order_release); }
  // The oldest one: f(source, came, octets), whose octets are gone when f returns. False when
  // there is none, which costs one load.
  template <class F>
    requires std::is_nothrow_invocable_v<F&, const Endpoint&, time::instant,
                                         std::span<const std::byte>>
  bool take(F f) noexcept {
    return ring_.drain(
               [&](const datagram& one) noexcept {
                 f(one.source, one.came, std::span(one.octets).first(one.size));
               },
               1) != 0;
  }
  // Before the owner waits for its bell. False when there is something to take after all.
  [[nodiscard]] bool prepare_sleep() noexcept {
    flag_.prepare_sleep();
    if (ring_.empty())
      return true;
    flag_.awake();
    return false;
  }
  void awake() noexcept { flag_.awake(); }

  // How many were dropped here, for want of room or for their length. For any core.
  [[nodiscard]] std::uint64_t refused() const noexcept {
    return refused_.load(std::memory_order_relaxed);
  }

private:
  // Without initializers: a writer sets what it fills, and no more of the octets.
  struct datagram {
    Endpoint source;
    time::instant came;
    std::uint32_t size;
    std::array<std::byte, Largest> octets;
  };

  // Seldom written, and read for each datagram that is passed.
  alignas(sync::cache_line) typename A::template atomic<bool> open_{false};
  typename A::template atomic<std::uint64_t> refused_{0};
  sync::wake_flag<A> flag_;
  sync::mpsc_ring<datagram, N, A> ring_;
};

} // namespace vtr::net::detail

// Datagrams passed from one core to another (vtr/net/detail/passing.hpp): what arrives, what is
// dropped and counted, when the owner is woken, a long run beside a plain queue, and threads, for
// ThreadSanitizer. Every schedule of a few steps: network_passing_model_test.cpp.
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <random>
#include <semaphore>
#include <span>
#include <thread>
#include <vector>
#include <vtr/net/detail/passing.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::detail::passed;

namespace {

struct sender {
  std::uint64_t address = 0;
  std::uint16_t port = 0;
  bool operator==(const sender&) const = default;
};
struct seen {
  sender source;
  time::instant came{};
  std::vector<std::byte> octets;
  bool operator==(const seen&) const = default;
};

constexpr auto no_wake = []() noexcept {};

// A datagram that differs from every other in all its parts.
seen made(std::uint32_t number, std::size_t size) {
  seen one{{number * std::uint64_t{0x100000001}, static_cast<std::uint16_t>(number)},
           time::instant{std::int64_t{number} * 1000},
           std::vector<std::byte>(size)};
  for (std::size_t i = 0; i < size; ++i)
    one.octets[i] = static_cast<std::byte>(number + i * 7);
  return one;
}
template <class Ring, class Wake = decltype(no_wake)>
passed pass(Ring& ring, const seen& one, Wake wake = {}) {
  return ring.pass(one.source, one.came, one.octets, wake);
}
template <class Ring>
std::vector<seen> take_all(Ring& ring, std::size_t most = 100'000) {
  std::vector<seen> all;
  while (all.size() < most && ring.take([&](const sender& source, time::instant came,
                                            std::span<const std::byte> octets) noexcept {
    all.push_back({source, came, {octets.begin(), octets.end()}});
  })) {
  }
  return all;
}

// Ends the loops between threads when the ring loses something, so that the case fails.
struct patience {
  std::chrono::steady_clock::time_point until =
      std::chrono::steady_clock::now() + std::chrono::seconds(30);
  [[nodiscard]] bool over() const { return std::chrono::steady_clock::now() > until; }
};

} // namespace

TEST_CASE("passing: a datagram arrives whole, with who sent it and when it came") {
  const auto ring = std::make_unique<net::detail::passing_ring<sender>>();
  ring->open();
  // An empty one too, and one of exactly the largest size, which clients are told.
  const std::vector all{made(1, 1200), made(2, 0), made(3, 1), made(4, 1500)};
  for (const seen& one : all)
    CHECK(pass(*ring, one) == passed::given);
  CHECK(take_all(*ring) == all);
  CHECK(take_all(*ring).empty());
  CHECK_EQ(ring->refused(), 0U);
}

TEST_CASE("passing: one that is a byte too long is dropped and counted") {
  const auto ring = std::make_unique<net::detail::passing_ring<sender>>();
  ring->open();
  int wakes = 0;
  CHECK(ring->prepare_sleep());
  CHECK(pass(*ring, made(1, 1501), [&]() noexcept { ++wakes; }) == passed::too_long);
  CHECK_EQ(ring->refused(), 1U);
  CHECK_EQ(wakes, 0);
  CHECK(take_all(*ring).empty());
}

TEST_CASE("passing: a full ring drops the newest and counts it, and has room again") {
  net::detail::passing_ring<sender, 8, 4> ring;
  ring.open();
  for (std::uint32_t i = 0; i < 4; ++i)
    CHECK(pass(ring, made(i, 8)) == passed::given);
  CHECK(pass(ring, made(4, 8)) == passed::full);
  CHECK(pass(ring, made(5, 8)) == passed::full);
  CHECK_EQ(ring.refused(), 2U);
  CHECK(take_all(ring, 1) == std::vector{made(0, 8)});
  CHECK(pass(ring, made(6, 8)) == passed::given);
  CHECK(take_all(ring) == std::vector{made(1, 8), made(2, 8), made(3, 8), made(6, 8)});
  CHECK_EQ(ring.refused(), 2U);
}

TEST_CASE("passing: nothing goes to an owner that has not begun or has left") {
  net::detail::passing_ring<sender, 8, 4> ring;
  CHECK(!ring.is_open());
  CHECK(pass(ring, made(1, 8)) == passed::shut);
  CHECK(pass(ring, made(1, 9)) == passed::shut);
  ring.open();
  CHECK(ring.is_open());
  CHECK(pass(ring, made(2, 8)) == passed::given);
  ring.shut();
  CHECK(!ring.is_open());
  CHECK(pass(ring, made(3, 8)) == passed::shut);
  CHECK_EQ(ring.refused(), 0U);                     // the caller has another way for some of these
  CHECK(take_all(ring) == std::vector{made(2, 8)}); // for its count
}

TEST_CASE("passing: a sleeping owner is woken once, when the datagram can be read") {
  net::detail::passing_ring<sender, 8, 4> ring;
  ring.open();
  int wakes = 0;
  std::vector<seen> found;
  const auto wake = [&]() noexcept {
    ++wakes;
    found = take_all(ring);
  };
  CHECK(pass(ring, made(1, 8), wake) == passed::given); // awake: it looks before it sleeps
  CHECK_EQ(wakes, 0);
  CHECK(!ring.prepare_sleep());
  CHECK(pass(ring, made(2, 8), wake) == passed::given); // and so it is awake still
  CHECK_EQ(wakes, 0);
  CHECK_EQ(take_all(ring).size(), 2U);

  CHECK(ring.prepare_sleep());
  CHECK(pass(ring, made(3, 8), wake) == passed::given);
  CHECK_EQ(wakes, 1);
  CHECK(found == std::vector{made(3, 8)});
  CHECK(pass(ring, made(4, 8), wake) == passed::given); // it was rung for this sleep
  CHECK_EQ(wakes, 1);
  CHECK_EQ(take_all(ring).size(), 1U);

  // Woken for something else.
  CHECK(ring.prepare_sleep());
  ring.awake();
  CHECK(pass(ring, made(5, 8), wake) == passed::given);
  CHECK_EQ(wakes, 1);
}

TEST_CASE("passing: a long run does what a plain queue does") {
  std::mt19937 random(289);
  net::detail::passing_ring<sender, 32, 8> ring;
  std::deque<seen> plain;
  bool open = false;
  std::uint64_t refused = 0;
  std::array<int, 6> happened{};
  for (std::uint32_t step = 0; step < 50'000; ++step) {
    const std::uint32_t what = random() % 64;
    if (what == 0) {
      open = !open;
      open ? ring.open() : ring.shut();
      ++happened[0];
    } else if (what < 36) {
      const seen one = made(step, random() % 34);
      const passed how = pass(ring, one);
      if (!open) {
        CHECK(how == passed::shut);
      } else if (one.octets.size() > 32) {
        CHECK(how == passed::too_long);
        ++refused;
      } else if (plain.size() == 8) {
        CHECK(how == passed::full);
        ++refused;
      } else {
        CHECK(how == passed::given);
        plain.push_back(one);
      }
      ++happened[1 + static_cast<std::size_t>(how)];
    } else {
      const std::vector<seen> got = take_all(ring, 1);
      CHECK_EQ(got.size(), plain.empty() ? 0U : 1U);
      if (!plain.empty()) {
        CHECK(got.front() == plain.front());
        plain.pop_front();
        ++happened[5];
      }
    }
    CHECK_EQ(ring.refused(), refused);
  }
  for (const int times : happened)
    CHECK(times >= 100);
}

// Nothing else that the threads do puts their steps in an order, so ThreadSanitizer sees when the
// ring does not.
TEST_CASE("passing: a thread that only takes gets each datagram whole, in its sender's order") {
  constexpr std::uint32_t each = 2000;
  net::detail::passing_ring<sender, 64, 4> ring;
  ring.open();
  const patience waits;
  const auto writes = [&](std::uint32_t who) {
    for (std::uint32_t i = 0; i < each; ++i)
      while (pass(ring, made(i * 2 + who, i % 65)) != passed::given && !waits.over())
        std::this_thread::yield();
  };
  std::thread first(writes, 0U);
  std::thread second(writes, 1U);
  std::array<std::uint32_t, 2> next{};
  bool whole = true;
  std::uint32_t count = 0;
  while (count < 2 * each && !waits.over()) {
    const std::vector<seen> got = take_all(ring, 1);
    if (got.empty()) {
      std::this_thread::yield();
      continue;
    }
    ++count;
    const auto number = static_cast<std::uint32_t>(got[0].came.ns / 1000);
    std::uint32_t& i = next[number % 2];
    whole &= number / 2 == i && got[0] == made(number, i % 65);
    ++i;
  }
  first.join();
  second.join();
  CHECK_EQ(count, 2 * each);
  CHECK(whole);
}

TEST_CASE(
    "passing: threads that pass while the owner sleeps, wakes and leaves lose count of none") {
  constexpr std::uint32_t writers = 3;
  constexpr std::uint32_t each = 20'000;
  constexpr std::uint64_t leaves_after = 30'000;
  net::detail::passing_ring<sender, 16, 16> ring;
  std::counting_semaphore<> bell{0};
  const patience waits;
  bool woken = true;
  ring.open();
  std::array<std::uint64_t, writers> given{};
  std::array<std::uint64_t, writers> dropped{};
  std::array<std::uint64_t, writers> at_shut{};
  std::uint64_t taken = 0;
  std::thread owner([&] {
    while (taken < leaves_after && woken) {
      if (const std::size_t got = take_all(ring, 1).size(); got != 0) {
        taken += got;
        continue;
      }
      if (!ring.prepare_sleep())
        continue;
      woken = bell.try_acquire_until(waits.until);
      ring.awake();
    }
    ring.shut();
    taken += take_all(ring).size();
  });
  std::vector<std::thread> threads;
  for (std::uint32_t who = 0; who < writers; ++who)
    threads.emplace_back([&, who] {
      const auto wake = [&]() noexcept { bell.release(); };
      for (std::uint32_t i = 0; i < each && !waits.over(); ++i)
        switch (pass(ring, made(i, 16), wake)) {
        case passed::given:
          ++given[who];
          break;
        case passed::shut:
          ++at_shut[who];
          break;
        default:
          // Sent again, so that the owner gets what it leaves after.
          ++dropped[who];
          --i;
          std::this_thread::yield();
        }
    });
  for (std::thread& one : threads)
    one.join();
  owner.join();
  const std::uint64_t left_over = take_all(ring).size(); // passed as it was shut
  const auto sum = [](const auto& of) { return of[0] + of[1] + of[2]; };
  CHECK(woken);
  CHECK(taken >= leaves_after);
  CHECK_EQ(sum(given), taken + left_over);
  CHECK_EQ(sum(given) + sum(at_shut), std::uint64_t{writers} * each);
  CHECK_EQ(sum(dropped), ring.refused());
}

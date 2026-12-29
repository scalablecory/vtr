// sync::guarded (vtr/sync/guarded.hpp): an object that several threads use, one at a time. What
// must not compile: sync_guarded_refused.cpp.
#include <array>
#include <atomic>
#include <chrono>
#include <memory>
#include <stdexcept>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/sync/guarded.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

TEST_CASE("sync guarded: threads that change it one after the other lose no change") {
  struct pair {
    int up = 0;
    int down = 0;
  };
  sync::guarded<pair> both;
  std::atomic<int> uneven = 0;
  std::vector<std::thread> threads;
  for (int i = 0; i < 4; ++i)
    threads.emplace_back([&] {
      for (int k = 0; k < 20'000; ++k) {
        both.with([](pair& it) {
          ++it.up;
          --it.down;
        });
        uneven += std::as_const(both).with([](const pair& it) { return it.up + it.down != 0; });
      }
    });
  for (auto& one : threads)
    one.join();
  CHECK_EQ(both.with([](const pair& it) { return it.up; }), 80'000);
  CHECK_EQ(uneven.load(), 0);
}

TEST_CASE("sync guarded: a thread that finds it taken sleeps, and all that sleep are woken") {
  sync::guarded<int> count(0);
  std::atomic<bool> inside = false;
  std::thread first([&] {
    count.with([&](int& it) {
      inside = true;
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
      it = 1;
    });
  });
  while (!inside)
    std::this_thread::yield();
  std::array<int, 3> seen{};
  std::vector<std::thread> others;
  for (int& mine : seen)
    others.emplace_back([&] { mine = count.with([](int& it) { return it++; }); });
  first.join();
  for (auto& one : others)
    one.join();
  CHECK_EQ(seen[0] + seen[1] + seen[2], 1 + 2 + 3);
}

TEST_CASE("sync guarded: what the function throws comes out, and the object is free again") {
  sync::guarded<std::string> text("before");
  bool thrown = false;
  try {
    text.with([](std::string& it) {
      it = "half";
      throw std::runtime_error("no");
    });
  } catch (const std::runtime_error&) {
    thrown = true;
  }
  CHECK(thrown);
  CHECK_EQ(text.with([](const std::string& it) { return it; }), "half");
}

TEST_CASE("sync guarded: an object that cannot move is made in place, and gives what only moves") {
  struct fixed {
    explicit fixed(int first) : value(std::make_unique<int>(first)) {}
    fixed(const fixed&) = delete;
    std::unique_ptr<int> value;
  };
  sync::guarded<fixed> one(7);
  const std::unique_ptr<int> taken = one.with([](fixed& it) { return std::move(it.value); });
  REQUIRE(taken != nullptr);
  CHECK_EQ(*taken, 7);
}

TEST_CASE("sync guarded: with() inside with() of the same object panics, of another one does not") {
  sync::guarded<int> one(1);
  sync::guarded<int> other(2);
  CHECK_EQ(one.with([&](int& a) { return a + other.with([](int& b) { return b; }); }), 3);
  const auto [panicked, text] =
      testing::panics_with([&] { one.with([&](int&) { one.with([](int& it) { ++it; }); }); });
  CHECK(panicked);
  CHECK(text.find("with() inside with() of the same object") != std::string::npos);
}

// A program that follows services through a mdns::browse_table, for the table's tests: time is
// a number here, and the network is what the test hands to hear().
#pragma once

#include <algorithm>
#include <memory>
#include <new>
#include <vector>
#include <vtr/mdns/browse.hpp>
#include <vtr/mdns/testing/browse_messages.hpp>
#include <vtr/testing/testing.hpp>

namespace browse_test {
using namespace vtr;
using namespace mdns::testing;

inline constexpr io::ipv4_address laser = io::ipv4_address::from_octets(10, 0, 0, 11);
inline constexpr io::ipv4_address other = io::ipv4_address::from_octets(10, 0, 0, 12);

inline io::ipv6_address source(std::uint32_t n) {
  return io::ipv6_address::mapped(io::ipv4_address{0x0a000000u + n});
}

// Counts what is out, and refuses while `refuse`.
struct counting_memory {
  int* out;
  bool* refuse;
  void* allocate(std::size_t n, std::size_t align) noexcept {
    if (*refuse)
      return nullptr;
    ++*out;
    return ::operator new(n, std::align_val_t{align < 16 ? 16 : align}, std::nothrow);
  }
  void deallocate(void* p, std::size_t, std::size_t align) noexcept {
    --*out;
    ::operator delete(p, std::align_val_t{align < 16 ? 16 : align});
  }
};

// A table that is woken only when next_due() says so, as a driver does it.
struct follower {
  struct sent {
    time::instant at;
    asked message;
  };
  int blocks = 0;
  bool refuse = false;
  time::instant now = time::instant{} + time::seconds(1000);
  mdns::browse_table<counting_memory> table;
  std::vector<sent> questions;
  std::vector<mdns::service_news> news;
  std::vector<time::instant> news_at;
  std::size_t room = 1472;
  int wakeups = 0;

  explicit follower(std::uint32_t most = 32, std::uint64_t seed = 1)
      : follower(mdns::browse_config{.seed = {seed, 2}, .type = "_ipp._tcp", .most = most}) {}
  explicit follower(const mdns::browse_config& config)
      : table(config, now, counting_memory{&blocks, &refuse}) {}

  void work() {
    while (auto n = table.take_news(now)) {
      news.push_back(*n);
      news_at.push_back(now);
      REQUIRE(news.size() < 100000);
    }
    for (int i = 0;; ++i) {
      REQUIRE(i < 100);
      auto out = std::make_unique<std::byte[]>(room);
      const std::size_t n = table.write_question({out.get(), room}, now);
      if (n == 0)
        break;
      bool ok = false;
      questions.push_back({now, read({out.get(), n}, ok)});
      CHECK(ok);
    }
  }
  void hear(message& m, std::uint32_t from = 11) {
    const auto view = m.bytes();
    auto copy = std::make_unique<std::byte[]>(view.size());
    std::memcpy(copy.get(), view.data(), view.size());
    table.heard({copy.get(), view.size()}, source(from), now);
    work();
  }
  void hear(message&& m, std::uint32_t from = 11) { hear(m, from); }
  void run(time::duration d) {
    const time::instant end = now + d;
    while (true) {
      const time::instant due = table.next_due(now);
      if (due > end)
        break;
      REQUIRE(due > now || wakeups == 0);
      now = std::max(now, due);
      REQUIRE(++wakeups < 200000);
      work();
      REQUIRE(table.next_due(now) > now); // else the driver spins
    }
    now = end;
  }
  // The times, in ms after `since`, at which `name` was asked for.
  std::vector<std::int64_t> times(const dns::name& name, std::uint16_t type,
                                  time::instant since) const {
    std::vector<std::int64_t> out;
    for (const auto& q : questions)
      if (q.at >= since)
        for (int i = 0; i < q.message.count(name, type); ++i)
          out.push_back((q.at - since).count_ms());
    return out;
  }
};

inline const dns::name type_name = named("_ipp._tcp.local");

} // namespace browse_test

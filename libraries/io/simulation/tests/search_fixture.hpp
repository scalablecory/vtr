// What the tests of sim::search share: two machines that talk, a child process that dies, and
// a text that is searched.
#pragma once

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace vtr::sim::tests {

// As testing::panics_with, with the same line ends on Windows.
template <class F>
std::pair<bool, std::string> dies(F call) {
  auto [aborted, text] = testing::panics_with(call);
  std::erase(text, '\r');
  return {aborted, std::move(text)};
}

inline bool holds(const std::string& text, const std::string& part) {
  if (text.find(part) != std::string::npos)
    return true;
  std::fprintf(stderr, "no \"%s\" in:\n%s\n", part.c_str(), text.c_str());
  return false;
}
inline bool lacks(const std::string& text, const std::string& part) {
  if (text.find(part) == std::string::npos)
    return true;
  std::fprintf(stderr, "\"%s\" in:\n%s\n", part.c_str(), text.c_str());
  return false;
}
inline std::size_t count(const std::string& text, const std::string& part) {
  std::size_t n = 0;
  for (std::size_t at = 0; (at = text.find(part, at)) != std::string::npos; ++at)
    ++n;
  return n;
}
// 0 when no rule broke: no search begins with that seed.
inline std::uint64_t broken_seed(const found& result) { return result.broken_seed.value_or(0); }

template <class Pool>
lease written(Pool& pool, std::string_view text) {
  lease paper = pool.try_acquire();
  std::memcpy(paper.append(static_cast<std::uint32_t>(text.size())).data(), text.data(),
              text.size());
  return paper;
}
inline void set_seed(const char* seed, const char* name = "VTR_SEED") {
#ifdef _WIN32
  _putenv_s(name, seed);
#else
  setenv(name, seed, 1);
#endif
}
inline void set_seeds(const char* range) { set_seed(range, "VTR_SEEDS"); }

// One sends `messages`, a second apart, and one hears them until it is told to stop.
struct club {
  explicit club(test_bench& b) : bench(b), sender(b.socket("Ann")), hearer(b.socket("Bob")) {}
  test_bench& bench;
  datagram_socket sender, hearer;
  paged_buffer_pool<> pool{100};
  int heard = 0;

  task<void> send(int messages, std::string_view text = "hello") {
    for (int i = 0; i < messages; ++i) {
      if (i != 0)
        co_await bench.loop.sleep_for(time::seconds(1));
      (void)co_await sender.send_to(written(pool, text), hearer.local_endpoint());
    }
  }
  task<void> hear() {
    while (!bench.closing().requested())
      if ((co_await hearer.receive_from(pool.try_acquire(), bench.closing())).status)
        ++heard;
  }
  void run(int messages, std::string_view text = "hello") {
    bench.start("hear", hear());
    bench.run(send(messages, text));
  }
};

inline void quiet_talk(test_bench& bench) {
  club c(bench);
  c.run(2);
  bench.must(c.heard == 2, "both arrive: {}", c.heard);
}
inline void lossy_talk(test_bench& bench) {
  bench.network().config() = {.latency = time::milliseconds(5), .loss = 0.3};
  club c(bench);
  c.run(3);
  bench.must(c.heard == 3, "all of them arrive: {} of {}", c.heard, 3);
}

inline task<void> nothing() { co_return; }
inline task<void> nap(exec::executor& ex, time::duration length) { co_await ex.sleep_for(length); }
inline task<void> for_ever(exec::executor& ex) {
  for (;;)
    co_await ex.sleep_for(time::seconds(1));
}

} // namespace vtr::sim::tests

// How many primes are below a number: counted once, and remembered for everybody who asks later.
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <print>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/core/output.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

// The whole text as a number, or 0.
std::uint32_t number(std::string_view text) {
  std::uint32_t value = 0;
  const char* const end = text.data() + text.size();
  const auto [last, wrong] = std::from_chars(text.data(), end, value);
  return wrong == std::errc{} && last == end ? value : 0;
}

std::uint32_t count_primes_below(std::uint32_t end) {
  std::vector<bool> divided(end);
  std::uint32_t count = 0;
  for (std::uint64_t each = 2; each < end; ++each) {
    if (divided[each])
      continue;
    ++count;
    for (std::uint64_t next = each * each; next < end; next += each)
      divided[next] = true;
  }
  return count;
}

task<void> tell(auto& net, std::string_view server, std::uint32_t end) {
  // A person waits here, and not a page: a second is nothing beside counting again.
  memcached::cache answers(net, {.address = server, .within = 1_s});
  const auto known = co_await answers.get("primes-below:" + std::to_string(end));
  if (known) {
    std::println("{} primes, as somebody has counted", known.text());
    co_return;
  }
  const std::string count = std::to_string(count_primes_below(end));
  std::println("{} primes, counted now", count);
  // Whether it was kept does not matter: at worst somebody counts again.
  (void)co_await answers.fill(known, count, memcached::until_evicted);
}

int main(int argc, char** argv) try {
  const std::uint32_t end = argc == 3 ? number(argv[2]) : 0;
  if (end == 0 || end > 100'000'000)
    return std::puts("usage: primes SERVER NUMBER (at most 100000000)"), 1;
  net::run([&](auto& net) { return tell(net, argv[1], end); });
  return end_of_output();
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}

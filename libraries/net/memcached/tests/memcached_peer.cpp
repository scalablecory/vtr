// Does with a real memcached what the lines on its standard input say, for memcached_peer_test.py,
// and answers each with one line:
//
//   values           every kind of value, time and answer; "good", or what was not
//   crowd            a thousand callers at once, each with values of its own
//   get KEY          the value, or "none"
//   set KEY VALUE    "yes" or "no"
//   until KEY        asks until there is a value
//   until-set KEY VALUE
//   large KEY BYTES  a value of that size: "yes" or "no"
//   fill             puts values until the server refuses one
//   again            whether the connection has lived through that
//   hurry            a hundred calls, which must take less than the limit of one
//   trouble          why the last connection ended
#include <cstddef>
#include <cstdio>
#include <optional>
#include <poll.h>
#include <print>
#include <sstream>
#include <string>
#include <string_view>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/memcached/cache.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using memcached::until_evicted;

namespace {

// The next line of the standard input; nothing at its end. The loop goes on meanwhile.
task<std::optional<std::string>> next_line(exec::executor& loop) {
  std::string line;
  while (true) {
    pollfd input{.fd = STDIN_FILENO, .events = POLLIN, .revents = 0};
    if (::poll(&input, 1, 0) == 0) {
      (void)co_await loop.sleep_for(1_ms);
      continue;
    }
    char letter = 0;
    if (::read(STDIN_FILENO, &letter, 1) != 1)
      co_return std::nullopt;
    if (letter == '\n')
      co_return line;
    line += letter;
  }
}

task<bool> puts(memcached::cache& to, memcached::entry what) {
  const memcached::change is = co_await to.set(what);
  co_return is == memcached::change::done;
}

std::string pattern(std::size_t size, std::size_t seed) {
  std::string out(size, '\0');
  for (std::size_t i = 0; i < size; ++i)
    out[i] = static_cast<char>(i * 31 + i / 253 + seed);
  return out;
}

task<std::string> values(memcached::cache& at, exec::executor& loop) {
  for (const std::size_t size : {0U, 1U, 4096U, 16384U, 100'000U, 1'000'000U}) {
    const std::string value = pattern(size, size);
    if (!co_await puts(at, {.key = "a", .value = value, .keep_for = 1_min}))
      co_return "a value was not kept";
    const auto got = co_await at.get("a");
    if (!got || got->text() != value)
      co_return "a value did not come back";
  }
  const std::string longest(memcached::most_key, 'k');
  if (!co_await puts(at, {.key = longest, .value = "long", .keep_for = time::hours(24 * 365)}))
    co_return "the longest key and time were refused";
  const auto kept = co_await at.get(longest); // a time over 30 days would be one in 1971
  if (!kept || kept->text() != "long")
    co_return "a value with a long time is gone";
  if (!co_await puts(at, {.key = "a", .value = "x", .keep_for = time::duration::zero()}))
    co_return "a value without a time was not taken off";
  const auto over = co_await at.get("a");
  if (over)
    co_return "a value without a time is there";
  if (!co_await puts(at, {.key = "short", .value = "x", .keep_for = 1_s}))
    co_return "a short time was refused";
  (void)co_await loop.sleep_for(3_s);
  const auto late = co_await at.get("short");
  if (late)
    co_return "a value outlived its time";
  for (int turn = 0; turn < 2; ++turn) { // the second time nothing is there
    const memcached::change gone = co_await at.remove(longest);
    if (gone != memcached::change::done)
      co_return "a remove was not done";
  }
  const auto removed = co_await at.get(longest);
  if (removed)
    co_return "a removed value is there";
  // memcached's own largest: an item with its key and head is 1 MiB, so this one is too large.
  const std::string large = pattern(1024 * 1024, 1);
  if (co_await puts(at, {.key = "short", .value = large, .keep_for = 1_min}))
    co_return "a value was kept that is too large";
  const auto stats = at.stats();
  co_return stats.unanswered == 0 && stats.refused == 1 && stats.opened == 1 ? "good"
                                                                             : "miscounted";
}

task<void> one_of_many(memcached::cache& at, std::size_t which, std::size_t& good) {
  const std::string key = "caller" + std::to_string(which);
  for (std::size_t turn = 0; turn < 20; ++turn) {
    const std::string value = pattern((which * 37 + turn * 101) % 3000, which + turn);
    const bool kept = co_await puts(at, {.key = key, .value = value, .keep_for = 1_min});
    const auto got = co_await at.get(key);
    if (kept && got && got->text() == value)
      ++good;
  }
}
task<std::string> crowd(memcached::cache& at) {
  std::size_t good = 0;
  co_await exec::with_scope([&](exec::open_scope& scope) {
    for (std::size_t i = 0; i < 1000; ++i)
      scope.start(one_of_many(at, i, good));
  });
  co_return good == 20'000 ? "good" : std::to_string(good) + " of 20000";
}

task<std::string> hurry(memcached::cache& at, exec::executor& loop) {
  // The call that finds out waits; those behind it do not.
  (void)co_await at.get("lamp");
  const time::instant from = loop.now();
  for (int i = 0; i < 100; ++i)
    (void)co_await at.get("lamp");
  co_return loop.now() - from < 1_s ? "good" : "slow";
}

task<std::string> fill(memcached::cache& at) {
  const std::string value = pattern(10'000, 3);
  for (int i = 0; i < 10'000; ++i) {
    const std::uint64_t before = at.stats().refused;
    if (co_await puts(
            at, {.key = "fill" + std::to_string(i), .value = value, .keep_for = until_evicted}))
      continue;
    co_return at.stats().refused == before + 1 ? "good" : "it failed otherwise";
  }
  co_return "it took them all";
}

template <class Network>
task<std::string> answer(Network& net, memcached::cache& at, std::string_view line) {
  std::istringstream words{std::string(line)};
  std::string what, key, value;
  words >> what >> key >> value;
  if (what == "values")
    co_return co_await values(at, net.loop());
  if (what == "crowd")
    co_return co_await crowd(at);
  if (what == "hurry")
    co_return co_await hurry(at, net.loop());
  if (what == "fill")
    co_return co_await fill(at);
  if (what == "trouble")
    co_return memcached::describe(at.stats().last_trouble);
  if (what == "again")
    co_return at.stats().connected&& at.stats().opened == 3 ? "good" : "it was opened again";
  if (what == "large")
    value.assign(static_cast<std::size_t>(std::stoul(value)), 'v');
  while (true) {
    if (what == "get" || what == "until") {
      const auto got = co_await at.get(key);
      if (got || what == "get")
        co_return got ? std::string(got->text()) : "none";
    } else {
      const bool kept = co_await puts(at, {.key = key, .value = value, .keep_for = 1_min});
      if (kept || what != "until-set")
        co_return kept ? "yes" : "no";
    }
    (void)co_await net.loop().sleep_for(10_ms);
  }
}

template <class Network>
task<void> talk(Network& net, std::string_view address) {
  memcached::cache at(net, {.address = address});
  while (true) {
    const auto line = co_await next_line(net.loop());
    if (!line)
      co_return;
    const std::string says = co_await answer(net, at, *line);
    std::println("{}", says);
    (void)std::fflush(stdout);
  }
}

} // namespace

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: memcached_peer ADDRESS"), 1;
  net::run([&](auto& net) { return talk(net, argv[1]); });
  return 0;
} catch (const std::exception& thrown) {
  std::println(stderr, "{}", thrown.what());
  return 1;
}

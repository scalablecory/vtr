// Does with a real memcached what the lines on its standard input say, for memcached_peer_test.py,
// and answers each with one line:
//
//   values           every kind of value, time and answer; "good", or what was not
//   crowd            a thousand callers at once, each with values of its own
//   places           who may fill, and who may not any more
//   late PID COUNT   so many times: a fill is on its way to the server, which stands still, and
//                    its connection is given up; the key is removed on another one; "good" when
//                    the old value was never found behind that. PID is the server.
//   get KEY          the value, or "none"
//   put KEY VALUE    in the place of what is there: "yes" or "no"
//   until KEY        asks until there is a value
//   until-put KEY VALUE
//   large KEY BYTES  a value of that size: "yes" or "no"
//   fill             puts values until the server refuses one
//   again            whether the connection has lived through that
//   hurry            a hundred calls, which must take less than the limit of one
//   trouble          why the last connection ended, when it has
#include <csignal>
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
using memcached::removal;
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

// In the place of what is there.
task<bool> puts(memcached::cache& to, memcached::key_text key, memcached::value_view value,
                memcached::keep_time keep_for) {
  if (co_await to.remove(key) == removal::unsure)
    co_return false;
  const auto none = co_await to.get(key);
  co_return co_await to.fill(none, value, keep_for);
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
    if (!co_await puts(at, "a", value, 1_min))
      co_return "a value was not kept";
    const auto got = co_await at.get("a");
    if (!got || got.text() != value)
      co_return "a value did not come back";
  }
  const std::string longest(memcached::most_key, 'k');
  if (!co_await puts(at, longest, "long", time::hours(24 * 365)))
    co_return "the longest key and time were refused";
  const auto kept = co_await at.get(longest); // a time over 30 days would be one in 1971
  if (!kept || kept.text() != "long")
    co_return "a value with a long time is gone";
  if (!co_await puts(at, "short", "x", 1_s))
    co_return "a short time was refused";
  (void)co_await loop.sleep_for(3_s);
  const auto late = co_await at.get("short");
  if (late)
    co_return "a value outlived its time";
  for (int turn = 0; turn < 2; ++turn) // the second time nothing is there
    co_await at.remove_surely(longest);
  const auto removed = co_await at.get(longest);
  if (removed)
    co_return "a removed value is there";
  // memcached's own largest: an item with its key and head is 1 MiB, so this one is too large.
  const std::string large = pattern(1024 * 1024, 1);
  if (co_await puts(at, "short", large, 1_min))
    co_return "a value was kept that is too large";
  const auto stats = at.stats();
  const bool counted = stats.unanswered == 0 && stats.refused == 1 && stats.overtaken == 0;
  co_return counted&& stats.opened == 1 ? "good" : "miscounted";
}

task<std::string> places(memcached::cache& at) {
  co_await at.remove_surely("p");
  const auto first = co_await at.get("p");
  const auto second = co_await at.get("p");
  const std::uint64_t asked = at.stats().calls;
  if (co_await at.fill(second, "of the second", 1_min))
    co_return "two may fill one place";
  if (at.stats().calls != asked)
    co_return "the second one has sent something";
  co_await at.remove_surely("p");
  if (co_await at.fill(first, "old", 1_min))
    co_return "a fill came back behind a removal";
  const auto third = co_await at.get("p");
  if (co_await at.fill(first, "old", 1_min))
    co_return "a fill took another one's place";
  if (!co_await at.fill(third, "new", 1_min))
    co_return "the one who may could not fill";
  if (co_await at.fill(third, "again", 1_min))
    co_return "a place was filled twice";
  // One that goes unused is the next one's, and takes nothing of another's away.
  std::optional unused(co_await at.get("q"));
  unused.reset();
  if (const auto next = co_await at.get("q"); !co_await at.fill(next, "new", 1_min))
    co_return "a place was not given back";
  unused.emplace(co_await at.get("r"));
  if (!co_await puts(at, "r", "new", 1_min))
    co_return "a removed place could not be filled";
  unused.reset();
  for (const std::string_view key : {"p", "q", "r"}) {
    const auto got = co_await at.get(key);
    if (!got || got.text() != "new")
      co_return "something else is there";
  }
  co_return "good";
}

// Returns when the program stands still, or is no more.
void stop_program(pid_t which) {
  (void)::kill(which, SIGSTOP);
  const std::string path = "/proc/" + std::to_string(which) + "/stat";
  char state = 0;
  while (state != 'T') {
    std::FILE* const file = std::fopen(path.c_str(), "r");
    if (file == nullptr)
      return;
    if (std::fscanf(file, "%*d (%*[^)]) %c", &state) != 1)
      state = 0;
    (void)std::fclose(file);
  }
}
task<void> go_on_soon(exec::executor& loop, pid_t which) {
  (void)co_await loop.sleep_for(time::microseconds(200));
  (void)::kill(which, SIGCONT);
}
task<void> remove_into(memcached::cache& at, std::string_view key, removal& out) {
  out = co_await at.remove(key);
}
// Gives what was wrong, if anything: a value is asked for and found by nobody, and its fill is
// left lying in the socket of a server that stands still.
template <class Network>
task<std::string> leave_fill(Network& net, std::string_view address, std::string_view key,
                             pid_t server) {
  memcached::cache other(net, {.address = address, .within = 1_s});
  const auto none = co_await other.get(key);
  if (none)
    co_return "there is a value before the first";
  stop_program(server);
  io::cancel_source stop;
  const exec::executor::deadline limit(net.loop(), stop, net.loop().now() + 2_ms);
  const bool kept = co_await other.fill(none, "old", 1_min, stop.token());
  co_return kept ? "a server that stands still kept something" : "";
}
template <class Network>
task<std::string> late(Network& net, memcached::cache& at, std::string_view address, pid_t server,
                       int count) {
  int confirmed = 0;
  for (int i = 0; i < count; ++i) {
    const std::string key = "late" + std::to_string(i);
    const std::string wrong = co_await leave_fill(net, address, key, server);
    if (!wrong.empty())
      co_return wrong;
    // The removal is on its way on another connection now, and the server's threads see to both.
    removal is = removal::unsure;
    co_await vtr::when_all(remove_into(at, key, is), go_on_soon(net.loop(), server));
    confirmed += is == removal::gone ? 1 : 0;
    (void)co_await net.loop().sleep_for(1_ms);
    const auto got = co_await at.get(key);
    if (got && is == removal::gone)
      co_return "an old value came back in round " + std::to_string(i);
  }
  co_return confirmed > count * 9 / 10 ? "good" : std::to_string(confirmed) + " were confirmed";
}

task<void> one_of_many(memcached::cache& at, std::size_t which, std::size_t& good) {
  const std::string key = "caller" + std::to_string(which);
  for (std::size_t turn = 0; turn < 20; ++turn) {
    const std::string value = pattern((which * 37 + turn * 101) % 3000, which + turn);
    const bool kept = co_await puts(at, key, value, 1_min);
    const auto got = co_await at.get(key);
    if (kept && got && got.text() == value)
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
    if (co_await puts(at, "fill" + std::to_string(i), value, until_evicted))
      continue;
    co_return at.stats().refused == before + 1 ? "good" : "it failed otherwise";
  }
  co_return "it took them all";
}

template <class Network>
task<std::string> answer(Network& net, memcached::cache& at, std::string_view address,
                         std::string_view line) {
  std::istringstream words{std::string(line)};
  std::string what, key, value;
  words >> what >> key >> value;
  if (what == "values")
    co_return co_await values(at, net.loop());
  if (what == "places")
    co_return co_await places(at);
  if (what == "late")
    co_return co_await late(net, at, address, std::stoi(key), std::stoi(value));
  if (what == "crowd")
    co_return co_await crowd(at);
  if (what == "hurry")
    co_return co_await hurry(at, net.loop());
  if (what == "fill")
    co_return co_await fill(at);
  if (what == "trouble") {
    while (at.stats().connected)
      (void)co_await net.loop().sleep_for(10_ms);
    co_return memcached::describe(at.stats().last_trouble);
  }
  if (what == "again") {
    const auto stats = at.stats();
    co_return stats.connected&& stats.opened == 3 ? "good" : "it was opened again";
  }
  if (what == "large")
    value.assign(static_cast<std::size_t>(std::stoul(value)), 'v');
  while (true) {
    if (what == "get" || what == "until") {
      const auto got = co_await at.get(key);
      if (got || what == "get")
        co_return got ? std::string(got.text()) : "none";
    } else {
      const bool kept = co_await puts(at, key, value, 1_min);
      if (kept || what != "until-put")
        co_return kept ? "yes" : "no";
    }
    (void)co_await net.loop().sleep_for(10_ms);
  }
}

template <class Network>
task<void> talk(Network& net, std::string_view address) {
  // More time than a program gives it: a busy machine is not what is tried here.
  memcached::cache at(net, {.address = address, .within = 1_s});
  while (true) {
    const auto line = co_await next_line(net.loop());
    if (!line)
      co_return;
    const std::string says = co_await answer(net, at, address, *line);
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

// How fast the questions of many lookups leave (detail/pace.hpp): by itself, against a plain model
// of the rule, and as a resolver over shared ports uses it.
#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <format>
#include <optional>
#include <span>
#include <string>
#include <utility>
#include <vector>
#include <vtr/dns/detail/pace.hpp>
#include <vtr/dns/detail/shared_ports.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/io/timer.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>
#include <vtr/sim/devices.hpp>
#include <vtr/sim/search.hpp>
#include <vtr/sim/test_bench.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::time;
using dns::detail::usual_pace;

namespace {
constexpr auto burst = static_cast<std::size_t>(usual_pace::burst);

// When the next question may leave after those that left at `before`: any 64 + k of them take k
// gaps at least. Looks at each of them anew, where the line keeps one number.
instant allowed_after(std::span<const instant> before) {
  instant at = instant::min();
  for (std::size_t k = 1; burst - 1 + k <= before.size(); ++k)
    at = std::max(at, before[before.size() - (burst - 1) - k] +
                          usual_pace::gap * static_cast<std::int64_t>(k));
  return at;
}

// A coroutine that its owner may destroy while it waits.
struct dropped {
  struct promise_type : vtr::async_frame {
    dropped get_return_object() {
      return dropped{std::coroutine_handle<promise_type>::from_promise(*this)};
    }
    static std::suspend_never initial_suspend() noexcept { return {}; }
    static std::suspend_always final_suspend() noexcept { return {}; }
    static void return_void() noexcept {}
    static void unhandled_exception() { throw; }
  };
  explicit dropped(std::coroutine_handle<promise_type> made) : handle(made) {}
  dropped(const dropped&) = delete;
  dropped& operator=(const dropped&) = delete;
  ~dropped() { handle.destroy(); }
  std::coroutine_handle<promise_type> handle;
};
using usual_line = dns::detail::pace<usual_pace>;
dropped stand_in(usual_line& line, exec::executor& loop, std::optional<instant>& left,
                 io::cancel_token stop) {
  usual_line::turn turn(line);
  while (!turn.may_leave(loop.now())) {
    io::linked_cancel_source src(stop);
    const usual_line::turn::waiting here(turn, src.source());
    co_await io::pause_until(loop, turn.wait_until(), src.token());
    if (stop.requested())
      co_return;
  }
  left = loop.now();
}
struct one_question {
  duration comes;
  std::optional<duration> gives_up; // after that; at a nanosecond at which none may leave
  bool is_dropped;                  // it gives up without a word
};
task<void> ask_one(usual_line& line, exec::executor& loop, const one_question& plan,
                   std::size_t which, std::vector<std::size_t>& in_line,
                   std::optional<instant>& left) {
  (void)co_await loop.sleep_for(plan.comes);
  in_line.push_back(which);
  io::cancel_source stop;
  const dropped asking = stand_in(line, loop, left, stop.token());
  (void)co_await loop.sleep_for(plan.gives_up.value_or(seconds(5)));
  if (!plan.is_dropped)
    stop.request_cancel();
  (void)co_await loop.sleep_for(plan.is_dropped ? duration{} : milliseconds(1));
}

struct tally {
  std::size_t waited = 0, gave_up = 0;
};
task<void> compare(sim::test_bench& bench, usual_line& line, tally& seen) {
  auto& loop = bench.loop;
  auto& dice = bench.dice();
  std::vector<one_question> plans(40 + dice.below(300));
  const duration within = milliseconds(1 + static_cast<std::int64_t>(dice.below(200)));
  for (one_question& each : plans) {
    // On whole microseconds, so that questions meet the moments at which one may leave.
    each.comes = dice.chance(0.4) ? duration{} : microseconds(bench.between({}, within).count_us());
    if (dice.chance(0.3))
      each.gives_up = microseconds(bench.between({}, milliseconds(60)).count_us()) + nanoseconds(1);
    each.is_dropped = dice.chance(0.5);
  }
  const instant start = loop.now();
  std::vector<std::optional<instant>> left(plans.size());
  std::vector<std::size_t> in_line; // in the order that they came: equal times have none
  for (std::size_t i = 0; i < plans.size(); ++i)
    loop.spawn(ask_one(line, loop, plans[i], i, in_line, left[i]));
  (void)co_await loop.sleep_for(within + seconds(6));

  bench.must(in_line.size() == plans.size(), "every question came");
  std::vector<instant> gone;
  for (const std::size_t i : in_line) {
    const instant came = start + plans[i].comes;
    const instant may = std::max(came, allowed_after(gone));
    if (plans[i].gives_up && came + *plans[i].gives_up < may) {
      bench.must(!left[i], "question {} gave up before its turn", i);
      ++seen.gave_up;
      continue;
    }
    bench.must(left[i] == may, "question {} leaves {} after it came, as soon as it may", i,
               may - came);
    seen.waited += may > came ? 1 : 0;
    gone.push_back(may);
  }
}

struct plain_sockets {
  using socket_type = sim::legacy::datagram_socket;
  io::result<socket_type> open() const { return socket_type::bind(*network, {host, 0}); }
  sim::datagram_network* network;
  io::ipv4_address host;
};
using ports = dns::detail::shared_ports<plain_sockets, exec::executor>;
using resolver = dns::resolver<ports, exec::executor, 0>;
constexpr io::ipv4_endpoint server{io::ipv4_address::from_octets(10, 0, 1, 1), 53};

// A resolver, and a name server that answers nothing and notes when each query comes.
struct silent_world {
  silent_world() { bench.network().config().latency = milliseconds(1); }
  void run(task<void> work) {
    bench.start("server", note_queries(*this));
    names.set_servers(std::span(&server, 1));
    bench.run(std::move(work));
  }
  static task<void> note_queries(silent_world& in) {
    auto socket = sim::legacy::datagram_socket::bind(in.bench.network(), server);
    REQUIRE(socket);
    while (!in.bench.closing().requested()) {
      const auto got = co_await socket->receive_from(in.buffers.try_acquire(), in.bench.closing());
      if (got.status)
        in.came.push_back(in.bench.loop.now() - milliseconds(1));
    }
  }
  paged_buffer_pool<> buffers{2048};
  std::vector<instant> came; // when each query left
  sim::test_bench bench;
  ports places{plain_sockets{&bench.network(), io::ipv4_address::from_octets(10, 0, 0, 1)},
               bench.loop, 12};
  resolver names{places, bench.loop, buffers, {.seed = {1, 2}}};
};
struct ended {
  dns::status code{};
  duration took{};
};
task<void> look(silent_world& in, std::string name, duration limit, ended& out) {
  const instant from = in.bench.loop.now();
  const auto found = co_await in.names.resolve(name, dns::family::ipv4, limit);
  out = {found.code, in.bench.loop.now() - from};
}
task<void> look_up_many(silent_world& in, std::size_t count, duration limit,
                        std::vector<ended>& out) {
  out.resize(count);
  for (std::size_t i = 0; i < count; ++i)
    in.bench.loop.spawn(look(in, std::format("name{}.test", i), limit, out[i]));
  (void)co_await in.bench.loop.sleep_for(limit + seconds(1));
}
} // namespace

TEST_CASE(
    "dns pace: each question leaves as soon as the rule lets it, in the order that they came, "
    "and one that gives up holds up nobody") {
  tally seen;
  CHECK(sim::search(300, [&seen](sim::test_bench& bench) {
    usual_line line;
    bench.run(compare(bench, line, seen));
  }));
  CHECK(seen.waited > 1000);
  CHECK(seen.gave_up > 1000);
}

TEST_CASE("dns pace: with a server that says nothing, the second and third askings of many lookups "
          "are spread as the first are") {
  silent_world in;
  std::vector<ended> out;
  in.run(look_up_many(in, 500, seconds(60), out));
  REQUIRE(in.came.size() >= 1000u); // each asked twice at least
  for (std::size_t i = 0; i < in.came.size(); ++i)
    CHECK(in.came[i] >= allowed_after(std::span(in.came).first(i)));
  CHECK(in.came[499] - in.came[0] == usual_pace::gap * (500 - 64));
}

TEST_CASE("dns pace: sixty names each minute never wait") {
  silent_world in;
  std::vector<instant> asked;
  in.run([](silent_world& on, std::vector<instant>& when) -> task<void> {
    for (int minute = 0; minute < 5; ++minute) {
      when.push_back(on.bench.loop.now());
      std::vector<ended> out;
      co_await look_up_many(on, 60, seconds(1), out); // one asking each
      (void)co_await on.bench.loop.sleep_for(seconds(58));
    }
  }(in, asked));
  REQUIRE(in.came.size() == 300u);
  for (std::size_t i = 0; i < in.came.size(); ++i)
    CHECK(in.came[i] == asked[i / 60]);
}

TEST_CASE("dns pace: the wait counts in a lookup's time, and one that ends in it sends nothing") {
  silent_world in;
  std::vector<ended> out;
  in.run(look_up_many(in, 1000, milliseconds(100), out));
  for (const ended& each : out) {
    CHECK(each.code == dns::status::timed_out);
    CHECK(each.took == milliseconds(100));
  }
  CHECK(in.came.size() >= 64u + 199);
  CHECK(in.came.size() <= 64u + 200);
}

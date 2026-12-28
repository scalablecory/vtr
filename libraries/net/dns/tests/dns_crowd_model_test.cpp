// Minutes of a machine_resolver's life at random: names that many want, programs that ask again in
// the moment in which they gave up, servers of every speed, and few sockets. What a lookup may be
// told follows from what its name's servers do; the model below knows that and no more of the code.
#include "crowd.hpp"

#include <vtr/sim/search.hpp>

using namespace crowds;

namespace {
// What the servers do with a name, always the same.
struct fate {
  enum class kind : std::uint8_t { answered, denied, silent } what;
  duration delay; // of an answer
};
struct plan {
  std::string name;
  duration begins, limit; // it gives up after that
  bool again;             // and asks once more in the same moment, until it is told something
};
struct outcome {
  std::string name;
  std::optional<status> code;
  io::ipv4_address found;
  instant began, ended;
  duration limit;
};
struct tally {
  std::array<unsigned, 10> codes{};
  unsigned joined = 0, again = 0;
};

io::ipv4_address address_of(std::string_view label) {
  std::uint32_t sum = 17;
  for (const char c : label)
    sum = sum * 31 + static_cast<unsigned char>(c);
  return io::ipv4_address{0x0a000000u | (sum & 0xffffffu)};
}

task<void> ask(crowd& in, plan what, std::vector<outcome>& out) {
  (void)co_await in.bench.loop.sleep_for(what.begins);
  for (int i = 0; i < 40; ++i) {
    const instant began = in.bench.loop.now();
    const auto got = co_await in.names.resolve(what.name, dns::family::ipv4, what.limit);
    out.push_back({what.name.substr(0, what.name.find('.')), got.code, got.v4(0), began,
                   in.bench.loop.now(), what.limit});
    if (!what.again || got.code != status::timed_out)
      break;
  }
}

constexpr duration on_the_way = milliseconds(2); // to the server and back
constexpr duration dead = seconds(10);           // until a lone silent server is given up

void judge(sim::test_bench& bench, const std::map<std::string, fate>& fates,
           const std::vector<outcome>& ends, std::size_t lookups, duration longest_limit,
           tally& seen) {
  // All questions, each asked three times, could stand in the pace's line at once.
  const duration in_line = microseconds(500) * static_cast<std::int64_t>(lookups) * 3;
  for (const outcome& each : ends) {
    const fate& of = fates.at(each.name);
    const duration took = each.ended - each.began;
    ++seen.codes[static_cast<std::size_t>(*each.code)];
    bench.must(took <= each.limit, "{} ends in its time: {} of {}", each.name, took, each.limit);
    switch (*each.code) {
    case status::ok:
      bench.must(of.what == fate::kind::answered, "{} has an address", each.name);
      bench.must(each.found == address_of(each.name), "{} has its own address", each.name);
      break;
    case status::no_such_name:
      bench.must(of.what == fate::kind::denied, "{} does not exist", each.name);
      break;
    case status::timed_out: {
      // Whoever asked before it goes within the longest limit of all; then it asks itself, perhaps
      // after the second in which a failure is remembered.
      const duration patience = longest_limit + seconds(1) + of.delay + on_the_way + in_line;
      const bool own_time = took == each.limit;
      // A server that has been given up before is remembered for more than a second, and then
      // every lookup is told at once.
      const auto was_before = [&each](const outcome& other) {
        return other.name == each.name && other.ended - other.began < other.limit &&
               other.ended + dead <= each.ended;
      };
      if (of.what == fate::kind::silent)
        bench.must(own_time || took + seconds(1) >= dead ||
                       took == duration{} || // the failure was remembered
                       std::ranges::any_of(ends, was_before),
                   "{} is told of a silent server after {}", each.name, took);
      else
        bench.must(own_time && each.limit < patience, "{} is answered in {}, but ended after {}",
                   each.name, patience, took);
      break;
    }
    default:
      bench.must(false, "{}: {}", each.name, dns::describe(*each.code));
    }
  }
}

void live(sim::test_bench& bench, std::size_t ports, tally& seen) {
  auto& dice = bench.dice();
  crowd in(ports, &bench);
  in.sockets.limit = 16;
  std::map<std::string, fate> fates;
  std::vector<plan> plans;
  const duration limits[] = {milliseconds(300), seconds(1), milliseconds(1500), seconds(5),
                             seconds(60)};
  duration longest{};
  const int groups = 40 + static_cast<int>(dice.below(60));
  for (int i = 0; i < groups; ++i) {
    const std::string label = std::format("n{}", i);
    const auto kind = dice.below(10);
    fates[label] = {kind < 6   ? fate::kind::answered
                    : kind < 7 ? fate::kind::denied
                               : fate::kind::silent,
                    // On a grid that the limits are on too. Under the first wait of 2 s, or the
                    // question would be asked again, which other tests have.
                    milliseconds(100) * static_cast<std::int64_t>(dice.below(19)) - on_the_way +
                        (dice.chance(0.5) ? on_the_way : milliseconds(102))};
    const duration begins = milliseconds(100) * static_cast<std::int64_t>(dice.below(1200));
    const int wanted = dice.chance(0.5) ? 1 : 2 + static_cast<int>(dice.below(8));
    for (int k = 0; k < wanted; ++k) {
      const duration limit = limits[dice.below(std::size(limits))];
      const bool again = dice.chance(0.4);
      longest = std::max(longest, limit);
      plans.push_back({label + ".test",
                       begins + milliseconds(100) * static_cast<std::int64_t>(dice.below(20)),
                       limit, again});
      seen.joined += k != 0;
      seen.again += again;
    }
  }
  in.react = [&fates](const seen_query& query) {
    const fate& of = fates.at(query.name);
    reaction how;
    how.delay = of.delay;
    if (of.what == fate::kind::silent)
      how.script.mode = dns::testing::server_script::reply::silent;
    else if (of.what == fate::kind::answered)
      how.script.any_other = address_of(query.name);
    return how;
  };
  std::vector<outcome> ends;
  in.run([](crowd& on, const std::vector<plan>& all, std::vector<outcome>& out) -> task<void> {
    for (const plan& each : all)
      on.bench.loop.spawn(ask(on, each, out));
    (void)co_await on.bench.loop.sleep_for(seconds(400));
  }(in, plans, ends));

  bench.must(ends.size() >= plans.size(), "every lookup ends: {} of {}", ends.size(), plans.size());
  bench.must(in.sockets.most_open <= ports, "{} of {} ports were open", in.sockets.most_open,
             ports);
  bench.must(!in.sockets.two_readers, "one lookup at a time reads a port");
  bench.must(in.sockets.open_now == 0, "every port is closed");
  const duration oldest = ports == 12 ? milliseconds(2100) : milliseconds(3440);
  bench.must(in.oldest_port_joined() < oldest, "a port took a question after {}",
             in.oldest_port_joined());
  judge(bench, fates, ends, plans.size(), longest, seen);
}
} // namespace

TEST_CASE("dns crowd: in minutes of slow servers, names that many want and programs without "
          "patience, each lookup is told what its servers say, in time") {
  tally seen;
  const auto run = [&seen](sim::test_bench& bench, std::size_t ports) { live(bench, ports, seen); };
  CHECK(sim::search(60, run, 12uz));
  CHECK(sim::search(60, run, 4uz));
  for (const status code : {status::ok, status::no_such_name, status::timed_out})
    CHECK(seen.codes[static_cast<std::size_t>(code)] > 500);
  CHECK(seen.joined > 1000);
  CHECK(seen.again > 1000);
}

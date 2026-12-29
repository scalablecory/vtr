// The histogram against a sorted list of the same times, the schedule against its rate, the end of
// a warm-up, and the reader of answers at every cut.
#include "../answers.hpp"
#include "../arrivals.hpp"
#include "../histogram.hpp"
#include "../schedule.hpp"
#include "../warm_up.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/random/generator.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

// Times of all sizes: each from one of the powers of two up to 2^37 ns, which is 137 s.
std::vector<time::duration> many_times(std::uint64_t seed, std::size_t count) {
  random::generator dice({seed, 1});
  std::vector<time::duration> out;
  for (std::size_t i = 0; i < count; ++i) {
    const std::uint32_t bits = dice.below(38);
    out.push_back({static_cast<std::int64_t>(dice.next() >> (63 - bits)) / 2});
  }
  return out;
}

constexpr std::array<std::uint32_t, 8> places = {0, 1, 100, 500, 900, 990, 999, 1000};

} // namespace

TEST_CASE("load: the histogram's percentiles are those of the sorted times, within 1 %") {
  for (const std::size_t count : {1u, 2u, 3u, 10u, 99u, 100u, 101u, 999u, 1000u, 1001u, 20000u}) {
    auto times = many_times(count, count);
    load::histogram seen;
    for (const auto each : times)
      seen.add(each);
    std::sort(times.begin(), times.end());
    CHECK_EQ(seen.count(), count);
    CHECK_EQ(seen.most().time.ns, times.back().ns);
    for (const std::uint32_t place : places) {
      // The definition: the smallest time that at least so many of 1,000 do not exceed.
      std::size_t at = 0;
      while ((at + 1) * 1000 < static_cast<std::size_t>(place) * count)
        ++at;
      const auto told = seen.within(place);
      if (times[at] > load::histogram::longest) {
        CHECK(told.at_least);
        continue;
      }
      CHECK(!told.at_least);
      CHECK(told.time >= times[at]);
      CHECK(static_cast<double>(told.time.ns - times[at].ns) <=
            static_cast<double>(times[at].ns) * 0.0079);
    }
  }
}

// The warm-up of a server that answers so many in each second, each in so many microseconds.
template <class Server>
load::warmth warmed(std::uint32_t least, Server server) {
  load::warm_up judge(least);
  for (std::uint32_t second = 0; !judge.over(); ++second) {
    const auto [answers, us] = server(second);
    judge.second(answers, static_cast<std::int64_t>(answers) * us * 1000);
    REQUIRE(second < 1000);
  }
  return judge.so_far();
}
struct one_second {
  std::uint64_t answers;
  std::int64_t us;
};

TEST_CASE("load: a warm-up lasts for its least time, and until the seconds agree") {
  const auto even = [](std::uint32_t) { return one_second{1000, 500}; };
  CHECK_EQ(warmed(15, even).seconds, 15u);
  CHECK(warmed(15, even).steady);
  CHECK_EQ(warmed(1, even).seconds, 2u); // one second to compare with
  // Faster from second 13 on: at 15 the last five are not like the five before.
  const auto late = [](std::uint32_t now) { return one_second{1000, now < 13 ? 500 : 100}; };
  const load::warmth then = warmed(15, late);
  CHECK(then.steady);
  CHECK(then.seconds >= 22u);
  CHECK(then.seconds <= 23u);
  // The times are the same, and only the answers become more.
  const auto more = [](std::uint32_t now) { return one_second{now < 13 ? 1000u : 5000u, 500}; };
  CHECK_EQ(warmed(15, more).seconds, then.seconds);
}

TEST_CASE("load: a warm-up of a server that never settles ends, and says so") {
  const auto slower = [](std::uint32_t now) { return one_second{1000, 100 + 50 * now}; };
  CHECK_EQ(warmed(15, slower).seconds, 60u);
  CHECK(!warmed(15, slower).steady);
  CHECK_EQ(warmed(1, slower).seconds, 8u);
  // Nothing answers: there is nothing to wait for.
  const auto silent = [](std::uint32_t) { return one_second{0, 0}; };
  CHECK_EQ(warmed(15, silent).seconds, 15u);
}

TEST_CASE("load: a run settles for 2 s, or for twice what an answer took in the warm-up") {
  const auto takes = [](std::int64_t us) {
    return warmed(15, [us](std::uint32_t) { return one_second{1000, us}; });
  };
  CHECK_EQ(load::settles(takes(500), 15), 2u);
  CHECK_EQ(load::settles(takes(3'000'000), 15), 7u);
  CHECK_EQ(load::settles(takes(30'000'000), 15), 15u);
  CHECK_EQ(load::settles({}, 0), 0u); // no warm-up at all
}

TEST_CASE("load: seconds that differ by chance do not hold up a warm-up") {
  // A few answers a second, as with a low --rate: 80 to 120, and the times just as uneven.
  int unsettled = 0;
  for (std::uint64_t seed = 1; seed <= 300; ++seed) {
    random::generator dice({seed, 2});
    const auto uneven = [&](std::uint32_t) {
      return one_second{80 + dice.below(41), 400 + dice.below(201)};
    };
    const load::warmth got = warmed(15, uneven);
    unsettled += got.steady && got.seconds <= 25 ? 0 : 1;
  }
  CHECK(unsettled <= 15);
}

TEST_CASE("load: each step of the histogram ends where the next begins, up to 100 s") {
  const std::size_t last = load::detail::step_of(load::histogram::longest);
  for (std::size_t step = 0; step <= last; ++step) {
    const auto end = load::detail::end_of(step);
    CHECK_EQ(load::detail::step_of(end), step);
    CHECK_EQ(load::detail::step_of(end + 1_ns), step + 1);
  }
}

TEST_CASE("load: the steps of a histogram are told in order, with all that they hold") {
  load::histogram seen;
  CHECK(!seen.unfinished_from());
  for (const std::int64_t ns : {5, 5, 700, 1'000'000})
    seen.add(time::nanoseconds(ns));
  std::vector<std::pair<std::int64_t, std::uint64_t>> told;
  const auto take = [&](time::duration up_to, std::uint64_t count) {
    told.emplace_back(up_to.ns, count);
  };
  seen.each_step(take);
  // 700 is in a step of 4 ns, and a million in one of 4,096.
  CHECK(told == decltype(told){{5, 2}, {703, 1}, {1'003'519, 1}});
  CHECK(!seen.unfinished_from());
  seen.add_unfinished(time::nanoseconds(701));
  CHECK_EQ(seen.unfinished_from()->ns, 703);
}

TEST_CASE("load: two histograms add up to the one of all times") {
  const auto times = many_times(7, 5000);
  load::histogram all;
  load::histogram odd;
  load::histogram even;
  for (std::size_t i = 0; i < times.size(); ++i) {
    all.add(times[i]);
    (i % 2 == 0 ? even : odd).add(times[i]);
  }
  odd.add_unfinished(3_s);
  all.add_unfinished(3_s);
  even.add(odd);
  CHECK_EQ(even.count(), all.count());
  CHECK_EQ(even.most().time.ns, all.most().time.ns);
  for (const std::uint32_t place : places) {
    CHECK_EQ(even.within(place).time.ns, all.within(place).time.ns);
    CHECK_EQ(even.within(place).at_least, all.within(place).at_least);
  }
}

TEST_CASE("load: a wait that had not ended makes the percentiles from it on a least time") {
  load::histogram seen;
  for (int i = 0; i < 98; ++i)
    seen.add(1_ms);
  seen.add_unfinished(500_ms);
  seen.add_unfinished(2_s);
  CHECK(!seen.within(980).at_least);
  CHECK(seen.within(990).at_least);
  CHECK(seen.within(990).time >= 500_ms);
  CHECK(seen.within(990).time < 505_ms);
  CHECK_EQ(seen.most().time.ns, (2_s).ns);
  CHECK(seen.most().at_least);
  // One that took longer than the histogram knows is such a one, and its time is in most().
  load::histogram slow;
  slow.add(200_s);
  CHECK(slow.within(500).at_least);
  CHECK_EQ(slow.most().time.ns, (200_s).ns);
  CHECK_EQ(load::histogram().within(500).time.ns, 0);
}

TEST_CASE("load: a schedule has the rate that it was given, with gaps as people make them") {
  for (const double rate : {10.0, 12'345.0, 700'000'000.0}) {
    load::schedule due(rate, {}, 5);
    constexpr int draws = 200'000;
    const double mean = 1e9 / rate;
    time::instant last{};
    double squares = 0;
    int shorter = 0;
    for (int i = 0; i < draws; ++i) {
      CHECK(due.next() >= last);
      const time::instant next = due.next();
      CHECK_EQ(due.take().ns, next.ns);
      const double gap = static_cast<double>((next - last).ns);
      squares += (gap - mean) * (gap - mean);
      shorter += gap < mean ? 1 : 0;
      last = next;
    }
    CHECK(std::abs(static_cast<double>(last.ns) / draws / mean - 1) < 0.01);
    if (rate < 1e6) { // above, whole nanoseconds are too coarse for these
      // An exponential's deviation is its mean, and 63 % of its gaps are shorter than that.
      CHECK(std::abs(std::sqrt(squares / draws) / mean - 1) < 0.02);
      CHECK(std::abs(static_cast<double>(shorter) / draws - 0.632) < 0.01);
    }
  }
}

TEST_CASE("load: the same seed gives the same moments, and another seed others") {
  load::schedule one(1000, {77}, 5);
  load::schedule same(1000, {77}, 5);
  load::schedule other(1000, {77}, 6);
  int alike = 0;
  for (int i = 0; i < 1000; ++i) {
    const auto at = one.take();
    CHECK_EQ(same.take().ns, at.ns);
    alike += other.take().ns == at.ns ? 1 : 0;
  }
  CHECK(alike < 3);
}

TEST_CASE("load: a due request goes to the thread with the freest connection, and to one alone") {
  using kind = load::arrivals::turn::kind;
  const time::instant start{1'000'000};
  const time::instant end = start + 1_s;
  load::arrivals due(1000, 5, 2);
  load::schedule same(1000, start, 5);
  due.begin(start, end);
  due.begin(start, end); // each thread says it

  // An idle connection takes the next before its time.
  due.best_place(0, 0);
  due.best_place(1, 1);
  const auto first = due.next(0, start);
  CHECK(first.what == kind::take);
  CHECK_EQ(first.when.ns, same.take().ns);
  // One with a request under way does not.
  const time::instant second = same.take();
  const auto early = due.next(1, second - 1_us);
  CHECK(early.what == kind::wait);
  CHECK_EQ(early.when.ns, second.ns);
  // At its time it leaves the request to the idle one for a moment, and takes it when nobody has
  // a better place.
  const auto left = due.next(1, second);
  CHECK(left.what == kind::wait);
  CHECK_EQ(left.when.ns, (second + load::arrivals::courtesy).ns);
  due.best_place(0, load::arrivals::full);
  const auto taken = due.next(1, second);
  CHECK(taken.what == kind::take);
  CHECK_EQ(taken.when.ns, second.ns);

  // Those that nobody took are there once, up to the end.
  std::size_t rest = 0;
  while (const auto at = due.left_over()) {
    CHECK_EQ(at->ns, same.take().ns);
    CHECK(*at < end);
    ++rest;
  }
  CHECK(rest > 800);
  CHECK(same.next() >= end);
  CHECK(due.over());
  CHECK(due.next(1, end).what == kind::over);
}

TEST_CASE("load: the answers are the same wherever the bytes are cut") {
  const load::right_answer right{.status = 200, .content = "hello"};
  const std::string_view stream =
      "HTTP/1.1 200 OK\r\nContent-Length: 5\r\n\r\nhello"
      "HTTP/1.1 100 Continue\r\n\r\n"
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n1\r\nh\r\n4\r\nello\r\n0\r\n\r\n"
      "HTTP/1.1 204 None\r\n\r\n"
      "HTTP/1.1 200 OK\r\nContent-Length: 0\r\n\r\n"
      "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n6\r\nhelloo\r\n0\r\n\r\n"
      "HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhelpo";
  const std::vector<load::verdict> wanted = {
      load::verdict::right,         load::verdict::right,         load::verdict::wrong_status,
      load::verdict::wrong_content, load::verdict::wrong_content, load::verdict::changed};
  for (std::size_t first = 0; first <= stream.size(); ++first)
    for (std::size_t second = first; second <= stream.size(); second += 7) {
      load::answer_reader reader(right);
      std::vector<load::verdict> told;
      std::string left;
      for (const std::string_view piece :
           {stream.substr(0, first), stream.substr(first, second - first), stream.substr(second)}) {
        left += piece;
        // Of exactly this size, so that a read past its end is seen.
        const auto bytes = std::make_unique<char[]>(left.size());
        std::copy(left.begin(), left.end(), bytes.get());
        const std::size_t used = reader.feed({bytes.get(), left.size()},
                                             [&](load::verdict what) { told.push_back(what); });
        left.erase(0, used);
      }
      CHECK(told == wanted);
      CHECK(left.empty());
      CHECK(!reader.broken());
      CHECK(!reader.in_content());
      CHECK(reader.said_close());
    }
}

// What a machine without an operating system says of its cores, read as a server's times.
#include "../machine_times.hpp"

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

namespace {

std::string answer(std::string_view busy_ns, std::string_view more = "") {
  return R"({"postgres":{"open":1,"behind":0,"waited":0,"waited_ns":0},)"
         R"("memcached":{"open":1,"behind":null,"waited":0,"waited_ns":0},"busy_ns":)" +
         std::string(busy_ns) + std::string(more) + "}";
}

// Two cores, of which each number is `more` higher.
std::optional<load::server_times> two_cores(std::uint64_t more, std::int64_t at_ns) {
  const auto core = [more](std::uint64_t from) {
    std::string out;
    for (const std::string_view name :
         {"connections", "passes", "sleeps", "interrupts", "frames_received", "frames_sent"})
      out +=
          (out.empty() ? "{\"" : ",\"") + std::string(name) + "\":" + std::to_string(from++ * more);
    return out + "}";
  };
  const std::string time = std::to_string(at_ns);
  return load::read_machine_times(
      answer("[[1," + time + "],[2," + time + "]]",
             ",\"machine\":{\"frames_between_cores\":" + std::to_string(50 * more) +
                 ",\"cores\":[" + core(10) + "," + core(20) + "]}"));
}

} // namespace

TEST_CASE("load: a machine's cores are the threads of one process, by the machine's clock") {
  const auto times = load::read_machine_times(answer("[[7,1000],[900,1000],[0,1000]]"));
  REQUIRE(times.has_value());
  CHECK_EQ(times->at_ns, 1000);
  CHECK_EQ(times->threads.size(), 3u);
  CHECK_EQ(times->threads.at(1).computed.ns, 900);
  REQUIRE(times->processes.size() == 1);
  CHECK_EQ(times->processes.begin()->second.computed.ns, 907);
}

TEST_CASE("load: what says nothing of cores, or what cannot be, is no machine's answer") {
  for (const std::string_view wrong :
       {"[]", "[[1]]", "[[1,2,3]]", "[1,2]", "[[-1,5]]", "[[6,5]]", "[[1,5],[1,6]]", "null"})
    CHECK(!load::read_machine_times(answer(wrong)));
  CHECK(!load::read_machine_times(""));
  CHECK(!load::read_machine_times("Not Found"));
  CHECK(!load::read_machine_times("{}"));
  CHECK(load::read_machine_times(answer("[[5,5]]")).has_value());
}

TEST_CASE("load: what a machine did between two looks, with its connections at the second") {
  const auto before = two_cores(1, 1'000'000'000);
  const auto after = two_cores(4, 1'500'000'000);
  REQUIRE(before && after);
  const load::server_work work = load::work_between(*before, *after);
  CHECK_EQ(work.seconds, 0.5);
  REQUIRE(work.machine.has_value());
  CHECK_EQ(work.machine->frames_between_cores, 150u);
  REQUIRE(work.machine->cores.size() == 2);
  const load::core_work& last = work.machine->cores[1];
  CHECK_EQ(last.connections, 80u);
  CHECK_EQ(last.passes, 63u);
  CHECK_EQ(last.sleeps, 66u);
  CHECK_EQ(last.interrupts, 69u);
  CHECK_EQ(last.frames_received, 72u);
  CHECK_EQ(last.frames_sent, 75u);
  CHECK_EQ(work.machine->cores[0].passes, 33u);
}

TEST_CASE("load: a machine that began anew, or says nothing of it, did nothing that is told") {
  const auto before = two_cores(4, 1'000);
  const auto after = two_cores(1, 2'000);
  const auto silent = load::read_machine_times(answer("[[1,3000],[2,3000]]"));
  REQUIRE(before && after && silent);
  CHECK(!load::work_between(*before, *after).machine);
  CHECK(!load::work_between(*before, *silent).machine);
  CHECK(!load::work_between(*silent, *after).machine);
  auto one = *after;
  one.machine->cores.pop_back(); // another machine
  CHECK(!load::work_between(one, *before).machine);
  // One that speaks of other cores than it has is not believed at all.
  CHECK(!load::read_machine_times(
      answer("[[1,3000]]", ",\"machine\":{\"frames_between_cores\":0,\"cores\":[]}")));
}

TEST_CASE("load: a machine's two answers tell of a run when enough of it lies between them") {
  using vtr::time::milliseconds;
  const auto tell = [](std::int64_t first_came, std::int64_t last_asked, std::int64_t last_came) {
    return load::in_the_run(milliseconds(1000), milliseconds(first_came), milliseconds(last_asked),
                            milliseconds(last_came));
  };
  CHECK(tell(1, 999, 1000));
  CHECK(tell(450, 550, 1000)); // a tenth of the run
  CHECK(!tell(451, 550, 1000));
  CHECK(!tell(1037, 1037, 1039)); // the first one was lost and asked for again
  CHECK(tell(0, 1000, 1050));     // late by a twentieth of the time between them
  CHECK(!tell(0, 1000, 1051));
  CHECK(tell(300, 700, 1020));
  CHECK(!tell(300, 700, 1021));
}

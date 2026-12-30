// What a machine without an operating system says of its cores, read as a server's times.
#include "../machine_times.hpp"

#include <string>
#include <string_view>
#include <vtr/testing/testing.hpp>

namespace {

std::string answer(std::string_view busy_ns) {
  return R"({"postgres":{"open":1,"behind":0,"waited":0,"waited_ns":0},)"
         R"("memcached":{"open":1,"behind":null,"waited":0,"waited_ns":0},"busy_ns":)" +
         std::string(busy_ns) + "}";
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

// What a plan is made of: sets that are gone through, joined and taken from each other; the
// groups that share a cache; and machines written down in a line.
#include <algorithm>
#include <iterator>
#include <ranges>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/topology/topology.hpp>

using namespace vtr::topology;

namespace {
cpu_set set_of(const char* list) { return *parse_cpu_list(list); }

std::vector<unsigned> listed(const cpu_set& cpus) {
  std::vector<unsigned> ids;
  for (const unsigned id : cpus)
    ids.push_back(id);
  return ids;
}

struct seen_group {
  cpu_set cpus;
  std::uint64_t size; // of its cache; 0: not known
  bool operator==(const seen_group&) const = default;
};
std::vector<seen_group> grouped(const machine& m, const cpu_set& workers, unsigned level) {
  std::vector<seen_group> seen;
  for (const cpu_group group : m.groups(workers, level)) {
    seen.push_back({group.cpus, group.cache ? group.cache->size : 0});
    if (seen.size() > max_cpus) // a range that does not end
      break;
  }
  return seen;
}

template <class M>
concept groupable = requires(M&& m, cpu_set workers) { std::forward<M>(m).groups(workers, 3); };
} // namespace

TEST_CASE("topology: a set is gone through in order, across its words") {
  CHECK(listed(set_of("0,63-64,127,255")) == std::vector<unsigned>({0, 63, 64, 127, 255}));
  CHECK(listed(cpu_set()).empty());
  CHECK_EQ(listed(set_of("0-255")).size(), 256u);

  static_assert(std::forward_iterator<cpu_set::iterator>);
  const cpu_set some = set_of("3,9,200");
  CHECK_EQ(std::ranges::distance(some), 3);
  CHECK_EQ(*std::ranges::max_element(some), 200u);
}

TEST_CASE("topology: a loop may change the set that it goes through") {
  cpu_set left = set_of("1-4");
  std::vector<unsigned> seen;
  for (const unsigned id : left) {
    left -= set_of("2-4");
    seen.push_back(id);
  }
  CHECK(seen == std::vector<unsigned>({1, 2, 3, 4}));
  CHECK(left == set_of("1"));
}

TEST_CASE("topology: sets are joined, cut and taken from each other") {
  const cpu_set a = set_of("0-3,100"), b = set_of("2-5,100,255");
  CHECK((a | b) == set_of("0-5,100,255"));
  CHECK((a & b) == set_of("2-3,100"));
  CHECK((a - b) == set_of("0-1"));
  CHECK((b - a) == set_of("4-5,255"));
  cpu_set c = a;
  c |= b;
  CHECK(c == (a | b));
  c &= a;
  CHECK(c == a);
  c -= b;
  CHECK(c == (a - b));
}

TEST_CASE("topology: uniform numbers the first thread of every core, then the second ones") {
  const machine m = machine::uniform({.packages = 2, .cores = 3, .threads = 2});
  CHECK_EQ(m.cpu_count, 12u);
  CHECK_EQ(m.node_count, 2u);
  CHECK_EQ(m.cpus_ignored, 0u);
  CHECK(!m.fallback);
  CHECK(m.smt_siblings(4) == set_of("4,10"));
  CHECK(m.node_cpus(0) == set_of("0-2,6-8"));
  CHECK(m.one_per_core(1) == set_of("3-5"));
  CHECK_EQ(m.find(5)->core, 2u);
  CHECK_EQ(m.find(5)->package, 1u);
  CHECK_EQ(machine::uniform({}).cpu_count, 1u);
  CHECK_EQ(machine::uniform({.packages = 0, .cores = 0, .threads = 0}).cpu_count, 1u);
}

TEST_CASE("topology: a uniform machine larger than the model is counted") {
  const machine m = machine::uniform({.packages = 2, .cores = 128, .threads = 2});
  CHECK_EQ(m.cpu_count, 256u);
  CHECK_EQ(m.cpus_ignored, 256u); // the second threads
  CHECK_EQ(m.node_count, 2u);
  const machine huge = machine::uniform({.packages = ~0u, .cores = ~0u, .threads = ~0u});
  CHECK_EQ(huge.cpu_count, 256u);
  CHECK_EQ(huge.cpus_ignored, 0xffffu);
  CHECK_EQ(huge.node_count, 1u);
  machine guess;
  single_node(guess, 65792 + 7); // 65536 more than fit, and some
  CHECK_EQ(guess.cpus_ignored, 0xffffu);
}

TEST_CASE("topology: add_cpu refuses a double and counts what does not fit") {
  machine m;
  CHECK(m.add_cpu({.id = 7, .core = 1, .package = 0, .node = 3}));
  CHECK_EQ(m.node_count, 4u);
  CHECK(!m.add_cpu({.id = 7, .core = 2}));
  CHECK_EQ(m.find(7)->core, 1u); // as it was
  CHECK_EQ(m.cpu_count, 1u);
  CHECK_EQ(m.cpus_ignored, 0u);
  CHECK(!m.add_cpu({.id = 256}));
  CHECK(!m.add_cpu({.id = 8, .node = 0xffff}));
  CHECK_EQ(m.cpus_ignored, 2u);
  CHECK(m.add_cpu({.id = 255, .node = 0xfffe}));
  CHECK_EQ(m.node_count, 0xffffu);
  CHECK_EQ(m.cpu_count, 2u);
}

TEST_CASE("topology: one cpu per core of the whole machine, and only allowed ones") {
  machine m = machine::uniform({.packages = 2, .cores = 4, .threads = 2});
  CHECK(m.one_per_core() == set_of("0-7"));
  m.allowed = set_of("1,2,9,12,13,40"); // 1 and 9 are one core; 40 is not there
  CHECK(m.one_per_core() == set_of("1,2,12,13"));
  CHECK(m.one_per_core() == (m.one_per_core(0) | m.one_per_core(1)));
}

TEST_CASE("topology: each worker is in one group, with the cache that it shares") {
  machine pc = machine::uniform({.packages = 1, .cores = 8, .threads = 2});
  REQUIRE(pc.add_cache({.level = 2, .size = 7, .shared = set_of("0-15")})); // another level
  REQUIRE(pc.add_cache({.level = 3, .type = cache_type::instruction, .shared = set_of("0-15")}));
  REQUIRE(pc.add_cache({.level = 3, .size = 32, .shared = set_of("0-3,8-11")}));
  REQUIRE(pc.add_cache({.level = 3, .size = 96, .shared = set_of("4-7,12-15")}));
  CHECK(grouped(pc, pc.one_per_core(), 3) ==
        std::vector<seen_group>({{set_of("0-3"), 32}, {set_of("4-7"), 96}}));
  // No group for a cache that no worker uses; a worker that the machine lacks is in none.
  CHECK(grouped(pc, set_of("5,13,99"), 3) == std::vector<seen_group>({{set_of("5,13"), 96}}));
  CHECK(grouped(pc, {}, 3).empty());

  const cpu_groups groups = pc.groups(set_of("5"), 3);
  const auto only = groups.begin();
  CHECK(only->cache == pc.cache_of(5, 3)); // the machine's own entry
}

TEST_CASE("topology: a worker that two caches claim is in the first one's group only") {
  machine m = machine::uniform({.cores = 4});
  REQUIRE(m.add_cache({.level = 3, .size = 10, .shared = set_of("0-2")}));
  REQUIRE(m.add_cache({.level = 3, .size = 20, .shared = set_of("2-3")}));
  CHECK(grouped(m, m.all(), 3) ==
        std::vector<seen_group>({{set_of("0-2"), 10}, {set_of("3"), 20}}));
}

TEST_CASE("topology: workers whose cache is not known come last, by memory node") {
  machine m = machine::uniform({.packages = 3, .cores = 4});
  CHECK(grouped(m, m.all(), 3) ==
        std::vector<seen_group>({{set_of("0-3"), 0}, {set_of("4-7"), 0}, {set_of("8-11"), 0}}));
  REQUIRE(m.add_cache({.level = 3, .size = 5, .shared = set_of("4-6")}));
  CHECK(grouped(m, set_of("1-9"), 3) ==
        std::vector<seen_group>(
            {{set_of("4-6"), 5}, {set_of("1-3"), 0}, {set_of("7"), 0}, {set_of("8-9"), 0}}));
  // A machine of which only the number is known is one group.
  single_node(m, 4);
  CHECK(grouped(m, m.all(), 3) == std::vector<seen_group>({{set_of("0-3"), 0}}));
  // A worker that is not there, below one that is, does not end the loop.
  machine late;
  REQUIRE(late.add_cpu({.id = 4}));
  CHECK(grouped(late, set_of("1,4"), 3) == std::vector<seen_group>({{set_of("4"), 0}}));
}

TEST_CASE("topology: the groups of a machine that is about to go do not compile") {
  CHECK(groupable<machine&>);
  CHECK(groupable<const machine&>);
  CHECK(!groupable<machine>);
}

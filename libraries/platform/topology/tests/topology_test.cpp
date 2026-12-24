#include <vtr/testing/testing.hpp>
#include <vtr/topology/topology.hpp>

using namespace vtr::topology;

namespace {
cpu_set ids(std::initializer_list<unsigned> l) {
  cpu_set s;
  for (unsigned i : l)
    s.add(i);
  return s;
}

// Two packages, one node each, two cores per package, two threads per core:
// package 0 core 0 = CPUs 0, 4; core 1 = 1, 5; package 1 core 0 = 2, 6; core 1 = 3, 7.
machine two_nodes() {
  machine m;
  for (unsigned id = 0; id < 8; ++id) {
    const auto pkg = static_cast<std::uint16_t>((id % 4) / 2);
    m.cpus[m.cpu_count++] = {static_cast<std::uint16_t>(id), static_cast<std::uint16_t>(id % 2),
                             pkg, pkg};
  }
  m.node_count = 2;
  return m;
}
} // namespace

TEST_CASE("topology: a cpu list with ranges and single ids") {
  const auto s = parse_cpu_list("0-3,8,10-11\n");
  REQUIRE(s.has_value());
  CHECK_EQ(s->count(), 7u);
  CHECK(s->contains(0) && s->contains(3) && s->contains(8) && s->contains(11));
  CHECK(!s->contains(4) && !s->contains(9));
}

TEST_CASE("topology: an empty cpu list is an empty set") {
  const auto s = parse_cpu_list("\n");
  REQUIRE(s.has_value());
  CHECK(s->empty());
}

TEST_CASE("topology: malformed cpu lists are refused") {
  for (const char* bad : {"3-1", "a", "1,", ",1", "1--2", "-1", "1-", "1 2", "0-1000000000"})
    CHECK(!parse_cpu_list(bad).has_value());
}

TEST_CASE("topology: cpu ids past the model are counted, not stored") {
  unsigned ignored = 0;
  const auto s = parse_cpu_list("254-259,999999999", &ignored);
  REQUIRE(s.has_value());
  CHECK_EQ(s->count(), 2u); // 254, 255
  CHECK_EQ(ignored, 5u);    // 256-259 and 999999999
}

TEST_CASE("topology: cache sizes with and without suffixes") {
  CHECK_EQ(parse_size("32K\n").value_or(0), 32u * 1024);
  CHECK_EQ(parse_size("6144K").value_or(0), 6144u * 1024);
  CHECK_EQ(parse_size("2M").value_or(0), 2u * 1024 * 1024);
  CHECK_EQ(parse_size("1G").value_or(0), 1024ull * 1024 * 1024);
  CHECK_EQ(parse_size("512").value_or(0), 512u);
  CHECK_EQ(parse_size("999999999G").value_or(0), 999999999ull << 30); // largest: no overflow
  for (const char* bad : {"", "K", "12k", "1.5M", "-1", "1234567890"})
    CHECK(!parse_size(bad).has_value());
}

TEST_CASE("topology: cache types") {
  CHECK(parse_cache_type("Data\n") == cache_type::data);
  CHECK(parse_cache_type("Instruction") == cache_type::instruction);
  CHECK(parse_cache_type("Unified") == cache_type::unified);
  CHECK(!parse_cache_type("unified").has_value());
}

TEST_CASE("topology: single_node is a guess of one core per cpu") {
  machine m;
  single_node(m, 4);
  CHECK(m.fallback);
  CHECK_EQ(m.cpu_count, 4u);
  CHECK_EQ(m.node_count, 1u);
  CHECK_EQ(m.one_per_core(0).count(), 4u);
  single_node(m, 0);
  CHECK_EQ(m.cpu_count, 1u); // at least one
  single_node(m, 300);
  CHECK_EQ(m.cpu_count, max_cpus);
  CHECK_EQ(m.cpus_ignored, 300u - max_cpus);
}

TEST_CASE("topology: smt siblings share package and core") {
  const machine m = two_nodes();
  CHECK(m.smt_siblings(0) == ids({0, 4}));
  CHECK(m.smt_siblings(3) == ids({3, 7}));
  CHECK(m.smt_siblings(99).empty());
}

TEST_CASE("topology: node cpus and one cpu per physical core") {
  const machine m = two_nodes();
  CHECK(m.node_cpus(0) == ids({0, 1, 4, 5}));
  CHECK(m.node_cpus(1) == ids({2, 3, 6, 7}));
  CHECK(m.one_per_core(0) == ids({0, 1}));
  CHECK(m.one_per_core(1) == ids({2, 3}));
}

TEST_CASE("topology: placement picks only allowed cpus, the lowest allowed sibling of a core") {
  machine m = two_nodes();
  CHECK(m.usable() == m.all()); // nothing known: every cpu
  // As under `taskset -c 4,5,2`: core 0 of node 0 only through its second thread, core 1
  // through 5, and node 1 only through cpu 2.
  m.allowed = ids({4, 5, 2});
  CHECK(m.usable() == ids({2, 4, 5}));
  CHECK(m.one_per_core(0) == ids({4, 5}));
  CHECK(m.one_per_core(1) == ids({2}));
  // Allowed ids the machine does not have are not usable.
  m.allowed = ids({0, 200});
  CHECK(m.usable() == ids({0}));
  CHECK(m.one_per_core(1).empty());
}

TEST_CASE("topology: identical caches are recorded once") {
  machine m = two_nodes();
  const cache l3{3, cache_type::unified, 64, 8u << 20, ids({0, 1, 4, 5})};
  CHECK(m.add_cache(l3));
  CHECK(m.add_cache(l3));
  CHECK_EQ(m.cache_count, 1u);
  CHECK(m.add_cache({1, cache_type::data, 64, 32 << 10, ids({0, 4})}));
  CHECK(m.add_cache({1, cache_type::instruction, 64, 32 << 10, ids({0, 4})}));
  CHECK_EQ(m.cache_count, 3u);
}

TEST_CASE("topology: caches past the model are counted") {
  machine m;
  for (unsigned i = 0; i < max_caches + 3; ++i)
    m.add_cache({static_cast<std::uint8_t>(1 + i / max_cpus), cache_type::unified, 64, 1 << 20,
                 ids({i % static_cast<unsigned>(max_cpus)})}); // each another one
  CHECK_EQ(m.cache_count, max_caches);
  CHECK_EQ(m.caches_ignored, 3u);
}

TEST_CASE("topology: cache_of finds the data or unified cache a cpu uses") {
  machine m = two_nodes();
  m.add_cache({1, cache_type::instruction, 64, 64 << 10, ids({0, 4})});
  m.add_cache({1, cache_type::data, 64, 32 << 10, ids({0, 4})});
  m.add_cache({3, cache_type::unified, 64, 8u << 20, ids({2, 3, 6, 7})});
  REQUIRE(m.cache_of(0, 1) != nullptr);
  CHECK(m.cache_of(0, 1)->type == cache_type::data);
  CHECK(m.cache_of(0, 3) == nullptr);
  REQUIRE(m.cache_of(6, 3) != nullptr);
  CHECK_EQ(m.cache_of(6, 3)->size, 8u << 20);
}

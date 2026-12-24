#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sched.h>
#include <string>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vtr/testing/testing.hpp>
#include <vtr/topology/linux.hpp>

using namespace vtr::topology;
namespace fs = std::filesystem;

namespace {
// A sysfs-shaped tree in a fresh temporary directory, removed at the end.
struct fake_sysfs {
  fs::path root;
  fake_sysfs() {
    char tmpl[] = "/tmp/vtr-topology-XXXXXX";
    root = ::mkdtemp(tmpl);
  }
  ~fake_sysfs() { fs::remove_all(root); }
  void file(const std::string& rel, const std::string& text) const {
    const fs::path p = root / rel;
    fs::create_directories(p.parent_path());
    std::ofstream(p) << text;
  }
  void cpu(unsigned id, unsigned core, unsigned package) const {
    const std::string d = "cpu/cpu" + std::to_string(id) + "/topology/";
    file(d + "core_id", std::to_string(core) + "\n");
    file(d + "physical_package_id", std::to_string(package) + "\n");
  }
  void cache(unsigned id, unsigned index, unsigned level, const char* type, const char* size,
             const char* shared) const {
    const std::string d =
        "cpu/cpu" + std::to_string(id) + "/cache/index" + std::to_string(index) + "/";
    file(d + "level", std::to_string(level) + "\n");
    file(d + "type", std::string(type) + "\n");
    file(d + "size", std::string(size) + "\n");
    file(d + "coherency_line_size", "64\n");
    file(d + "shared_cpu_list", std::string(shared) + "\n");
  }
  [[nodiscard]] std::string str() const { return root.string(); }
};

cpu_set ids(std::initializer_list<unsigned> l) {
  cpu_set s;
  for (unsigned i : l)
    s.add(i);
  return s;
}

// Two nodes of two cores with two threads each: node 0 = CPUs 0,1,4,5; node 1 = 2,3,6,7.
void two_socket_machine(const fake_sysfs& t) {
  t.file("cpu/online", "0-7\n");
  for (unsigned id = 0; id < 8; ++id) {
    const unsigned pkg = (id % 4) / 2;
    t.cpu(id, id % 2, pkg);
    const std::string core = std::to_string(id % 4) + "," + std::to_string(id % 4 + 4);
    t.cache(id, 0, 1, "Data", "32K", core.c_str());
    t.cache(id, 1, 1, "Instruction", "32K", core.c_str());
    t.cache(id, 2, 3, "Unified", "8192K", pkg ? "2-3,6-7" : "0-1,4-5");
  }
  t.file("node/node0/cpulist", "0-1,4-5\n");
  t.file("node/node1/cpulist", "2-3,6-7\n");
}
} // namespace

TEST_CASE("topology-linux: a two-node machine with SMT") {
  fake_sysfs t;
  two_socket_machine(t);
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK(!m.fallback);
  CHECK_EQ(m.cpu_count, 8u);
  CHECK_EQ(m.node_count, 2u);
  CHECK(m.node_cpus(1) == ids({2, 3, 6, 7}));
  CHECK(m.smt_siblings(5) == ids({1, 5}));
  CHECK(m.one_per_core(0) == ids({0, 1}));
  // 4 L1 data, 4 L1 instruction, 2 L3: identical caches seen from several CPUs once.
  CHECK_EQ(m.cache_count, 10u);
  REQUIRE(m.cache_of(6, 3) != nullptr);
  CHECK_EQ(m.cache_of(6, 3)->size, 8192u * 1024);
  CHECK_EQ(m.cache_of(6, 3)->line, 64u);
  CHECK_EQ(st.files_malformed, 0u);
}

TEST_CASE("topology-linux: without node directories the machine is one node") {
  fake_sysfs t;
  t.file("cpu/online", "0-3\n");
  for (unsigned id = 0; id < 4; ++id)
    t.cpu(id, id, 0);
  machine m;
  linux_sysfs::discover(m, 1, t.str());
  CHECK(!m.fallback);
  CHECK_EQ(m.node_count, 1u);
  CHECK(m.node_cpus(0) == ids({0, 1, 2, 3}));
}

TEST_CASE("topology-linux: without an online list the fallback is single_node") {
  fake_sysfs t;
  machine m;
  const auto st = linux_sysfs::discover(m, 6, t.str());
  CHECK(m.fallback);
  CHECK_EQ(m.cpu_count, 6u);
  CHECK_EQ(st.files_missing, 1u);
}

TEST_CASE("topology-linux: a malformed online list falls back and is counted") {
  fake_sysfs t;
  t.file("cpu/online", "0-x\n");
  machine m;
  const auto st = linux_sysfs::discover(m, 2, t.str());
  CHECK(m.fallback);
  CHECK_EQ(m.cpu_count, 2u);
  CHECK_EQ(st.files_malformed, 1u);
}

TEST_CASE("topology-linux: cpu ids with gaps keep their ids") {
  fake_sysfs t;
  t.file("cpu/online", "0,2,5\n");
  for (unsigned id : {0u, 2u, 5u})
    t.cpu(id, id, 0);
  machine m;
  linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(m.cpu_count, 3u);
  CHECK(m.all() == ids({0, 2, 5}));
  CHECK(m.find(5) != nullptr);
  CHECK(m.find(1) == nullptr);
}

TEST_CASE("topology-linux: missing or malformed per-cpu files keep the defaults") {
  fake_sysfs t;
  t.file("cpu/online", "0-1\n");
  t.file("cpu/cpu0/topology/core_id", "seven\n");
  // cpu1 has no topology directory at all.
  t.cache(0, 0, 2, "Unified", "lots", "0"); // size malformed: cache kept, size 0
  t.cache(0, 1, 0, "Unified", "1M", "0");   // level 0: not a cache
  t.cache(0, 2, 3, "Sideways", "1M", "0");  // unknown type: skipped
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(m.cpu_count, 2u);
  CHECK_EQ(m.find(0)->core, 0u); // unknown: unused core ids of the package, in order
  CHECK_EQ(m.find(1)->core, 1u);
  CHECK_EQ(st.cores_unknown, 2u);
  CHECK_EQ(m.cache_count, 1u);
  CHECK_EQ(m.caches[0].size, 0u);
  CHECK(st.files_malformed >= 3u);
  CHECK(st.files_missing >= 3u);
}

TEST_CASE("topology-linux: a cpu without core_id is not taken for another's sibling") {
  // cpu1 has no core_id; cpu3's core_id is 1. Giving cpu1 its own id as the core (the
  // old default) made the two SMT siblings.
  fake_sysfs t;
  t.file("cpu/online", "0-3\n");
  t.cpu(0, 0, 0);
  t.file("cpu/cpu1/topology/physical_package_id", "0\n");
  t.cpu(2, 0, 0);
  t.cpu(3, 1, 0);
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(st.cores_unknown, 1u);
  CHECK(m.smt_siblings(1) == ids({1}));
  CHECK(m.smt_siblings(3) == ids({3}));
  CHECK(m.smt_siblings(0) == ids({0, 2}));
  CHECK_EQ(m.find(1)->core, 2u);
}

TEST_CASE("topology-linux: core ids that start again in each cluster do not pair processors") {
  // Two clusters of four cores in package 0, as Linux numbers them on Arm (parse_cluster in
  // drivers/base/arch_topology.c): core_id 0 to 3 in both, and no two threads on a core.
  fake_sysfs t;
  t.file("cpu/online", "0-7\n");
  for (unsigned id = 0; id < 8; ++id) {
    const std::string dir = "cpu/cpu" + std::to_string(id) + "/topology/";
    t.cpu(id, id % 4, 0);
    t.file(dir + "cluster_id", std::to_string(id / 4) + "\n");
    t.file(dir + "core_cpus_list", std::to_string(id) + "\n");
  }
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(st.cores_renumbered, 4u);
  CHECK(m.one_per_core(0) == ids({0, 1, 2, 3, 4, 5, 6, 7}));
  for (unsigned id = 0; id < 8; ++id)
    CHECK(m.smt_siblings(id) == ids({id}));
  CHECK_EQ(m.find(3)->core, 3u); // the first cluster keeps its ids
  CHECK_EQ(m.find(4)->core, 4u);
}

TEST_CASE("topology-linux: threads stay paired in a cluster whose core ids are repeated") {
  // Two clusters of two cores with two threads each, 0-3 and 4-7; a kernel older than 5.10
  // calls the list of a core's threads thread_siblings_list.
  fake_sysfs t;
  t.file("cpu/online", "0-7\n");
  for (unsigned id = 0; id < 8; ++id) {
    t.cpu(id, id / 2 % 2, 0);
    const unsigned first = id & ~1u;
    t.file("cpu/cpu" + std::to_string(id) + "/topology/thread_siblings_list",
           std::to_string(first) + "-" + std::to_string(first + 1) + "\n");
  }
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(st.cores_renumbered, 4u);
  CHECK(m.one_per_core(0) == ids({0, 2, 4, 6}));
  CHECK(m.smt_siblings(5) == ids({4, 5}));
  CHECK(m.smt_siblings(6) == ids({6, 7}));
}

TEST_CASE("topology-linux: a list of a core's threads without the processor itself is ignored") {
  fake_sysfs t;
  t.file("cpu/online", "0-1\n");
  for (unsigned id : {0u, 1u}) {
    t.cpu(id, 0, 0); // two threads of core 0
    t.file("cpu/cpu" + std::to_string(id) + "/topology/core_cpus_list", id ? "5\n" : "0-1\n");
  }
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(st.cores_renumbered, 0u);
  CHECK(m.smt_siblings(0) == ids({0, 1}));
}

TEST_CASE("topology-linux: every cache of 256 processors is known, each core with its own three") {
  // Two EPYC 9754 with a thread to a core: 256 cores, each with two level 1 caches and a
  // level 2, and a level 3 for each eight of them.
  fake_sysfs t;
  t.file("cpu/online", "0-255\n");
  for (unsigned id = 0; id < 256; ++id) {
    t.cpu(id, id % 128, id / 128);
    const std::string own = std::to_string(id);
    const std::string group = std::to_string(id & ~7u) + "-" + std::to_string(id | 7u);
    t.cache(id, 0, 1, "Data", "32K", own.c_str());
    t.cache(id, 1, 1, "Instruction", "32K", own.c_str());
    t.cache(id, 2, 2, "Unified", "1024K", own.c_str());
    t.cache(id, 3, 3, "Unified", "16384K", group.c_str());
  }
  machine m;
  linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(m.caches_ignored, 0u);
  CHECK_EQ(m.cache_count, 3u * 256 + 32);
  REQUIRE(m.cache_of(255, 3) != nullptr);
  CHECK_EQ(m.cache_of(255, 3)->shared.count(), 8u);
}

TEST_CASE("topology-linux: node ids of 64 and above are read; ids past cpu::node counted") {
  fake_sysfs t;
  t.file("cpu/online", "0-3\n");
  for (unsigned id = 0; id < 4; ++id)
    t.cpu(id, id, 0);
  t.file("node/node0/cpulist", "0\n");
  t.file("node/node64/cpulist", "1\n");
  t.file("node/node200/cpulist", "2\n");
  t.file("node/node70000/cpulist", "3\n");
  t.file("node/online", "0,64,200\n"); // a file, not a node directory
  t.file("node/nodeX/cpulist", "3\n"); // not a node
  machine m;
  const auto st = linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(m.find(1)->node, 64u);
  CHECK_EQ(m.find(2)->node, 200u);
  CHECK_EQ(m.find(3)->node, 0u);
  CHECK_EQ(m.node_count, 201u);
  CHECK_EQ(st.nodes_ignored, 1u);
  CHECK_EQ(st.files_malformed, 0u);
}

TEST_CASE("topology-linux: a file too long for the reader is malformed, not truncated") {
  fake_sysfs t;
  t.file("cpu/online", std::string(5000, '0'));
  machine m;
  const auto st = linux_sysfs::discover(m, 3, t.str());
  CHECK(m.fallback);
  CHECK_EQ(st.files_malformed, 1u);
}

TEST_CASE("topology-linux: cpus past the model are counted") {
  fake_sysfs t;
  t.file("cpu/online", "0-299\n");
  machine m;
  linux_sysfs::discover(m, 1, t.str());
  CHECK_EQ(m.cpu_count, max_cpus);
  CHECK_EQ(m.cpus_ignored, 300u - max_cpus);
}

TEST_CASE("topology-linux: this machine agrees with sysconf") {
  machine m;
  linux_sysfs::discover(m);
  const long online = ::sysconf(_SC_NPROCESSORS_ONLN);
  CHECK(!m.fallback);
  CHECK_EQ(static_cast<long>(m.cpu_count + m.cpus_ignored), online);
  CHECK(m.node_count >= 1u);
  CHECK(m.one_per_core(m.cpus[0].node).count() >= 1u);
}

TEST_CASE("topology-linux: discovery under a restricted affinity places only on allowed CPUs") {
  machine all;
  linux_sysfs::discover(all);
  if (all.cpu_count < 2)
    SKIP("needs two online CPUs to restrict to one");
  // A child restricted to the last online CPU, as `taskset -c <last>` would start it.
  const unsigned last = all.cpus[all.cpu_count - 1].id;
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    cpu_set_t set;
    CPU_ZERO(&set);
    CPU_SET(last, &set);
    if (::sched_setaffinity(0, sizeof set, &set) != 0)
      ::_exit(2);
    machine m;
    linux_sysfs::discover(m);
    const auto placed = m.one_per_core(m.find(last)->node);
    const bool ok = m.allowed.count() == 1 && m.allowed.contains(last) && placed.count() == 1 &&
                    placed.contains(last);
    ::_exit(ok ? 0 : 1);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  CHECK(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

TEST_CASE("topology-linux: a thread pinned to a CPU runs there; a CPU that is not is refused") {
  machine m;
  (void)linux_sysfs::discover(m);
  REQUIRE(m.cpu_count >= 1u);
  // The last online CPU (not 0, where the test may already be running) when there are two.
  const unsigned cpu = m.cpus[m.cpu_count - 1].id;
  bool ran_there = false;
  std::thread t([&] {
    if (!linux_sysfs::pin_this_thread(cpu))
      return;
    for (int i = 0; i < 100 && !ran_there; ++i) {
      std::this_thread::yield();
      ran_there = static_cast<unsigned>(::sched_getcpu()) == cpu;
    }
  });
  t.join();
  CHECK(ran_there);
  CHECK(!linux_sysfs::pin_this_thread(1u << 20));
}

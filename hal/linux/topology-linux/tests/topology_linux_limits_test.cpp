// The time that a control group leaves to a process, and the memory node of a network card, over
// trees of files in the shape of the kernel's.
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>
#include <string>
#include <vtr/testing/testing.hpp>
#include <vtr/topology/linux.hpp>

using namespace vtr::topology;
namespace fs = std::filesystem;

namespace {
// Files in a fresh temporary directory, removed at the end.
struct tree {
  fs::path root;
  tree() {
    char name[] = "/tmp/vtr-limits-XXXXXX";
    root = ::mkdtemp(name);
  }
  ~tree() { fs::remove_all(root); }
  tree(const tree&) = delete;
  void file(const std::string& at, const std::string& text) const {
    fs::create_directories((root / at).parent_path());
    std::ofstream(root / at) << text;
  }
  void link(const std::string& at, const std::string& to) const {
    fs::create_directories((root / at).parent_path());
    fs::create_directory_symlink(root / to, root / at);
  }
  // cpu_time() for a process whose groups are `own`.
  [[nodiscard]] std::optional<double> time(const std::string& own) const {
    file("own", own);
    return linux_sysfs::cpu_time((root / "own").string(), (root / "cg").string());
  }
  [[nodiscard]] std::optional<unsigned> node(const char* name) const {
    return linux_sysfs::node_of_interface(name, (root / "net").string());
  }
};
} // namespace

TEST_CASE("topology-linux: the limit on time is the group's quota, in processors") {
  tree t;
  t.file("cg/shop/web/cpu.max", "150000 100000\n");
  CHECK_EQ(t.time("0::/shop/web\n").value_or(0), 1.5);
  t.file("cg/shop/web/cpu.max", "5000 20000\n");
  CHECK_EQ(t.time("0::/shop/web").value_or(0), 0.25); // no newline at the end
  t.file("cg/shop/web/cpu.max", "4000000000000 1000000\n");
  CHECK_EQ(t.time("0::/shop/web\n").value_or(0), 4000000.0);
}

TEST_CASE("topology-linux: a group without a limit has none") {
  tree t;
  t.file("cg/shop/cpu.max", "max 100000\n");
  CHECK(!t.time("0::/shop\n"));
  CHECK(!t.time("0::/\n"));
  CHECK(!t.time("0::/elsewhere\n"));
  CHECK(!t.time(""));
  CHECK(!linux_sysfs::cpu_time((t.root / "missing").string(), t.root.string()));
}

TEST_CASE("topology-linux: the smallest limit on the way to the root counts") {
  tree t;
  t.file("cg/a/b/c/cpu.max", "300000 100000\n");
  t.file("cg/a/b/cpu.max", "max 100000\n");
  t.file("cg/a/cpu.max", "200000 100000\n");
  CHECK_EQ(t.time("0::/a/b/c\n").value_or(0), 2.0);
  // The root itself: a container that sees its own part of the tree has its limit there.
  t.file("cg/cpu.max", "100000 100000\n");
  CHECK_EQ(t.time("0::/a/b/c\n").value_or(0), 1.0);
  CHECK_EQ(t.time("0::/\n").value_or(0), 1.0);
  t.file("cg/a/cpu.max", "50000 100000\n");
  CHECK_EQ(t.time("0::/a/b/c\n").value_or(0), 0.5);
  // A path of the host's, of which the container's tree has nothing but the root.
  CHECK_EQ(t.time("0::/docker/0123abcd\n").value_or(0), 1.0);
}

TEST_CASE("topology-linux: version 1 of the control groups, whose cpu controller has a line") {
  tree t;
  t.file("cg/cpu/docker/x/cpu.cfs_quota_us", "250000\n");
  t.file("cg/cpu/docker/x/cpu.cfs_period_us", "100000\n");
  t.file("cg/cpu/docker/cpu.cfs_quota_us", "-1\n"); // no limit
  t.file("cg/cpu/docker/cpu.cfs_period_us", "100000\n");
  t.file("cg/cpu/set/cpu.cfs_quota_us", "100000\n");
  t.file("cg/cpu/set/cpu.cfs_period_us", "100000\n");
  CHECK_EQ(
      t.time("5:cpuset:/set\n4:cpu,cpuacct:/docker/x\n1:name=systemd:/set\n0::/\n").value_or(0),
      2.5);
  CHECK_EQ(t.time("4:cpuacct,cpu:/docker/x\n").value_or(0), 2.5);
  CHECK(!t.time("4:cpu:/docker\n"));
  CHECK(!t.time("5:cpuset:/set\n4:cpuacct:/set\n"));
}

TEST_CASE("topology-linux: a limit that is no number, or zero, is none") {
  tree t;
  for (const char* text : {"", "100000", "x 100000\n", "100000 \n", "100000 0\n", "0 100000\n",
                           "-5 100000\n", "1e5 100000\n", "99999999999999999999 1\n"}) {
    t.file("cg/a/cpu.max", text);
    CHECK(!t.time("0::/a\n"));
  }
  t.file("cg/a/cpu.max", "100000 100000\n");
  for (const char* own : {"nonsense\n", "0:\n", ":\n\n", "0::"})
    CHECK(!t.time(own));
}

TEST_CASE("topology-linux: a group outside of what the process sees leads nowhere else") {
  tree t;
  t.file("other/cpu.max", "100000 100000\n"); // beside the tree, not in it
  CHECK(!t.time("0::/../other\n"));
  t.file("cg/cpu.max", "700000 100000\n");
  CHECK_EQ(t.time("0::/../other\n").value_or(0), 7.0); // the root is still ours to read
  t.file("cg/a/..b/cpu.max", "300000 100000\n");       // a name that only looks like it
  CHECK_EQ(t.time("0::/a/..b\n").value_or(0), 3.0);
}

TEST_CASE("topology-linux: the node of a network card is its device's") {
  tree t;
  t.file("devices/pci0/numa_node", "1\n");
  t.link("net/eth0/device", "devices/pci0");
  CHECK_EQ(t.node("eth0").value_or(99), 1u);
  t.file("devices/pci0/numa_node", "0\n");
  CHECK_EQ(t.node("eth0").value_or(99), 0u);
  t.file("devices/pci0/numa_node", "-1\n"); // what the kernel says when it does not know
  CHECK(!t.node("eth0"));
}

TEST_CASE("topology-linux: the node of a virtio card is that of the PCI device below it") {
  tree t;
  t.file("devices/pci7/numa_node", "2\n");
  t.file("devices/pci7/virtio3/status", "7\n");
  t.link("net/eth0/device", "devices/pci7/virtio3");
  CHECK_EQ(t.node("eth0").value_or(99), 2u);
}

TEST_CASE("topology-linux: an interface that is no device, or no interface, has no node") {
  tree t;
  t.file("net/lo/mtu", "65536\n");
  t.file("devices/numa_node", "1\n");
  t.file("net/numa_node", "1\n");
  t.file("device/numa_node", "1\n");
  for (const char* name : {"lo", "eth9", "", ".", "..", "../net/lo", "a/b"})
    CHECK(!t.node(name));
}

TEST_CASE("topology-linux: this process can be asked for its limit") {
  const auto time = linux_sysfs::cpu_time();
  CHECK(!time || *time > 0);
}

// Systems that give no sockets: a filter of system calls stands for them, in a child process each.
#include "poor_system.hpp"

#include <cerrno>
#include <cstdio>
#include <sys/syscall.h>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net_linux_test::refuse;
using net_linux_test::said_in_child;

namespace {

// What making the network says there.
void start() {
  try {
    net::system_network net;
    std::fputs("made", stderr);
  } catch (const vtr::failure& e) {
    std::fprintf(stderr, "%s: %s", io::testing::name_of(io::testing::kind_of(e)), e.what());
  }
}

} // namespace

TEST_CASE("net linux: a kernel without io_uring, an old one and a forbidden one read differently") {
  CHECK(said_in_child([] {
          refuse(__NR_io_uring_setup, ENOSYS);
          start();
        }) ==
        "io_failure: no sockets: this system's kernel has no io_uring (Linux 5.1 brought it)");
  CHECK(said_in_child([] {
          refuse(__NR_io_uring_setup, EPERM);
          start();
        }) ==
        "io_failure: no sockets: io_uring is forbidden here, by a container's rules or by the "
        "setting kernel.io_uring_disabled");
  // The rings of before 5.11 lack operations, which ring::init asks the kernel for.
  CHECK(said_in_child([] {
          refuse(__NR_io_uring_register, EINVAL);
          start();
        }) == "io_failure: no sockets: this system's kernel is too old (they need Linux 5.11)");
}

TEST_CASE("net linux: no descriptor left for the ring is out_of_space") {
  CHECK(said_in_child([] {
          refuse(__NR_io_uring_setup, EMFILE);
          start();
        }) == "out_of_space: no sockets: there is no memory or descriptor left for io_uring");
}

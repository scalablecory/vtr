// Systems that give no sockets, or no IPv6 ones: a filter of system calls stands for them, in
// a child process each.
#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <string>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {

// From here on this process gets the error `why` for the system call `number`, or only for one
// whose first argument is `first`. It cannot be taken back.
void refuse(long number, int why, int first = -1) {
  ::sock_filter steps[] = {
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(::seccomp_data, nr)),
      BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, static_cast<unsigned>(number), 0, 3),
      BPF_STMT(BPF_LD | BPF_W | BPF_ABS, offsetof(::seccomp_data, args[0])),
      BPF_JUMP(BPF_JMP | (first < 0 ? BPF_JGE : BPF_JEQ) | BPF_K,
               first < 0 ? 0u : static_cast<unsigned>(first), 0, 1),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ERRNO | static_cast<unsigned>(why)),
      BPF_STMT(BPF_RET | BPF_K, SECCOMP_RET_ALLOW),
  };
  const ::sock_fprog program{.len = std::size(steps), .filter = steps};
  if (::prctl(PR_SET_NO_NEW_PRIVS, 1, 0, 0, 0) != 0 ||
      ::prctl(PR_SET_SECCOMP, SECCOMP_MODE_FILTER, &program) != 0)
    std::fputs("no filter", stderr);
}

// Runs `call` in a child and gives what it printed.
template <class F>
std::string said_in_child(F call) {
  const auto end = testing::panics_detail::in_child(call, true);
  return end.how == testing::child_end::kind::exited && end.code == 0 ? end.text
                                                                      : "failed: " + end.text;
}

// What making the network says there.
void start() {
  try {
    net::system_network net;
    std::fputs("made", stderr);
  } catch (const vtr::failure& e) {
    std::fprintf(stderr, "%s: %s", io::testing::name_of(io::testing::kind_of(e)), e.what());
  }
}

// Connects to a listener on 127.0.0.1 and to an IPv6 address, on a machine without IPv6.
task<void> without_ipv6(net::system_network& net) {
  auto door = uring::tcp_listener::listen(net.ring(), {io::ipv4_address{0x7f000001}, 0});
  const io::ipv6_endpoint there(door.local_endpoint());
  auto made = co_await net.connect(there);
  auto taken = co_await door.accept();
  std::fputs(made && taken ? "IPv4 connects" : "IPv4 fails", stderr);
  auto never =
      co_await net.connect({io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1), 9});
  std::fputs(never ? "" : ", IPv6 gives a value", stderr);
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

TEST_CASE("net linux: a machine without IPv6 reaches IPv4 addresses") {
  CHECK(said_in_child([] {
          refuse(__NR_socket, EAFNOSUPPORT, AF_INET6);
          try {
            net::run([](auto& net) { return without_ipv6(net); });
          } catch (const vtr::connection_failure& e) {
            std::fprintf(stderr, ", IPv6: %s", e.what());
          }
        }) == "IPv4 connects, IPv6: network unreachable");
}

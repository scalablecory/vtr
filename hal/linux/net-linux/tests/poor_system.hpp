// Systems that lack something, each for the rest of a process, which is a child of the test: a
// filter of system calls refuses them, or a network of the process has no IPv6.
#pragma once

#include <cerrno>
#include <cstddef>
#include <cstdio>
#include <iterator>
#include <linux/audit.h>
#include <linux/filter.h>
#include <linux/seccomp.h>
#include <net/if.h>
#include <sched.h>
#include <string>
#include <sys/ioctl.h>
#include <sys/prctl.h>
#include <sys/socket.h>
#include <sys/syscall.h>
#include <unistd.h>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace net_linux_test {

// From here on this process gets the error `why` for the system call `number`, or only for one
// whose first argument is `first`. It cannot be taken back.
inline void refuse(long number, int why, int first = -1) {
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
  const auto end = vtr::testing::panics_detail::in_child(call, true);
  return end.how == vtr::testing::child_end::kind::exited && end.code == 0 ? end.text
                                                                           : "failed: " + end.text;
}

// The two kinds of a machine without IPv6. A kernel that was started with ipv6.disable=1 opens no
// socket of the family:
inline bool no_ipv6_sockets() {
  refuse(__NR_socket, EAFNOSUPPORT, AF_INET6);
  return ::socket(AF_INET6, SOCK_DGRAM, 0) < 0 && errno == EAFNOSUPPORT;
}
// and where it is switched off, as in many containers, the sockets open and no address is there.
//
// A network of this process alone, with 127.0.0.1, in which the setting `name` of IPv6 is 1.
inline bool network_with(const char* name) {
  if (::unshare(CLONE_NEWUSER | CLONE_NEWNET) != 0)
    return false;
  std::FILE* const setting = std::fopen(name, "w");
  if (setting == nullptr)
    return false;
  const bool written = std::fputs("1", setting) >= 0;
  const bool on = std::fclose(setting) == 0 && written;
  ::ifreq loopback{};
  loopback.ifr_name[0] = 'l', loopback.ifr_name[1] = 'o';
  loopback.ifr_flags = IFF_UP | IFF_RUNNING;
  const int any = ::socket(AF_INET, SOCK_DGRAM, 0);
  const bool up = ::ioctl(any, SIOCSIFFLAGS, &loopback) == 0;
  ::close(any);
  return on && up;
}
inline bool ipv6_switched_off() { return network_with("/proc/sys/net/ipv6/conf/all/disable_ipv6"); }
// Not a machine without IPv6, but one whose IPv6 sockets take no IPv4 unless they are told to.
inline bool families_apart() { return network_with("/proc/sys/net/ipv6/bindv6only"); }

} // namespace net_linux_test

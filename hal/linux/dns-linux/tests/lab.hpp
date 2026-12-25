// Two scripted DNS servers on this machine's loopback, in a network namespace that the test
// makes for itself, and the two files that a system_resolver reads: no question leaves it.
#pragma once

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <net/if.h>
#include <optional>
#include <sched.h>
#include <string>
#include <string_view>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>
#include <utility>
#include <vtr/dns/connect.hpp>
#include <vtr/dns/system_resolver.hpp>
#include <vtr/dns/testing/server.hpp>
#include <vtr/exec/event_loop.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/uring/legacy.hpp>
#include <vtr/uring/ring.hpp>

namespace dns_linux_testing {

using namespace vtr;
using namespace vtr::time;
using dns::family;
using dns::status;
using dns::testing::server_script;

// A new network of this process alone, with nothing but its loopback, which is up.
inline bool new_network(int with) {
  if (::unshare(CLONE_NEWNET | with) != 0)
    return false;
  const int any = ::socket(AF_INET, SOCK_DGRAM, 0);
  ::ifreq loopback{};
  std::strcpy(loopback.ifr_name, "lo");
  loopback.ifr_flags = IFF_UP | IFF_RUNNING;
  const bool up = ::ioctl(any, SIOCSIFFLAGS, &loopback) == 0;
  ::close(any);
  return up;
}
// One where this process may take port 53. Made once, before the first ring.
inline bool network_of_our_own() {
  static const bool made = new_network(CLONE_NEWUSER);
  return made;
}

// A folder of its own, gone with the object.
class folder {
public:
  folder() { REQUIRE(::mkdtemp(name_) != nullptr); }
  folder(const folder&) = delete;
  folder& operator=(const folder&) = delete;
  ~folder() {
    for (const char* each : {"/servers", "/hosts"}) {
      ::unlink((name_ + std::string(each)).c_str());
      ::rmdir((name_ + std::string(each)).c_str());
    }
    ::rmdir(name_);
  }
  std::string servers() const { return name_ + std::string("/servers"); }
  std::string hosts() const { return name_ + std::string("/hosts"); }

private:
  char name_[32] = "/tmp/dns_linux_XXXXXX";
};

inline void write(const std::string& path, std::string_view text) {
  std::ofstream(path, std::ios::binary) << text;
}

// This system's time, and what the test adds to it.
struct moved_clock {
  uring::monotonic_clock real;
  duration by{};
  instant now() const noexcept { return real.now() + by; }
};

struct chance_source {
  bool works = true;
  bool fill(std::span<std::byte> out) noexcept {
    std::ranges::fill(out, std::byte{7});
    return works;
  }
};

inline constexpr io::ipv4_address first_address{0x7f000001}, second_address{0x7f000002};

// Two servers, at 127.0.0.1 and 127.0.0.2, both named in the file. Both know www.test, each with
// an address of its own.
struct lab {
  explicit lab(std::string_view hosts = "192.0.2.77 printer.office printer\n",
               std::string_view servers = "nameserver 127.0.0.1\nnameserver 127.0.0.2\n") {
    if (!network_of_our_own())
      SKIP("this system gives no network namespace");
    REQUIRE(ring.init());
    write(files.servers(), servers);
    write(files.hosts(), hosts);
    scripts[0].hosts[0] = {"www.test", io::ipv4_address{0xc000020a}, 300};
    scripts[1].hosts[0] = {"www.test", io::ipv4_address{0xc000020b}, 300};
    loop.spawn(serve(ring, first_address, scripts[0], stop.token()));
    loop.spawn(serve(ring, second_address, scripts[1], stop.token()));
  }
  ~lab() {
    stop.request_cancel();
    exec::event_loop(loop, [&] { return loop.stats().live_tasks == 0; }, ring);
  }
  static task<void> serve(uring::ring& ring, io::ipv4_address at, server_script& script,
                          io::cancel_token stop) {
    auto socket = uring::legacy::bind(ring, io::ipv4_endpoint{at, dns::server_port});
    REQUIRE(socket);
    fixed_buffer_pool<2048, 4> buffers;
    co_await dns::testing::serve(*socket, buffers, script, stop);
  }
  dns::system_files paths() {
    servers_path = files.servers();
    hosts_path = files.hosts();
    return {.servers = servers_path, .hosts = hosts_path};
  }

  static task<void> look(dns::system_resolver& asked, std::string_view name, family kind,
                         duration limit, io::cancel_token stop,
                         std::optional<dns::system_result>* out) {
    *out = co_await asked.resolve(name, kind, limit, stop);
  }
  dns::system_result resolve(dns::system_resolver& asked, std::string_view name,
                             family kind = family::ipv4, duration limit = seconds(20),
                             io::cancel_token canceled = {}) {
    std::optional<dns::system_result> out;
    const instant start = loop.now();
    exec::run(loop, look(asked, name, kind, limit, canceled, &out), ring);
    took = loop.now() - start;
    return *out;
  }
  // The first address, or the words for why there is none.
  std::string say(dns::system_resolver& asked, std::string_view name, family kind = family::ipv4) {
    const dns::result found = resolve(asked, name, kind);
    if (found.code != status::ok)
      return dns::describe(found.code);
    return kind == family::ipv4 ? io::text(found.v4(0)).c_str() : io::text(found.v6(0)).c_str();
  }
  // The same, behind the whole name that it is the answer of.
  std::string say_whole(dns::system_resolver& asked, std::string_view name,
                        family kind = family::ipv4) {
    const std::string whole(resolve(asked, name, kind).full_name());
    return whole + ": " + say(asked, name, kind);
  }

  folder files;
  std::string servers_path, hosts_path;
  uring::ring ring;
  moved_clock clock;
  exec::executor loop{clock_ref(clock)};
  chance_source chance;
  std::array<server_script, 2> scripts{};
  io::cancel_source stop;
  duration took{};
};

// Connects to a name and says how it ended.
inline task<void> connect_to(auto& connector, const char* name, std::uint16_t port,
                             std::optional<dns::connect_status>* out) {
  const auto made = co_await connector.connect(name, port, {});
  *out = made.status;
}

inline const std::string absent = dns::describe(status::no_such_name);

} // namespace dns_linux_testing

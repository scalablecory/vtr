// This system's network against what every system's has to pass, on the loopback interface,
// and what only a Windows system does.
#include <cstdint>
#include <memory>
#include <string>
#include <utility>
#include <vtr/io/testing/thrown.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/testing/much_faster.hpp>
#include <vtr/testing/testing.hpp>

#include <cpuid.h>

#include <winsock2.h>
#include <ws2tcpip.h>

#include <Windows.h>

using namespace vtr;
using net::system_network;
using net::testing::loopback4;
using net::testing::loopback6;

namespace vtr::iocp::testing { // hal/windows/iocp/tests/iocp_loopback_only.cpp
void refuse_sockets(int count, int error, int after = 0) noexcept;
void without_ipv6(bool now) noexcept;
} // namespace vtr::iocp::testing

namespace {

// Whether sockets are to look as if a layered service provider made them.
bool another_layer = false;

int WSAAPI layered_getsockopt(SOCKET socket, int level, int name, char* value, int* size) {
  static const auto real = reinterpret_cast<decltype(&::getsockopt)>(
      reinterpret_cast<void*>(::GetProcAddress(::GetModuleHandleW(L"ws2_32.dll"), "getsockopt")));
  const int done = real(socket, level, name, value, size);
  if (another_layer && done == 0 && level == SOL_SOCKET && name == SO_PROTOCOL_INFOW)
    reinterpret_cast<::WSAPROTOCOL_INFOW*>(value)->dwServiceFlags1 &= ~DWORD{XP1_IFS_HANDLES};
  return done;
}

// Whether Windows holds nothing back that is written to `stream`.
bool goes_at_once(const system_network::stream_type& stream) {
  DWORD on = 0;
  int size = sizeof on;
  return ::getsockopt(stream.socket(), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<char*>(&on),
                      &size) == 0 &&
         on != 0;
}

// What `call` threw, as "kind: text", or "nothing".
template <class F>
std::string said_by(F call) {
  try {
    call();
  } catch (const vtr::failure& e) {
    return std::string(io::testing::name_of(io::testing::kind_of(e))) + ": " + e.what();
  }
  return "nothing";
}

task<bool> connects(system_network& net, io::ipv6_endpoint to) {
  co_return (co_await net.connect(to)).has_value();
}

// Whether an IPv4 listener below is reached by a network that found no IPv6.
task<bool> reaches_ipv4(system_network& net) {
  auto door =
      iocp::tcp_listener::listen(net.port(), {io::ipv4_address::from_octets(127, 0, 0, 1), 0});
  auto made = co_await net.connect(io::ipv6_endpoint(door.local_endpoint()));
  auto taken = co_await door.accept();
  co_return made&& taken;
}

} // namespace

extern "C" {
// The import pointer that the library's calls of getsockopt go through.
extern decltype(&::getsockopt) const vtr_import_getsockopt __asm__("__imp_getsockopt");
decltype(&::getsockopt) const vtr_import_getsockopt = &layered_getsockopt;
}

TEST_CASE("net windows: what is written goes at once, on both ends") {
  CHECK(net::run([](auto& net) { return net::testing::both_ends(net, goes_at_once); }));
}

TEST_CASE("net windows: the system's network passes the suite, over IPv6 and over IPv4") {
  CHECK(net::testing::passes_suite<system_network>(loopback6));
  CHECK(net::testing::passes_suite<system_network>(loopback4));
}

TEST_CASE("net windows: a processor with AVX2 has the instructions for AES-GCM too") {
  // Windows does not say whether it has AES; every x86-64 processor with AVX2 does.
  if (!::IsProcessorFeaturePresent(PF_AVX2_INSTRUCTIONS_AVAILABLE))
    SKIP("this processor has no AVX2");
  const crypto::cpu_features has = system_network::crypto_features();
  CHECK(has.aes);
  CHECK(has.clmul);
}

TEST_CASE("net windows: the processor is asked for its instructions once") {
  volatile unsigned leaf = 1;
  volatile bool seen = false;
  CHECK(testing::much_faster([&] { seen = system_network::crypto_features().aes; },
                             [&] {
                               unsigned a = 0, b = 0, c = 0, d = 0;
                               seen = __get_cpuid(leaf, &a, &b, &c, &d) != 0 && c != 0;
                             }));
}

TEST_CASE("net windows: the time is the system's") {
  CHECK(net::testing::has_the_time<system_network>());
  CHECK(net::testing::has_fine_time<system_network>());
}

TEST_CASE("net windows: a burst of connects reaches a server of this computer that is busy") {
  CHECK_EQ(net::run([](auto& net) { return net::testing::burst(net, 300); }), 300);
}

TEST_CASE("net windows: a server's socket holds as many datagrams as asked, and never fewer") {
  constexpr int wanted = 4 * 1024 * 1024;
  char room[240];
  system_network net;
  const auto socket = net.bind({loopback6, 0});
  const auto held = [&socket] {
    int now = 0;
    int size = sizeof now;
    REQUIRE(::getsockopt(socket.socket(), SOL_SOCKET, SO_RCVBUF, reinterpret_cast<char*>(&now),
                         &size) == 0);
    return now;
  };
  const int before = held();
  CHECK_EQ(system_network::hold_datagrams(socket, 1024, room), "");
  CHECK_EQ(held(), before);
  CHECK_EQ(system_network::hold_datagrams(socket, wanted, room), "");
  CHECK_EQ(held(), wanted);
}

TEST_CASE("net windows: a listener at any port has a number that UDP has free too") {
  system_network net;
  CHECK_EQ(
      net::testing::without_udp(
          net,
          [&](auto at) { return std::make_unique<system_network::listener_type>(net.listen(at)); }),
      0);
  // The listener of all cores.
  using door = net::detail::windows_cores::door;
  CHECK_EQ(net::testing::without_udp(net, [](auto at) { return std::make_unique<door>(at); }), 0);
}

TEST_CASE("net windows: the unspecified address is this computer") {
  CHECK(net::run([](auto& net) { return net::testing::unspecified_is_here(net); }));
}

TEST_CASE("net windows: a machine without IPv6 reaches IPv4 addresses") {
  iocp::testing::without_ipv6(true);
  system_network net;
  CHECK(net::run(net, reaches_ipv4));
  // An address of IPv6 is not cut to one of IPv4: the last four bytes of this one are 127.0.0.1.
  constexpr auto six = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0x7f00, 1);
  CHECK_EQ(said_by([&] { net::run(net, [&](auto& on) { return connects(on, {six, 9}); }); }),
           "connection_failure: network unreachable");
  iocp::testing::without_ipv6(false);
}

TEST_CASE("net windows: a system without sockets says so, and whose they are") {
  iocp::testing::refuse_sockets(1, WSAENOBUFS);
  CHECK_EQ(said_by([] { const system_network net; }),
           "io_failure: no sockets: Windows gives this program none");
  another_layer = true;
  const std::string said = said_by([] { const system_network net; });
  another_layer = false;
  CHECK_EQ(said, "io_failure: no sockets: another program on this computer has put itself in the "
                 "place of Windows' own (a \"layered service provider\", as old filters and VPNs "
                 "install)");
}

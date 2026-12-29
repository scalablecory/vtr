// This system's network against what every system's has to pass, on the loopback interface.
// Systems that give none are in net_linux_start_test.cpp.
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/system_network_checks.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using net::system_network;

namespace {

// Whether the system holds nothing back that is written to `stream`.
bool goes_at_once(const system_network::stream_type& stream) {
  int on = 0;
  socklen_t size = sizeof(on);
  return ::getsockopt(stream.fd(), IPPROTO_TCP, TCP_NODELAY, &on, &size) == 0 && on != 0;
}

} // namespace

TEST_CASE("net linux: what is written goes at once, on both ends") {
  CHECK(net::run([](auto& net) { return net::testing::both_ends(net, goes_at_once); }));
}

TEST_CASE("net linux: the system's network passes the suite, over IPv6 and over IPv4") {
  CHECK(net::testing::passes_suite<system_network>(net::testing::loopback6));
  CHECK(net::testing::passes_suite<system_network>(net::testing::loopback4));
}

TEST_CASE("net linux: a burst of connects reaches a server of this computer that is busy") {
  CHECK_EQ(net::run([](auto& net) { return net::testing::burst(net, 300); }), 300);
}

TEST_CASE("net linux: the unspecified address is this computer") {
  CHECK(net::run([](auto& net) { return net::testing::unspecified_is_here(net); }));
}

TEST_CASE("net linux: the processor's instructions for AES-GCM are what the compiler sees too") {
  const crypto::cpu_features has = system_network::crypto_features();
#if defined(__x86_64__)
  CHECK_EQ(has.aes, __builtin_cpu_supports("aes") != 0);
  CHECK_EQ(has.clmul, __builtin_cpu_supports("pclmul") && __builtin_cpu_supports("ssse3"));
#else
  CHECK_EQ(has.aes, has.clmul); // Arm processors have both or neither
#endif
}

TEST_CASE("net linux: the time is the system's") {
  CHECK(net::testing::has_the_time<system_network>());
  CHECK(net::testing::has_fine_time<system_network>());
}

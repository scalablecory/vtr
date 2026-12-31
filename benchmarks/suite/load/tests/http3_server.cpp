// The server of stub_http3.hpp on the system's sockets, for tests of the whole program: on a free
// UDP port of 127.0.0.1 it answers each request with "hello" after so many microseconds. It prints
// the port and the SHA-256 fingerprint of its certificate, whose key everybody knows, and ends with
// its input.
// Usage: load_http3_server DELAY_US [PLACES [REFUSES_MS]]
#include "stub_http3.hpp"

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string_view>
#include <thread>
#include <unistd.h>
#include <utility>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/crypto/sha2.hpp>
#include <vtr/exec/with_scope.hpp>
#include <vtr/io/address.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/test_authority.hpp>
#include <vtr/tls/testing/secure_peer.hpp>
#include <vtr/x509/certificate.hpp>

namespace {

template <class Net>
vtr::task<void> serve(Net& net, const load::testing::http3_behaviour& how,
                      std::span<const std::byte> certificate) {
  load::testing::http3_served seen;
  load::testing::http3_server<Net> server(net, 0, how, seen);
  std::printf("%u", static_cast<unsigned>(server.port()));
  char before = ' ';
  for (const std::byte each : vtr::crypto::sha256::hash(certificate))
    std::printf("%c%02X", std::exchange(before, ':'), std::to_integer<unsigned>(each));
  std::printf("\n");
  std::fflush(stdout);
  co_await vtr::exec::with_scope([&](vtr::exec::open_scope& scope) { return server.serve(scope); });
}

} // namespace

int main(int argc, char** argv) {
  const long delay = argc > 1 ? std::atol(argv[1]) : 0;
  load::testing::http3_behaviour how;
  how.answer = [delay](std::uint64_t) {
    load::testing::http3_reply out;
    out.takes = vtr::time::microseconds(delay);
    return out;
  };
  how.places = argc > 2 ? static_cast<std::size_t>(std::atol(argv[2])) : 16;
  how.refuses_for = vtr::time::milliseconds(argc > 3 ? std::atol(argv[3]) : 0);

  vtr::net::testing::test_authority authority(1, "a bench");
  const std::vector<std::byte> own = authority.issue("localhost", 1'735'689'600, 4'000'000'000);
  const std::array<vtr::x509::bytes, 1> chain{own};
  constexpr std::array<std::string_view, 1> speaks{"h3"};
  const vtr::tls::testing::identity who{
      .chain = chain, .key = authority.server_key(), .alpn = speaks};
  how.who = &who;

  std::thread([] {
    char unused = 0;
    while (::read(STDIN_FILENO, &unused, 1) > 0)
      continue;
    std::_Exit(0);
  }).detach();
  vtr::net::run([&](auto& net) { return serve(net, how, own); });
  return 0;
}

// What a server would use of this machine's network: its name servers, the interface of its
// default route, that interface's addresses, and a watch that says when to look again. Give
// it an interface's name or index to see that one. Runs as iphelper_example_runs.
#include <array>
#include <atomic>
#include <cstdio>
#include <vtr/iphelper/network.hpp>

namespace {
// `address` as text, NUL-terminated.
template <class Address>
std::array<char, 64> text(const Address& address) {
  std::array<char, 64> out{};
  vtr::io::format(address, out.data());
  return out;
}
} // namespace

int main(int argc, char** argv) {
  using namespace vtr;
  // A server rings an iocp::doorbell here, and its loop reads again.
  std::atomic<unsigned> changes = 0;
  const iphelper::change_watch watch(
      [](void* count) noexcept { static_cast<std::atomic<unsigned>*>(count)->fetch_add(1); },
      &changes);

  std::array<io::ipv6_address, 3> servers;
  const std::size_t count = iphelper::name_servers(std::span<io::ipv6_address>(servers));
  for (std::size_t i = 0; i < count; ++i)
    std::printf("name server %s\n", text(servers[i]).data());

  const std::uint32_t index =
      argc > 1 ? iphelper::find_interface(argv[1]) : iphelper::default_interface();
  std::array<iphelper::address6, 4> addresses6;
  const iphelper::interface_state now = iphelper::read_interface(index, addresses6);
  if (now.index == 0) {
    std::puts("no such interface");
    return argc > 1 ? 1 : 0; // a machine without a network is no failure
  }
  std::printf("interface %u, %s\n", now.index, now.running ? "running" : "not running");
  std::printf("  %s mask %s\n", text(now.address).data(), text(now.mask).data());
  for (std::size_t i = 0; i < now.count6; ++i)
    std::printf("  %s/%u\n", text(addresses6[i].address).data(), addresses6[i].prefix);
  std::printf("read again after a change: %u calls so far\n", changes.load());
  return 0;
}

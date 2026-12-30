// The connected UDP sockets of --h3-to-machine, over loopback alone, and who may be named by it.
#include "../machine_windows.hpp"

#include <cstring>
#include <string>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
const io::ipv6_address here = io::ipv6_address::mapped(io::ipv4_address::from_octets(127, 0, 0, 1));

vtr::lease holding(std::vector<std::byte>& room, const char* text) {
  std::memcpy(room.data(), text, std::strlen(text));
  vtr::lease out = vtr::lease::borrow(room);
  out.commit(static_cast<std::uint32_t>(std::strlen(text)));
  return out;
}
struct seen {
  io::ipv6_endpoint own;
  std::string at_server;
  std::string at_client;
};
task<seen> talk(net::system_network& net) {
  seen out;
  auto server = net.bind({here, 0});
  auto stranger = net.bind({here, 0});
  auto client = load::connected_to(net.port(), server.local_endpoint());
  out.own = client.local_endpoint();
  std::vector<std::byte> room(100);
  std::vector<std::byte> in(100);
  (void)co_await client.send_to(holding(room, "question"), server.local_endpoint());
  auto asked = co_await server.receive_from(vtr::lease::borrow(in));
  if (asked.status)
    out.at_server.assign(reinterpret_cast<const char*>(in.data()), asked.status->size);
  // The stranger's comes first, and the client is not to see it.
  (void)co_await stranger.send_to(holding(room, "stranger"), out.own);
  (void)co_await server.send_to(holding(room, "answer"), out.own);
  auto answered = co_await client.receive_from(vtr::lease::borrow(in));
  if (answered.status)
    out.at_client.assign(reinterpret_cast<const char*>(in.data()), answered.status->size);
  co_return out;
}
} // namespace

TEST_CASE("load: a connected socket has one address and hears the one it is connected to alone") {
  const seen all = net::run([](auto& net) { return talk(net); });
  CHECK(all.own.address() == here);
  CHECK(all.own.port() != 0);
  CHECK_EQ(all.at_server, "question");
  CHECK_EQ(all.at_client, "answer");
}

TEST_CASE("load: --h3-to-machine takes no name and no address outside this computer's switch") {
  CHECK(!load::calls_machine());
  for (const char* const host : {"localhost", "::1", "198.51.100.7", "0.0.0.0", "255.255.255.255"})
    CHECK(!load::call_machine(host).empty());
  CHECK(!load::calls_machine()); // so every socket is made as without the option
  CHECK_EQ(load::call_machine("127.0.0.1"), "");
  CHECK(load::calls_machine());
}

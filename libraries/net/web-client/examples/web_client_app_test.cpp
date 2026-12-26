// Tests a program that asks a web service, without the service: a name that is made up, and a
// server of ten lines on this machine that says what the case wants.
#include <cstdio>
#include <print>
#include <string>
#include <vtr/io/stream_util.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/net/testing/made_up_names.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: app
// The program's own function. It takes the client, so that a test can give it one.
task<std::string> door_state(auto& web, std::string_view address) {
  try {
    auto answer = co_await web.get(address, {.within = 200_ms});
    if (!answer.ok())
      co_return "unknown";
    co_return std::string(co_await answer.text(16));
  } catch (const failure& e) {
    co_return std::string("unknown: ") + e.what();
  }
}
// guide: end

// guide: server
// Takes one request, and says `text`.
task<void> say(auto& net, auto& door, std::string text) {
  auto caller = co_await door.accept();
  std::byte request[1024];
  (void)co_await caller->read(lease::borrow(request));
  auto out = lease::borrow(std::as_writable_bytes(std::span(text)));
  out.set_region(0, static_cast<std::uint32_t>(text.size()));
  co_await io::write_all(*caller, std::move(out), {}, io::write_option::flush);
  co_await net.loop().sleep_for(300_ms); // longer than the program waits
}

task<std::string> door_state_when(auto& net, std::string text) {
  constexpr auto here = io::ipv6_address::from_groups(0, 0, 0, 0, 0, 0, 0, 1);
  auto door = net.listen({here, 0});
  net.loop().spawn(say(net, door, std::move(text)));
  net::testing::made_up_names names(net.loop(), {{"door.example", here}});
  web::client web(net, names);
  const auto port = std::to_string(door.local_endpoint().port());
  const std::string state = co_await door_state(web, "http://door.example:" + port + "/state");
  co_await net.loop().sleep_for(400_ms); // `say` still uses the door
  co_return state;
}
// guide: end

int main() try {
  // guide: cases
  const auto when = [](std::string text) {
    return net::run([&](auto& net) { return door_state_when(net, text); });
  };
  std::println("open:    {}", when("HTTP/1.1 200 OK\r\nContent-Length: 4\r\n\r\nopen"));
  std::println("broken:  {}", when("HTTP/1.1 500 Oh\r\nContent-Length: 0\r\n\r\n"));
  std::println("silent:  {}", when(""));
  std::println("strange: {}", when("what do you want?\r\n\r\n"));
  std::println("chatty:  {}", when("HTTP/1.1 200 OK\r\nContent-Length: 9000\r\n\r\n"));
  // guide: end
} catch (const failure& e) {
  std::println("{}", e.what());
  return 1;
}

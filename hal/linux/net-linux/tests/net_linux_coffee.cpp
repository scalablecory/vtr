// A program that is found as NAME.local on every link, virtual ones too, until Ctrl-C or `kill`,
// for net_linux_beside_avahi.py. It prints a line whenever its state changes:
//   name coffee links 2 without 0: running
#include <cstdio>
#include <vtr/exec/with_scope.hpp>
#include <vtr/neighbors/machine_name.hpp>
#include <vtr/net/system_network.hpp>

using namespace vtr;

namespace {

constexpr mdns::service page{.instance = "Coffee machine", .type = "_http._tcp", .port = 8080};

task<void> tell(auto& name, io::cancel_token stop) {
  auto now = name.now();
  while (true) {
    std::printf("name %s links %u without %u: %s\n", now.name[0] != '\0' ? now.name : "-",
                unsigned{now.links}, unsigned{now.links_without}, describe(now.trouble));
    std::fflush(stdout);
    const auto next = co_await name.wait_for_change(now, stop);
    if (!next)
      co_return;
    now = *next;
  }
}

task<void> serve(auto& net, auto& name, exec::open_scope& scope) {
  scope.start(name.run(scope.token()));
  scope.start(tell(name, scope.token()));
  (void)co_await net.ctrl_c();
  scope.cancel();
}

task<void> program(auto& net, const char* hostname) {
  net::machine_name name(net, {.hostname = hostname, .links = {.virtual_links = true}}, page);
  co_await exec::with_scope([&](exec::open_scope& scope) { return serve(net, name, scope); });
}

} // namespace

int main(int count, char** words) {
  if (count != 2)
    return 2;
  net::run([&](auto& net) { return program(net, words[1]); });
}

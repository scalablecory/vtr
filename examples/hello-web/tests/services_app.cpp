// hello_web_services: a test program of the Linux host's parts for web::test_services and
// web::mdns (without web::ipv6, so over an IPv4 socket), built for the Linux host only. It
// serves the greeting at / beside TCP discard (port 9) and chargen (port 19), and answers
// for vtr.local, so hello_web_services_linux (tests/services_linux_test.py) sees the
// services served, their refusal without CAP_NET_BIND_SERVICE, the mDNS part's notices
// when there is no interface to answer on, and web::connection_limit read by the plain
// server (a third connection answered 503).
#include <string_view>
#include <vtr/web/mdns.hpp>
#include <vtr/web/test_services.hpp>

namespace web = vtr::web;

namespace {

std::string_view hello() { return "Hello from vtr!\n"; }

using api = web::routes<web::get<"/", hello>>;

} // namespace

int vtr::platform::app_main() noexcept {
  // Two connections at once: services_linux_test.py holds two and sees the third answered
  // 503 (its LIMIT: change both).
  return web::run<api>(web::test_services{}, web::mdns("vtr"), web::connection_limit{2});
}

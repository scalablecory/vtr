// web::serve on this system's sockets, with web::client as its client. On 127.0.0.1, at a port
// that is free.
#include <charconv>
#include <string>
#include <string_view>
#include <vtr/coro/when_all.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using net::system_network;

namespace {

struct counter {
  int asked = 0;
};
std::string_view hello(counter& seen) {
  ++seen.asked;
  return "hello";
}
struct api : web::routes<web::get<"/", hello>> {};

// Where the server says that it is.
struct place {
  std::string address;
  auto listener() {
    return web::tells{[this](std::string_view line) noexcept {
      if (line.starts_with("serving on "))
        address = line.substr(11);
    }};
  }
};

task<void> ask(system_network& net, const place& where, int times, io::cancel_source& stop) {
  web::client web(net);
  for (int i = 0; i < times; ++i) {
    auto answer = co_await web.get(where.address);
    CHECK(answer.ok());
    CHECK_EQ(co_await answer.text(), "hello");
  }
  stop.request_cancel();
}

task<void> serve_and_ask(system_network& net, counter& seen, int times) {
  place where;
  io::cancel_source stop;
  co_await when_all(web::serve<api>(net, seen, web::port{0}, where.listener(), stop.token()),
                    ask(net, where, times, stop));
}

} // namespace

TEST_CASE("web server: it serves on this system's sockets, and ends") {
  for (int round = 0; round < 3; ++round) {
    counter seen;
    net::run([&](auto& net) { return serve_and_ask(net, seen, 20); });
    CHECK_EQ(seen.asked, 20);
  }
}

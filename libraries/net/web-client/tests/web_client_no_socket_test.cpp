// web::client when the machine has no socket left: it says so at once, and the next request works.
#include "plain_sockets.hpp"
#include <string>
#include <string_view>
#include <vtr/net/system_network.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace fixture;

namespace {

task<std::string> get(auto& web, std::string_view address) {
  try {
    auto page = co_await web.get(address, {.within = time::seconds(5)});
    const std::string_view text = co_await page.text();
    co_return std::string(text);
  } catch (const vtr::failure& e) {
    co_return e.is(web::error::no_memory) ? "no room" : e.what();
  }
}

} // namespace

TEST_CASE("web client: no socket left is told at once, and the next request works") {
  const plain_server server;
  net::run([&](auto& net) {
    return [](auto& on, std::string_view address) -> task<void> {
      web::client web(on);
      CHECK_EQ(co_await get(web, address), "hello");
      std::string end;
      {
        const all_descriptors none;
        end = co_await get(web, address);
      }
      CHECK_EQ(end, "no room");
      CHECK_EQ(co_await get(web, address), "hello");
    }(net, server.address);
  });
}

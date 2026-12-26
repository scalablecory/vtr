// Gets what is at a web address and writes it out, however long it is.
#include <cstdio>
#include <print>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

task<int> fetch(auto& net, std::string_view address) {
  web::client web(net);
  try {
    auto page = co_await web.get(address);
    if (!page.ok())
      std::println(stderr, "{}", page.reason());
    while (const auto piece = co_await page.read())
      std::fwrite(piece->data(), 1, piece->size(), stdout);
    co_return page.ok() ? 0 : 1;
  } catch (const failure& e) { // a redirect may have led to another host
    std::println(stderr, "{}: {}", web.host().empty() ? address : web.host(), e.what());
    co_return 1;
  }
}

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: fetch ADDRESS"), 1;
  return end_of_output(net::run([&](auto& net) { return fetch(net, argv[1]); }));
} catch (const failure& e) { // no sockets here
  std::println(stderr, "{}", e.what());
  return 1;
}

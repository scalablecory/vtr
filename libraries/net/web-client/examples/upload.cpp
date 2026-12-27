// Sends a file to a web address, however large it is.
#include <print>
#include <string_view>
#include <vtr/core/output.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/client.hpp>
#include <vtr/web/file.hpp>

using namespace vtr;

// guide: upload
task<bool> upload(auto& net, std::string_view address, const char* name) {
  web::client web(net);
  auto answer = co_await web.post(address, web::file(name),
                                  {.extra = {{"Content-Type", "application/octet-stream"}}});
  std::print("{}\n{}", answer.reason(), co_await answer.text());
  co_return answer.ok();
}
// guide: end

int main(int argc, char** argv) try {
  if (argc != 3)
    return std::puts("usage: upload ADDRESS FILE"), 1;
  const bool taken = net::run([&](auto& net) { return upload(net, argv[1], argv[2]); });
  return end_of_output(taken ? 0 : 1);
} catch (const failure& e) {
  std::println("{}: {}", argv[2], e.what());
  return 1;
}

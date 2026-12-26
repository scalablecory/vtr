// Sends a reading to a server of one's own, whose certificate no system trusts: the authority
// that signed it is in a file beside the program.
#include <fstream>
#include <print>
#include <sstream>
#include <string>
#include <vtr/net/system_network.hpp>
#include <vtr/web/client.hpp>
#include <vtr/x509/pem.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: send
task<bool> report(auto& net, const x509::certificate_list& ours, std::string_view address,
                  std::string_view degrees) {
  web::client web(net, {.authorities = ours}); // ours, and nobody else's
  const auto answer = co_await web.post(address, degrees,
                                        {.within = 5_s, .extra = {{"Content-Type", "text/plain"}}});
  std::println("{}", answer.reason());
  co_return answer.ok();
}
// guide: end

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: report AUTHORITY.pem ADDRESS DEGREES"), 1;
  std::ostringstream all;
  if (!(all << std::ifstream(argv[1]).rdbuf())) {
    std::println("{}: cannot be read, or is empty", argv[1]);
    return 1;
  }
  const std::string text = all.str();
  const auto ours = x509::read_pem(text);
  if (!ours) {
    std::println("{}:{}: {}", argv[1], ours.error().line, x509::describe(ours.error()));
    return 1;
  }
  return net::run([&](auto& net) { return report(net, *ours, argv[2], argv[3]); }) ? 0 : 1;
} catch (const failure& e) {
  std::println("{}: {}", argv[2], e.what());
  return 1;
}

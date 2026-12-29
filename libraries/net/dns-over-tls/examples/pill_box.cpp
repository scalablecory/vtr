// A pill box at somebody's bed, without an operating system and without a clock. It asks the clinic
// what to give out today, and tells the home's network nothing of it: neither whom it asks for,
// nor what comes.
#include "private_office.hpp"

#include <optional>
#include <print>
#include <span>
#include <vtr/dns/over_tls.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/told_time.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/testing/office_board.hpp>
#include <vtr/ntp/ask.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;
using namespace vtr::literals;

// guide: program
task<void> fill(auto& plain, std::span<const x509::certificate> roots) {
  std::optional<ntp::answer> told;
  while (!told) {
    try {
      told = co_await ntp::ask(plain, "10.0.0.20"); // an address, so no name is looked up
    } catch (const failure& e) {
      std::println("no time yet: {}", e.what());
    }
    if (!told)
      (void)co_await plain.loop().sleep_for(1_min);
  }
  net::told_time clock(*told, plain.loop());

  dns::over_tls net(plain, {{.address = "10.0.0.20", .name = "dns.example"}},
                    {.authorities = roots, .clock = clock});
  web::client web(net, {.authorities = roots, .clock = clock});
  auto page = co_await web.get("https://clinic.example/today");
  std::println("{}", co_await page.text());
}
// guide: end

int main() {
  net::testing::office home;
  net::testing::office_board board(home);
  private_office clinic(home);
  clinic.page = "2 white, 1 blue";
  io::cancel_source evening;
  home.loop.spawn(clinic.run(evening.token()));
  net::machine net(board, {.hostname = "pill-box"});
  const auto roots = clinic.roots(); // in the program's own image, on a real one
  net::run(net, [&](auto& plain) { return fill(plain, roots); });
  home.finish(evening);
  std::println("(the home's name server was asked {} times)", home.name_server.queries);
}

// When a clinic is open, as its web page says, without telling the network that somebody asked for
// the clinic's name: the program that clinic.cpp runs on this system's network, and
// clinic_test.cpp on one that it makes up.
#pragma once

#include <print>
#include <vtr/dns/over_tls.hpp>
#include <vtr/web/client.hpp>

using namespace vtr;

// guide: program
task<void> show_hours(auto& net) {
  web::client web(net);
  auto page = co_await web.get("https://clinic.example/hours");
  if (page.ok())
    std::print("{}", co_await page.text());
  else
    std::println("{}", page.reason()); // 404 Not Found
}

task<void> show_hours_in_private(auto& plain, dns::tls_server server) {
  dns::over_tls net(plain, {server});
  co_await show_hours(net);
}
// guide: end

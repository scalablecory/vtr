// The printers in this computer's network, as a person would name them.
#pragma once

#include <format>
#include <string>
#include <string_view>
#include <vtr/neighbors/find_services.hpp>

// A line for each.
vtr::task<std::string> list_printers(auto& net) {
  const auto printers = co_await vtr::net::find_services(net, vtr::net::kind::printers);
  if (printers.empty())
    co_return "no printer answered\n";
  std::string lines;
  for (const vtr::net::service& printer : printers) {
    const std::string_view model = printer.text["ty"].value_or(""); // some leave it empty
    lines += std::format("{}, a {}, at {}\n", printer.name, model.empty() ? "printer" : model,
                         vtr::io::text(printer.address).c_str());
  }
  co_return lines;
}

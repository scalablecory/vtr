// The printers in this computer's network, as a person would name them.
#pragma once

#include <print>
#include <vtr/neighbors/find_services.hpp>

vtr::task<void> say_printers(auto& net) {
  const auto printers = co_await vtr::net::find_services(net, vtr::net::kind::printers);
  if (printers.empty())
    std::println("no printer answered");
  for (const vtr::net::service& printer : printers)
    std::println("{}, a {}, at {}", printer.name, printer.text["ty"].value_or("printer"),
                 vtr::io::text(printer.address).c_str());
}

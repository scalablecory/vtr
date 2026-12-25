// A program that says where it died, when nobody catches an exception.
#include <cstdio>
#include <string>
#include <vtr/throw_trace/print.hpp>

int port_from(const std::string& setting) { return std::stoi(setting) + 1; }

int main() {
  vtr::throw_trace::print_uncaught(); // from here on
  std::printf("port %d\n", port_from("eighty"));
}

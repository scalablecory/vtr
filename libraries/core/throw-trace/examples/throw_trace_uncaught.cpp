// A program that says where it died, when nobody catches an exception.
#include "print_trace.hpp"

#include <cstdlib>
#include <string>

[[gnu::noinline]] int port_from(const std::string& setting) { return std::stoi(setting) + 1; }

// guide: handler
[[noreturn]] void say_where() {
  if (const auto thrown = std::current_exception())
    try {
      std::rethrow_exception(thrown);
    } catch (const std::exception& e) {
      std::printf("nobody caught this: %s\n", e.what());
      print_trace(e);
    } catch (...) { // no std::exception, so there is nothing to print
    }
  std::fflush(stdout);
  std::_Exit(1);
}

int main() {
  std::set_terminate(say_where);
  std::printf("port %d\n", port_from("eighty"));
}
// guide: end

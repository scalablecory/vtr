// A program that says where it died, when nobody catches an exception.
#include "print_trace.hpp"

#include <cstdlib>
#include <string>

[[gnu::noinline]] int port_from(const std::string& setting) { return std::stoi(setting) + 1; }

// guide: handler
std::terminate_handler usual; // prints the type and what(), and ends with abort()

[[noreturn]] void say_where() {
  if (std::current_exception()) // none where a std::thread was not joined, for example
    try {
      throw;
    } catch (const std::exception& e) {
      print_trace(e, stderr);
    } catch (...) { // no std::exception: it has no trace that one can ask for
    }
  usual();
  std::abort();
}

int main() {
  usual = std::set_terminate(say_where);
  std::printf("port %d\n", port_from("eighty"));
}
// guide: end

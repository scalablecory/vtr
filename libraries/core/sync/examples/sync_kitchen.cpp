// A kitchen timer. Type "tea 180" and "egg 300", as many as you like; Ctrl-D, on Windows
// Ctrl-Z and Enter, says that no more will come.
#include "kitchen.hpp"

#include <iostream>
#include <sstream>
#include <string>
#include <vtr/core/output.hpp>
#include <vtr/exec/program.hpp>

// guide: thread
void read_keyboard(orders::sender& out) {
  for (std::string line; std::getline(std::cin, line);) { // waits for a person
    dish next{};
    if (!(std::istringstream(line) >> next.name >> next.seconds))
      std::cerr << "a dish and its seconds, please: tea 180\n";
    else if (!out.send(next))
      return; // nobody listens any more
  }
}

task<void> start(exec::program& here) {
  orders typed(here);
  typed.start(read_keyboard); // on a thread of its own
  co_await kitchen(here.loop(), typed);
}

int main() {
  exec::run(start);
  return end_of_output(); // 1 when a full disk did not take all of it
}
// guide: end

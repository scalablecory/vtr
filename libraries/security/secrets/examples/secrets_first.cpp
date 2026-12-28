// The code that opens the garage from a phone: drawn when the program starts for the first time,
// and the same one ever after, in a file that nobody else on this computer can read.
#include <print>
#include <string>
#include <string_view>
#include <vtr/random/generator.hpp>
#include <vtr/random/system.hpp>
#include <vtr/secrets/system.hpp>

using namespace vtr;

secrets::bytes new_code() {
  auto luck = random::generator::from(random::system_source{});
  secrets::bytes code(12);
  for (std::byte& one : code)
    one = static_cast<std::byte>('0' + luck.below(10));
  return code;
}

int main() try {
  const auto code = secrets::read_or_make("garage.code", new_code);
  std::println("Type this into the app on your phone: {}", code.text());
} catch (const failure& e) { // others can read it, the disk is full, ...
  std::println("garage.code: {}", e.what());
  return 1;
}

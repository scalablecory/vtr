// A weather service gives each customer a token. The program asks for it once, does not show it,
// and keeps it. `secrets_token new` puts another one in its place.
#include <print>
#include <string_view>
#include <vtr/secrets/system.hpp>

using namespace vtr;

// guide: ask
// Typed or pasted once, by a person or a script, and read back in each run after that.
secrets::bytes token() {
  return secrets::read_or_make("weather.token", [] {
    return secrets::ask_passphrase("The token from your weather account: ");
  });
}
// guide: end

// guide: change
void change_token() {
  const auto mine = secrets::lock("weather.token"); // one at a time, until this returns
  if (!mine) {
    std::println("another window is changing it");
    return;
  }
  const auto fresh = secrets::ask_passphrase("The new token: ");
  if (fresh.empty())
    std::println("nothing was typed, so the old one stays");
  else
    secrets::replace("weather.token", fresh);
}
// guide: end

int main(int argc, char** argv) try {
  if (argc > 1 && std::string_view(argv[1]) == "new")
    change_token();
  // Never the token itself: what a program prints is soon in a log.
  std::println("asking for the weather with a token of {} letters", token().size());
} catch (const failure& e) {
  std::println("weather.token: {}", e.what());
  return 1;
}

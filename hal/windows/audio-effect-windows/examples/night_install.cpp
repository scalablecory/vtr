// Installs Night on the default output, or removes it: "night_install remove", which is also what
// Windows' settings run. It changes the computer that it runs on.
#include "night.hpp"

#include <cstdio>
#include <string_view>
#include <vtr/audio_effect/installation.hpp>

#pragma clang diagnostic ignored "-Wc23-extensions" // #embed
constexpr unsigned char dll[] = {
#embed "night.dll"
};

int main(int count, char** given) {
  const bool removes = count > 1 && std::string_view(given[1]) == "remove";
  try {
    vtr::audio_effect::installation its(
        vtr::audio_effect::package_of<night>("1.0", std::as_bytes(std::span(dll))));
    if (removes)
      its.remove();
    else
      its.install(vtr::audio_effect::default_output());
  } catch (const vtr::failure& e) { // everything is as it was, or `remove` can go on
    std::printf("It did not work: %s.\n", e.what());
    return 1;
  }
  std::puts(removes ? "Night is gone." : "Night is on.");
}

// "night_install install" puts Night onto the default output, and "night_install remove", which is
// also what Windows' settings run, takes it away. Both change the computer that they run on.
#include "../examples/night.hpp"

#include <cstdio>
#include <string_view>
#include <vtr/audio_effect/installation.hpp>

#pragma clang diagnostic ignored "-Wc23-extensions" // #embed
constexpr unsigned char dll[] = {
#embed "night.dll"
};

int main(int count, char** given) {
  const std::string_view word = count > 1 ? given[1] : "";
  const bool removes = word == "remove";
  if (!removes && word != "install") {
    std::puts("Nothing was changed. Say \"install\" or \"remove\".");
    return 0;
  }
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

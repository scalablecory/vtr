// A box goes into a cellar for ten years. How many of the authorities that it trusts today
// are still good on its last day, if nobody ever updates it?
#include <chrono>
#include <cstdio>
#include <vtr/core/failure.hpp>
#include <vtr/x509/system_anchors.hpp>

using namespace std::chrono;

int main() try {
  const vtr::x509::certificate_list trusted = vtr::x509::system_anchors();
  const sys_seconds last_day = floor<seconds>(system_clock::now()) + years(10);
  int still_good = 0;
  for (const auto& authority : trusted.certificates())
    still_good += sys_seconds(seconds(authority.not_after)) >= last_day ? 1 : 0;
  std::printf("%zu authorities are trusted here today\n", trusted.certificates().size());
  std::printf("%d of them in ten years\n", still_good);
} catch (const vtr::failure& e) { // no list: every server would look like a false one
  std::fprintf(stderr, "%s\n", e.what());
  return 1;
}

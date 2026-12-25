// A call through an interface that the test's engine gave, which its watch must notice in the
// audio call: here to Windows' log. The table of imports does not see it.
#include "../src/testing_fakes.hpp"
#include "../src/testing_watch.hpp"
#include <cstdio>

int main() {
  namespace fake = vtr::audio_effect::testing;
  fake::fake_log log;
  fake::import_watch watch(GetModuleHandleW(nullptr));
  log.ApoLog(APO_LOG_LEVEL_INFO, L"%hs", "before");
  std::printf("%zu line, and nobody minds\n", log.lines().size());
  watch.arm();
  log.ApoLog(APO_LOG_LEVEL_INFO, L"%hs", "within");
  watch.disarm();
  std::printf("nobody noticed\n");
}

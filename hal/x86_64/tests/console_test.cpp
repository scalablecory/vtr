// Host test of the console's formatter (console.cpp built for the host): formatting into a
// buffer touches no port, and format(nullptr, 0, ...) only counts (the size query). A port
// access here would be a privileged instruction in user mode and kill the test.
#include <cstring>
#include <vtr/testing/testing.hpp>
#include <vtr/x86_64/x86_64.hpp>

using namespace vtr;

TEST_CASE("console: format writes into its buffer and truncates with a NUL") {
  char buf[32];
  CHECK_EQ(x86_64::format(buf, sizeof buf, "x=%d %s %x", 42, "ok", 0xbeefu), 12u);
  CHECK(std::strcmp(buf, "x=42 ok beef") == 0);
  char small[5];
  CHECK_EQ(x86_64::format(small, sizeof small, "%d", 123456), 4u);
  CHECK(std::strcmp(small, "1234") == 0);
}

TEST_CASE("console: format(nullptr, 0) counts without writing anywhere") {
  // Phase 7 review: a null buffer meant "the serial port", so the size query wrote to COM1.
  CHECK_EQ(x86_64::format(nullptr, 0, "x=%d", 42), 0u);
}

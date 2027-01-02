// panics_with (panics.hpp): the child's stderr, without the line QEMU user mode prints on the
// stderr of an emulated process that aborts (the emulated presets, such as linux-aarch64).
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>

namespace {
constexpr char emulator_line[] = "qemu: uncaught target signal 6 (Aborted) - core dumped\n";
} // namespace

TEST_CASE("panics_with: the emulator's line after the child's text on an abort is dropped") {
  const auto [aborted, text] = vtr::testing::panics_with([] {
    std::fputs("first\n", stderr);
    std::fputs(emulator_line, stderr);
    std::abort();
  });
  CHECK(aborted);
  CHECK_EQ(text, std::string("first\n"));
}

TEST_CASE("panics_with: the emulator's line stays when the child writes more after it") {
  const auto [aborted, text] = vtr::testing::panics_with([] {
    std::fputs(emulator_line, stderr);
    std::fputs("last\n", stderr);
    std::abort();
  });
  CHECK(aborted);
  CHECK_EQ(text, std::string(emulator_line) + "last\n");
}

TEST_CASE("panics_with: a line like the emulator's without the core-dumped ending stays") {
  const auto [aborted, text] = vtr::testing::panics_with([] {
    std::fputs("qemu: uncaught target signal 6 (Aborted)\n", stderr);
    std::abort();
  });
  CHECK(aborted);
  CHECK_EQ(text, std::string("qemu: uncaught target signal 6 (Aborted)\n"));
}

TEST_CASE("panics_with: a child that does not abort keeps its lines") {
  const auto [aborted, text] = vtr::testing::panics_with([] { std::fputs(emulator_line, stderr); });
  CHECK(!aborted);
  CHECK_EQ(text, std::string(emulator_line));
}

TEST_CASE("panics_saying: true for an abort with the text, and for nothing less") {
  using vtr::testing::panics_saying;
  CHECK(panics_saying("two", [] {
    std::fputs("one two three\n", stderr);
    std::abort();
  }));
  CHECK(!panics_saying("four", [] {
    std::fputs("one two three\n", stderr);
    std::abort();
  }));
  CHECK(!panics_saying("two", [] { std::fputs("one two three\n", stderr); }));
}

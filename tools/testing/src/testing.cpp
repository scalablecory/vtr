#include <vtr/testing/testing.hpp>

#include <csetjmp>
#include <cstdio>
#include <unistd.h>

// Defined by the LLVM profile runtime in coverage builds, absent (null) otherwise.
extern "C" __attribute__((weak)) int __llvm_profile_write_file(void);

namespace vtr::testing {
namespace {
test_case* head = nullptr;
test_case** tail = &head;
std::size_t failure_count = 0;
bool current_failed = false;
std::jmp_buf abort_point;
} // namespace

void register_test(test_case* t) noexcept {
  *tail = t;
  tail = &t->next;
}
test_case* first_test() noexcept { return head; }

void write(std::string_view s) noexcept { std::fwrite(s.data(), 1, s.size(), stderr); }
void write_int(long long v) noexcept { std::fprintf(stderr, "%lld", v); }

void report_failure(std::string_view expr, std::source_location loc) noexcept {
  ++failure_count;
  current_failed = true;
  std::fprintf(stderr, "%s:%u: check failed: %.*s\n", loc.file_name(),
               static_cast<unsigned>(loc.line()), static_cast<int>(expr.size()), expr.data());
}

[[noreturn]] void abort_test() noexcept { std::longjmp(abort_point, 1); }

std::size_t failures() noexcept { return failure_count; }

[[noreturn]] void exit_child(int code) noexcept {
  if (__llvm_profile_write_file)
    (void)__llvm_profile_write_file();
  ::_exit(code);
}

int run_all(std::string_view filter, bool list_only) noexcept {
  int failed = 0;
  int ran = 0;
  for (test_case* t = head; t; t = t->next) {
    if (!filter.empty() && t->name.find(filter) == std::string_view::npos)
      continue;
    if (list_only) {
      std::fprintf(stderr, "%.*s\n", static_cast<int>(t->name.size()), t->name.data());
      continue;
    }
    current_failed = false;
    ++ran;
    // REQUIRE failures longjmp here. Tests must not rely on destructors running after a
    // failed REQUIRE (resources may leak in that case; the run is already failing).
    if (setjmp(abort_point) == 0)
      t->fn();
    if (current_failed) {
      ++failed;
      std::fprintf(stderr, "FAILED: %.*s\n", static_cast<int>(t->name.size()), t->name.data());
    }
  }
  if (!list_only)
    std::fprintf(stderr, "%d test(s), %d failed\n", ran, failed);
  return failed;
}

} // namespace vtr::testing

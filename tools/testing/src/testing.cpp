#include <vtr/testing/testing.hpp>

#include <csetjmp>
#include <cstdio>
#ifdef _WIN32
#include "child_windows.hpp"
#include <process.h>
#else
#include <unistd.h>

// Defined by the LLVM profile runtime in coverage builds, absent (null) otherwise.
extern "C" __attribute__((weak)) int __llvm_profile_write_file(void);
#endif

namespace vtr::testing {
namespace {
test_case* head = nullptr;
test_case** tail = &head;
std::size_t failure_count = 0;
bool current_failed = false;
std::jmp_buf abort_point;
int ran_count = 0;
int skipped_count = 0;
} // namespace

void register_test(test_case* t) noexcept {
  *tail = t;
  tail = &t->next;
}
test_case* first_test() noexcept { return head; }

void write(std::string_view s) noexcept { std::fwrite(s.data(), 1, s.size(), stderr); }
void write_int(long long v) noexcept { std::fprintf(stderr, "%lld", v); }

void report_failure(std::string_view expr, std::source_location loc) noexcept {
#ifdef _WIN32
  if (replaying_child())
    return; // the parent reported it
#endif
  ++failure_count;
  current_failed = true;
  std::fprintf(stderr, "%s:%u: check failed: %.*s\n", loc.file_name(),
               static_cast<unsigned>(loc.line()), static_cast<int>(expr.size()), expr.data());
}

[[noreturn]] void abort_test() noexcept { std::longjmp(abort_point, 1); }

[[noreturn]] void skip_test(std::string_view why) noexcept {
  std::fprintf(stderr, "skipped: %.*s\n", static_cast<int>(why.size()), why.data());
  std::longjmp(abort_point, 2);
}

std::size_t failures() noexcept { return failure_count; }

[[noreturn]] void exit_child(int code) noexcept {
#ifndef _WIN32
  if (__llvm_profile_write_file)
    (void)__llvm_profile_write_file();
#endif
  ::_exit(code);
}

namespace {
// Runs one case; returns 0, or what the case's longjmp carried: 1 for a REQUIRE failure,
// 2 for a SKIP. Tests must not rely on destructors running after either (resources may
// leak then). A function of its own, never inlined, so that no local of run_all's loop
// lives across the setjmp: a longjmp may leave such a local indeterminate (C11 7.13.2.1),
// which GCC's -Wclobbered reports when optimizing.
[[gnu::noinline]] int run_one(test_case* t) noexcept {
  const int jumped = setjmp(abort_point);
#ifdef _WIN64
  // With the frame setjmp saved, longjmp unwinds the stack to it as an exception would, and
  // the noexcept functions it starts in would end the process. Without one it only
  // restores the registers, as it does elsewhere.
  if (jumped == 0)
    reinterpret_cast<_JUMP_BUFFER*>(abort_point)->Frame = 0;
#endif
  if (jumped == 0)
    t->fn();
  return jumped;
}
} // namespace

#ifdef _WIN32
void run_child_case(unsigned position) noexcept {
  for (test_case* t = head; t; t = t->next)
    if (position-- == 0) {
      run_one(t);
      break;
    }
}
#endif

int run_all(std::string_view filter, bool list_only, unsigned shard, unsigned shards) noexcept {
  int failed = 0;
  ran_count = 0;
  skipped_count = 0;
  unsigned index = 0;
  for (test_case* t = head; t; t = t->next) {
    const unsigned position = index++;
    if (shards > 1 && position % shards != shard)
      continue;
    if (!filter.empty() && t->name.find(filter) == std::string_view::npos)
      continue;
    if (list_only) {
      std::fprintf(stderr, "%.*s\n", static_cast<int>(t->name.size()), t->name.data());
      continue;
    }
    current_failed = false;
#ifdef _WIN32
    child_case_begins(position);
#endif
    ++ran_count;
    const int jumped = run_one(t);
    if (current_failed) {
      ++failed;
      std::fprintf(stderr, "FAILED: %.*s\n", static_cast<int>(t->name.size()), t->name.data());
    } else if (jumped == 2) {
      ++skipped_count;
      std::fprintf(stderr, "SKIPPED: %.*s\n", static_cast<int>(t->name.size()), t->name.data());
    }
  }
  if (!list_only) {
    if (skipped_count)
      std::fprintf(stderr, "%d test(s), %d failed, %d skipped\n", ran_count, failed, skipped_count);
    else
      std::fprintf(stderr, "%d test(s), %d failed\n", ran_count, failed);
  }
  return failed;
}

int last_ran() noexcept { return ran_count; }
int last_skipped() noexcept { return skipped_count; }

int exit_status(int failed, bool list_only) noexcept {
  if (list_only)
    return 0;
  if (failed)
    return 1;
  if (ran_count == 0) {
    std::fprintf(stderr, "no test case ran (a filter that matches nothing?)\n");
    return 1;
  }
  return skipped_count == ran_count ? skip_exit_code : 0;
}

} // namespace vtr::testing

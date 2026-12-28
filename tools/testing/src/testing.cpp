#include "child.hpp"

#include <vtr/testing/testing.hpp>

#include <atomic>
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
// Who takes the checks that fail in a run of sim::search, which is on a thread of its own:
// abort_test could not jump from there to the test case. The same lines are in
// libraries/io/simulation/src/search.cpp, and nothing else ties the two together, so that
// neither needs the other to be built. Null outside a search. In one, `here()` says whether
// the calling thread is in a run, and `failed` ends that run and does not return. `in_child()`
// is called in a child process of a run (panics.hpp): nobody waits there for a run that stays
// as it is.
struct check_taker {
  bool (*here)() noexcept;
  void (*failed)(std::string_view what, std::string_view values, std::source_location at) noexcept;
  void (*in_child)() noexcept;
};
inline std::atomic<const check_taker*> takes_checks{nullptr};

namespace {
const check_taker* taker_here() noexcept {
  const check_taker* const taker = takes_checks.load();
  return taker != nullptr && taker->here() ? taker : nullptr;
}
// What detail_print_pair writes for a taker, before the check is reported.
char taken_values[256];
std::size_t taken_size = 0;

test_case* head = nullptr;
test_case** tail = &head;
std::size_t failure_count = 0;
bool current_failed = false;
std::jmp_buf abort_point;
bool child_of_a_run = false; // child_begins() said so: abort_point is another thread's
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

void write_value(std::string_view s) noexcept {
#ifdef _WIN32
  if (replaying_child())
    return; // as report_failure
#endif
  if (taker_here() == nullptr)
    return write(s);
  s = s.substr(0, sizeof taken_values - taken_size);
  s.copy(taken_values + taken_size, s.size());
  taken_size += s.size();
}
void write_value(long long v) noexcept {
  char digits[24];
  write_value(std::string_view(
      digits, static_cast<std::size_t>(std::snprintf(digits, sizeof digits, "%lld", v))));
}
bool values_first() noexcept { return taker_here() != nullptr; }

void report_failure(std::string_view expr, std::source_location loc) noexcept {
  if (const check_taker* const taker = taker_here()) {
    std::string_view values(taken_values, taken_size);
    taken_size = 0;
    if (values.starts_with("    values: ") && values.ends_with('\n'))
      values = values.substr(12, values.size() - 13);
    taker->failed(expr, values, loc);
  }
#ifdef _WIN32
  if (replaying_child())
    return; // the parent reported it
#endif
  ++failure_count;
  current_failed = true;
  std::fprintf(stderr, "%s:%u: check failed: %.*s\n", loc.file_name(),
               static_cast<unsigned>(loc.line()), static_cast<int>(expr.size()), expr.data());
}

void child_begins() noexcept {
  if (const check_taker* const taker = taker_here()) {
    taker->in_child();
    takes_checks = nullptr;
    child_of_a_run = true;
  }
}

[[noreturn]] void abort_test() noexcept {
  if (child_of_a_run)
    exit_child(1);
  std::longjmp(abort_point, 1);
}

[[noreturn]] void skip_test(std::string_view why) noexcept {
  if (const check_taker* const taker = taker_here())
    taker->failed("a test that cannot run here says SKIP before its search", why, {});
  std::fprintf(stderr, "skipped: %.*s\n", static_cast<int>(why.size()), why.data());
  if (child_of_a_run)
    exit_child(1);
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

// The single-instance pool's misuse checks, which exist only with VTR_DEBUG_CHECKS: in
// every other build its deallocate does nothing and a second live allocation overlaps the
// first (the README's hazard). This binary is its own translation unit, so defining the
// macro here changes no other test's pool.
#define VTR_DEBUG_CHECKS 1

#include <cstddef>
#include <sys/wait.h>
#include <unistd.h>
#include <vtr/allocators/single_instance.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr::alloc;

namespace {
template <class F>
bool dies(F f) {
  const ::pid_t pid = ::fork();
  if (pid == 0) {
    f();
    vtr::testing::exit_child(0);
  }
  int status = 0;
  ::waitpid(pid, &status, 0);
  return !(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}
} // namespace

static_assert(!deallocate_is_noop<single_instance_pool<>>); // it clears its mark

TEST_CASE("single-instance checks: one allocation after another is fine") {
  single_instance_pool<> s;
  for (int i = 0; i < 4; ++i) {
    void* p = s.allocate(100);
    REQUIRE(p);
    s.deallocate(p, 100);
  }
  void* big = s.allocate(1000); // a replacement while nothing is live
  REQUIRE(big);
  s.deallocate(big, 1000);
  CHECK_EQ(s.acquisitions(), 2u);
}

TEST_CASE("single-instance checks: a second live allocation panics") {
  CHECK(dies([] {
    single_instance_pool<> s;
    (void)s.allocate(100);
    (void)s.allocate(100); // would overlap the first
    vtr::testing::exit_child(0);
  }));
  CHECK(dies([] {
    single_instance_pool<> s;
    (void)s.allocate(100);
    (void)s.allocate(1000); // a replacement would free the live block
    vtr::testing::exit_child(0);
  }));
}

TEST_CASE("single-instance checks: destroying the pool with its block live panics") {
  CHECK(dies([] {
    { // the block's user must end first
      single_instance_pool<> s;
      (void)s.allocate(100);
    }
    vtr::testing::exit_child(0);
  }));
}

TEST_CASE("single-instance checks: freeing a pointer it did not give panics") {
  CHECK(dies([] {
    single_instance_pool<> s;
    void* p = s.allocate(100);
    s.deallocate(static_cast<std::byte*>(p) + 16, 100);
    vtr::testing::exit_child(0);
  }));
}

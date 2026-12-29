// A program on every core of a system that starts some of its threads and then no more: this
// program's pthread_create stands before the C library's. Not under a sanitizer, which has its own
// there.
#include <atomic>
#include <cerrno>
#include <dlfcn.h>
#include <pthread.h>
#include <unistd.h>
#include <vtr/core/failure.hpp>
#include <vtr/net/system_cores.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

std::atomic<int> asked = 0;
std::atomic<int> refuses_the = 0; // which call since; 0 for none

} // namespace

// NOLINTNEXTLINE(readability-inconsistent-declaration-parameter-name)
extern "C" int pthread_create(pthread_t* made, const pthread_attr_t* how, void* (*body)(void*),
                              void* with) noexcept {
  if (++asked == refuses_the) {
    ::usleep(20'000); // the threads before it would begin meanwhile
    return EAGAIN;
  }
  using call = int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
  static const call next = reinterpret_cast<call>(::dlsym(RTLD_NEXT, "pthread_create"));
  return next(made, how, body, with);
}

TEST_CASE("net-linux threads: when the last cannot be started no program begins") {
  if (net::usable_cores() < 3)
    SKIP("fewer than three processors here");
  std::atomic<int> began = 0;
  bool refused = false;
  asked = 0;
  refuses_the = 3; // the one that accepts, the second core, the third
  try {
    net::run_on_every_core(
        net::at_most{3},
        [](auto& net, std::atomic<int>& programs) -> task<void> {
          ++programs;
          (void)co_await net.loop().sleep_for(1_ms);
        },
        began);
  } catch (const out_of_space& e) {
    refused = e.is(errc::no_space);
  }
  refuses_the = 0;
  CHECK_EQ(asked.load(), 3);
  CHECK(refused);
  CHECK_EQ(began.load(), 0);
}

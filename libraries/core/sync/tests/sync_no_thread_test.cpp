// A system that has no thread left for a crew or a box. This program's pthread_create, which
// std::thread calls, refuses from a certain call on; and it counts what the threads block of
// the signals.
#include <atomic>
#include <cerrno>
#include <csignal>
#include <dlfcn.h>
#include <pthread.h>
#include <vtr/core/failure.hpp>
#include <vtr/exec/program.hpp>
#include <vtr/sync/mailbox.hpp>
#include <vtr/sync/workers.hpp>
#include <vtr/testing/testing.hpp>

using namespace vtr;

namespace {
int still_there = 1'000; // threads that the system still has
int made = 0;
} // namespace

extern "C" int pthread_create(pthread_t* out_thread, const pthread_attr_t* how,
                              void* (*body)(void*), void* with) noexcept {
  using create = int (*)(pthread_t*, const pthread_attr_t*, void* (*)(void*), void*);
  static const auto real = reinterpret_cast<create>(::dlsym(RTLD_NEXT, "pthread_create"));
  if (still_there == 0)
    return EAGAIN;
  --still_there;
  ++made;
  return real(out_thread, how, body, with);
}

TEST_CASE("sync no thread: a crew that gets three of four has none, and says out_of_space") {
  exec::run([](exec::program& here) -> task<void> {
    still_there = 3;
    made = 0;
    bool refused = false;
    try {
      const sync::workers crew(here, 4);
    } catch (const out_of_space& failure) {
      refused = failure.code() == errc::no_space;
    }
    CHECK(refused);
    CHECK_EQ(made, 3); // it went through here
    still_there = 1'000;
    sync::workers crew(here, 4);
    CHECK_EQ(co_await crew.run([] { return 1; }), 1);
  });
}

TEST_CASE("sync no thread: a box that gets none destroys the work, and works on") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    still_there = 0;
    bool refused = false;
    try {
      box.start([](auto& out) { (void)out.send(1); });
    } catch (const out_of_space& failure) {
      refused = failure.code() == errc::no_space;
    }
    CHECK(refused);
    CHECK(!co_await box.receive()); // the sender that it had made has gone
    still_there = 1'000;
    box.start([](auto& out) { (void)out.send(2); });
    CHECK_EQ(co_await box.receive(), std::optional(2));
  });
}

TEST_CASE("sync no thread: a thread of ours takes no signal but those of a fault") {
  exec::run([](exec::program& here) -> task<void> {
    sync::workers crew(here);
    const auto blocked = [](int which) {
      sigset_t now;
      pthread_sigmask(SIG_SETMASK, nullptr, &now);
      return sigismember(&now, which) == 1;
    };
    CHECK(co_await crew.run([&] { return blocked(SIGINT) && blocked(SIGCHLD); }));
    CHECK(!co_await crew.run([&] { return blocked(SIGSEGV) || blocked(SIGABRT); }));
    CHECK(!blocked(SIGINT)); // here nothing changed
  });
}

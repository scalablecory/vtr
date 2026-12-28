// A system that has no thread left for a crew or a box. This program's pthread_create, which
// std::thread calls, refuses from a certain call on. And which signals our threads block.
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
int joined = 0;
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
extern "C" int pthread_join(pthread_t which, void** out_answer) {
  using join = int (*)(pthread_t, void**);
  static const auto real = reinterpret_cast<join>(::dlsym(RTLD_NEXT, "pthread_join"));
  ++joined;
  return real(which, out_answer);
}

TEST_CASE("sync no thread: a crew that gets three of four has none, and says out_of_space") {
  exec::run([](exec::program& here) -> task<void> {
    still_there = 3;
    made = 0;
    joined = 0;
    bool refused = false;
    try {
      const sync::workers crew(here, 4);
    } catch (const out_of_space& failure) {
      refused = failure.code() == errc::no_space;
    }
    CHECK(refused);
    CHECK_EQ(made, 3); // it went through here
    CHECK_EQ(joined, 3);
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

TEST_CASE("sync no thread: a box joins the threads that are over when it starts another") {
  exec::run([](exec::program& here) -> task<void> {
    sync::mailbox<int> box(here);
    joined = 0;
    for (int i = 0; i < 20; ++i) {
      box.start([](auto& out) { CHECK(out.send(1)); });
      CHECK_EQ(co_await box.receive(), std::optional(1));
      co_await here.loop().sleep_for(time::milliseconds(2)); // the thread ends
    }
    CHECK(joined >= 10); // each but the last, when no thread took its time
  });
  CHECK_EQ(joined, 20);
}

// A program that a job starts inherits what its thread blocks: with SIGTERM or SIGINT among
// them it could be ended by neither kill nor Ctrl-C.
TEST_CASE("sync no thread: a thread of ours blocks the signals that its maker blocks") {
  exec::run([](exec::program& here) -> task<void> {
    const auto blocked = [](int which) {
      sigset_t now;
      pthread_sigmask(SIG_SETMASK, nullptr, &now);
      return sigismember(&now, which) == 1;
    };
    sigset_t one;
    sigset_t before;
    sigemptyset(&one);
    sigaddset(&one, SIGUSR1);
    pthread_sigmask(SIG_BLOCK, &one, &before);
    sync::workers crew(here);
    pthread_sigmask(SIG_SETMASK, &before, nullptr);
    CHECK(co_await crew.run([&] { return blocked(SIGUSR1); }));
    CHECK(!co_await crew.run([&] { return blocked(SIGINT) || blocked(SIGTERM); }));
  });
}

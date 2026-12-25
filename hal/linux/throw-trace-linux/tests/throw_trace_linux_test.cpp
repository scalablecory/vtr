// throw-trace-linux: which definition a lookup answers (and the abort when there is none),
// and that a program linked with the capture reaches the C++ runtime's throw and
// allocation through it (libstdc++.so's own throws included), from several threads at once.
#include <algorithm>
#include <array>
#include <atomic>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <dlfcn.h>
#include <exception>
#include <fstream>
#include <functional>
#include <iterator>
#include <malloc.h>
#include <new>
#include <stdexcept>
#include <string>
#include <string_view>
#include <sys/resource.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>
#include <vector>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/linux.hpp>
#include <vtr/throw_trace/print.hpp>
#include <vtr/throw_trace/trace.hpp>

namespace runtime = vtr::throw_trace::linux_runtime;

// NOLINTBEGIN(readability-identifier-naming,bugprone-reserved-identifier): the ABI's names
extern "C" {
// Defined only by this executable and exported (CMakeLists.txt): no object after it in
// the search order has it.
[[gnu::visibility("default"), gnu::used, gnu::noinline]] void vtr_throw_trace_linux_probe() {
  asm volatile("");
}
[[noreturn]] void __wrap___cxa_throw(void* object, std::type_info* type, void (*destroy)(void*));
void* __wrap___cxa_allocate_exception(std::size_t size) noexcept;
}
// NOLINTEND(readability-identifier-naming,bugprone-reserved-identifier)

namespace {

// The file name of the object holding `address`, or empty.
std::string_view object_of(const void* address) {
  Dl_info info{};
  if (dladdr(address, &info) == 0 || info.dli_fname == nullptr)
    return {};
  return info.dli_fname;
}

// libstdc++.so's own throws, each from inside the library.
[[gnu::noinline]] int call_at(const std::vector<int>& v) {
  const int got = v.at(5);
  asm volatile("");
  return got;
}
int (*volatile call_at_fn)(const std::vector<int>&) = call_at;
[[gnu::noinline]] void throw_bad_alloc() { std::__throw_bad_alloc(); }
void (*volatile throw_bad_alloc_fn)() = throw_bad_alloc;

} // namespace

TEST_CASE("throw-trace-linux: the runtime's __cxa_throw is found in the shared C++ runtime") {
  void* found =
      runtime::next_definition("__cxa_throw", reinterpret_cast<const void*>(&__wrap___cxa_throw));
  REQUIRE(found != nullptr);
  CHECK(found != reinterpret_cast<void*>(&__wrap___cxa_throw));
  // The program's own definition is the capture's: the one the dynamic linker binds.
  CHECK(dlsym(RTLD_DEFAULT, "__cxa_throw") == reinterpret_cast<void*>(&__wrap___cxa_throw));
  CHECK(object_of(found).find("libstdc++") != std::string_view::npos);
}

TEST_CASE("throw-trace-linux: the runtime's __cxa_allocate_exception is found beside it") {
  void* found = runtime::next_definition(
      "__cxa_allocate_exception", reinterpret_cast<const void*>(&__wrap___cxa_allocate_exception));
  REQUIRE(found != nullptr);
  CHECK(object_of(found).find("libstdc++") != std::string_view::npos);
}

TEST_CASE(
    "throw-trace-linux: a name defined only before the caller is found by the default search") {
  void* found = runtime::next_definition("vtr_throw_trace_linux_probe", nullptr);
  CHECK(found == reinterpret_cast<void*>(&vtr_throw_trace_linux_probe));
}

TEST_CASE("throw-trace-linux: the caller's own definition is never the answer") {
  CHECK(runtime::next_definition("vtr_throw_trace_linux_probe",
                                 reinterpret_cast<const void*>(&vtr_throw_trace_linux_probe)) ==
        nullptr);
}

TEST_CASE("throw-trace-linux: a name no object defines is not found") {
  CHECK(runtime::next_definition("vtr_throw_trace_linux_no_such_function", nullptr) == nullptr);
}

TEST_CASE(
    "throw-trace-linux: vector::at's throw from inside libstdc++.so is caught with its trace") {
  const std::vector<int> empty;
  bool caught = false;
  const auto before = vtr::throw_trace::counters().thrown;
  try {
    (void)call_at_fn(empty);
  } catch (const std::out_of_range& e) {
    caught = true;
    const auto r = vtr::throw_trace::find(e);
    REQUIRE(r.has_value());
    CHECK(r->count >= 2);
  }
  CHECK(caught);
  CHECK_EQ(vtr::throw_trace::counters().thrown - before, 1u);
}

TEST_CASE("throw-trace-linux: with no runtime definition the lookup writes its line and aborts") {
  int fds[2];
  REQUIRE(::pipe(fds) == 0);
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0) {
    ::dup2(fds[1], STDERR_FILENO);
    ::close(fds[0]);
    (void)runtime::definition_or_abort("vtr_throw_trace_linux_no_such_function", nullptr);
    ::_exit(0); // returned: the test sees a normal exit
  }
  ::close(fds[1]);
  std::string err;
  char buf[256];
  for (ssize_t n; (n = ::read(fds[0], buf, sizeof buf)) > 0;)
    err.append(buf, static_cast<std::size_t>(n));
  ::close(fds[0]);
  int status = 0;
  REQUIRE(::waitpid(child, &status, 0) == child);
  CHECK(WIFSIGNALED(status));
  CHECK_EQ(WIFSIGNALED(status) ? WTERMSIG(status) : 0, SIGABRT);
  CHECK_EQ(err, std::string("throw-trace: no C++ runtime definition of "
                            "vtr_throw_trace_linux_no_such_function\n"));
  // A name that is defined is answered, as next_definition answers it.
  CHECK(runtime::definition_or_abort("vtr_throw_trace_linux_probe", nullptr) ==
        reinterpret_cast<void*>(&vtr_throw_trace_linux_probe));
}

namespace {
// Throws and catches `rounds` times, counting the catches whose record find() answers.
[[gnu::noinline]] void throw_runtime_error(int round) {
  throw std::runtime_error(round % 2 == 0 ? "even" : "odd");
}
void (*volatile throw_runtime_error_fn)(int) = throw_runtime_error;
struct retained_large_error : std::exception {
  std::array<std::uintptr_t, 64> payload{};
};
[[gnu::noinline]] void throw_retained_large() { throw retained_large_error{}; }
void (*volatile throw_retained_large_fn)() = throw_retained_large;
void throw_and_find(int rounds, std::atomic<int>& found, std::atomic<int>& missed) {
  for (int i = 0; i < rounds; ++i) {
    try {
      throw_runtime_error_fn(i);
    } catch (const std::exception& e) {
      (vtr::throw_trace::find(e) ? found : missed).fetch_add(1);
    }
  }
}
} // namespace

TEST_CASE("throw-trace-linux: each thread finds the records of its own throws") {
  constexpr int threads = 8, rounds = 2000;
  std::atomic<int> found{0}, missed{0};
  const auto before = vtr::throw_trace::counters().thrown;
  std::vector<std::thread> workers;
  for (int t = 0; t < threads; ++t)
    workers.emplace_back(throw_and_find, rounds, std::ref(found), std::ref(missed));
  for (std::thread& w : workers)
    w.join();
  CHECK_EQ(found.load(), threads * rounds);
  CHECK_EQ(missed.load(), 0);
  // The counters are the calling thread's: the workers' throws are not this thread's.
  CHECK_EQ(vtr::throw_trace::counters().thrown, before);
}

TEST_CASE("throw-trace-linux: threads that hold hundreds of exceptions at once lose no trace") {
  constexpr int threads = 8, held_by_each = 300;
  std::atomic<int> found{0}, missed{0}, waiting{0};
  std::vector<std::thread> all;
  for (int t = 0; t < threads; ++t)
    all.emplace_back([&] {
      std::vector<std::exception_ptr> held;
      for (int i = 0; i < held_by_each; ++i) {
        try {
          throw_runtime_error_fn(i);
        } catch (...) {
          held.push_back(std::current_exception());
        }
      }
      // Every thread's at once, so that the table holds all of them.
      ++waiting;
      while (waiting < threads)
        std::this_thread::yield();
      for (const std::exception_ptr& one : held) {
        const auto r = vtr::throw_trace::find(one);
        (r && r->count > 1 ? found : missed).fetch_add(1);
      }
    });
  for (std::thread& t : all)
    t.join();
  CHECK_EQ(found.load(), threads * held_by_each);
  CHECK_EQ(missed.load(), 0);
}

// ASan and TSan take memory of their own for each throw, which this child has not.
#if !defined(__SANITIZE_ADDRESS__) && !defined(__SANITIZE_THREAD__) &&                             \
    !__has_feature(address_sanitizer) && !__has_feature(thread_sanitizer)
TEST_CASE("throw-trace-linux: without memory for a record a throw goes on, and print says so") {
  const auto [aborted, text] = vtr::testing::panics_with([] {
    namespace trace = vtr::throw_trace;
    std::vector<std::exception_ptr> held;
    held.reserve(8000);
    // The heap goes on with 4 MiB that it has, and nobody gets more from the system.
    ::mallopt(M_MMAP_THRESHOLD, 32 << 20); // the most it takes
    ::mallopt(M_TRIM_THRESHOLD, 32 << 20);
    void* volatile memory = std::malloc(4 << 20); // volatile: or the compiler leaves both out
    std::free(memory);
    const ::rlimit none{0, 0};
    if (::setrlimit(RLIMIT_DATA, &none) != 0)
      return;
    // Other cases may have made the table larger: up to the first throw that finds it full.
    while (held.size() < held.capacity() && trace::counters().dropped == 0) {
      errno = 7;
      try {
        throw_runtime_error_fn(1);
      } catch (const std::exception& e) {
        if (trace::counters().dropped == 0)
          held.push_back(std::current_exception());
        else if (errno == 7 && held.size() >= trace::hosted_slots && !trace::find(e))
          trace::print(e);
      }
    }
    held[3] = nullptr;
    try {
      throw_runtime_error_fn(1);
    } catch (const std::exception& e) {
      if (trace::find(e))
        ::vtr::testing::exit_child(::write(STDERR_FILENO, "found again\n", 12) == 12 ? 0 : 1);
    }
  });
  CHECK(!aborted);
  CHECK_EQ(text,
           "std::runtime_error: odd\n  (no trace; throws that found no memory for theirs: 1)\n"
           "found again\n");
}
#endif

TEST_CASE("throw-trace-linux: without its names' table print gives addresses and the build id") {
  std::vector<std::string> lines;
  try {
    try {
      throw_runtime_error_fn(0);
    } catch (...) {
      std::throw_with_nested(std::runtime_error("odd one out"));
    }
  } catch (const std::exception& e) {
    vtr::throw_trace::print(e, [&](std::string_view line) { lines.emplace_back(line); });
  }
  REQUIRE(lines.size() > 4);
  CHECK_EQ(lines[0], "std::runtime_error: odd one out"); // read from the type's mangled name
  // What tools/symbolize/symbolize.py reads, once and before the first frame that needs it:
  // the id, and where the program was loaded.
  const std::string image = lines[1];
  CHECK(image.starts_with("image: build "));
  CHECK_EQ(std::ranges::count(lines, image), 1);
  CHECK_EQ(std::ranges::count(lines, "caused by std::runtime_error: even"), 1);
  CHECK(lines[2].starts_with("  #0 0x"));
  CHECK_EQ(lines[2].find('('), std::string::npos); // the program's own, in no other file
  const std::size_t at = image.find(" at 0x");
  REQUIRE(at != std::string::npos);
  const std::string_view id = std::string_view(image).substr(13, at - 13);
  // The same id in the file: the GNU note of type 3 (elf(5)): three words, the owner, the id.
  std::ifstream in("/proc/self/exe", std::ios::binary);
  const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  std::string note(16, '\0');
  const std::uint32_t words[] = {4, static_cast<std::uint32_t>(id.size() / 2), 3};
  std::memcpy(note.data(), words, sizeof words);
  std::memcpy(note.data() + sizeof words, "GNU", 4);
  const std::size_t noted = file.find(note);
  REQUIRE(noted != std::string::npos);
  std::string expected;
  for (const char c : file.substr(noted + note.size(), id.size() / 2)) {
    constexpr char digits[] = "0123456789abcdef";
    expected += digits[static_cast<unsigned char>(c) >> 4];
    expected += digits[static_cast<unsigned char>(c) & 15U];
  }
  CHECK_EQ(std::string(id), expected);
  Dl_info own{};
  REQUIRE(dladdr(reinterpret_cast<const void*>(&throw_runtime_error), &own) != 0);
  CHECK_EQ(std::strtoull(image.c_str() + at + 6, nullptr, 16),
           static_cast<unsigned long long>(reinterpret_cast<std::uintptr_t>(own.dli_fbase)));
}

TEST_CASE("throw-trace-linux: bad_alloc thrown inside libstdc++.so is caught with its trace") {
  bool caught = false;
  try {
    throw_bad_alloc_fn();
  } catch (const std::bad_alloc& e) {
    caught = true;
    CHECK(vtr::throw_trace::find(e).has_value());
  }
  CHECK(caught);
}

namespace {
// How the child `pid` ended: its exit status, or minus the signal that killed it.
int end_of(pid_t pid) {
  int status = 0;
  if (::waitpid(pid, &status, 0) != pid)
    return -1000;
  return WIFSIGNALED(status) ? -WTERMSIG(status) : WEXITSTATUS(status);
}
} // namespace

TEST_CASE("throw-trace-linux: a child of fork() throws, whatever other threads were doing") {
  std::atomic<bool> stop{false};
  std::vector<std::thread> workers;
  for (int t = 0; t < 6; ++t)
    workers.emplace_back([&stop] {
      while (!stop) {
        try {
          throw_runtime_error_fn(1);
        } catch (const std::exception&) {
        }
      }
    });
  int ended = 0, last = 0;
  for (; ended < 300 && last == 0; ++ended) {
    const pid_t child = ::fork();
    if (child == 0) { // none of the workers exists here
      ::alarm(5);
      try {
        throw_runtime_error_fn(ended);
      } catch (const std::exception&) {
        ::_exit(0);
      }
      ::_exit(1);
    }
    last = child < 0 ? -1000 : end_of(child);
  }
  stop = true;
  for (std::thread& w : workers)
    w.join();
  CHECK_EQ(last, 0); // minus SIGALRM: the child waited for ever
  CHECK_EQ(ended, 300);
}

namespace {
const std::exception* held_by_main = nullptr;
std::atomic<int> handled{0}, unanswered{0};
void find_in_handler(int) {
  if (!vtr::throw_trace::find(*held_by_main))
    unanswered.fetch_add(1);
  handled.fetch_add(1);
}
// Throws until 3000 signals have been answered, or one has not been for 5 s.
[[noreturn]] void throw_under_signals() {
  ::signal(SIGUSR1, find_in_handler);
  std::atomic<bool> stop{false};
  try {
    throw_runtime_error_fn(1);
  } catch (const std::exception& e) {
    held_by_main = &e;
    const pthread_t main_thread = ::pthread_self();
    std::thread sender([&stop, main_thread] {
      for (int sent = 1; sent <= 3000; ++sent) {
        ::pthread_kill(main_thread, SIGUSR1);
        const auto limit = std::chrono::steady_clock::now() + std::chrono::seconds(5);
        while (handled < sent)
          if (std::chrono::steady_clock::now() > limit)
            ::_exit(2); // the handler waits for the thread that it interrupted
      }
      stop = true;
    });
    while (!stop) {
      try {
        throw_runtime_error_fn(2);
      } catch (const std::exception& later) {
        (void)vtr::throw_trace::find(later);
      }
    }
    sender.join();
  }
  ::_exit(unanswered == 0 ? 0 : 3);
}
} // namespace

TEST_CASE("throw-trace-linux: a signal handler finds a trace, whatever its thread was doing") {
  const pid_t child = ::fork();
  REQUIRE(child >= 0);
  if (child == 0)
    throw_under_signals();
  CHECK_EQ(end_of(child), 0);
}

TEST_CASE("throw-trace-linux: retained trace crosses thread exit and final release") {
  std::exception_ptr held;
  vtr::throw_trace::record original;
  std::thread producer([&] {
    try {
      throw_runtime_error_fn(17);
    } catch (const std::exception& e) {
      held = std::current_exception();
      const auto r = vtr::throw_trace::find(e);
      REQUIRE(r.has_value());
      original = *r;
    }
  });
  producer.join();
  REQUIRE(held != nullptr);
  std::thread consumer([&] {
    for (int i = 0; i < 8; ++i) {
      try {
        throw_runtime_error_fn(i);
      } catch (const std::exception& e) {
        CHECK(vtr::throw_trace::find(e).has_value());
      }
    }
    try {
      std::rethrow_exception(held);
    } catch (const std::exception& e) {
      const auto r = vtr::throw_trace::find(e);
      REQUIRE(r.has_value());
      CHECK_EQ(r->object, original.object);
      CHECK_EQ(r->count, original.count);
      for (std::size_t i = 0; i < r->count; ++i)
        CHECK_EQ(r->frames[i], original.frames[i]);
    }
    held = nullptr;
  });
  consumer.join();
  CHECK(held == nullptr);
  // Different-sized objects prevent address reuse from hiding missing cross-thread
  // final-release cleanup while every table entry is admitted again.
  std::array<std::exception_ptr, vtr::throw_trace::hosted_slots> retained;
  for (auto& ptr : retained) {
    try {
      throw_retained_large_fn();
    } catch (const std::exception& e) {
      ptr = std::current_exception();
      CHECK(vtr::throw_trace::find(e).has_value());
    }
  }
}

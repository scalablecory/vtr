// A panic in a process that logs through the console output, each in a child process: over
// pipes in place of the console (decision 0214; on a real one: log_windows_console_test.cpp).
#include "outputs.hpp"

#include <atomic>
#include <vtr/core/panic.hpp>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::log::testing;
using log::windows_console::console_out;
using vtr::testing::panics;
using vtr::testing::panics_with;

namespace {
// Standard error, `ms` for each write.
template <int ms>
std::size_t slow_write(void* handle, const char* bytes, std::size_t size) noexcept {
  ::Sleep(ms);
  DWORD written = 0;
  ::WriteFile(handle, bytes, static_cast<DWORD>(size), &written, nullptr);
  return written;
}
std::size_t discard(void*, const char*, std::size_t size) noexcept { return size; }
std::size_t panicking_write(void*, const char*, std::size_t) noexcept {
  vtr::panic("in the writer");
}

// Longer than what a full pipe has left once a write that waited on it is canceled.
constexpr const char* long_words =
    "last words ........................................................................"
    "..................................................................................."
    "...................................................................................";

// Runs `call`, which panics, in a child, and gives the milliseconds it took.
template <class F>
ULONGLONG time_of_panic(F call) {
  const ULONGLONG start = ::GetTickCount64();
  CHECK(panics(call));
  return ::GetTickCount64() - start;
}
} // namespace

TEST_CASE("log-windows panic: the log's last lines come before the panic's message") {
  const auto [ended, text] = panics_with([] {
    console_out out;
    for (int i = 0; i < 200; ++i)
      out.write(numbered(i));
    vtr::panic("last words");
  });
  CHECK(ended);
  const auto lines = lines_of(text);
  REQUIRE(lines.size() == 201u);
  CHECK(lines[199].starts_with("line 000199 "));
  CHECK(lines[200].starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: with a stuck standard error the process ends, unprinted") {
  const ULONGLONG took = time_of_panic([] {
    pipe unread;
    redirect_stderr(unread.write_end);
    console_out out;
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic(long_words);
  });
  CHECK(took < 3000); // not by the writer thread's limit on a stuck print
}

TEST_CASE("log-windows panic: a console slow but moving gets every line and the message") {
  const auto [ended, text] = panics_with([] {
    console_out out({.write = &slow_write<100>});
    for (int i = 0; i < 120; ++i) // about 8 writes
      out.write(numbered(i));
    vtr::panic("last words");
  });
  CHECK(ended);
  const auto lines = lines_of(text);
  REQUIRE(lines.size() == 121u);
  CHECK(lines[120].starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a console that moves too long gets the message without the rest") {
  std::string text;
  const ULONGLONG start = ::GetTickCount64();
  {
    auto [ended, said] = panics_with([] {
      console_out out({.write = &slow_write<100>});
      for (int i = 0; i < 900; ++i) // about 60 writes, 6 s
        out.write(numbered(i));
      vtr::panic("last words");
    });
    CHECK(ended);
    text = std::move(said);
  }
  const ULONGLONG took = ::GetTickCount64() - start;
  CHECK(took >= 1900);
  CHECK(took < 4000);
  const auto lines = lines_of(text);
  REQUIRE(!lines.empty());
  CHECK(lines.size() < 600);
  CHECK(lines.back().starts_with("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a console that sticks after the check is given five seconds") {
  const ULONGLONG took = time_of_panic([] {
    pipe unread;
    redirect_stderr(unread.write_end);
    console_out out({.write = &discard}); // finds nothing wrong
    out.write("fine\n");
    DWORD mode = PIPE_NOWAIT, written = 0;
    ::SetNamedPipeHandleState(unread.write_end, &mode, nullptr, nullptr);
    while (::WriteFile(unread.write_end, "x", 1, &written, nullptr) != 0 && written == 1) {
    }
    mode = PIPE_WAIT;
    ::SetNamedPipeHandleState(unread.write_end, &mode, nullptr, nullptr);
    vtr::panic("last words");
  });
  CHECK(took >= 4900);
  CHECK(took < 8000);
}

TEST_CASE("log-windows panic: on the writer thread it ends the process at once, unprinted") {
  for (const bool to_stderr : {true, false}) {
    const ULONGLONG start = ::GetTickCount64();
    const auto [ended, text] = panics_with([to_stderr] {
      const pipe other;
      console_out out({.handle = to_stderr ? nullptr : other.write_end, .write = &panicking_write});
      out.write("one\n");
      ::Sleep(10'000);
      vtr::testing::exit_child(0);
    });
    CHECK(ended);
    CHECK_EQ(text, std::string());
    CHECK(::GetTickCount64() - start < 3000);
  }
}

TEST_CASE("log-windows panic: it needs no memory from the heap") {
  const auto [ended, text] = panics_with([] {
    console_out out;
    std::atomic<bool> held = false;
    std::thread other([&held] {
      ::HeapLock(::GetProcessHeap()); // for good: an allocation now never returns
      held = true;
      ::Sleep(INFINITE);
    });
    for (int i = 0; i < 100; ++i)
      out.write("one more line before the lock is taken or after it\n");
    while (!held) {
    }
    out.write("the last line\n");
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.contains("the last line\nvtr panic: last words ("));
}

TEST_CASE("log-windows panic: two threads that panic at once end the process") {
  for (const bool stuck : {false, true}) {
    const auto both = [stuck] {
      pipe unread;
      if (stuck)
        redirect_stderr(unread.write_end);
      console_out out;
      for (int i = 0; i < 2000; ++i)
        out.write(numbered(i));
      std::atomic<int> ready = 0;
      const auto panic_together = [&ready] {
        ++ready;
        while (ready != 2) {
        }
        vtr::panic("last words");
      };
      std::thread other(panic_together);
      panic_together();
    };
    const ULONGLONG start = ::GetTickCount64();
    const auto [ended, text] = panics_with(both);
    CHECK(ended);
    CHECK(::GetTickCount64() - start < 4000);
    CHECK_EQ(text.contains("vtr panic: last words ("), !stuck);
  }
}

TEST_CASE("log-windows panic: a log stuck on another output does not silence it") {
  const auto [ended, text] = panics_with([] {
    pipe unread;
    console_out out({.handle = unread.write_end});
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.contains("vtr panic: last words ("));
}

TEST_CASE("log-windows panic: a log on standard output, stuck with standard error, ends too") {
  const ULONGLONG took = time_of_panic([] {
    // Without the writer's watch the print never ends: then this ends it, too late.
    std::thread([] {
      ::Sleep(9000);
      ::TerminateProcess(::GetCurrentProcess(), 1);
    }).detach();
    pipe unread; // one console behind both
    HANDLE second = nullptr;
    REQUIRE(::DuplicateHandle(::GetCurrentProcess(), unread.write_end, ::GetCurrentProcess(),
                              &second, 0, FALSE, DUPLICATE_SAME_ACCESS) != 0);
    redirect_stderr(second);
    console_out out({.handle = unread.write_end});
    for (int i = 0; i < 2000; ++i)
      out.write(numbered(i));
    ::Sleep(100);
    vtr::panic(long_words); // printed, for all the log knows
  });
  CHECK(took < 8000);
}

TEST_CASE("log-windows panic: after the output's end a panic prints as before") {
  const auto [ended, text] = panics_with([] {
    {
      const console_out out;
    }
    vtr::panic("last words");
  });
  CHECK(ended);
  CHECK(text.starts_with("vtr panic: last words ("));
}

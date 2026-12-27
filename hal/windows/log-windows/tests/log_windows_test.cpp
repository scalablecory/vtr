// The console output's ring and its writer thread, over pipes and scripted writes: what
// arrives, what is dropped and reported, and its end (decision 0214).
#include "outputs.hpp"

#include <atomic>
#include <optional>
#include <vtr/core/failure.hpp>
#include <vtr/log/logger.hpp>
#include <vtr/log/system.hpp>
#include <vtr/testing/panics.hpp>

using namespace vtr;
using namespace vtr::log::testing;
using log::windows_console::console_out;

namespace {
unsigned open_handles() {
  DWORD count = 0;
  ::GetProcessHandleCount(::GetCurrentProcess(), &count);
  return count;
}

// A write function's script, and what it was given. The handle is the script's address.
struct script {
  std::vector<std::string> given = {};
  std::size_t most = 1024;       // taken of each write
  std::string_view refused = {}; // a write that holds this fails
  static std::size_t write(void* self, const char* bytes, std::size_t size) noexcept {
    auto& on = *static_cast<script*>(self);
    on.given.emplace_back(bytes, size);
    if (!on.refused.empty() && on.given.back().contains(on.refused))
      return 0;
    return size < on.most ? size : on.most;
  }
};
} // namespace

TEST_CASE("log-windows: lines arrive whole and in order, across the ring's end") {
  pipe to;
  reader from(to.read_end);
  std::string expected;
  {
    console_out out({.handle = to.write_end, .ring_bytes = 1031}); // a line often wraps
    for (int i = 0; i < 2000; ++i) {
      const std::string line = numbered(i);
      std::string_view rest = line;
      const auto dropped = out.dropped_lines();
      out.write(rest.substr(0, 7));
      out.write(rest.substr(7));
      if (out.dropped_lines() != dropped) {
        --i; // the ring was full
        ::Sleep(0);
      } else {
        expected += line;
      }
    }
  }
  to.close_writer();
  std::string seen;
  const std::string text = from.finish();
  for (const std::string_view line : lines_of(text))
    if (!line.starts_with("log: "))
      seen.append(line).append("\n");
  CHECK(seen == expected);
}

TEST_CASE("log-windows: with nobody reading, no write waits, and each lost line is reported") {
  constexpr int given = 3000;
  pipe to;
  std::optional<console_out> out;
  out.emplace(log::windows_console::output_options{.handle = to.write_end});
  const ULONGLONG start = ::GetTickCount64();
  for (int i = 0; i < given; ++i)
    out->write(numbered(i));
  CHECK(::GetTickCount64() - start < 2000);
  const auto dropped = out->dropped_lines();
  CHECK(dropped > 0);
  // The reader returns: the ring empties, and the next line follows the notice.
  reader from(to.read_end);
  ::Sleep(200);
  out->write("after\n");
  out.reset();
  to.close_writer();
  const std::string text = from.finish();
  const auto lines = lines_of(text);
  REQUIRE(lines.size() >= 2);
  const auto kept = lines.size() - 2;
  CHECK_EQ(kept + dropped, static_cast<std::uint64_t>(given));
  for (std::size_t i = 0; i < kept; ++i)
    if (std::string(lines[i]) + "\n" != numbered(static_cast<int>(i))) {
      CHECK_EQ(i, kept); // the first line that is not the next one
      break;
    }
  CHECK(lines[kept] ==
        "log: " + std::to_string(dropped) + " lines dropped: the output was not ready");
  CHECK(lines[kept + 1] == "after");
}

TEST_CASE("log-windows: lines dropped last are reported at the end") {
  pipe to;
  std::optional<console_out> out;
  out.emplace(log::windows_console::output_options{.handle = to.write_end, .ring_bytes = 1024});
  const std::string long_line = std::string(1024, 'x') + "\n";
  out->write("first\n");
  out->write(long_line);
  CHECK_EQ(out->dropped_lines(), 1u);
  out.reset();
  to.close_writer();
  CHECK_EQ(reader(to.read_end).finish(),
           std::string("first\nlog: 1 line dropped: the output was not ready\n"));
}

TEST_CASE("log-windows: a line as long as the ring fits, one byte more does not") {
  script by;
  {
    console_out out({.handle = &by, .ring_bytes = 1024, .write = &script::write});
    out.write(std::string(1023, 'a') + "\n");
    CHECK_EQ(out.dropped_lines(), 0u);
  }
  std::string text;
  for (const auto& part : by.given)
    text += part;
  CHECK(text == std::string(1023, 'a') + "\n");
}

TEST_CASE("log-windows: a ring under 1 KiB is refused") {
  bool refused = false;
  try {
    const console_out out({.ring_bytes = 1023});
  } catch (const vtr::invalid_argument&) {
    refused = true;
  }
  CHECK(refused);
}

TEST_CASE("log-windows: a write that takes a part is continued") {
  script by{.most = 3};
  {
    console_out out({.handle = &by, .write = &script::write});
    out.write("0123456789\n");
  }
  REQUIRE(by.given.size() == 4u);
  CHECK_EQ(by.given[1], std::string("3456789\n"));
  CHECK_EQ(by.given[3], std::string("9\n"));
}

TEST_CASE("log-windows: a write that fails is not tried again and costs its lines only") {
  script by{.refused = "bad"};
  std::uint64_t dropped = 0, failures = 0;
  {
    console_out out({.handle = &by, .write = &script::write});
    for (const char* line : {"good 1\n", "bad\n", "good 2\n"}) {
      out.write(line);
      ::Sleep(50); // each in a write of its own
    }
    dropped = out.dropped_lines();
    failures = out.failures();
  }
  CHECK_EQ(dropped, 1u);
  CHECK_EQ(failures, 1u);
  CHECK_EQ(by.given.size(), 3u);
  // A line that takes several writes and loses its first is one line lost.
  by = {.refused = "bad"};
  {
    console_out out({.handle = &by, .write = &script::write});
    out.write("bad" + std::string(2000, 'x') + "\n");
    ::Sleep(50);
    dropped = out.dropped_lines();
  }
  CHECK_EQ(dropped, 1u);
  CHECK_EQ(by.given.size(), 2u);
}

TEST_CASE("log-windows: a long line is cut between characters") {
  script by;
  std::string line;
  for (int i = 0; i < 300; ++i)
    line += "\xe2\x9c\x93\xf0\x9f\x98\x80\xc3\xa9"; // 3, 4 and 2 bytes
  line += "\n";
  {
    console_out out({.handle = &by, .write = &script::write});
    out.write(line);
  }
  CHECK(by.given.size() >= 3u);
  std::string text;
  for (const auto& part : by.given) {
    CHECK((static_cast<unsigned char>(part[0]) & 0xc0) != 0x80);
    CHECK(part.size() > 1020 || part.back() == '\n');
    text += part;
  }
  CHECK(text == line);
}

TEST_CASE("log-windows: the end waits for a stuck output only so long, then cancels it") {
  {
    const console_out first;
  } // what Windows opens for a first thread is open after this
  pipe to;
  const unsigned before = open_handles();
  const ULONGLONG start = ::GetTickCount64();
  {
    console_out out({.handle = to.write_end, .end_wait = time::milliseconds(100)});
    for (int i = 0; i < 500; ++i)
      out.write(numbered(i));
  }
  const ULONGLONG took = ::GetTickCount64() - start;
  CHECK(took >= 80);
  CHECK(took < 1000);
  CHECK_EQ(open_handles(), before); // the thread has ended
}

TEST_CASE("log-windows: a thread that nothing ends keeps its memory and frees it later") {
  struct held {
    HANDLE go = ::CreateEventW(nullptr, TRUE, FALSE, nullptr);
    std::atomic<int> ended = 0;
    static std::size_t write(void* self, const char*, std::size_t size) noexcept {
      auto& on = *static_cast<held*>(self);
      ::WaitForSingleObject(on.go, INFINITE); // no I/O, so no cancel ends it
      ++on.ended;
      return size;
    }
  } by;
  const unsigned before = open_handles();
  {
    console_out out({.handle = &by, .end_wait = time::milliseconds(10), .write = &held::write});
    out.write("one\n");
    ::Sleep(50);
    out.write("two\n");
  }
  CHECK_EQ(by.ended.load(), 0);
  ::SetEvent(by.go);
  for (int i = 0; i < 200 && open_handles() != before; ++i)
    ::Sleep(5);
  CHECK_EQ(by.ended.load(), 1); // it gave the rest up
  CHECK_EQ(open_handles(), before);
  ::CloseHandle(by.go);
}

TEST_CASE("log-windows: a write that takes a part is not continued once the end gives up") {
  struct slow {
    std::atomic<int> calls = 0;
    static std::size_t write(void* self, const char*, std::size_t) noexcept {
      ++static_cast<slow*>(self)->calls;
      ::Sleep(1);
      return 1;
    }
  } by;
  const unsigned before = open_handles();
  {
    console_out out({.handle = &by, .end_wait = time::milliseconds(20), .write = &slow::write});
    for (int i = 0; i < 50; ++i) // 3 s and more at this pace
      out.write(numbered(i));
  }
  CHECK(by.calls.load() > 0);
  CHECK_EQ(open_handles(), before); // the thread has ended, in the middle of a line
}

TEST_CASE("log-windows: a line from a second thread panics") {
  CHECK(vtr::testing::panics([] {
    script by;
    console_out out({.handle = &by, .write = &script::write});
    out.write("one\n");
    std::thread([&] { out.write("two\n"); }).join();
    vtr::testing::exit_child(0);
  }));
}

TEST_CASE("log-windows: an output moved goes on, and one assigned over ends") {
  script by;
  console_out out({.handle = &by, .write = &script::write});
  out.write("one\n");
  console_out moved = std::move(out);
  moved.write("two\n");
  moved = std::move(out); // NOLINT(bugprone-use-after-move): it holds nothing now
  std::string text;
  for (const auto& part : by.given) // its thread has ended
    text += part;
  CHECK_EQ(text, std::string("one\ntwo\n"));
}

TEST_CASE("log-windows: a second output is refused until the first has ended") {
  script first, second;
  const auto refused = [&] {
    try {
      const console_out out({.handle = &second, .write = &script::write});
    } catch (const vtr::state_conflict& e) {
      return e.is(vtr::errc::exists);
    }
    return false;
  };
  {
    console_out out({.handle = &first, .write = &script::write});
    const unsigned before = open_handles();
    CHECK(refused());
    CHECK(refused()); // a refusal is not the end of the first
    CHECK_EQ(open_handles(), before);
    out.write("one\n");
  }
  REQUIRE(first.given.size() == 1u);
  CHECK_EQ(first.given[0], std::string("one\n"));
  try {
    const console_out small({.ring_bytes = 1023});
  } catch (const vtr::invalid_argument&) {
  } // refused itself, it does not stand in the way of the next
  {
    console_out out({.handle = &second, .write = &script::write});
    out.write("two\n");
  }
  REQUIRE(second.given.size() == 1u);
  CHECK_EQ(second.given[0], std::string("two\n"));
}

namespace {
// Each line without its time.
std::string without_times(std::string_view text) {
  std::string out;
  for (const std::string_view line : lines_of(text))
    out.append(line.substr(line.find(' ') + 1)).append("\n");
  return out;
}
// What `call` writes to the standard output or error `which`.
template <class F>
std::string written_to(DWORD which, F call) {
  const HANDLE before = ::GetStdHandle(which);
  pipe to;
  ::SetStdHandle(which, to.write_end);
  call();
  ::SetStdHandle(which, before);
  to.close_writer();
  return without_times(reader(to.read_end).finish());
}
} // namespace

TEST_CASE("log-windows: a console_logger writes to standard error, and to standard output when "
          "asked") {
  CHECK_EQ(written_to(STD_ERROR_HANDLE,
                      [] {
                        log::console_logger lg;
                        lg.info<log::cat::http, "GET {path} {status}">("/", 200u);
                        lg.flush();
                      }),
           std::string("I http GET / 200\n"));
  CHECK_EQ(written_to(STD_OUTPUT_HANDLE,
                      [] {
                        log::console_logger lg(log::stream::standard_output);
                        lg.info<log::cat::http, "GET {path} {status}">("/news", 200u);
                      }),
           std::string("I http GET /news 200\n")); // written by the logger's end
}

TEST_CASE("log-windows: a console_logger for a standard output that is not there writes nothing "
          "to standard error") {
  const HANDLE before = ::GetStdHandle(STD_OUTPUT_HANDLE);
  ::SetStdHandle(STD_OUTPUT_HANDLE, nullptr);
  const std::string error = written_to(STD_ERROR_HANDLE, [] {
    log::console_logger lg(log::stream::standard_output);
    lg.info<log::cat::http, "GET {path} {status}">("/", 200u);
  });
  ::SetStdHandle(STD_OUTPUT_HANDLE, before);
  CHECK_EQ(error, std::string());
}

namespace {
struct short_ring : log::config {
  static constexpr std::size_t ring_records = 4;
  static constexpr log::level min_level = log::level::debug;
};
} // namespace

TEST_CASE("log-windows: a console_logger takes a configuration and an output, its times start at "
          "0, and flush writes what its ring holds and the count of what it did not") {
  script on;
  {
    log::console_logger<short_ring> lg{console_out({.handle = &on, .write = &script::write})};
    CHECK(lg.clock().now() - lg.console().options().uptime_origin < time::seconds(10));
    for (unsigned i = 0; i < 6; ++i)
      lg.debug<log::cat::http, "page {number}">(i);
    lg.flush();
    CHECK(lg.next() == nullptr);
    CHECK_EQ(lg.console().out().dropped_lines(), 0u);
  }
  std::string text;
  for (const std::string& part : on.given)
    text += part;
  CHECK_EQ(without_times(text),
           std::string("D http page 0\nD http page 1\nD http page 2\nD http page 3\n"
                       "W log  dropped 2 records on core 0\n"));
}

TEST_CASE("log-windows: a logger's record goes through, without colours on a pipe") {
  struct still_clock {
    time::instant now() noexcept { return {}; }
  } clock;
  pipe to;
  {
    using console = log::console_sink<console_out>;
    console_out out({.handle = to.write_end});
    const auto options = out.console_options({});
    CHECK(!options.colors);
    log::logger<log::config, log::sinks<console>> lg(
        time::clock_ref(clock), log::sinks<console>(console(std::move(out), options)));
    lg.info<log::cat::http, "GET {path} {status}">("/items/42", 200u);
    lg.drain_some(8);
  }
  to.close_writer();
  CHECK_EQ(reader(to.read_end).finish(), std::string("+0.000 I http GET /items/42 200\n"));
}

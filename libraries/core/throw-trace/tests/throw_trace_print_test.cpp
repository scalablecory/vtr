// throw-trace: what `print` writes for each kind of exception, and `print_uncaught` in programs
// that end (print.hpp). This program has its names, files and lines (vtr_throw_trace), on Linux
// written into it and on Windows in its .pdb file. The names' form differs between the two: a
// check asks for what both have.
#include <algorithm>
#include <coroutine>
#include <cstddef>
#include <cstdio>
#include <exception>
#include <stdexcept>
#include <string>
#include <string_view>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/coro/detached.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/testing/panics.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/throw_trace/print.hpp>

namespace trace = vtr::throw_trace;

namespace shop {

struct closed : std::exception {
  const char* what() const noexcept override { return "no flour"; }
};
struct told : std::exception {
  explicit told(const char* text) : text_(text) {}
  const char* what() const noexcept override { return text_; }

private:
  const char* text_;
};
struct rain {};
template <class T>
struct order_of : std::exception {};

// The functions a throw passes through, each a frame of its own, through volatile pointers so
// that no call is inlined or proved to throw.
constexpr int shelf_line = __LINE__ + 1;
[[gnu::noinline]] void read_shelf() { throw closed{}; }
void (*volatile read_shelf_fn)() = read_shelf;
constexpr int look_line = __LINE__ + 2;
[[gnu::always_inline]] inline void look() {
  read_shelf_fn();
  asm volatile(""); // no tail call
}
constexpr int open_line = __LINE__ + 1;
[[gnu::noinline]] void open_shop() { look(); }
void (*volatile open_shop_fn)() = open_shop;

} // namespace shop

namespace {

using lines = std::vector<std::string>;

template <class Thrown>
lines printed(const Thrown& thrown) {
  lines out;
  trace::print(thrown, [&](std::string_view line) { out.emplace_back(line); });
  return out;
}
template <class F>
std::exception_ptr thrown_by(F&& throws) {
  try {
    throws();
  } catch (...) {
    return std::current_exception();
  }
  return nullptr;
}
// Of an exception that is thrown with `value`: the lines before its first frame.
template <class T>
lines heading(T value) {
  void (*volatile raise)(const T&) = [](const T& v) { throw v; };
  lines out = printed(thrown_by([&] { raise(value); }));
  out.erase(std::find_if(out.begin(), out.end(),
                         [](const std::string& line) { return line.starts_with("  #0 "); }),
            out.end());
  return out;
}

// The index of the first line from `from` on that has every text of `has`, or -1.
int find(const lines& in, std::initializer_list<std::string_view> has, int from = 0) {
  for (std::size_t i = static_cast<std::size_t>(from); i < in.size(); ++i)
    if (std::all_of(has.begin(), has.end(),
                    [&](std::string_view text) { return in[i].find(text) != std::string::npos; }))
      return static_cast<int>(i);
  return -1;
}
std::string at_line(int line) { return " at throw_trace_print_test.cpp:" + std::to_string(line); }

std::size_t count(std::string_view in, std::string_view text) {
  std::size_t n = 0;
  for (std::size_t at = 0; (at = in.find(text, at)) != std::string_view::npos; at += text.size())
    ++n;
  return n;
}

// What a child wrote to its standard error, and whether it ended in abort().
template <class F>
std::pair<bool, std::string> ended(F call) {
  auto [aborted, text] = vtr::testing::panics_with(call);
  std::erase(text, '\r');
  return {aborted, std::move(text)};
}

} // namespace

TEST_CASE("throw-trace print: the type and what(), then each call with its file and line") {
  const lines out = printed(thrown_by(shop::open_shop_fn));
  REQUIRE(out.size() > 4);
  CHECK_EQ(out[0], "shop::closed: no flour");
  // The return address of the last call in a function is the next one's: the call is meant.
  CHECK_EQ(find(out, {"  #0 shop::read_shelf", at_line(shop::shelf_line)}), 1);
  // A function that the compiler inlined is a frame like the others.
  CHECK_EQ(find(out, {"  #1 shop::look", at_line(shop::look_line)}), 2);
  CHECK_EQ(find(out, {"  #2 shop::open_shop", at_line(shop::open_line)}), 3);
  CHECK(find(out, {" main"}) > 3);      // the harness's: with its line where that has -g too
  CHECK_EQ(find(out, {"image: "}), -1); // every frame has a name or a module
}

TEST_CASE("throw-trace print: a frame of the standard library says which file it is in") {
  void (*volatile at)() = [] { (void)std::vector<int>().at(1); };
  const lines out = printed(thrown_by(at));
  CHECK(out[0].starts_with("std::out_of_range: "));
#ifdef _WIN32
  CHECK_EQ(find(out, {"  #0 std::"}), 1); // linked statically, with Microsoft's names
#else
  CHECK_EQ(find(out, {"  #0 0x", " (libstdc++.so.", "+0x"}), 1);
#endif
}

TEST_CASE("throw-trace print: a caught std::exception prints as its exception_ptr does") {
  try {
    shop::open_shop_fn();
  } catch (const std::exception& e) {
    CHECK(printed(e) == printed(std::current_exception()));
  }
}

TEST_CASE("throw-trace print: each cause under the exception it caused, with its own calls") {
  void (*volatile wrap)() = [] {
    try {
      shop::open_shop_fn();
    } catch (...) {
      std::throw_with_nested(shop::told("no bread"));
    }
  };
  const auto again = [&] {
    try {
      wrap();
    } catch (...) {
      std::throw_with_nested(std::runtime_error("no breakfast"));
    }
  };
  const lines out = printed(thrown_by(again));
  CHECK_EQ(out[0], "std::runtime_error: no breakfast");
  const int bread = find(out, {"caused by shop::told: no bread"});
  const int flour = find(out, {"caused by shop::closed: no flour"});
  CHECK(bread > 1);
  CHECK(flour > bread + 1);
  CHECK_EQ(find(out, {"shop::read_shelf"}), flour + 1);
}

TEST_CASE("throw-trace print: a chain of causes longer than eight says that there are more") {
  const auto chain = [](int causes) {
    std::exception_ptr last = thrown_by(shop::open_shop_fn);
    for (int i = 0; i < causes; ++i)
      last = thrown_by([&] {
        try {
          std::rethrow_exception(last);
        } catch (...) {
          std::throw_with_nested(shop::told("so"));
        }
      });
    return printed(last);
  };
  const lines eight = chain(8), nine = chain(9);
  const auto causes = [](const lines& in) {
    return std::count_if(in.begin(), in.end(),
                         [](const std::string& line) { return line.starts_with("caused by "); });
  };
  CHECK_EQ(causes(eight), 8);
  CHECK_EQ(find(eight, {"(and more causes)"}), -1);
  CHECK_EQ(causes(nine), 8);
  CHECK_EQ(nine.back(), "(and more causes)");
}

TEST_CASE("throw-trace print: an exception that is no std::exception prints its type") {
  CHECK(heading(7) == lines{"int"});
  CHECK(heading(shop::rain{}) == lines{"shop::rain"});
#ifdef _WIN32 // whose name for the type leaves the const out
  CHECK(heading(static_cast<const char*>("text")) == lines{"char*"});
#else
  CHECK(heading(static_cast<const char*>("text")) == lines{"const char*"});
#endif
  CHECK(heading(std::string("text")) == lines{"std::string"});
}

TEST_CASE("throw-trace print: no exception, and one that was never thrown") {
  CHECK(printed(std::exception_ptr()) == lines{"no C++ exception"});
  const lines never{"shop::closed: no flour", "  (no trace)"};
  CHECK(printed(shop::closed{}) == never);
  CHECK(printed(std::make_exception_ptr(shop::closed{})) == never);
}

TEST_CASE("throw-trace print: a text from a stranger stays inside its lines") {
  // Further lines are indented, so none can pass for a frame or a cause.
  CHECK(heading(shop::told("one\ncaused by two\n  #0 three\n")) ==
        (lines{"shop::told: one", "    caused by two", "      #0 three"}));
  CHECK(heading(shop::told("a\x1b[2Jb\rc\x7f\td")) ==
        (lines{"shop::told: a\\x1b[2Jb\\x0dc\\x7f\\x09"
               "d"}));
  // UTF-8 stays; bytes that are none do not: cut off, overlong, a surrogate, past U+10FFFF, a
  // C1 control character.
  CHECK(heading(shop::told("\xc3\xa9 \xe2\x82\xac \xf0\x9f\x8d\x9e")) ==
        lines{"shop::told: \xc3\xa9 \xe2\x82\xac \xf0\x9f\x8d\x9e"});
  CHECK(heading(shop::told("\xe2\x82")) == lines{"shop::told: \\xe2\\x82"});
  CHECK(heading(shop::told("\xc0\xaf\xe0\x9f\xbf")) ==
        lines{"shop::told: \\xc0\\xaf\\xe0\\x9f\\xbf"});
  CHECK(heading(shop::told("\xed\xa0\x80")) == lines{"shop::told: \\xed\\xa0\\x80"});
  CHECK(heading(shop::told("\xf4\x90\x80\x80")) == lines{"shop::told: \\xf4\\x90\\x80\\x80"});
  CHECK(heading(shop::told("\xc2\x9b")) == lines{"shop::told: \\xc2\\x9b"});
}

TEST_CASE("throw-trace print: an empty text, none at all, and one that is too long") {
  CHECK(heading(shop::told("")) == lines{"shop::told: (no text)"});
  CHECK(heading(shop::told(nullptr)) == lines{"shop::told: (no text)"});
  const std::string whole(1000, 'x'), longer(5000, 'x');
  CHECK(heading(shop::told(whole.c_str())) == lines{"shop::told: " + whole});
  const lines cut = heading(shop::told(longer.c_str()));
  REQUIRE(cut.size() == 1);
  CHECK(cut[0].size() <= 1024);
  CHECK(cut[0].size() > 1000);
  CHECK(cut[0].ends_with("xxx..."));
  // Cut before a character, never inside one.
  std::string wide;
  for (int i = 0; i < 1000; ++i)
    wide += "\xe2\x82\xac";
  const lines euros = heading(shop::told(wide.c_str()));
  REQUIRE(euros.size() == 1);
  CHECK(euros[0].ends_with("\xe2\x82\xac..."));
  CHECK_EQ(count(euros[0], "\\x"), 0u);
  // 1024 bytes of it, in lines that each have room.
  std::string many;
  for (int i = 0; i < 2000; ++i)
    many += "y\n";
  const lines each = heading(shop::told(many.c_str()));
  CHECK_EQ(each.size(), 512u);
  CHECK_EQ(each[510], "    y");
  CHECK_EQ(each[511], "    y...");
}

namespace {
[[gnu::noinline]] void deep(int calls) {
  if (calls == 0)
    shop::read_shelf_fn();
  else
    deep(calls - 1);
  asm volatile(""); // no tail call
}
} // namespace

TEST_CASE("throw-trace print: a stack deeper than a trace holds says that there are callers") {
  const lines out = printed(thrown_by([] { deep(40); }));
  CHECK(out.back().starts_with("  (and their callers: a trace holds 16)"));
}

namespace {
std::coroutine_handle<> waiting; // the task to go on with
struct later {
  bool await_ready() { return false; }
  void await_suspend(std::coroutine_handle<> task) { waiting = task; }
  void await_resume() {}
};
vtr::task<void> bake() {
  co_await later{};
  shop::open_shop_fn();
}
vtr::task<void> night_shift() { co_await bake(); }
vtr::task<void> diary(lines& out) {
  try {
    co_await night_shift();
  } catch (const std::exception& e) {
    out = printed(e);
  }
}
} // namespace

TEST_CASE("throw-trace print: the tasks that waited for the one that threw, the nearest first") {
  lines out;
  REQUIRE(vtr::start_detached(diary(out)));
  std::exchange(waiting, nullptr).resume();
  REQUIRE(out.size() > 6);
  const int first = find(out, {"  task ", "bake"});
  CHECK(first > 4);
  CHECK_EQ(find(out, {"  task ", "night_shift"}), first + 1);
  CHECK_EQ(find(out, {"  task ", "diary"}), first + 2);
  CHECK_EQ(out.size(), static_cast<std::size_t>(first) + 3); // vtr's own starter is left out
}

TEST_CASE("throw-trace print: a callable that throws gets no further line, and goes no further") {
  const std::exception_ptr thrown = thrown_by(shop::open_shop_fn);
  int calls = 0;
  trace::print(thrown, [&](std::string_view) {
    if (++calls == 2)
      throw 1;
  });
  CHECK_EQ(calls, 2);
  // One that says that it does not throw, and an object that keeps what it is given.
  struct counts {
    std::size_t lines = 0;
    void operator()(std::string_view) noexcept { ++lines; }
  } counter;
  trace::print(thrown, counter);
  CHECK_EQ(counter.lines, printed(thrown).size());
}

TEST_CASE("throw-trace print: without a callable the same lines go to standard error") {
  const auto [aborted, text] = ended([] {
    try {
      shop::open_shop_fn();
    } catch (const std::exception& e) {
      trace::print(e);
    }
  });
  CHECK(!aborted);
  CHECK(text.starts_with("shop::closed: no flour\n  #0 shop::read_shelf"));
  CHECK(text.ends_with("\n"));
  CHECK_EQ(count(text, "shop::closed"), 1u);
}

TEST_CASE("throw-trace uncaught: what leaves a noexcept function is printed, then the program "
          "ends") {
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    [] noexcept { shop::open_shop_fn(); }();
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "terminate, with this exception:\nshop::closed: no flour\n  #0 "), 1u);
  CHECK_EQ(count(text, "terminate, with this exception:"), 1u);
}

TEST_CASE("throw-trace uncaught: on a thread that starts later") {
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    std::thread([] { shop::open_shop_fn(); }).join();
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "terminate, with this exception:\nshop::closed: no flour\n  #0 "), 1u);
}

TEST_CASE("throw-trace uncaught: what leaves a detached task has its trace before the panic") {
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    (void)vtr::start_detached(night_shift(), nullptr, "night shift");
    std::exchange(waiting, nullptr).resume();
  });
  CHECK(aborted);
  const std::size_t printed_at = text.find("terminate, with this exception:\nshop::closed: ");
  const std::size_t panic_at = text.find("exception escaped the detached task night shift");
  REQUIRE(printed_at != std::string::npos);
  REQUIRE(panic_at != std::string::npos);
  CHECK(printed_at < panic_at);
  CHECK_EQ(count(text, "  task "), 2u);
  CHECK_EQ(count(text, "terminate, with this exception:"), 1u);
}

TEST_CASE("throw-trace uncaught: a handler that was set before is called after the printing") {
  constexpr std::string_view handler = "the handler before\n";
  const auto [aborted, text] = ended([] {
    std::set_terminate([] {
      std::fputs("the handler before\n", stderr);
      std::abort();
    });
    trace::print_uncaught();
    trace::print_uncaught(); // twice is as once
    [] noexcept { shop::open_shop_fn(); }();
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "terminate, with this exception:"), 1u);
  const std::size_t handled = text.find(handler);
  REQUIRE(handled != std::string::npos);
  CHECK_EQ(count(text, handler), 1u);
  // The handler's line is the last the program writes; QEMU user mode puts its own message
  // on the child's abort after it under the emulated linux-aarch64 preset.
  const std::string rest = text.substr(handled + handler.size());
  CHECK(rest.empty() || rest.starts_with("qemu: "));
}

TEST_CASE("throw-trace uncaught: an end without an exception prints nothing of its own") {
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    try {
      shop::open_shop_fn(); // caught, so not the reason
    } catch (const std::exception&) {
    }
    std::terminate();
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "with this exception"), 0u);
}

TEST_CASE("throw-trace uncaught: a second exception while the first unwinds is not printed once "
          "it was handled") {
  struct tidies {
    ~tidies() {
      try {
        void (*volatile fails)() = [] { throw shop::told("second"); };
        fails();
      } catch (const std::exception&) {
      }
      // From further down the stack than where the second one's object was.
      void (*volatile end)() = [] {
        volatile char room[4096];
        room[0] = 1;
        (void)room[0];
        std::terminate();
      };
      end();
    }
  };
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    try {
      const tidies at_the_end;
      shop::open_shop_fn();
    } catch (const std::exception&) {
    }
  });
  CHECK(aborted);
  // Neither is what a handler has at that moment, and the second one's memory is gone.
  CHECK_EQ(count(text, "with this exception"), 0u);
}

TEST_CASE("throw-trace uncaught: a program that does not ask for it ends as it did") {
  const auto [aborted, text] = ended([] {
    (void)vtr::start_detached(night_shift(), nullptr, "night shift");
    std::exchange(waiting, nullptr).resume();
  });
  CHECK(aborted);
  CHECK_EQ(count(text, "exception escaped the detached task night shift"), 1u);
#ifdef _WIN32 // coro asks for it at run time there; elsewhere this program has it linked
  CHECK_EQ(count(text, "with this exception"), 0u);
#endif
}

#if VTR_ASYNC_FRAMES
// The full tier (decision 0107 items 4 and 5): what ends the program in a coroutine names it and
// the tasks that wait for it, each at the line of its await.
namespace {
[[gnu::noinline]] void runs_out() { vtr::panic("out of flour"); }
void (*volatile runs_out_fn)() = runs_out;
[[gnu::noinline]] void gives_up() noexcept { std::terminate(); }
void (*volatile gives_up_fn)() = gives_up;
vtr::task<void> knead(bool panic) {
  if (panic)
    runs_out_fn();
  else
    gives_up_fn();
  co_return;
}
constexpr int knead_line = __LINE__ + 1;
vtr::task<void> loaf(bool panic) { co_await knead(panic); }

// The line of `text` that has `has`, from `from` on; empty when none has.
std::string_view line_with(std::string_view text, std::string_view has, std::size_t from = 0) {
  const std::size_t at = text.find(has, from);
  if (at == std::string_view::npos)
    return {};
  const std::size_t start = text.rfind('\n', at) + 1;
  return text.substr(start, text.find('\n', at) - start);
}
} // namespace

TEST_CASE("throw-trace print: a panic in a coroutine prints the tasks that wait for it, each at "
          "its await") {
  const auto [aborted, text] = ended([] { (void)vtr::start_detached(loaf(true)); });
  CHECK(aborted);
  const std::size_t panic_at = text.find("vtr panic: out of flour");
  const std::size_t tasks_at = text.find("\nin these tasks (the running one first):\n");
  REQUIRE(panic_at != std::string::npos);
  REQUIRE(tasks_at != std::string::npos);
  CHECK(panic_at < tasks_at);
  CHECK(line_with(text, "  task ", tasks_at).find("knead(") != std::string_view::npos);
  const std::string_view waits = line_with(text, "loaf(", tasks_at);
  CHECK(waits.starts_with("  task "));
  CHECK(waits.ends_with(at_line(knead_line)));
  CHECK_EQ(count(text, "  task "), 2u); // vtr's own starter is left out
}

TEST_CASE("throw-trace uncaught: an end without an exception in a coroutine prints the tasks") {
  const auto [aborted, text] = ended([] {
    trace::print_uncaught();
    (void)vtr::start_detached(loaf(false));
  });
  CHECK(aborted);
  const std::size_t tasks_at = text.find("terminate, in these tasks (the running one first):\n");
  REQUIRE(tasks_at != std::string::npos);
  CHECK(line_with(text, "loaf(", tasks_at).ends_with(at_line(knead_line)));
  CHECK_EQ(count(text, "with this exception"), 0u);
}
#endif

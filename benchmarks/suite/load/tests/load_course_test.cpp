// What a long run says of its server at the end: made of numbers that are given here, but for the
// last case, which looks at a process.
#include "../course.hpp"
#include "../course_watch.hpp"
#include "../report.hpp"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr::literals;

namespace {

bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

constexpr std::size_t pieces = 60;

// The value of each piece of a run, by its number.
template <class Value>
std::vector<double> each_of(Value value) {
  std::vector<double> out;
  for (std::size_t i = 0; i < pieces; ++i)
    out.push_back(value(static_cast<double>(i)));
  return out;
}
double saw(double i, double height) {
  return height * static_cast<double>(static_cast<int>(i) % 5);
}

// A run of so many seconds in which each piece has 1,000 answers after 2 ms, and a server that
// uses one processor and holds 80 MB, 40 files and 8 threads.
struct long_run {
  load::options what;
  load::tally seen;
  load::course its;

  explicit long_run(std::uint32_t seconds) {
    what.seconds = seconds;
    seen.pieces.resize(pieces);
    its.server = true;
    its.first.holds = {.memory = 70'000'000, .files = 40};
    its.first.threads = 8;
    for (std::size_t i = 0; i < pieces; ++i) {
      answers(i, 1000, 2_ms);
      its.looks.push_back({.processors = 1,
                           .holds = {.memory = 80'000'000, .files = 40},
                           .threads = 8,
                           .databases = 0.5,
                           .databases_memory = 300'000'000});
    }
  }
  void answers(std::size_t piece, int count, vtr::time::duration took) {
    seen.pieces[piece] = {};
    for (int i = 0; i < count; ++i)
      seen.pieces[piece].latency.add(took);
  }
  [[nodiscard]] std::string text() const { return load::course_text(what, seen, its); }
  [[nodiscard]] std::vector<std::string> flaws() const {
    return load::course_flaws(what, seen, its);
  }
};

} // namespace

TEST_CASE("load: a run is cut into ten pieces or more, and one that is short is not") {
  CHECK_EQ(load::pieces_of(1), 0u);
  CHECK_EQ(load::pieces_of(19), 0u);
  CHECK_EQ(load::pieces_of(20), 20u);
  CHECK_EQ(load::pieces_of(39), 30u);
  CHECK_EQ(load::pieces_of(60), 60u);
  CHECK_EQ(load::pieces_of(86'400), 60u);
}

TEST_CASE("load: what stays the same or only goes up and down has not risen") {
  CHECK(!load::rose(each_of([](double) { return 5.0; }), 0.05));
  CHECK(!load::rose(each_of([](double i) { return 100 + saw(i, 10); }), 0.05));
  // The first quarter is no part of it.
  CHECK(!load::rose(each_of([](double i) { return i < 15 ? 50.0 : 100.0; }), 0.05));
  CHECK(!load::rose(each_of([](double i) { return i < 45 ? 100.0 : 104.0; }), 0.05));
  const auto up = load::rose(each_of([](double i) { return i < 45 ? 100.0 : 106.0; }), 0.05);
  REQUIRE(up);
  CHECK_EQ(up->before, 100.0);
  CHECK_EQ(up->after, 106.0);
  // More than so much, but one piece of the second quarter had it too.
  CHECK(!load::rose(each_of([](double i) { return i == 20 || i >= 45 ? 106.0 : 100.0; }), 0.05));
  CHECK(!load::rose(each_of([](double i) { return i < 45 ? 100.0 : 50.0; }), 0.05));
}

TEST_CASE("load: what is held grows when it had not stopped to at the end") {
  const auto line = load::grows(each_of([](double i) { return 100 + i; }), 10);
  REQUIRE(line);
  CHECK_EQ(line->before, 122.0);
  CHECK_EQ(line->after, 152.0);
  CHECK(!load::grows(each_of([](double i) { return 100 + i; }), 30)); // not by more than that
  // A program that collects its garbage, with what it does not find.
  CHECK(load::grows(each_of([](double i) { return 100 + i + saw(i, 3); }), 10).has_value());
  CHECK(!load::grows(each_of([](double i) { return 100 + saw(i, 30); }), 10));
  // It grew, and was full in the third quarter.
  CHECK(!load::grows(each_of([](double i) { return i < 32 ? 100 + i : 132.0; }), 9));
  CHECK(!load::grows(each_of([](double i) { return 200 - i; }), 10));
}

TEST_CASE("load: a server that stays as it is has a table and no word under it") {
  long_run one(1200);
  const std::string text = one.text();
  CHECK(has(text, "over the run   a second        P50        P99    CPUs     memory   files  "
                  "threads\n"
                  "at its begin                                             70.0 MB      40        "
                  "8\n"
                  "    to 120 s         50    2.00 ms    2.00 ms    1.00    80.0 MB      40        "
                  "8\n"));
  CHECK(has(text, "\n  to 1,200 s "));
  CHECK_EQ(static_cast<int>(std::count(text.begin(), text.end(), '\n')), 12);
  CHECK(one.flaws().empty());
  one.its.databases = true;
  CHECK(has(one.text(), "threads   databases' CPUs, memory\n"));
  CHECK(has(one.text(), "        8           0.50     300 MB\n"));
  // Of a server that is not seen the requests are told alone.
  one.its = {};
  CHECK(has(one.text(), "over the run   a second        P50        P99\n    to 120 s "));
  one.seen.pieces[7].wrong = 1234;
  CHECK(has(one.text(), "P99      wrong\n"));
  CHECK(has(one.text(), "\n    to 240 s         50    2.00 ms    2.00 ms      1,234\n"));
  one.seen.pieces.clear();
  CHECK_EQ(one.text(), "");
  CHECK(one.flaws().empty());
}

TEST_CASE("load: a server that is slower at the end is told by what became slower") {
  long_run one(100);
  for (std::size_t i = 45; i < pieces; ++i)
    one.answers(i, 800, 3_ms);
  CHECK(has(one.text(), "\nThe answers became slower during the run. From its second quarter to "
                        "its last went requests a second from 600 to 480, P50 from 2.00 ms to 3.00 "
                        "ms, P99 from 2.00 ms to 3.00 ms and the server's CPU for a request from "
                        "1.67 ms to 2.08 ms.\n"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the answers became slower");

  // At a set rate it answers as many, and may only need more for each.
  long_run other(1200);
  for (std::size_t i = 30; i < pieces; ++i)
    other.its.looks[i].processors = 1.2;
  CHECK(has(other.text(), "went the server's CPU for a request from 20.0 ms to 24.0 ms.\n"));
  CHECK_EQ(other.flaws().size(), 1u);

  // An end without any answer is slower too.
  long_run last(1200);
  for (std::size_t i = 45; i < pieces; ++i)
    last.answers(i, 0, 1_ms);
  CHECK(has(last.text(), "requests a second from 50 to 0"));
  CHECK(has(last.text(), "\n  to 1,200 s          0          -          -"));
}

TEST_CASE("load: databases that need more for a request are named beside the slower server") {
  long_run one(1200);
  one.its.databases = true;
  for (std::size_t i = 45; i < pieces; ++i)
    one.its.looks[i].databases = 0.8;
  CHECK(!has(one.text(), "slower")); // that alone is nothing of the server's
  CHECK(one.flaws().empty());
  for (std::size_t i = 45; i < pieces; ++i)
    one.answers(i, 1000, 4_ms);
  CHECK(has(one.text(), "went P50 from 2.00 ms to 4.00 ms and P99 from 2.00 ms to 4.00 ms. So did "
                        "the databases' CPU for a request from 10.0 ms to 16.0 ms: they have more "
                        "rows to look through, and the times may be theirs.\n"));
  one.its.databases = false;
  CHECK(!has(one.text(), "So did"));
  // The databases' memory is not the server's.
  long_run other(1200);
  other.its.databases = true;
  for (std::size_t i = 0; i < pieces; ++i)
    other.its.looks[i].databases_memory += i * 10'000'000;
  CHECK(other.flaws().empty());
}

TEST_CASE("load: a server that keeps something of each request is told with how much") {
  long_run one(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    one.its.looks[i].holds.memory += i * 100'000; // for 1,000 requests
  const std::string text = one.text();
  CHECK(has(text, "\nThe server's memory still grew at the end: between the second quarter and the "
                  "last it went from 82.2 MB to 85.2 MB, which is 300 KB a minute, or 100.0 bytes "
                  "for each request.\n"));
  CHECK(!has(text, "In a run this short"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the server's memory still grew");
  // In a shorter run it is told, and is no doubt.
  one.what.seconds = 599;
  CHECK(has(one.text(), "for each request.\nIn a run this short that can be a server that has not "
                        "filled its pools yet: --seconds 1200 tells.\n"));
  CHECK(one.flaws().empty());

  long_run little(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    little.its.looks[i].holds.memory += i * 30'000; // under a megabyte between the quarters
  CHECK(little.flaws().empty());
  long_run large(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    large.its.looks[i].holds.memory = 1'000'000'000 + i * 600'000; // under 2 %
  CHECK(large.flaws().empty());
}

TEST_CASE("load: open files and threads that become more are told, one of them too") {
  long_run one(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    one.its.looks[i].holds.files += i;
  CHECK(has(one.text(), "\nThe server's open files still grew in number at the end: they went from "
                        "62 to 92.\n"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the server's open files still grew");
  long_run other(1200);
  for (std::size_t i = 45; i < pieces; ++i)
    ++other.its.looks[i].threads;
  CHECK(has(other.text(), "\nThe server's threads still grew in number at the end: they went from "
                          "8 to 9.\n"));
  REQUIRE(other.flaws().size() == 1);
  CHECK_EQ(other.flaws()[0], "the server's threads still grew");
}

TEST_CASE("load: the report has the course of each run, and the doubts of all once") {
  long_run one(1200);
  one.what.runs = 2;
  one.seen.asked = one.seen.right = one.seen.done_in_time = 60'000;
  one.seen.latency.add(2_ms);
  for (std::size_t i = 0; i < pieces; ++i)
    one.its.looks[i].holds.memory += i * 100'000;
  const std::vector<load::tally> runs{one.seen, one.seen};
  load::server_use use;
  use.holds = {{.memory = 85'000'000, .files = 1}, {.memory = 95'000'000, .files = 1}};
  use.courses = {one.its, one.its};
  use.growth_text = "The shop's tables grew.";
  const std::string text = load::report(one.what, 1, true, runs, use);
  CHECK(has(text, "\nserver's memory         90.0 MB      85.0 MB      95.0 MB\n"));
  CHECK(has(text, "\nrun 1\nover the run "));
  CHECK(has(text, "\nrun 2\nover the run "));
  CHECK(has(text, "\nThe shop's tables grew.\n"));
  int told = 0;
  for (const std::string& each : load::flaws(one.what, 1, runs, use))
    told += each == "the server's memory still grew" ? 1 : 0;
  CHECK_EQ(told, 1);
}

TEST_CASE("load: the line of a run that goes on, and what is known of a server that ended") {
  long_run one(1200);
  one.its.looks.resize(6);
  CHECK_EQ(load::progress_text(
               one.what,
               {.until = 120, .part = 120, .answers = 1'481'400, .waited_ns = 1'822'122'000'000},
               one.its),
           "  120 of 1,200 s: 12,345 requests a second, 1.23 ms on average, and the server holds "
           "80.0 MB\n");
  CHECK_EQ(
      load::progress_text(one.what, {.until = 240, .part = 120, .answers = 0, .waited_ns = 0}, {}),
      "  240 of 1,200 s: 0 requests a second\n");
  one.its.looks.back().holds = {.memory = 4'200'000'000, .files = 1024};
  CHECK_EQ(load::ended_text(140, one.its),
           "the server ended 140 s into the run, so there are no numbers. Its memory went from "
           "70.0 MB to 4.20 GB by the last look before that, and its open files from 40 to 1,024");
  CHECK_EQ(load::ended_text(0, {}), "the server ended 0 s into the run, so there are no numbers");
}

TEST_CASE("load: sizes are written with three digits that count") {
  CHECK_EQ(load::size_text(0), "0.00 KB");
  CHECK_EQ(load::size_text(4096), "4.10 KB");
  CHECK_EQ(load::size_text(999'600), "1.00 MB");
  CHECK_EQ(load::size_text(84'200'000), "84.2 MB");
  CHECK_EQ(load::size_text(2'500'000'000), "2.50 GB");
}

namespace {

// A process that does a step for each byte that it is sent, and answers with one when it has.
class stepping {
public:
  stepping() {
    REQUIRE(::pipe(to_) == 0);
    REQUIRE(::pipe(from_) == 0);
    child_ = ::fork();
    if (child_ == 0)
      work();
  }
  stepping(const stepping&) = delete;
  stepping& operator=(const stepping&) = delete;
  ~stepping() {
    end();
    for (const int each : {to_[0], to_[1], from_[0], from_[1]})
      ::close(each);
  }
  void step(char what) {
    char done = 0;
    REQUIRE(::write(to_[1], &what, 1) == 1);
    REQUIRE(::read(from_[0], &done, 1) == 1);
  }
  void end() {
    if (child_ > 0 && ::write(to_[1], "e", 1) == 1)
      ::waitpid(child_, nullptr, 0);
    child_ = 0;
  }
  [[nodiscard]] int number() const { return static_cast<int>(child_); }

private:
  static void take(std::size_t bytes, int kind) {
    void* const at = ::mmap(nullptr, bytes, PROT_READ | PROT_WRITE, kind | MAP_ANONYMOUS, -1, 0);
    if (at == MAP_FAILED)
      ::_exit(1);
    for (std::size_t i = 0; i < bytes; i += 4096)
      static_cast<volatile char*>(at)[i] = 1;
  }
  [[noreturn]] void work() {
    char what = 0;
    while (::read(to_[0], &what, 1) == 1 && what != 'e') {
      if (what == 'm')
        take(std::size_t{20} << 20, MAP_PRIVATE);
      if (what == 's')
        take(std::size_t{40} << 20, MAP_SHARED);
      if (what == 'f' && ::open("/dev/null", O_RDONLY) < 0)
        ::_exit(1);
      if (::write(from_[1], "d", 1) != 1)
        ::_exit(1);
    }
    ::_exit(0);
  }
  int to_[2]{}, from_[2]{};
  ::pid_t child_ = 0;
};
constexpr double megabyte = 1 << 20;

} // namespace

TEST_CASE("load: a look has the memory and the open files that a process took since the last") {
  stepping one, other;
  auto server = load::server_process::named({one.number()});
  const auto databases = load::server_process::named({other.number()});
  REQUIRE(server);
  REQUIRE(databases);
  load::course_watch watch(&*server, &*databases);
  REQUIRE(watch.begin());
  one.step('m');
  one.step('f');
  one.step('f');
  REQUIRE(watch.look());
  one.step('s');
  other.step('m');
  REQUIRE(watch.look());
  const load::course& seen = watch.so_far();
  CHECK(seen.server);
  CHECK(seen.databases);
  REQUIRE(seen.looks.size() == 2);
  const auto grew = [](std::uint64_t from, std::uint64_t to) {
    return (static_cast<double>(to) - static_cast<double>(from)) / megabyte;
  };
  CHECK(grew(seen.first.holds.memory, seen.looks[0].holds.memory) >= 20);
  CHECK(grew(seen.first.holds.memory, seen.looks[0].holds.memory) < 30);
  CHECK_EQ(seen.looks[0].holds.files, seen.first.holds.files + 2);
  CHECK(grew(seen.looks[0].holds.memory, seen.looks[1].holds.memory) >= 40);
  CHECK(grew(seen.first.databases_memory, seen.looks[0].databases_memory) < 1);
  CHECK(grew(seen.looks[0].databases_memory, seen.looks[1].databases_memory) >= 20);
  CHECK_EQ(seen.looks[1].threads, 1u);
  CHECK(seen.looks[1].processors > 0);
  CHECK(seen.looks[1].databases > 0);

  // What two processes share counts once, and what each has for itself for both.
  const auto alone = server->holds();
  other.step('s');
  const auto theirs = databases->holds();
  server->join(*databases);
  const auto both = server->holds();
  REQUIRE(alone);
  REQUIRE(theirs);
  REQUIRE(both);
  CHECK(grew(alone->memory, both->memory) >= 20);
  const double twice = grew(both->memory, alone->memory + theirs->memory);
  CHECK(twice > 39); // the 40 that both have
  CHECK(twice < 41);

  // Without its databases the server is still seen; without the server nothing is.
  other.end();
  load::course_watch rest(&*databases, nullptr);
  CHECK(!rest.begin());
  const auto again = load::server_process::named({one.number()});
  REQUIRE(again);
  load::course_watch left(&*again, &*databases);
  CHECK(left.begin());
  CHECK(!left.so_far().databases);
  CHECK(left.look());
  one.end();
  CHECK(!left.look());
  CHECK_EQ(left.so_far().looks.size(), 1u);
  load::course_watch nobody(nullptr, nullptr);
  CHECK(nobody.begin());
  CHECK(nobody.look());
  CHECK(!nobody.so_far().server);
}

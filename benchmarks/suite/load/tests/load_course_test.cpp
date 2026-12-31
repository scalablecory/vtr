// What a long run says of its server at the end: made of numbers that are given here, but for the
// last case, which looks at a process.
#include "../course.hpp"
#include "../course_watch.hpp"
#include "../report.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <csignal>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <thread>
#include <vector>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>

#include <fcntl.h>
#include <sched.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

using namespace vtr::literals;

namespace {

bool has(std::string_view text, std::string_view part) {
  return text.find(part) != std::string_view::npos;
}

constexpr std::size_t pieces = 60;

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
  [[nodiscard]] std::string text() const { return load::course_text(what.seconds, seen, its); }
  [[nodiscard]] std::vector<std::string> flaws() const {
    return load::course_flaws(what.seconds, seen, its);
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

TEST_CASE("load: the last piece ends with the run, whatever its length") {
  for (std::uint32_t seconds = 20; seconds <= 86'400; ++seconds) {
    const std::size_t all = load::pieces_of(seconds);
    if (load::end_of_piece(seconds, all, all) != seconds) {
      CHECK_EQ(seconds, 0u); // 57 was one, by a sum of rounded parts
      break;
    }
  }
  CHECK_EQ(load::end_of_piece(1200, 60, 1), 20.0);
  CHECK_EQ(load::end_of_piece(57, 50, 0), 0.0);
}

TEST_CASE("load: a server that stays as it is has a table and what may have gone unseen") {
  long_run one(1200);
  const std::string text = one.text();
  CHECK(has(text, "over the run   a second        P50        P99    CPUs     memory   files  "
                  "threads\n"
                  "at its begin                                             70.0 MB      40        "
                  "8\n"
                  "    to 120 s         50    2.00 ms    2.00 ms    1.00    80.0 MB      40        "
                  "8\n"));
  CHECK(has(text, "\n  to 1,200 s "));
  CHECK(has(text, "\nThe fewest answers came from 0 to 20 s: 50 a second, P99 2.00 ms.\n"
                  "A steady change of less than this over the whole run may have gone unseen: "
                  "requests a second 4.3 %, P50 4.5 %, P99 15.0 %, the server's CPU for a request "
                  "4.5 %, the server's memory 1.50 MB, which is 108 MB a day.\n"));
  CHECK_EQ(static_cast<int>(std::count(text.begin(), text.end(), '\n')), 14);
  CHECK(one.flaws().empty());
  one.what.seconds = 599; // too short to say it of the memory
  CHECK(has(one.text(), "P99 15.0 %, the server's CPU for a request 4.5 %.\n"));
  one.what.seconds = 1200;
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
  CHECK(has(one.text(),
            "\nThe answers became slower toward the end of the run. From its second "
            "quarter to its last went requests a second from 600 to 480, P50 from 2.00 ms to 3.00 "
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

  // All through the run, by a twentieth: that is another sentence, over the whole of it.
  long_run even(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    even.answers(i, 1000,
                 vtr::time::nanoseconds(static_cast<std::int64_t>(100'000'000 + i * 100'000)));
  const std::string text = even.text();
  CHECK(has(text, "\nThe answers became slower all through the run. From its beginning to its end, "
                  "by a line through its last three quarters, went P50 from "));
  CHECK(!has(text, "toward the end"));
  CHECK(!has(text, "unseen: P50"));
  CHECK(has(text, "unseen: the server's memory "));
  CHECK_EQ(even.flaws().size(), 1u);
}

TEST_CASE("load: times that are mostly the tool's own name no server that became slower") {
  long_run one(1200);
  for (std::size_t i = 45; i < pieces; ++i)
    one.answers(i, 1000, 3_ms);
  for (const auto& piece : one.seen.pieces)
    one.seen.latency.add(piece.latency);
  CHECK(has(one.text(), "P50 from 2.00 ms to 3.00 ms and P99 from 2.00 ms to 3.00 ms"));
  REQUIRE(one.flaws().size() == 1);
  for (int i = 0; i < 100; ++i)
    one.seen.lateness.add(1'600_us);
  CHECK(one.flaws().empty());
  CHECK(has(one.text(), "\n    to 120 s         50  < 2.00 ms  < 2.00 ms"));
  CHECK(has(one.text(), "a second, P99 < 2.00 ms."));
  // One piece alone can have such times, and then the report has the sentence as well.
  one.seen.latency = {};
  one.seen.latency.add(10_ms);
  one.seen.right = one.seen.asked = 1;
  CHECK(has(load::report(one.what, 1, true, {&one.seen, 1}, {}), "\n\"<\" before a time: "));
}

TEST_CASE("load: answers that became slower on a busy computer are no word against the server") {
  long_run one(1200);
  for (std::size_t i = 45; i < pieces; ++i)
    one.answers(i, 800, 3_ms);
  const char* const only_once = "\nWhether the server does that, a second run of the same load "
                                "tells: of 100 steady runs up to 11 show it by chance.\n";
  CHECK(has(one.text(), only_once));

  // This program's threads wait for nobody but other programs.
  const long_run quiet = one;
  for (load::course_look& each : one.its.looks)
    each.tool_in_line = 0.06;
  CHECK(has(one.text(), "\nThat says nothing of the server: the computer was busy with other "
                        "programs. This program's threads stood in line for a processor, as a part "
                        "of the time that they wanted one, from 6.0 % to 6.0 %.\n"));
  CHECK(!has(one.text(), only_once));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the computer was busy");
  one = quiet;
  for (load::course_look& each : one.its.looks)
    each.tool_in_line = 0.04;
  CHECK_EQ(one.flaws()[0], "the answers became slower");
  // Also when that was over before the end.
  one = quiet;
  for (std::size_t i = 15; i < 30; ++i)
    one.its.looks[i].tool_in_line = 0.2;
  CHECK_EQ(one.flaws()[0], "the computer was busy");

  // The server's own threads wait for each other all the time: more than before is a sign, and only
  // when a request costs it no more than before.
  one = quiet;
  for (std::size_t i = 0; i < pieces; ++i) {
    one.its.looks[i].in_line = 0.5;
    one.its.looks[i].processors = i < 45 ? 1 : 0.8;
  }
  CHECK_EQ(one.flaws()[0], "the answers became slower");
  for (std::size_t i = 45; i < pieces; ++i)
    one.its.looks[i].in_line = 0.6;
  CHECK_EQ(one.flaws()[0], "the computer was busy");
  CHECK(has(one.text(), "The server's threads stood in line for a processor, as a part of the time "
                        "that they wanted one, from 50.0 % to 60.0 %.\n"));
  for (load::course_look& each : one.its.looks)
    each.processors = 1;
  CHECK_EQ(one.flaws()[0], "the answers became slower");

  // What came only near its end is told of a server, and not of a busy computer.
  long_run late(1200);
  for (load::course_look& each : late.its.looks)
    each.tool_in_line = 0.3;
  CHECK(!has(late.text(), "busy"));
  CHECK(late.flaws().empty());
}

TEST_CASE("load: a run that varies too much to show a change says so") {
  long_run one(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    one.answers(i, 1000, vtr::time::milliseconds(static_cast<std::int64_t>(10 + i * i * 7 % 61)));
  CHECK(one.flaws().empty());
  CHECK(has(one.text(),
            "\nThe run is too short, or varies too much, to tell a steady change of P50 "
            "and P99.\n"));
  CHECK(has(one.text(), "unseen: requests a second 4.3 %, the server's CPU"));
}

TEST_CASE("load: the piece in which a server stood still is named, and a doubt") {
  long_run one(1200);
  one.answers(32, 20, 9_ms);
  CHECK(has(one.text(),
            "\nThe fewest answers came from 640 to 660 s: 1 a second, P99 9.00 ms. That "
            "is less than half of the usual 50: the server stood still for a while, or "
            "something else on this computer did not let it work.\n"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "hardly an answer from 640 to 660 s");
  one.answers(32, 0, 9_ms);
  CHECK(has(one.text(), "from 640 to 660 s: 0 a second. That is"));
  one.answers(32, 500, 9_ms);
  CHECK(has(one.text(), "from 640 to 660 s: 25 a second, P99 9.00 ms.\n"));
  CHECK(one.flaws().empty());
  // Of twenty in a piece there are now and then eight.
  long_run few(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    few.answers(i, i == 7 ? 8 : 20, 2_ms);
  CHECK(few.flaws().empty());
}

TEST_CASE(
    "load: a run that ended before its time has the course until then, in a last short line") {
  long_run one(1200);
  one.seen.pieces.resize(25);
  one.its.looks.resize(25);
  const std::string text = load::course_text(500, one.seen, one.its);
  CHECK(has(text, "\n     to 40 s         50 "));
  CHECK(has(text, "\n    to 480 s         50 "));
  CHECK(has(text, "\n    to 500 s         50    2.00 ms    2.00 ms    1.00    80.0 MB"));
  // Of a few pieces nothing is said but what they were.
  one.seen.pieces.resize(3);
  one.its.looks.resize(3);
  one.its.looks[2].holds.memory = 900'000'000;
  CHECK(!has(load::course_text(60, one.seen, one.its), "unseen"));
  CHECK(load::course_flaws(60, one.seen, one.its).empty());
}

TEST_CASE("load: what a server held at the end is the middle of the last quarter's looks") {
  long_run one(1200);
  one.its.looks.back().holds = {.memory = 500'000'000, .files = 7};
  const load::holding last = {.memory = 510'000'000, .files = 9};
  CHECK_EQ(load::held_at_the_end(one.its, last).memory, 80'000'000u);
  CHECK_EQ(load::held_at_the_end(one.its, last).files, 9u);
  for (std::size_t i = 45; i < pieces; ++i)
    one.its.looks[i].holds.memory = 90'000'000;
  CHECK_EQ(load::held_at_the_end(one.its, last).memory, 90'000'000u);
  CHECK_EQ(load::held_at_the_end({}, last).memory, 510'000'000u);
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
  CHECK(has(one.text(), "went P50 from 2.00 ms to 4.00 ms and P99 from 2.00 ms to 4.00 ms.\nThe "
                        "databases' CPU for a request went from 10.0 ms to 16.0 ms in that time: "
                        "they have more rows to look through, and the times may be theirs.\n"));
  one.its.databases = false;
  CHECK(!has(one.text(), "databases"));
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
  CHECK(has(text, "\nThe server's memory still grew at the end: where it was lowest it went from "
                  "79.8 MB to 85.8 MB over the run, which is 300 KB a minute, or 100.0 bytes for "
                  "each request.\nThat can also be a server that fills its pools, or has not "
                  "collected its garbage yet: --seconds 3600 tells.\n"));
  // No word on memory beside it.
  CHECK(has(text, "P99 15.0 %, the server's CPU for a request 4.5 %.\n"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the server's memory still grew");
  // In a shorter run it is told, and is no doubt.
  one.what.seconds = 60;
  CHECK(has(one.text(), "for each request.\nThat can also be a server that fills its pools, or has "
                        "not collected its garbage yet: --seconds 1200 tells.\n"));
  CHECK(one.flaws().empty());

  long_run little(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    little.its.looks[i].holds.memory += i * 16'000; // under a megabyte over the run
  CHECK(little.flaws().empty());
  long_run large(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    large.its.looks[i].holds.memory = 1'000'000'000 + i * 160'000; // under 1 %
  CHECK(large.flaws().empty());

  // Pools that fill are told too, and are no doubt.
  long_run filling(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    filling.its.looks[i].holds.memory +=
        static_cast<std::uint64_t>(1e8 * (1 - std::exp(-static_cast<double>(i) / 20)));
  CHECK(has(filling.text(), "\nThe server's memory grew, and less and less: where it was lowest "));
  CHECK(filling.flaws().empty());
}

TEST_CASE("load: what rose only late in the run is told with the run that would show more") {
  long_run one(1200);
  for (std::size_t i = 54; i < pieces; ++i) {
    one.answers(i, 1000, 3_ms);
    one.its.looks[i].holds.memory = 95'000'000;
  }
  CHECK(has(one.text(),
            "\nOnly late in the run went P50 from 2.00 ms to 3.00 ms, P99 from 2.00 ms to 3.00 ms "
            "and the server's memory where it was lowest from 80.0 MB to 95.0 MB. The run is too "
            "short to say whether that goes on: --seconds 3600 tells.\nA steady change"));
  CHECK(one.flaws().empty());
}

TEST_CASE("load: open files and threads that become more and more are told, and a few are not") {
  long_run one(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    one.its.looks[i].holds.files += i;
  CHECK(has(one.text(), "\nThe server's open files still grew in number at the end: they went from "
                        "38 to 98.\n"));
  REQUIRE(one.flaws().size() == 1);
  CHECK_EQ(one.flaws()[0], "the server's open files still grew");
  long_run other(1200);
  for (std::size_t i = 0; i < pieces; ++i)
    other.its.looks[i].threads += i / 6;
  CHECK(
      has(other.text(), "\nThe server's threads still grew in number at the end: they went from "));
  REQUIRE(other.flaws().size() == 1);
  CHECK_EQ(other.flaws()[0], "the server's threads still grew");
  // One more now and then, and many at once and then no more.
  long_run healthy(1200);
  for (std::size_t i = 0; i < pieces; ++i) {
    healthy.its.looks[i].threads += i / 15;
    healthy.its.looks[i].holds.files += i < 46 ? 0 : 100;
  }
  CHECK(!has(healthy.text(), "in number"));
  CHECK(healthy.flaws().empty());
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
  CHECK_EQ(load::ended_text(120, 140, one.its),
           "the server ended between 120 and 140 s of the run. Its memory went from 70.0 MB to "
           "4.20 GB by the last look before that, and its open files from 40 to 1,024");
  CHECK_EQ(load::ended_text(0, 0, {}), "the server ended before the measured time began");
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
  const auto tool = load::server_process::this_one();
  load::course_watch watch(&*server, &*databases, tool);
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
  load::course_watch rest(&*databases, nullptr, tool);
  CHECK(!rest.begin());
  const auto again = load::server_process::named({one.number()});
  REQUIRE(again);
  load::course_watch left(&*again, &*databases, tool);
  CHECK(left.begin());
  CHECK(!left.so_far().databases);
  CHECK(left.look());
  one.end();
  CHECK(!left.look());
  CHECK_EQ(left.so_far().looks.size(), 1u);
  load::course_watch nobody(nullptr, nullptr, tool);
  CHECK(nobody.begin());
  CHECK(nobody.look());
  CHECK(!nobody.so_far().server);
}

TEST_CASE("load: a look has how long the threads of the server and of this tool stood in line") {
  // Two that compute on one processor, and one that waits for its next step.
  ::cpu_set_t one_processor;
  CPU_ZERO(&one_processor);
  CPU_SET(::sched_getcpu(), &one_processor);
  std::vector<::pid_t> greedy;
  for (int i = 0; i < 2; ++i) {
    const ::pid_t child = ::fork();
    if (child == 0) {
      ::alarm(20); // it ends also when this test does not end it
      ::sched_setaffinity(0, sizeof one_processor, &one_processor);
      volatile unsigned turns = 0;
      while (true) {
        const unsigned before = turns;
        turns = before + 1;
      }
    }
    greedy.push_back(child);
  }
  stepping idle;
  const auto busy = load::server_process::named({static_cast<int>(greedy[0])});
  const auto other = load::server_process::named({idle.number()});
  REQUIRE(busy);
  REQUIRE(other);
  load::course_watch as_server(&*busy, nullptr, *other);
  load::course_watch as_tool(&*other, nullptr, *busy);
  CHECK(as_server.begin());
  CHECK(as_tool.begin());
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  CHECK(as_server.look());
  CHECK(as_tool.look());
  for (const ::pid_t each : greedy) {
    ::kill(each, SIGKILL);
    ::waitpid(each, nullptr, 0);
  }
  const load::course_look server = as_server.so_far().looks.at(0);
  const load::course_look tool = as_tool.so_far().looks.at(0);
  CHECK(as_tool.so_far().lines);
  CHECK(server.in_line > 0.2);
  CHECK(server.tool_in_line < 0.1);
  CHECK(tool.tool_in_line > 0.2);
  CHECK(tool.in_line < 0.1);
}

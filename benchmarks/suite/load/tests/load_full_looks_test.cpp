// What follows from all looks at a server that did not get to a share, with looks that are made up.
#include "../full_looks.hpp"

#include <optional>
#include <string>
#include <vtr/testing/testing.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::limit;

namespace {

constexpr load::device_look full_way{.number = 5, .share = 0.95};
constexpr load::device_look free_way{.number = 5, .share = 0.6};

// Two seconds of a machine with several cores, of three threads that make the load.
load::outcome look(double share, double busiest, std::optional<load::device_look> way = free_way) {
  load::outcome out;
  out.seen.asked = out.seen.right = out.seen.done_in_time = 200'000;
  out.seen.used.computed = 3_s;
  out.seen.busiest_thread = 1_s;
  out.seconds = 2;
  out.share = share;
  out.work.busiest = busiest;
  out.way = way;
  return out;
}

load::full_looks looks_at(const load::outcome& best) {
  load::full_looks full{.look = {}, .best = best, .machine = true, .threads = 3};
  full.saw(128, best);
  return full;
}

// The words for one look, as the first of all.
std::string unsure_by(auto change) {
  load::outcome seen = look(0.42, 0.95);
  change(seen);
  return looks_at(seen).unsure;
}

} // namespace

TEST_CASE("load: a look at a machine that cannot be believed leaves no verdict") {
  const load::outcome core_full = look(0.42, 0.95);
  load::full_looks full = looks_at(core_full);
  CHECK(full.what_stopped(0.5, core_full, core_full) == limit::thread);
  // The longer look has no figures, since the machine fell silent.
  load::outcome silent;
  silent.no_share = "the machine tells it itself";
  full.saw(128, silent);
  CHECK(full.what_stopped(0.5, core_full, core_full) == limit::unsure);
  CHECK_EQ(full.unsure, "the machine tells it itself");
  // A good one after it changes nothing, and the first reason stays.
  full.saw(128, core_full);
  full.saw(512, load::outcome{});
  CHECK(full.what_stopped(0.5, core_full, core_full) == limit::unsure);
  CHECK_EQ(full.unsure, "the machine tells it itself");

  // Nor is it said that the way was full, or that it waited.
  for (const load::outcome& one : {look(0.42, 0.8, full_way), look(0.42, 0.8)}) {
    load::full_looks others = looks_at(one);
    CHECK(others.what_stopped(0.5, one, one) != limit::unsure);
    others.saw(512, load::outcome{}); // of which the reason would say "with up to 512"
    CHECK(others.what_stopped(0.5, one, one) == limit::unsure);
    CHECK_EQ(others.unsure, "how much it computed is not known");
  }
  // For a program nothing of that counts.
  full.machine = false;
  CHECK(full.what_stopped(0.5, core_full, core_full) == limit::thread);
}

TEST_CASE("load: a look with silent, missing or wrong answers cannot be believed") {
  CHECK_EQ(unsure_by([](auto&) {}), "");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.silent = 32; }),
           "32 of the 128 connections never had an answer in a look at it");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.not_open = 3; }),
           "3 of the 128 connections were not open when a look at it began");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.unanswered = 1; }),
           "1 of the 200,000 requests of a look at it never had an answer");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.done_in_time = 0; }),
           "no right answer came in a look at it");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.broken_off = 1; }),
           "connections ended with an error in a look at it");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.broke_rules = 1; }),
           "connections ended with an error in a look at it");
  // One is enough, though a program may have two in a hundred at a rate that it holds.
  CHECK_EQ(unsure_by([](auto& one) { one.seen.wrong_status = 1; }),
           "1 of the 200,000 requests of a look at it went wrong");
  CHECK_EQ(unsure_by([](auto& one) { one.seen.wrong_status = 2'000; }),
           "2,000 of the 200,000 requests of a look at it went wrong");
  // Of a try before this one, which was told of too late.
  CHECK_EQ(unsure_by([](auto& one) { one.dropped = "that"; }), "that");
}

TEST_CASE("load: the look that failed says why, and the longer one how much the machine can do") {
  // The longer look had 57 % with a full way; then the machine did not hold a rate for 50 %, twice.
  load::full_looks full = looks_at(look(0.57, 0.8, full_way));
  full.judged = true;
  const load::outcome last = look(0.31, 0.5);
  full.saw(128, last);
  CHECK(full.what_stopped(0.5, last, look(0.3, 0.5)) == limit::held_up);
  // What the failing look shows counts.
  CHECK(full.what_stopped(0.5, look(0.31, 0.5, full_way), last) == limit::way);
  // A full core in a short look says nothing when the longer one has none.
  full = looks_at(look(0.42, 0.85));
  CHECK(full.what_stopped(0.5, full.best, look(0.43, 0.95)) == limit::thread);
  full.judged = true;
  CHECK(full.what_stopped(0.5, full.best, look(0.43, 0.95)) == limit::elsewhere);
}

TEST_CASE("load: the most that a machine used is that of all looks") {
  load::full_looks full = looks_at(look(0.435, 0.8));
  full.judged = true;
  CHECK_EQ(full.at_most(full.best), 0.435);
  full.saw(512, look(0.52, 0.8));
  full.saw(128, look(0.41, 0.8));
  CHECK_EQ(full.at_most(full.best), 0.52);
  CHECK(full.what_stopped(0.5, full.best, full.best) == limit::elsewhere);
  CHECK(full.what_stopped(0.46, full.best, full.best) == limit::held_up);
  full.machine = false;
  CHECK_EQ(full.at_most(full.best), 0.435);
}

TEST_CASE("load: a full thread of the tool comes before a full way to a machine") {
  load::outcome one = look(0.42, 0.8, full_way);
  load::full_looks full = looks_at(one);
  one.seen.used.computed = 4_s; // two thirds of the three threads' time
  one.seen.busiest_thread = 1'690_ms;
  CHECK(full.what_stopped(0.5, one, one) == limit::way);
  one.seen.busiest_thread = 1'700_ms;
  CHECK(full.what_stopped(0.5, one, one) == limit::tool);
  one.way = free_way;
  CHECK(full.what_stopped(0.5, one, one) == limit::tool);
  full.machine = false;
  CHECK(full.what_stopped(0.5, one, one) == limit::elsewhere);
}

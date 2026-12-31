#include "run_watch.hpp"
#include "course_watch.hpp"
#include "machine_times.hpp"
#include "system.hpp"

#include <algorithm>
#include <chrono>
#include <csignal>
#include <cstdio>
#include <thread>

namespace load {
namespace {

using namespace std::chrono_literals;
namespace time = vtr::time;
using clock = std::chrono::steady_clock; // the one of net::run's loops

std::atomic<bool> wanted_to_end{false};
static_assert(std::atomic<bool>::is_always_lock_free); // a handler sets it

extern "C" void note_the_wish(int) {
  wanted_to_end.store(true);
  std::signal(SIGINT, SIG_DFL);
}

// False when the person wants the end before that.
bool sleep_or_asked(clock::time_point until) {
  constexpr std::chrono::milliseconds at_most{200};
  while (!end_on_request::asked()) {
    const clock::time_point now = clock::now();
    if (now >= until)
      return true;
    std::this_thread::sleep_until(std::min(until, now + at_most));
  }
  return false;
}

// Looks at the server at the end of each piece of a long run, and tells the person how it goes.
void follow(const options& what, const bench& on, clock::time_point from, signals& threads,
            outcome& out) {
  const std::size_t pieces = pieces_of(what.seconds);
  const server_process tool = server_process::this_one();
  course_watch its(on.process ? &*on.process : nullptr, on.databases ? &*on.databases : nullptr,
                   tool);
  bool there = its.begin();
  auto [answers, waited] = threads.sum();
  const std::size_t each_line = what.seconds < 60 ? pieces + 1 : pieces / 10;
  const scenario* const mix = on.server.right.of;
  std::size_t over = 0; // pieces that have a look
  bool goes_on = there;
  while (goes_on && over < pieces) {
    const double until = end_of_piece(what.seconds, pieces, over + 1);
    if (!sleep_or_asked(from + std::chrono::nanoseconds(static_cast<std::int64_t>(until * 1e9)))) {
      out.broken_off =
          "you ended the run after " +
          with_commas(static_cast<std::uint64_t>(end_of_piece(what.seconds, pieces, over))) +
          " s that were looked at";
      break;
    }
    there = goes_on = its.look();
    if (!there)
      break;
    ++over;
    if (mix != nullptr && mix->cold() && mix->cold()->too_few)
      goes_on = over == pieces; // else the one who asked for the run says it
    if (over % each_line == 0) {
      const auto [all_answers, all_waited] = threads.sum();
      say(progress_text(what,
                        {.until = until,
                         .part = end_of_piece(what.seconds, pieces, each_line),
                         .answers = all_answers - std::exchange(answers, all_answers),
                         .waited_ns = all_waited - std::exchange(waited, all_waited)},
                        its.so_far()));
    }
  }
  out.its_course = its.so_far();
  out.looked_at = over;
  out.lasted = end_of_piece(what.seconds, pieces, over);
  if (!there) {
    const bool began = !(over == 0 && out.its_course.first.holds.memory == 0);
    out.broken_off = ended_text(
        out.lasted, began ? end_of_piece(what.seconds, pieces, over + 1) : 0, out.its_course);
  }
  if (over < pieces)
    threads.enough.store(true);
}

} // namespace

void say(std::string_view text) {
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fflush(stdout);
}

std::string bench::name() const { return process ? process->name() : machine ? "the machine" : ""; }
std::optional<server_times> bench::until_now(const options& what) const {
  return process   ? process->until_now()
         : machine ? machine_times(what, whom, server.at)
                   : std::nullopt;
}

std::string broken_text(const outcome& run, std::size_t number) {
  std::string out = "Run " + std::to_string(number) + " ended before its time";
  if (number > 1)
    out += ", and is not in the numbers above";
  if (run.looked_at == 0)
    return out + ".\n";
  return out + ". Until then:\n" + course_text(run.lasted, run.seen, run.its_course);
}

end_on_request::end_on_request() {
  wanted_to_end.store(false);
  before_ = std::signal(SIGINT, note_the_wish);
  if (before_ == SIG_IGN) // who started this program does not want it to hear that
    std::signal(SIGINT, SIG_IGN);
}
end_on_request::~end_on_request() {
  if (before_ != SIG_ERR)
    std::signal(SIGINT, before_);
}
bool end_on_request::asked() noexcept { return wanted_to_end.load(); }

void watch(const options& what, const bench& on, std::int64_t start, signals& threads,
           outcome& out) {
  const clock::time_point from{std::chrono::nanoseconds(start)};
  const auto databases_used = [&] {
    return on.databases ? on.databases->until_now() : std::nullopt;
  };
  const auto lost = [&] {
    return what.speaks == protocol::http3 ? losses_until_now(on.server.at.port())
                                          : datagram_losses{};
  };
  std::this_thread::sleep_until(from);
  const auto before = on.until_now(what);
  // A machine's answer waits behind the load's own. The last one is to come before that ends.
  const clock::duration asking = on.machine ? clock::now() - from : clock::duration{};
  const auto databases_before = databases_used();
  const auto lost_before = lost();
  // Of a machine alone: a program is no further than this computer's own memory.
  const auto for_devices = [&] {
    return on.machine ? time_for_devices() : std::vector<time::duration>{};
  };
  const auto devices_before = for_devices();
  const clock::time_point devices_from = clock::now();
  if (pieces_of(what.seconds) != 0) {
    follow(what, on, from, threads, out);
    if (threads.enough.load())
      return;
  }
  const clock::time_point end = from + std::chrono::seconds(what.seconds);
  std::this_thread::sleep_until(end - asking);
  const auto since = [&] { return time::nanoseconds((clock::now() - from) / 1ns); };
  const time::duration asked = since();
  const auto after = on.until_now(what);
  out.said_late = on.machine && !(before && after &&
                                  in_the_run(time::seconds(what.seconds),
                                             time::nanoseconds(asking / 1ns), asked, since()));
  std::this_thread::sleep_until(end);
  out.way = busiest_for_devices(devices_before, for_devices(),
                                time::nanoseconds((clock::now() - devices_from) / 1ns));
  if (const auto now = databases_used(); databases_before && now && on.databases_processors != 0) {
    const server_work theirs = work_between(*databases_before, *now);
    out.databases_share = theirs.processors / static_cast<double>(on.databases_processors);
    out.databases_busiest = theirs.busiest;
  }
  if (on.process)
    if (const auto last = on.process->holds())
      out.holds = held_at_the_end(out.its_course, *last);
  out.datagrams_lost = lost_between(lost_before, lost());
  if (!before || !after || out.said_late)
    return;
  out.work = work_between(*before, *after);
  out.share = out.work.processors / static_cast<double>(on.processors);
}

} // namespace load

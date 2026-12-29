// What a run saw: counts of how its requests ended, and the times of the right answers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vtr/time/time.hpp>

#include "histogram.hpp"

namespace load {

// What a thread computed, and how long it stood in line for a processor that another one had.
struct thread_use {
  vtr::time::duration computed{};
  vtr::time::duration in_line{};
};

// What one thread saw, or several together.
struct tally {
  histogram latency;  // of the right answers, and the waits of the unanswered
  histogram lateness; // of the tool: from when a request could go out until it did
  // The requests that count (the top of worker.hpp): asked is the sum of the seven below it.
  std::uint64_t asked = 0;
  std::uint64_t right = 0;
  std::uint64_t wrong_status = 0;
  std::uint64_t wrong_content = 0; // of another length than the right one's
  std::uint64_t changed = 0;       // of its status and length, with other bytes
  std::uint64_t lost = 0;          // the connection failed, or what came was no answer
  std::uint64_t cut_off = 0;       // the server ended it without a whole answer, and nothing else
  std::uint64_t unanswered = 0;    // when the patience was over
  // The right answers that came in the measured time, whenever they were asked for.
  std::uint64_t done_in_time = 0;
  // With a rate: the requests that were due in the measured time, and those that ended in it,
  // in whatever way and whenever they were due.
  std::uint64_t due_in_time = 0;
  std::uint64_t ended_in_time = 0;
  // Requests whose connection ended without an answer to them, and that went out again: on a
  // connection of which the server had said that it ends, and on one that ended without a word.
  std::uint64_t sent_again = 0;
  std::uint64_t dropped = 0;
  // Those that went out again since the server had ended their connection with an error; how many
  // connections it ended so, and the last error's name.
  std::uint64_t thrown_back = 0;
  std::uint64_t broken_off = 0;
  std::string_view broken_off_with; // of static storage
  // The fewest requests that the server took at once on a connection, by its own word.
  std::size_t least_at_once = std::numeric_limits<std::size_t>::max();
  // Those that were the first on a connection after a long idle time, and how many of them went
  // like the dropped ones. Servers end a connection that is idle for long, and a request can cross
  // with that: nobody can say of one which it was. settle() says it of many.
  std::uint64_t idle_sent = 0;
  std::uint64_t idle_dropped = 0;
  std::uint64_t connected_in_time = 0; // connections made in the measured time, with TLS its
                                       // handshake too
  std::uint64_t failed_connects = 0;   // in the whole run
  std::string_view not_taken_since;    // why the last of them failed; of static storage
  std::uint64_t silent = 0;            // connections that had requests, and never an answer
  thread_use used;                     // by the tool's threads in the measured time
  std::uint16_t other_status = 0;      // the last wrong one; 0: there was none
  // The answers of `changed`, until settle() has decided what they are.
  histogram changed_latency;
  std::uint64_t changed_in_time = 0;
  bool page_changes = false; // settle() found that the page is another one now and then

  void add(const tally& other) noexcept {
    latency.add(other.latency);
    lateness.add(other.lateness);
    asked += other.asked;
    right += other.right;
    wrong_status += other.wrong_status;
    wrong_content += other.wrong_content;
    changed += other.changed;
    lost += other.lost;
    cut_off += other.cut_off;
    unanswered += other.unanswered;
    done_in_time += other.done_in_time;
    due_in_time += other.due_in_time;
    ended_in_time += other.ended_in_time;
    sent_again += other.sent_again;
    dropped += other.dropped;
    thrown_back += other.thrown_back;
    broken_off += other.broken_off;
    if (!other.broken_off_with.empty())
      broken_off_with = other.broken_off_with;
    least_at_once = std::min(least_at_once, other.least_at_once);
    idle_sent += other.idle_sent;
    idle_dropped += other.idle_dropped;
    connected_in_time += other.connected_in_time;
    failed_connects += other.failed_connects;
    if (!other.not_taken_since.empty())
      not_taken_since = other.not_taken_since;
    silent += other.silent;
    used.computed += other.used.computed;
    used.in_line += other.used.in_line;
    if (other.other_status != 0)
      other_status = other.other_status;
    changed_latency.add(other.changed_latency);
    changed_in_time += other.changed_in_time;
    page_changes = page_changes || other.page_changes;
  }

  // After a run, with the tallies of all threads together. A page with a clock in it is the same
  // for the first look and another one a second later: when more answers have the right status and
  // length with other bytes than with the right ones, it is such a page, and they are right.
  // And a server's end of an idle connection meets a request only when both are on their way at
  // the same moment, which is a matter of microseconds: when more than one in a hundred went so,
  // the server dropped them.
  void settle() noexcept {
    if (idle_dropped > 1 && idle_dropped * 100 > idle_sent)
      dropped += std::exchange(idle_dropped, 0);
    if (changed <= right)
      return;
    page_changes = true;
    right += changed;
    changed = 0;
    done_in_time += changed_in_time;
    changed_in_time = 0;
    latency.add(changed_latency);
    changed_latency = {};
  }

  // The requests that did not get the right answer, or not at once.
  [[nodiscard]] std::uint64_t went_wrong() const noexcept {
    return wrong_status + wrong_content + changed + lost + cut_off + dropped + thrown_back;
  }
};

} // namespace load

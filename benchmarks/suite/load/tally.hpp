// What a run saw: counts of how its requests ended, and the times of the right answers.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string_view>
#include <utility>
#include <vector>
#include <vtr/time/time.hpp>

#include "histogram.hpp"

namespace load {

// What a thread computed, and how long it stood in line for a processor that another one had.
struct thread_use {
  vtr::time::duration computed{};
  vtr::time::duration in_line{};
};

// The time within which so many of 1,000 requests had their answers, as a word about the server.
// When the tool's own delay at the same place is over half of it, the server was faster than that,
// and nobody can say by how much: `at_most`. compare.py has the same rule (Side.is_the_tools).
[[nodiscard]] inline histogram::reading
of_the_server(const histogram& latency, const histogram& lateness, std::uint32_t place) noexcept {
  histogram::reading out = latency.within(place);
  out.at_most = !out.at_least && lateness.within(place).time * 2 > out.time;
  return out;
}

// The requests of one call of a scenario. Those that never got a place are in none.
struct call_tally {
  std::string_view name;          // the scenario's, which outlives this
  histogram latency = {};         // as tally::latency
  std::uint64_t done_in_time = 0; // as tally::done_in_time
  std::uint64_t not_right = 0;    // that count, and got no right answer
  // From the run's first moment on, also before the measured time: those that were drawn, sent or
  // not, and those of them with a right answer.
  std::uint64_t drawn = 0;
  std::uint64_t right_in_all = 0;
  // The numbers of their customers (scenario::customer_of), added up.
  std::uint64_t customers_drawn = 0;
  std::uint64_t customers_right = 0;
};

// The answers that came in one piece of the measured time, whenever they were asked for. One of
// `tally::changed` is with the right ones here: only at the end can be said what it is.
struct piece_tally {
  histogram latency;
  std::uint64_t wrong = 0;
  void add(const piece_tally& other) noexcept {
    latency.add(other.latency);
    wrong += other.wrong;
  }
};

// After the measured time a thread waits for the answers that are due: until none has come for the
// first of these, and for the second at most. A server with 10,000 requests under way that does
// 2,500 a second needs 4 s for them, and that is no fault.
inline constexpr vtr::time::duration quiet_ends = vtr::time::seconds(5);
inline constexpr vtr::time::duration waits_at_most = vtr::time::seconds(30);

// How long a thread that makes the load did not get to its work, though it wanted to: it had no
// processor, or too much to do at once.
struct stand_stills {
  static constexpr vtr::time::duration least = vtr::time::milliseconds(2); // less does not count
  vtr::time::duration together{}, longest{};
  void add(vtr::time::duration late) noexcept {
    if (late < least)
      return;
    together = together + late;
    longest = std::max(longest, late);
  }
  void add(const stand_stills& other) noexcept {
    together = together + other.together;
    longest = std::max(longest, other.longest);
  }
};

// The lowest and the highest port of this computer that connections had; `last` 0: there was none.
struct port_range {
  std::uint16_t first = 65535, last = 0;

  // Nothing for a stream that does not tell its own.
  template <class Stream>
  void note(const Stream& way) noexcept {
    if constexpr (requires { way.local_endpoint(); })
      if (const std::uint16_t mine = way.local_endpoint().port(); mine != 0)
        add({mine, mine});
  }
  void add(const port_range& other) noexcept {
    first = std::min(first, other.first);
    last = std::max(last, other.last);
  }
};

// What one thread saw, or several together.
struct tally {
  histogram latency;   // of the right answers, and the waits of the unanswered
  histogram lateness;  // of the tool: from when a request could go out until it did
  stand_stills stands; // of the tool too, from the measured time's beginning to the last answer
  // The requests that count (the top of worker.hpp): asked is the sum of the nine below it.
  std::uint64_t asked = 0;
  std::uint64_t right = 0;
  std::uint64_t wrong_status = 0;
  std::uint64_t wrong_content = 0; // of another length than the right one's
  std::uint64_t changed = 0;       // of its status and length, with other bytes
  std::uint64_t malformed = 0; // the answer breaks the protocol's rules, or its head is too large
  std::uint64_t lost = 0;      // the connection failed with it
  std::uint64_t cut_off = 0;   // the server ended it without a whole answer, and nothing else
  // The same as idle_dropped below, for requests that may not be sent twice.
  std::uint64_t idle_lost = 0;
  std::uint64_t unanswered = 0; // when nobody waited for them any more (quiet_ends, waits_at_most)
  // From the end of the measured time to the last answer after it; and whether answers still came
  // when waits_at_most was over.
  vtr::time::duration rest{};
  bool rest_went_on = false;
  // Of the unanswered: those that never went out, since the server took no more on the connection.
  std::uint64_t never_sent = 0;
  std::string_view reset_with; // the code of the last of `cut_off`, if one came; of static storage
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
  // Times that the server refused a request alone, before it had begun with it: it went out again.
  std::uint64_t refused = 0;
  // The five counts of what went out again are of times: a request can be in one of them more than
  // once. These are the requests, each once for each count.
  std::uint64_t sent_again_requests = 0;
  std::uint64_t dropped_requests = 0;
  std::uint64_t refused_requests = 0;
  std::uint64_t thrown_back_requests = 0;
  std::uint64_t idle_requests = 0;
  // Of `right` and of `changed`, those whose request had been dropped, refused or thrown back
  // before; and of the others those that had been idle_dropped.
  std::uint64_t right_late = 0, changed_late = 0;
  std::uint64_t right_after_idle = 0, changed_after_idle = 0;
  // Those that went out again since their connection had ended with an error. How many connections
  // the server ended so, and how many this program, since the server had broken a rule; and the
  // last error's name of each kind, of static storage.
  std::uint64_t thrown_back = 0;
  std::uint64_t broken_off = 0;
  std::string_view broken_off_with;
  std::uint64_t broke_rules = 0;
  std::string_view broke_rule;
  // Datagrams that came and that a socket of this program had no room for, since the measured time
  // began.
  std::uint64_t datagrams_lost = 0;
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
  port_range ports;                    // of this program's TCP connections, in the whole run
  std::uint64_t not_open = 0;          // of the run's connections, when its load began
  std::uint64_t silent = 0;            // connections that had requests, and never an answer
  thread_use used;                     // by the tool's threads in the measured time
  // What the one of them computed that computed the most, of several runs in one of them.
  vtr::time::duration busiest_thread{};
  std::uint16_t other_status = 0; // the last wrong one; 0: there was none
  // The answers of `changed`, until settle() has decided what they are.
  histogram changed_latency;
  std::uint64_t changed_in_time = 0;
  bool page_changes = false;       // settle() found that the page is another one now and then
  bool waited_for_acts = false;    // requests did, on HTTP/1.1, for one that acts (scenario.hpp)
  std::vector<piece_tally> pieces; // of the measured time, as many as part::pieces says
  std::vector<call_tally> calls;   // each of the scenario, in its order; without one empty
  // Of a scenario, from the run's first moment on: the requests with any answer, and of those with
  // a cold session (cold.hpp) how often one went out, and how many got a right answer.
  std::uint64_t answered_in_all = 0;
  std::uint64_t cold_sent = 0, cold_right = 0;

  // How many of the scenario's requests the server may still have had to do when the run was over.
  [[nodiscard]] std::uint64_t left_open() const noexcept {
    std::uint64_t drawn = 0;
    for (const call_tally& each : calls)
      drawn += each.drawn;
    return drawn - answered_in_all;
  }

  void add(const tally& other) {
    if (calls.empty())
      calls = other.calls;
    else
      for (std::size_t i = 0; i < other.calls.size(); ++i) {
        calls[i].latency.add(other.calls[i].latency);
        calls[i].done_in_time += other.calls[i].done_in_time;
        calls[i].not_right += other.calls[i].not_right;
        calls[i].drawn += other.calls[i].drawn;
        calls[i].right_in_all += other.calls[i].right_in_all;
        calls[i].customers_drawn += other.calls[i].customers_drawn;
        calls[i].customers_right += other.calls[i].customers_right;
      }
    if (pieces.empty())
      pieces = other.pieces;
    else
      for (std::size_t i = 0; i < other.pieces.size(); ++i)
        pieces[i].add(other.pieces[i]);
    ports.add(other.ports);
    answered_in_all += other.answered_in_all;
    cold_sent += other.cold_sent;
    cold_right += other.cold_right;
    latency.add(other.latency);
    lateness.add(other.lateness);
    stands.add(other.stands);
    asked += other.asked;
    right += other.right;
    wrong_status += other.wrong_status;
    wrong_content += other.wrong_content;
    changed += other.changed;
    malformed += other.malformed;
    lost += other.lost;
    cut_off += other.cut_off;
    idle_lost += other.idle_lost;
    unanswered += other.unanswered;
    rest = std::max(rest, other.rest);
    rest_went_on = rest_went_on || other.rest_went_on;
    never_sent += other.never_sent;
    if (!other.reset_with.empty())
      reset_with = other.reset_with;
    done_in_time += other.done_in_time;
    due_in_time += other.due_in_time;
    ended_in_time += other.ended_in_time;
    sent_again += other.sent_again;
    dropped += other.dropped;
    refused += other.refused;
    thrown_back += other.thrown_back;
    sent_again_requests += other.sent_again_requests;
    dropped_requests += other.dropped_requests;
    refused_requests += other.refused_requests;
    thrown_back_requests += other.thrown_back_requests;
    idle_requests += other.idle_requests;
    right_late += other.right_late;
    right_after_idle += other.right_after_idle;
    changed_late += other.changed_late;
    changed_after_idle += other.changed_after_idle;
    broken_off += other.broken_off;
    if (!other.broken_off_with.empty())
      broken_off_with = other.broken_off_with;
    broke_rules += other.broke_rules;
    if (!other.broke_rule.empty())
      broke_rule = other.broke_rule;
    datagrams_lost += other.datagrams_lost;
    least_at_once = std::min(least_at_once, other.least_at_once);
    idle_sent += other.idle_sent;
    idle_dropped += other.idle_dropped;
    connected_in_time += other.connected_in_time;
    failed_connects += other.failed_connects;
    if (!other.not_taken_since.empty())
      not_taken_since = other.not_taken_since;
    not_open += other.not_open;
    silent += other.silent;
    used.computed += other.used.computed;
    used.in_line += other.used.in_line;
    busiest_thread = std::max(busiest_thread, other.busiest_thread);
    if (other.other_status != 0)
      other_status = other.other_status;
    changed_latency.add(other.changed_latency);
    changed_in_time += other.changed_in_time;
    page_changes = page_changes || other.page_changes;
    waited_for_acts = waited_for_acts || other.waited_for_acts;
  }

  // After a run, with the tallies of all threads together. A page with a clock in it is the same
  // for the first look and another one a second later: when more answers have the right status and
  // length with other bytes than with the right ones, it is such a page, and they are right.
  // And a server's end of an idle connection meets a request only when both are on their way at
  // the same moment, which is a matter of microseconds: when more than one in a hundred went so,
  // the server dropped them.
  void settle() noexcept {
    if (idle_dropped + idle_lost > 1 && (idle_dropped + idle_lost) * 100 > idle_sent) {
      lost += std::exchange(idle_lost, 0);
      dropped += std::exchange(idle_dropped, 0);
      dropped_requests = std::min(asked, dropped_requests + std::exchange(idle_requests, 0));
      right_late += std::exchange(right_after_idle, 0);
      changed_late += std::exchange(changed_after_idle, 0);
    }
    if (changed <= right)
      return;
    page_changes = true;
    right_late += std::exchange(changed_late, 0);
    right_after_idle += std::exchange(changed_after_idle, 0);
    right += changed;
    changed = 0;
    done_in_time += changed_in_time;
    changed_in_time = 0;
    latency.add(changed_latency);
    changed_latency = {};
  }

  // The requests that got a wrong answer or lost it, or the right one only after they had gone
  // wrong. Each counts once, so there are never more than were asked.
  [[nodiscard]] std::uint64_t went_wrong() const noexcept {
    return wrong_status + wrong_content + changed + malformed + lost + cut_off + right_late;
  }
};

} // namespace load

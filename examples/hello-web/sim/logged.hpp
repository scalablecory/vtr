// The twins' view of the event log: the records a host's recording sink holds
// (web::sim_host::environment's `log`, set with web::event_log), each formatted as one
// "LEVEL CATEGORY MESSAGE" line, for tests to match by prefix. An operation's done or failed
// end is such a line too (its message is the whole outcome: a request's end repeats its
// request line), with the time since its start after it, as the console writes it ("I http
// 10.0.0.4 GET / HTTP/1.1 200 14 ms"); its start, progress and a cancelled end carry the
// console's mark first ("I http > ...", "I ntp ~ ...", "I tls < cancelled";
// vtr/log/console.hpp), so a prefix written for the outcome matches the end alone. A wait
// (decision 0244 amendment A4) is "I mdns = timer, 250 ms left", and its end "I mdns =
// resumed", as the console writes them with its asides on.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>
#include <vtr/log/console.hpp>
#include <vtr/log/recording.hpp>
#include <vtr/testing/testing.hpp>

namespace hello_twin {

// The console's writer shape over a string, for log::write_elapsed.
struct appended {
  std::string* to;
  void write(std::string_view text) const noexcept { to->append(text); }
};

// The `i`th record of `recording` as a line (the header comment).
template <class Recording>
std::string logged_line_of(const Recording& recording, std::size_t i) {
  const vtr::log::record& r = recording[i];
  std::array<char, 256> buf{};
  std::string line =
      std::string(1, vtr::log::level_letter(r.lvl())) + " " + std::string(r.cat().text()) + " ";
  const vtr::log::kind k = r.kind();
  const vtr::log::wait_mark wait = r.where->wait;
  if (wait != vtr::log::wait_mark::none)
    line += "= ";
  else if (k == vtr::log::kind::start || k == vtr::log::kind::progress ||
           k == vtr::log::kind::cancelled)
    line += std::string(vtr::log::operation_marker(k)) + " ";
  line += std::string(recording.message(i, buf));
  if (wait == vtr::log::wait_mark::until) { // as the console writes it (console.hpp)
    appended out{&line};
    if (r.wait_left().ns > 0) {
      out.write(", ");
      vtr::log::write_elapsed(out, r.wait_left());
      out.write(" left");
    } else {
      out.write(", due");
    }
  }
  if (k == vtr::log::kind::done || k == vtr::log::kind::failed) {
    appended out{&line};
    out.write(" ");
    vtr::log::write_elapsed(out, r.at - r.started());
  }
  return line;
}

// Every line `recording` holds (a log::recording_sink), oldest first; `recording` must not
// be null.
template <class Recording>
std::vector<std::string> logged_lines(const Recording* recording) {
  REQUIRE(recording != nullptr);
  std::vector<std::string> out;
  for (std::size_t i = 0; i < recording->size(); ++i)
    out.push_back(logged_line_of(*recording, i));
  return out;
}

// A record of an operation as a twin checks it: its kind, its id and its parent's (0 for
// none), its line (logged_line_of), and whether it is a status (log::site::quiet) or an
// aside (log::site::aside).
struct logged_op {
  vtr::log::kind what = vtr::log::kind::event;
  std::uint32_t id = 0;
  std::uint32_t parent = 0;
  std::string line;
  vtr::time::duration elapsed{}; // since its start (0 for the start itself)
  bool quiet = false;
  bool aside = false; // a line of /log's and the display's, none of the console's
};

// Every operation record `recording` holds, oldest first (events left out).
template <class Recording>
std::vector<logged_op> logged_ops(const Recording* recording) {
  REQUIRE(recording != nullptr);
  std::vector<logged_op> out;
  for (std::size_t i = 0; i < recording->size(); ++i) {
    const vtr::log::record& r = (*recording)[i];
    if (!vtr::log::of_operation(r.kind()))
      continue;
    out.push_back(logged_op{.what = r.kind(),
                            .id = r.op_id(),
                            .parent = r.parent(),
                            .line = logged_line_of(*recording, i),
                            .elapsed = r.at - r.started(),
                            .quiet = r.where->quiet,
                            .aside = r.where->aside});
  }
  return out;
}

} // namespace hello_twin

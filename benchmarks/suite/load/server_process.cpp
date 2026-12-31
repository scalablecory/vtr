#include "server_process.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <sstream>

namespace load {
namespace {

constexpr std::string_view letters = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
constexpr std::string_view digits = "0123456789";

// "--name" with nothing in it that a value would have.
bool names_an_option(std::string_view word) {
  return word.size() > 2 && word.starts_with("--") && letters.contains(word[2]) &&
         std::ranges::all_of(word.substr(2), [](char each) {
           return letters.contains(each) || digits.contains(each) || each == '-';
         });
}
// The options of the suite's servers (../contract.md) whose values say how a server was started.
bool is_known(std::string_view option) {
  constexpr std::array<std::string_view, 9> names = {
      "--connections", "--lent",           "--listen",   "--listen-h2c", "--listen-tls",
      "--memcached",   "--pipeline-flush", "--postgres", "--threads"};
  return std::ranges::find(names, option) != names.end();
}
// A number, or an address on this computer with its port.
bool tells_nothing(std::string_view value) {
  constexpr std::string_view here = "127.";
  const auto made_of = [](std::string_view text, std::string_view others) {
    return !text.empty() && std::ranges::all_of(text, [&](char each) {
      return digits.contains(each) || others.contains(each);
    });
  };
  return made_of(value, "") || (value.starts_with(here) && made_of(value, ".:"));
}

} // namespace

std::optional<look_from_wsl> read_look(std::string_view text) {
  look_from_wsl out;
  std::uint64_t shared = 0; // counts once, as the largest of them
  std::istringstream lines{std::string(text)};
  for (std::string line; std::getline(lines, line);) {
    std::istringstream words(line);
    std::string kind;
    words >> kind;
    int number = 0;
    std::int64_t computed = 0;
    std::int64_t more = 0;
    if (kind == "at") {
      words >> out.times.at_ns;
    } else if (kind == "process") {
      std::uint64_t memory = 0;
      std::uint64_t shares = 0;
      std::uint64_t files = 0;
      words >> number >> computed >> more >> memory >> shares >> files;
      out.times.processes[number] = {vtr::time::nanoseconds(computed),
                                     vtr::time::nanoseconds(more)};
      out.holds.memory += memory;
      out.holds.files += files;
      shared = std::max(shared, shares);
    } else if (kind == "thread") {
      int process = 0;
      words >> number >> process >> computed >> more;
      out.times.threads[number] = {vtr::time::nanoseconds(computed), vtr::time::nanoseconds(more)};
      std::string all;
      words >> all;
      processor_set may;
      std::istringstream each(all);
      for (std::string one; std::getline(each, one, ',');) {
        std::size_t processor = may.size();
        if (!(std::istringstream(one) >> processor) || processor >= may.size())
          return std::nullopt;
        may[processor] = true;
      }
      (number == process ? out.first : out.others).push_back(may);
    } else {
      return std::nullopt;
    }
    if (words.fail())
      return std::nullopt;
  }
  if (out.times.at_ns == 0 || out.first.empty())
    return std::nullopt;
  out.holds.memory += shared;
  return out;
}

std::string numbers_text(const processor_set& which) {
  std::string out;
  for (std::size_t i = 0; i < which.size(); ++i) {
    if (!which[i])
      continue;
    const std::size_t first = i;
    while (i + 1 < which.size() && which[i + 1])
      ++i;
    out += (out.empty() ? "" : ",") + std::to_string(first);
    if (i != first)
      out += "-" + std::to_string(i);
  }
  return out;
}

std::vector<std::string> arguments_to_keep(std::span<const std::string> arguments,
                                           std::string_view home) {
  constexpr std::string_view hidden = "(not kept)";
  std::vector<std::string> out;
  std::string before; // the option without a value that came last, for which this may be one
  for (const std::string& each : arguments) {
    if (out.empty()) { // the program itself
      out.push_back(each);
      if (const std::size_t at = each.find(home); home.size() > 1 && at != std::string::npos)
        out.back().replace(at, home.size(), "~");
      continue;
    }
    const std::size_t equals = each.find('=');
    const std::string name = each.substr(0, equals);
    const bool has_value = equals != std::string::npos;
    // After an option that nobody here knows it may be a value, whatever it looks like.
    const bool may_be_value = !before.empty() && !is_known(before);
    if (names_an_option(name) && (is_known(name) || !may_be_value)) {
      const std::string value = has_value ? each.substr(equals + 1) : "";
      const bool keep = is_known(name) && tells_nothing(value);
      out.push_back(!has_value ? name : name + "=" + (keep ? value : std::string(hidden)));
      before = has_value ? "" : name;
    } else {
      out.emplace_back(is_known(before) && tells_nothing(each) ? std::string_view(each) : hidden);
      before = each.starts_with('-') ? each : ""; // "-p", whose value is next
    }
  }
  return out;
}

allowance allowance_of(std::span<const processor_set> first,
                       std::span<const processor_set> others) {
  std::vector<processor_set> kinds; // each once
  const auto together = [&kinds](std::span<const processor_set> threads) {
    processor_set all;
    for (const processor_set& each : threads) {
      all |= each;
      if (std::find(kinds.begin(), kinds.end(), each) == kinds.end())
        kinds.push_back(each);
    }
    return all;
  };
  const processor_set given = together(first);
  const processor_set all = given | together(others);
  std::size_t with_repeats = 0;
  for (const processor_set& each : kinds)
    with_repeats += each.count();
  allowance out{.given = given.count(), .all = all.count()};
  if (out.all == out.given)
    return out;
  out.threads_agree = with_repeats == out.all; // no processor is in two kinds
  if (out.threads_agree || out.given == 0)     // 0: the first threads have ended
    out.given = out.all;
  return out;
}

std::optional<std::uint64_t> lost_between(const datagram_losses& before,
                                          const datagram_losses& after) {
  if (before.empty() || after.empty())
    return std::nullopt;
  std::uint64_t lost = 0;
  for (const auto& [socket, now] : after) {
    const auto old = before.find(socket);
    lost += now - (old == before.end() || old->second > now ? 0 : old->second);
  }
  return lost;
}

namespace {
// Nothing when one of them says nothing, or when it is another machine or one that began anew.
std::optional<machine_work> did_between(const std::optional<machine_work>& before,
                                        const std::optional<machine_work>& after) {
  if (!before || !after || before->cores.size() != after->cores.size())
    return std::nullopt;
  machine_work out = *after;
  bool went_on = true;
  const auto less = [&went_on](std::uint64_t& now, std::uint64_t was) {
    went_on = went_on && now >= was;
    now -= was;
  };
  less(out.frames_between_cores, before->frames_between_cores);
  for (std::size_t i = 0; i < out.cores.size(); ++i) {
    core_work& its = out.cores[i];
    const core_work& was = before->cores[i];
    less(its.passes, was.passes);
    less(its.sleeps, was.sleeps);
    less(its.interrupts, was.interrupts);
    less(its.frames_received, was.frames_received);
    less(its.frames_sent, was.frames_sent);
  }
  return went_on ? std::optional(std::move(out)) : std::nullopt;
}
} // namespace

server_work work_between(const server_times& before, const server_times& after) {
  using vtr::time::duration;
  duration computed{};
  duration children{};
  for (const auto& [number, now] : after.processes) {
    const auto old = before.processes.find(number);
    const server_times::process was =
        old == before.processes.end() ? server_times::process{} : old->second;
    computed = computed + (now.computed - was.computed);
    children = children + (now.children - was.children);
  }
  // A child that has ended since brings its whole life, also what it had done before.
  for (const auto& [number, was] : before.processes)
    if (!after.processes.contains(number))
      children = children - was.computed - was.children;
  computed = computed + std::max(children, duration{});

  const auto took = static_cast<double>(std::max<std::int64_t>(after.at_ns - before.at_ns, 1));
  server_work out;
  out.computed = computed;
  out.processors = static_cast<double>(computed.ns) / took;
  out.seconds = took / 1e9;
  out.machine = did_between(before.machine, after.machine);
  double waited = 0;
  for (const auto& [number, now] : after.threads) {
    const auto old = before.threads.find(number);
    const server_times::thread was =
        old == before.threads.end() ? server_times::thread{} : old->second;
    const double busy = static_cast<double>((now.computed - was.computed).ns) / took;
    out.threads.push_back(busy);
    if (busy > out.busiest) {
      out.busiest = busy;
      out.busiest_one = number;
    }
    waited += static_cast<double>((now.waited - was.waited).ns);
  }
  if (waited > 0)
    out.in_line = waited / (waited + static_cast<double>(computed.ns));
  return out;
}

} // namespace load

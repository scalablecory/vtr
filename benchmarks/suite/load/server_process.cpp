#include "server_process.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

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
  double waited = 0;
  for (const auto& [number, now] : after.threads) {
    const auto old = before.threads.find(number);
    const server_times::thread was =
        old == before.threads.end() ? server_times::thread{} : old->second;
    out.busiest =
        std::max(out.busiest, static_cast<double>((now.computed - was.computed).ns) / took);
    waited += static_cast<double>((now.waited - was.waited).ns);
  }
  if (waited > 0)
    out.in_line = waited / (waited + static_cast<double>(computed.ns));
  return out;
}

} // namespace load

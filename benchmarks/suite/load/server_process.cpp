#include "server_process.hpp"

#include <algorithm>
#include <array>
#include <cstddef>

namespace load {
namespace {

// Whether an option of this name takes what nobody else is to know.
bool names_a_secret(std::string_view option) {
  std::string small;
  for (const char each : option)
    small += each >= 'A' && each <= 'Z' ? static_cast<char>(each - 'A' + 'a') : each;
  constexpr std::array<std::string_view, 6> words = {"pass", "secret", "token",
                                                     "key",  "auth",   "credential"};
  return std::ranges::any_of(words, [&](std::string_view word) { return small.contains(word); });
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

std::vector<std::string> without_secrets(std::vector<std::string> arguments,
                                         std::string_view home) {
  constexpr std::string_view hidden = "...";
  bool of_a_secret = false; // the word before was an option that takes one
  for (std::string& each : arguments) {
    if (home.size() > 1)
      for (std::size_t at = 0; (at = each.find(home, at)) != std::string::npos; ++at)
        each.replace(at, home.size(), "~");
    const std::size_t equals = each.find('=');
    const bool option = each.starts_with('-');
    if (equals != std::string::npos && names_a_secret(each.substr(0, equals)))
      each = each.substr(0, equals + 1).append(hidden);
    else if (of_a_secret && !option)
      each = hidden;
    of_a_secret = option && equals == std::string::npos && names_a_secret(each);
    if (const std::size_t begin = each.find("://"); begin != std::string::npos)
      if (const std::size_t at = each.find('@', begin); at != std::string::npos)
        each.replace(begin + 3, at - begin - 3, hidden);
  }
  return arguments;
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

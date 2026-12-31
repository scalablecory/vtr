#include "result.hpp"

#include <algorithm>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <system_error>
#include <utility>

namespace load::kept {
namespace {

std::vector<piece> pieces_of_run(const tally& seen, const course& its) {
  std::vector<piece> out;
  for (std::size_t i = 0; i < seen.pieces.size(); ++i) {
    const piece_tally& each = seen.pieces[i];
    piece one{.done = each.latency.count(),
              .wrong = each.wrong,
              .p50_ns = each.latency.within(500).time.ns,
              .p99_ns = each.latency.within(990).time.ns,
              .server_processors = std::nullopt,
              .server_memory = std::nullopt,
              .server_files = std::nullopt,
              .server_threads = std::nullopt,
              .databases_processors = std::nullopt,
              .databases_memory = std::nullopt,
              .server_in_line = std::nullopt,
              .tool_in_line = std::nullopt};
    if (its.server && its.looks.size() == seen.pieces.size()) {
      const course_look& look = its.looks[i];
      one.server_processors = look.processors;
      one.server_memory = look.holds.memory;
      one.server_files = look.holds.files;
      one.server_threads = look.threads;
      if (its.lines) {
        one.server_in_line = look.in_line;
        one.tool_in_line = look.tool_in_line;
      }
      if (its.databases) {
        one.databases_processors = look.databases;
        one.databases_memory = look.databases_memory;
      }
    }
    out.push_back(one);
  }
  return out;
}

} // namespace

times of(const histogram& all) {
  times out;
  all.each_step([&](vtr::time::duration up_to, std::uint64_t count) {
    out.up_to_ns.push_back(up_to.ns);
    out.counts.push_back(count);
  });
  out.most_ns = all.most().time.ns;
  if (const auto from = all.unfinished_from())
    out.unfinished_from_ns = from->ns;
  return out;
}

origin origin_in(const std::string& file) {
  std::ifstream in(file, std::ios::binary);
  const std::string text{std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
  if (auto read = vtr::json::read<origin>(text))
    return *std::move(read);
  return {};
}

std::string address_to_keep(const target& to, bool seen_here) {
  const bool own_name = to.host == "localhost" || to.host == "::1" || to.host.starts_with("127.");
  const std::size_t query = to.path.find('?');
  return (to.secure ? "https://" : "http://") +
         (own_name    ? to.authority
          : seen_here ? "localhost:" + std::to_string(to.port)
                      : "another computer") +
         to.path.substr(0, query) + (query == std::string::npos ? "" : "?...");
}

load_runs of(const options& what, std::size_t threads, std::span<const tally> runs,
             const server_use& server, std::string report, std::vector<std::string> doubts) {
  load_runs out;
  if (!runs.empty())
    out.full = name_of(who_was_full(what, threads, runs, server));
  out.asked = {.address = address_to_keep(what.to, !server.name.empty() && !server.machine),
               .protocol = std::string(name_of(what.speaks)),
               .tls = what.to.secure,
               .scenario = what.mix.name,
               .count = what.mix.count,
               .connections = what.connections,
               .addresses = what.addresses,
               .at_once = what.at_once,
               .rate = what.rate,
               .server_cpu = std::nullopt,
               .seconds = what.seconds,
               .warm_up_seconds = what.warm_up,
               .warmed_up_in = server.before.seconds,
               .headers = {}};
  if (what.server_cpu.size() == 1)
    out.asked.server_cpu = what.server_cpu.front();
  for (const header& each : what.to.headers)
    out.asked.headers.push_back(each.name);
  const std::string whole = what.to.address();
  if (const std::size_t at = report.find(whole); at != std::string::npos)
    report.replace(at, whole.size(), out.asked.address);
  out.report = std::move(report);
  out.failed = !server.not_kept.empty() || !server.cache_doubt.empty() ||
               std::ranges::any_of(runs, [](const tally& its) { return its.went_wrong() != 0; });
  out.doubts = std::move(doubts);
  for (std::size_t i = 0; i < runs.size(); ++i) {
    const tally& its = runs[i];
    run one{.asked = its.asked,
            .right = its.right,
            .done_in_time = its.done_in_time,
            .due_in_time = its.due_in_time,
            .ended_in_time = its.ended_in_time,
            .went_wrong = its.went_wrong(),
            .idle_lost = its.idle_lost,
            .unanswered = its.unanswered,
            .new_connections = its.connected_in_time,
            .not_open = its.not_open,
            .rest_seconds = static_cast<double>(its.rest.ns) / 1e9,
            .server_share = std::nullopt,
            .server_busiest_thread = std::nullopt,
            .server_cores = {},
            .server_did = std::nullopt,
            .first_port = std::nullopt,
            .last_port = std::nullopt,
            .new_sessions = std::nullopt,
            .cached_sessions = std::nullopt,
            .server_memory = std::nullopt,
            .server_files = std::nullopt,
            .databases_share = std::nullopt,
            .databases_busiest_thread = std::nullopt,
            .latency = of(its.latency),
            .tool_late = of(its.lateness),
            .calls = {},
            .course = {}};
    if (server.holds.size() == runs.size()) {
      one.server_memory = server.holds[i].memory;
      one.server_files = server.holds[i].files;
    }
    if (server.databases_shares.size() == runs.size())
      one.databases_share = server.databases_shares[i];
    if (server.databases_busiest.size() == runs.size())
      one.databases_busiest_thread = server.databases_busiest[i];
    one.course =
        pieces_of_run(its, server.courses.size() == runs.size() ? server.courses[i] : course{});
    if (server.shares.size() == runs.size())
      one.server_share = server.shares[i];
    if (server.shares.size() == runs.size() && server.busiest.size() == runs.size())
      one.server_busiest_thread = server.busiest[i];
    if (server.shares.size() == runs.size() && server.cores.size() == runs.size())
      one.server_cores = server.cores[i];
    if (server.shares.size() == runs.size() && server.did.size() == runs.size())
      one.server_did = {.seconds = server.did[i].first,
                        .frames_between_cores = server.did[i].second.frames_between_cores,
                        .cores = server.did[i].second.cores};
    if (its.ports.last != 0) {
      one.first_port = its.ports.first;
      one.last_port = its.ports.last;
    }
    if (server.cache.size() == runs.size()) {
      one.new_sessions = server.cache[i].fresh;
      one.cached_sessions = server.cache[i].stored;
    }
    for (const call_tally& each : its.calls)
      one.calls.push_back({.name = std::string(each.name),
                           .done_in_time = each.done_in_time,
                           .not_right = each.not_right,
                           .latency = of(each.latency)});
    out.runs.push_back(std::move(one));
  }
  return out;
}

void add_broken(load_runs& to, std::string why, const tally& seen, const course& its) {
  to.ended = std::move(why);
  to.until_then = pieces_of_run(seen, its);
  to.failed = true;
  if (to.runs.empty())
    to.missing = to.ended;
}

place::place(std::string name) : name_(std::move(name)), part_(name_ + ".part") {
  refuse_a_second();
  if (!std::ofstream(part_, std::ios::binary))
    throw std::runtime_error("no file can be made at " + name_ +
                             ": is there such a folder, and may you write there?");
}

place::~place() {
  std::error_code gone;
  std::filesystem::remove(part_, gone);
}

void place::refuse_a_second() const {
  std::error_code unseen;
  if (std::filesystem::exists(name_, unseen))
    throw std::runtime_error("there is a " + name_ +
                             " already, and it stays as it is: name another file for --result");
}

void place::keep(const file& all) {
  std::ofstream out(part_, std::ios::binary | std::ios::trunc);
  out << vtr::json::to_text(all) << '\n';
  out.close();
  std::error_code failed;
  if (out) {
    refuse_a_second();
    std::filesystem::rename(part_, name_, failed);
  }
  if (!out || failed)
    throw std::runtime_error("the result could not be written to " + name_ +
                             (failed ? ": " + failed.message() : ". Is the disk full?"));
}

} // namespace load::kept

// load ADDRESS [options]: how many requests a second a web server answers, and how long they take.
#include "options.hpp"
#include "probe.hpp"
#include "report.hpp"
#include "system.hpp"
#include "worker.hpp"

#include <atomic>
#include <cstdio>
#include <exception>
#include <span>
#include <string>
#include <thread>
#include <utility>
#include <vector>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;

namespace {

// Where the threads wait until the connections of all are open.
struct start_line {
  std::atomic<std::size_t> missing;
  std::atomic<std::int64_t> start{0}; // on the clock of all threads; 0: not yet known
};

template <class Net>
task<time::instant> everybody_ready(Net& net, start_line& line) {
  if (line.missing.fetch_sub(1) == 1)
    line.start.store((net.loop().now() + 10_ms).ns);
  while (line.start.load() == 0)
    (void)co_await net.loop().sleep_for(1_ms);
  co_return time::instant{line.start.load()};
}

template <class Net>
task<load::tally> one_part(Net& net, const load::part& mine, start_line& line) {
  load::worker<Net> work(net, mine);
  auto ready = [&] { return everybody_ready(net, line); };
  co_return co_await work.run(ready);
}

// One run of all threads. Throws: what a thread threw; std::system_error for a thread that the
// system does not give.
load::tally one_run(const load::options& what, const load::found& server, std::size_t threads,
                    std::uint64_t seed) {
  std::vector<load::part> parts(threads);
  std::vector<load::tally> seen(threads);
  std::vector<std::exception_ptr> failed(threads);
  start_line line{threads};
  for (std::size_t i = 0; i < threads; ++i) {
    load::part& mine = parts[i];
    mine.to = server.at;
    mine.request = what.to.request();
    mine.right = &server.right;
    mine.connections = what.connections / threads + (i < what.connections % threads ? 1 : 0);
    mine.at_once = what.at_once;
    // By its share of the connections, so that each of them has the same to do.
    mine.rate =
        what.rate * static_cast<double>(mine.connections) / static_cast<double>(what.connections);
    mine.warm_up = time::seconds(what.warm_up);
    mine.measured = time::seconds(what.seconds);
    mine.seed = seed * 1024 + i;
    mine.thread_time = &load::thread_time;
  }
  {
    std::vector<std::jthread> running;
    for (std::size_t i = 0; i < threads; ++i)
      running.emplace_back([&, i] {
        load::wake_on_time();
        try {
          seen[i] = net::run([&](auto& net) { return one_part(net, parts[i], line); });
        } catch (...) {
          failed[i] = std::current_exception();
          // The others do not wait for this one.
          if (line.missing.fetch_sub(1) == 1)
            line.start.store(1);
        }
      });
  }
  load::tally all;
  for (std::size_t i = 0; i < threads; ++i) {
    if (failed[i])
      std::rethrow_exception(failed[i]);
    all.add(seen[i]);
  }
  return all;
}

void say(std::string_view text) {
  std::fwrite(text.data(), 1, text.size(), stdout);
  std::fflush(stdout);
}

int measure(const load::options& what) {
  const std::size_t room = load::most_connections();
  if (what.connections > room) {
    std::fprintf(stderr,
                 "load: this computer can hold %zu connections to one server, not %zu: more need "
                 "more ports or open files\n",
                 room, what.connections);
    return 2;
  }
  const std::size_t threads = load::threads_for(what, load::processors());
  const auto server = net::run([&](auto& net) { return load::look(net, what); });
  if (!server) {
    std::fprintf(stderr, "load: %s\n", server.error().c_str());
    return 1;
  }
  if (server->right.status >= 300)
    say("The server answers with status " + std::to_string(server->right.status) +
        ". Is it the right page?\n");
  std::vector<load::tally> runs;
  bool any = false;
  for (std::uint32_t number = 1; number <= what.runs; ++number) {
    runs.push_back(one_run(what, *server, threads, number));
    any = any || runs.back().right != 0;
    if (what.runs > 1)
      say(load::run_line(what, number, runs.back()));
  }
  say(load::report(what, threads, server->right.same_content, runs));
  return any ? 0 : 1;
}

} // namespace

int main(int argc, char** argv) try {
  const auto what = load::read_options({argv + 1, static_cast<std::size_t>(argc - 1)});
  if (!what) {
    std::fprintf(stderr, "load: %s\n", what.error().c_str());
    return 2;
  }
  if (what->help) {
    say(load::help_text());
    return 0;
  }
  return measure(*what);
} catch (const std::exception& e) { // this system gives no sockets, no thread or no memory
  std::fprintf(stderr, "load: %s\n", e.what());
  return 1;
}

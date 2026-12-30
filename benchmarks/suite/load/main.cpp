// load ADDRESS [options]: how many requests a second a web server answers, and how long they take.
#include "built.hpp"
#include "cold.hpp"
#include "kept_work.hpp"
#include "machine_times.hpp"
#include "options.hpp"
#include "probe.hpp"
#include "quic_way.hpp"
#include "report.hpp"
#include "result.hpp"
#include "run_watch.hpp"
#include "runs.hpp"
#include "secure.hpp"
#include "server_process.hpp"
#include "shares.hpp"
#include "system.hpp"
#include "worker.hpp"

#include <array>
#include <cstdio>
#include <ctime>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vtr/core/failure.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/time/time.hpp>

using namespace vtr;
using namespace vtr::literals;
using load::bench;
using load::complain;
using load::counts;
using load::say;

namespace {

// The first address of the server's on which nobody takes a connection; none: all do.
template <load::connects Net>
task<std::optional<std::string>> silent_address(Net& net, io::ipv6_endpoint at,
                                                std::size_t addresses) {
  for (std::size_t i = 1; i < addresses; ++i) {
    const io::ipv6_endpoint to = load::address_behind(at, i);
    bool taken = false;
    io::cancel_source late;
    const exec::executor::deadline limit(net.loop(), late, net.loop().now() + 5_s);
    try {
      auto way = co_await net.connect(to, late.token());
      taken = way.has_value();
      if constexpr (requires { way->goodbye(); }) {
        if (taken)
          co_await way->goodbye();
      }
    } catch (const vtr::failure&) {
      taken = false;
    }
    if (!taken) {
      const io::ipv4_address here = to.v4().address();
      std::string text;
      for (int part = 0; part < 4; ++part)
        text += (part != 0 ? "." : "") + std::to_string(here.octet(part));
      co_return text + ":" + std::to_string(to.port());
    }
  }
  co_return std::nullopt;
}
template <class Net>
task<std::optional<std::string>> silent_by_quic(Net& net, const load::options& what,
                                                const load::belief& whom, io::ipv6_endpoint at) {
  load::quic_network<Net> safe(net, what.to.host, whom, 1, 1);
  co_return co_await silent_address(safe, at, what.addresses);
}
// Whether the server is there on all addresses that were asked for; says it when not.
bool has_addresses(const load::options& what, const load::belief& whom,
                   const io::ipv6_endpoint& at) {
  if (what.addresses == 1)
    return true;
  if (!at.is_v4() || !at.v4().address().is_loopback()) {
    complain("--addresses counts on from an address that begins with 127. Name the server by "
             "one, as in: load http://127.0.0.1:" +
             std::to_string(at.port()) + "/ --addresses " + std::to_string(what.addresses));
    return false;
  }
  const auto silent = net::run([&](auto& net) {
    return what.speaks == load::protocol::http3 ? silent_by_quic(net, what, whom, at)
                                                : silent_address(net, at, what.addresses);
  });
  if (silent)
    complain("nobody answers at " + *silent + ": with --addresses " +
             std::to_string(what.addresses) +
             " the server has to listen on each of so many, from the named one on");
  return !silent;
}

// What --result needs beside the runs. The server is asked while it is there.
void describe(load::kept::file& out, const bench& on) {
  out.tool = {.name = "load",
              .made_from = load::kept::origin_in(load::note_about_this()),
              .processors = out.on.for_the_tool,
              .threads = on.threads,
              .runs_on = load::numbers_text(load::server_process::this_one().given()),
              .start = {},
              .arguments = {}};
  if (on.machine) {
    out.server.name = on.name();
    out.server.processors = out.server.threads = on.processors; // a thread is a core of it
  }
  if (!on.process)
    return;
  const auto now = on.process->until_now();
  out.server = {.name = on.process->name(),
                .made_from = load::kept::origin_in(load::note_about(on.process->numbers())),
                .processors = on.processors,
                .threads = now ? now->threads.size() : 0,
                .runs_on = load::numbers_text(on.process->given()),
                .start = on.process->start(),
                .arguments = on.process->arguments()};
}

// The databases as --result keeps them; `programs` is null when they are not seen.
load::kept::databases databases_of(const load::shop_counts& now, const load::cold_line& cold,
                                   const load::server_process* programs) {
  return {.runs_on = programs != nullptr ? load::numbers_text(programs->given()) : "",
          .postgres = now.postgres,
          .memcached = now.memcached,
          .contract = now.contract,
          .data = now.data,
          .began = now.began,
          .bytes = now.bytes,
          .new_orders = now.new_orders,
          .cold_used = cold.next - 1,
          .cold = cold.last};
}

// Now, in UTC.
std::string now_text() {
  const std::time_t now = std::time(nullptr);
  std::array<char, 32> text;
  text[0] = 0;
  if (const std::tm* const utc = std::gmtime(&now))
    std::strftime(text.data(), text.size(), "%Y-%m-%dT%H:%M:%SZ", utc);
  return text.data();
}

int measure(const load::options& what) {
  // Before anything else makes the computer busy, or a run is made whose result has no place.
  load::kept::file result;
  result.began = now_text();
  result.on = load::about_this_computer();
  std::optional<load::kept::place> kept;
  if (!what.result.empty())
    kept.emplace(what.result);
  std::optional<load::cold_file> cold;
  std::optional<load::server_process> databases;
  const load::scenario_line* const line = load::find_scenario(what.mix.name);
  if (line != nullptr && line->shop) {
    const load::shop_counts now = counts();
    cold.emplace(now.cold_file);
    databases = load::server_process::at_all(now.ports);
    result.shop = databases_of(now, cold->line(), databases ? &*databases : nullptr);
  } else if (line != nullptr && line->uses_database) {
    // The suite's own databases, or others that this program cannot see: then it tells nothing.
    if (const auto now = load::count_shop()) {
      databases = load::server_process::at_all(now->ports);
      result.shop = databases_of(*now, {.next = 1, .last = 0}, databases ? &*databases : nullptr);
    }
  }
  const std::unique_ptr<load::scenario> mix =
      what.mix.name.empty() ? nullptr
                            : load::make_scenario(what.mix, cold ? &cold->line() : nullptr);
  if (const std::string why = too_few_cold(what, mix.get(), what.rate, what.warm_up);
      !why.empty()) {
    complain(why);
    return 2;
  }
  const load::most_connections room = load::make_room();
  if (what.connections > room.files) {
    complain("this program may hold " + load::with_commas(room.files) + " connections, not " +
             load::with_commas(what.connections) +
             ": each is an open file, and the system's limit is what \"ulimit -Hn\" says");
    return 2;
  }
  if (const std::size_t least = (what.connections + room.ports - 1) / room.ports;
      what.addresses < least) {
    complain("this computer has ports for " + load::with_commas(room.ports) +
             " connections to one address, not for " + load::with_commas(what.connections) +
             ". Let the server listen on " + std::to_string(least) +
             " addresses, 127.0.0.1 and those after it, and add --addresses " +
             std::to_string(least));
    return 2;
  }
  const std::size_t threads = load::threads_for(what, load::processors());
  auto whom = load::read_trust(what.trust);
  if (!whom) {
    complain(whom.error());
    return 2;
  }
  const auto server = net::run([&](auto& net) { return load::look(net, what, *whom, mix.get()); });
  if (!server) {
    std::fprintf(stderr, "load: %s\n", server.error().c_str());
    return 1;
  }
  if (!has_addresses(what, *whom, server->at))
    return 1;
  if (mix == nullptr)
    say(load::odd_status(server->right.status));
  bench on{
      .server = *server, .whom = *std::move(whom), .process = std::nullopt, .threads = threads};
  auto process = what.server_pid.empty()
                     ? load::server_process::behind(server->at, what.speaks == load::protocol::http3
                                                                    ? load::port_kind::udp
                                                                    : load::port_kind::tcp)
                     : load::server_process::named(what.server_pid);
  if (process && !what.built_elsewhere)
    if (const std::string why = load::built_otherwise(process->numbers(), mix != nullptr);
        !why.empty()) {
      complain(why + ". With --built-elsewhere it is measured all the same");
      return 2;
    }
  if (process) {
    const load::allowance its = process->processors();
    if (its.all != 0 && what.server_processors > its.all) {
      complain(process->name() + " may run on " + load::processors_text(its.all) +
               ", so --server-processors " + std::to_string(what.server_processors) +
               " is too many: leave it out, or give the server more");
      return 2;
    }
    on.processors = what.server_processors != 0 ? what.server_processors : its.given;
    if (its.all != 0)
      on.process = std::move(*process);
    else
      complain(process->name() + " has ended, or this program may not look into all of it: so " +
               "nobody tells how much it computes");
  } else if (const auto its = mix != nullptr && what.server_pid.empty()
                                  ? load::machine_times(what, on.whom, on.server.at)
                                  : std::nullopt) {
    on.machine = true;
    on.processors = its->threads.size();
    if (what.server_processors != 0 && what.server_processors != on.processors) {
      complain("the server is a machine with " + load::processors_text(on.processors) +
               ": leave --server-processors out");
      return 2;
    }
  } else if (!what.server_cpu.empty() || !what.server_pid.empty()) {
    complain(process.error());
    return 1;
  }
  if (!on.process && !on.machine && !what.server_cpu.empty()) {
    complain("the server has ended");
    return 1;
  }
  if (!what.server_cpu.empty())
    if (const std::string odd = odd_processors(what, on); !odd.empty()) {
      complain(odd);
      return 2;
    }
  if (kept)
    on.loads = &result.loads;
  on.databases = std::move(databases);
  if (on.databases)
    on.databases_processors = on.databases->processors().all;
  on.before = warm(what, on);
  if (kept)
    describe(result, on);
  int code = 1;
  if (!what.server_cpu.empty())
    code = measure_shares(what, on);
  else if (const auto all = measure_runs(what, on); all && !all->failed)
    code = 0;
  if (!result.loads.empty()) {
    kept->keep(result);
    say("The result is in " + what.result + ".\n");
  }
  return code;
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
  if (what->h3_to_machine) {
#ifdef _WIN32
    const std::string why = load::call_machine(what->to.host);
#else
    const std::string why = "--h3-to-machine is for Windows, where Hyper-V is";
#endif
    if (!why.empty()) {
      std::fprintf(stderr, "load: %s\n", why.c_str());
      return 2;
    }
  }
  return measure(*what);
} catch (const std::exception& e) { // this system gives no sockets, no thread or no memory
  std::fprintf(stderr, "load: %s\n", e.what());
  return 1;
}

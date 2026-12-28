// The UEFI host's lease resolver (platforms/web-host/common/include/vtr/web_host/
// lease_resolver.hpp) over a scripted host and resolver: before a lease a lookup answers
// no_servers at once without asking, and is reported; a lease's DNS server is given to the
// resolver before the lookup it serves, once per change; a lease given up takes it away; the
// operation a lookup is for goes to its report, and so do the lookup's waits (decision 0244
// amendment A4).
#include <cstdint>
#include <span>
#include <vector>
#include <vtr/coro/task.hpp>
#include <vtr/dns/resolver.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/testing/testing.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web_host/lease_resolver.hpp>

using namespace vtr;

namespace {

struct manual_clock {
  time::instant at{};
  time::instant now() const noexcept { return at; }
};

// The host's lease: its DNS server, unspecified without one.
struct scripted_host {
  io::ipv4_address server{};
  [[nodiscard]] io::ipv4_address dns_server() const noexcept { return server; }
};

// A resolver that answers ok at once from the servers it was given last, and records each
// set_servers and lookup.
struct scripted_resolver {
  using endpoint = io::ipv4_endpoint;
  std::vector<std::vector<io::ipv4_endpoint>> given; // each set_servers' list
  unsigned lookups = 0;
  void set_servers(std::span<const io::ipv4_endpoint> servers) {
    given.emplace_back(servers.begin(), servers.end());
  }
  vtr::task<dns::result> resolve(const char* /*name*/, std::uint16_t type,
                                 io::cancel_token /*stop*/) {
    ++lookups;
    dns::result answer;
    answer.code = given.empty() || given.back().empty() ? dns::status::no_servers : dns::status::ok;
    answer.type = type;
    co_return answer;
  }
  // The same with a watch (dns::lookup_watch): with a server, one wait for its answer until
  // 2 s past the clock's start, and its end.
  unsigned watched = 0;
  template <class Watch>
  vtr::task<dns::result> resolve(const char* name, std::uint16_t type, io::cancel_token stop,
                                 Watch& watch) {
    ++watched;
    if (!given.empty() && !given.back().empty()) {
      watch.waiting(dns::lookup_wait<io::ipv4_endpoint>{
          .what = dns::lookup_wait<io::ipv4_endpoint>::on::answer,
          .server = given.back()[0],
          .until = time::instant{} + time::seconds(2)});
      watch.waited();
    }
    co_return co_await resolve(name, type, stop);
  }
};

// A wait reported: the lookup's token, the server and the deadline.
struct reported_wait {
  std::size_t op = 0;
  io::ipv4_address server{};
  time::instant until{};
};

// The operation a lookup is for, as dns::connector passes a web::cause.
struct test_cause {
  std::uint32_t id = 0;
};

// Each answer reported: its status, and the lookup's start before it (an operation token
// that is the start's own count, so an answer reported without its start shows).
// Each start's parent goes to `parents` (0 for a lookup given none).
struct recorded_reports {
  std::vector<dns::status>* seen = nullptr;
  std::vector<std::uint32_t>* parents = nullptr;
  std::vector<reported_wait>* waits = nullptr;
  void lookup_waiting(const std::size_t& op, io::ipv4_address server,
                      time::instant until) const noexcept {
    if (waits != nullptr)
      waits->push_back({.op = op, .server = server, .until = until});
  }
  [[nodiscard]] std::size_t lookup_started(const char* name, std::uint16_t type) const noexcept {
    return lookup_started(name, type, test_cause{});
  }
  template <class Cause>
  [[nodiscard]] std::size_t lookup_started(const char* /*name*/, std::uint16_t /*type*/,
                                           Cause parent) const noexcept {
    if (parents != nullptr)
      parents->push_back(parent.id);
    return seen != nullptr ? seen->size() + 1 : 0;
  }
  void answered(const std::size_t& op, const char* /*name*/, std::uint16_t /*type*/,
                const dns::result& answer) const noexcept {
    if (seen != nullptr && op == seen->size() + 1)
      seen->push_back(answer.code);
  }
};

using resolver_type = web_host::lease_resolver<scripted_resolver, scripted_host, recorded_reports>;

task<void> lookup(resolver_type& resolver, dns::result* out) {
  *out = co_await resolver.resolve("pool.ntp.org", 1, {});
}
task<void> lookup_for(resolver_type& resolver, test_cause parent, dns::result* out) {
  *out = co_await resolver.resolve("pool.ntp.org", 1, {}, parent);
}

struct fixture {
  manual_clock clock;
  exec::executor ex{time::clock_ref(clock)};
  scripted_host host;
  scripted_resolver base;
  std::vector<dns::status> reported;
  std::vector<std::uint32_t> parents;
  std::vector<reported_wait> waits;
  resolver_type resolver{base, host};
  fixture() { resolver.report_to(recorded_reports{&reported, &parents, &waits}); }

  dns::result resolve() {
    dns::result out;
    out.code = dns::status::canceled; // overwritten when the lookup ends
    ex.spawn(lookup(resolver, &out));
    (void)ex.run_ready(16);
    return out;
  }
  dns::result resolve_for(test_cause parent) {
    dns::result out;
    out.code = dns::status::canceled;
    ex.spawn(lookup_for(resolver, parent, &out));
    (void)ex.run_ready(16);
    return out;
  }
};

const io::ipv4_address lease_dns = io::ipv4_address::from_octets(10, 0, 0, 1);

} // namespace

TEST_CASE("lease resolver: before a lease a lookup answers no_servers without asking") {
  fixture f;
  const dns::result got = f.resolve();
  CHECK(got.code == dns::status::no_servers);
  CHECK_EQ(f.base.lookups, 0u);
  CHECK_EQ(f.base.given.size(), 0u);
}

TEST_CASE("lease resolver: the answer before a lease is reported") {
  fixture f;
  (void)f.resolve();
  REQUIRE(f.reported.size() == 1u);
  CHECK(f.reported[0] == dns::status::no_servers);
}

TEST_CASE("lease resolver: a lease's DNS server is given before the lookup, once") {
  fixture f;
  f.host.server = lease_dns;
  CHECK(f.resolve().code == dns::status::ok);
  CHECK(f.resolve().code == dns::status::ok);
  CHECK_EQ(f.base.lookups, 2u);
  REQUIRE(f.base.given.size() == 1u);
  REQUIRE(f.base.given[0].size() == 1u);
  CHECK(f.base.given[0][0].address() == lease_dns);
  CHECK_EQ(f.base.given[0][0].port(), dns::server_port);
  REQUIRE(f.reported.size() == 2u);
  CHECK(f.reported[1] == dns::status::ok);
}

TEST_CASE("lease resolver: a lease given up takes its server away") {
  fixture f;
  f.host.server = lease_dns;
  (void)f.resolve();
  f.host.server = {};
  CHECK(f.resolve().code == dns::status::no_servers);
  CHECK_EQ(f.base.lookups, 1u);
  REQUIRE(f.base.given.size() == 2u);
  CHECK_EQ(f.base.given[1].size(), 0u);
}

TEST_CASE("lease resolver: the operation a lookup is for goes to its report; none, and none") {
  fixture f;
  f.host.server = lease_dns;
  CHECK(f.resolve_for(test_cause{23}).code == dns::status::ok);
  CHECK(f.resolve().code == dns::status::ok);
  f.host.server = {};
  CHECK(f.resolve_for(test_cause{24}).code == dns::status::no_servers); // without a lease too
  CHECK(f.parents == std::vector<std::uint32_t>{23, 0, 24});
  CHECK_EQ(f.reported.size(), 3u);
}

TEST_CASE("lease resolver: a lookup's waits go to its report as the lookup's own, with the "
          "server and the deadline the resolver gave") {
  fixture f;
  (void)f.resolve(); // before a lease: not asked, no wait
  f.host.server = lease_dns;
  CHECK(f.resolve().code == dns::status::ok);
  CHECK_EQ(f.base.watched, 1u);
  REQUIRE(f.waits.size() == 1u);
  CHECK_EQ(f.waits[0].op, 2u); // the second lookup's token
  CHECK(f.waits[0].server == lease_dns);
  CHECK(f.waits[0].until == time::instant{} + time::seconds(2));
}

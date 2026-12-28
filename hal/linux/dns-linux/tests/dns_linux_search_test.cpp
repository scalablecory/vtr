// Short names of a dns::system_resolver: which names the servers are asked for, in which order,
// and what ends the search.
#include "lab.hpp"

using namespace dns_linux_testing;
using reply = server_script::reply;

namespace {

constexpr io::ipv4_address found_at(std::uint8_t last) {
  return io::ipv4_address::from_octets(192, 0, 2, last);
}
constexpr std::string_view two_suffixes =
    "nameserver 127.0.0.1\nsearch office.example lab.example\n";

} // namespace

TEST_CASE("dns linux: a name without a dot is found under the suffixes of the search line, in "
          "their order, and the answer says as what") {
  lab t("", two_suffixes);
  t.scripts[0].hosts[1] = {"printer.lab.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "printer"), "printer.lab.example: 192.0.2.2");
  // Now the first suffix knows one too.
  t.scripts[0].hosts[2] = {"printer.office.example", found_at(1), 300};
  asked.flush();
  CHECK_EQ(t.say_whole(asked, "printer"), "printer.office.example: 192.0.2.1");
  REQUIRE(asked.search().size() == 2);
  CHECK_EQ(asked.search()[1], "lab.example");
}

TEST_CASE("dns linux: a name with a dot, or with one at its end, is asked for as it is") {
  lab t("", two_suffixes);
  t.scripts[0].hosts[1] = {"www.lab.office.example", found_at(1), 300};
  t.scripts[0].hosts[2] = {"printer.office.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.resolve(asked, "www.lab").code, status::no_such_name);
  CHECK_EQ(t.scripts[0].queries, 1u);
  const auto whole = t.resolve(asked, "printer.");
  CHECK_EQ(whole.code, status::no_such_name);
  CHECK_EQ(whole.full_name(), "printer");
  CHECK_EQ(t.scripts[0].queries, 2u);
}

TEST_CASE("dns linux: with ndots in the file a name with fewer dots goes through the search line "
          "first, and then as it was written") {
  lab t("", "nameserver 127.0.0.1\nsearch shop.svc.example svc.example\noptions ndots:3\n");
  t.scripts[0].hosts[1] = {"db.shop.svc.example", found_at(1), 300};
  t.scripts[0].hosts[2] = {"a.b.c.d.svc.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(std::string(t.resolve(asked, "db.shop").full_name()), "db.shop.svc.example");
  CHECK_EQ(t.scripts[0].queries, 2u); // db.shop.shop.svc.example first
  CHECK_EQ(std::string(t.resolve(asked, "www.test").full_name()), "www.test");
  CHECK_EQ(t.scripts[0].queries, 5u);
  CHECK_EQ(t.resolve(asked, "a.b.c.d").code, status::no_such_name);
  CHECK_EQ(t.scripts[0].queries, 6u);
  CHECK_EQ(t.say_whole(asked, "db.shop"), "db.shop.svc.example: 192.0.2.1");
}

TEST_CASE("dns linux: with ndots:0, as Docker writes it, a bare name is asked for as it was "
          "written first, and then through the search line") {
  lab t("", "nameserver 127.0.0.1\nsearch office.example local\noptions ndots:0\n");
  t.scripts[0].hosts[1] = {"db", found_at(1), 300};
  t.scripts[0].hosts[2] = {"db.office.example", found_at(2), 300};
  t.scripts[0].hosts[3] = {"printer.office.example", found_at(3), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "db"), "db: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  CHECK_EQ(t.say_whole(asked, "printer"), "printer.office.example: 192.0.2.3");
  const auto none = t.resolve(asked, "scanner");
  CHECK_EQ(none.code, status::no_such_name); // and not what the suffix `local` says
  CHECK_EQ(none.full_name(), "scanner.office.example");
}

TEST_CASE("dns linux: a name that no suffix has is asked for as it was written, as the servers of "
          "containers want it") {
  lab t("", two_suffixes);
  t.scripts[0].hosts[1] = {"db", found_at(3), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "db"), "db: 192.0.2.3");
  const unsigned before = t.scripts[0].queries;
  const auto none = t.resolve(asked, "cache");
  CHECK_EQ(none.code, status::no_such_name);
  CHECK_EQ(none.full_name(), "cache");
  CHECK_EQ(t.scripts[0].queries - before, 3u); // two suffixes, and the name
}

TEST_CASE("dns linux: a name that is there without such an address ends the search, so that its "
          "two addresses are of one machine") {
  lab t("", two_suffixes);
  t.scripts[0].hosts[1] = {"printer.office.example", found_at(1), 300};
  t.scripts[0].hosts[2] = {"printer.lab.example",
                           {},
                           300,
                           io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, 1)};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.1");
  const auto six = t.resolve(asked, "printer", family::ipv6);
  CHECK_EQ(six.code, status::no_data);
  CHECK_EQ(six.full_name(), "printer.office.example");
}

TEST_CASE("dns linux: a server that fails ends the search, and the answer says at which name") {
  lab t("", two_suffixes);
  t.scripts[0].mode = reply::server_failure;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  const auto failed = t.resolve(asked, "printer");
  CHECK_EQ(failed.code, status::server_failure);
  CHECK_EQ(failed.full_name(), "printer.office.example");
  CHECK_EQ(t.scripts[0].queries, 3u); // each of a lookup's three rounds, for the one name
}

TEST_CASE("dns linux: the hosts file knows a short name before any suffix, and a whole name of it "
          "is found by the short one") {
  lab t("192.0.2.77 printer\n192.0.2.78 scanner.lab.example\n", two_suffixes);
  t.scripts[0].hosts[1] = {"printer.office.example", found_at(1), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "printer"), "printer: 192.0.2.77");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say_whole(asked, "scanner"), "scanner.lab.example: 192.0.2.78");
  CHECK_EQ(t.scripts[0].queries, 2u); // for scanner.office.example, twice
  CHECK_EQ(t.say_whole(asked, "localhost"), "localhost: 127.0.0.1");
}

TEST_CASE("dns linux: a name under a suffix of the search line that ends in .local is asked of the "
          "servers, short or whole, and the hosts file comes first") {
  lab t("192.0.2.78 scanner.corp.local\n", "nameserver 127.0.0.1\nsearch corp.local lab.example\n");
  t.scripts[0].hosts[1] = {"printer.corp.local", found_at(1), 300};
  t.scripts[0].hosts[2] = {"scanner.corp.local", found_at(3), 300};
  t.scripts[0].hosts[3] = {"cutter.lab.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "scanner"), "scanner.corp.local: 192.0.2.78");
  CHECK_EQ(t.say_whole(asked, "scanner.corp.local"), "scanner.corp.local: 192.0.2.78");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say_whole(asked, "printer"), "printer.corp.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  asked.flush();
  CHECK_EQ(t.say(asked, "Printer.CORP.local."), "192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 2u);
  // "There is no such name" is an answer: for a whole name the last one, and for a short one the
  // next suffix's turn.
  const auto none = t.resolve(asked, "cutter.corp.local");
  CHECK_EQ(none.code, status::no_such_name);
  CHECK_EQ(none.full_name(), "cutter.corp.local");
  CHECK_EQ(t.say(asked, "cutter"), "192.0.2.2");
}

TEST_CASE("dns linux: no server hears of a name under .local that is under no suffix of the search "
          "line, and of its neighbor under one it does") {
  lab t("", "nameserver 127.0.0.1\nsearch cluster.local\noptions ndots:5\n");
  t.scripts[0].hosts[1] = {"db.cluster.local", found_at(1), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  for (const char* name : {"grinder.local", "db.evilcluster.local", "evilcluster.local",
                           "cluster.local", "local", "db.cluster.local.grinder.local"}) {
    CHECK_EQ(t.resolve(asked, name).code, status::local_name);
    CHECK_EQ(t.scripts[0].queries, 0u);
  }
  CHECK_EQ(t.say(asked, "db.cluster.local."), "192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE("dns linux: `local` alone in the search line sends no name under .local to a server") {
  lab t("192.0.2.78 scanner.local\n", "nameserver 127.0.0.1\nsearch local lab.example\n");
  t.scripts[0].hosts[1] = {"grinder.local", found_at(1), 300};
  t.scripts[0].hosts[2] = {"grinder.lab.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.resolve(asked, "grinder.local").code, status::local_name);
  CHECK_EQ(t.resolve(asked, "db.shop.local").code, status::local_name);
  CHECK_EQ(t.say_whole(asked, "scanner"), "scanner.local: 192.0.2.78");
  CHECK_EQ(t.scripts[0].queries, 0u);
  CHECK_EQ(t.say_whole(asked, "grinder"), "grinder.lab.example: 192.0.2.2");
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE(
    "dns linux: with a Kubernetes search line a service is found by its short name and by its "
    "whole one, and a name of the Internet too") {
  lab t("", "nameserver 127.0.0.1\nsearch shop.svc.cluster.local svc.cluster.local cluster.local\n"
            "options ndots:5\n");
  t.scripts[0].hosts[1] = {"db.shop.svc.cluster.local", found_at(1), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say_whole(asked, "db"), "db.shop.svc.cluster.local: 192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  asked.flush();
  CHECK_EQ(std::string(t.resolve(asked, "db.shop").full_name()), "db.shop.svc.cluster.local");
  CHECK_EQ(t.scripts[0].queries, 3u); // db.shop.shop.svc.cluster.local first
  asked.flush();
  const auto whole = t.resolve(asked, "db.shop.svc.cluster.local"); // four dots: short, too
  CHECK_EQ(whole.code, status::ok);
  CHECK_EQ(whole.full_name(), "db.shop.svc.cluster.local");
  CHECK_EQ(t.scripts[0].queries, 7u);
  CHECK_EQ(t.say(asked, "www.test"), "192.0.2.10");
}

TEST_CASE("dns linux: whether a name under .local is asked for goes by the search line as it is "
          "now") {
  lab t("", "nameserver 127.0.0.1\n");
  t.scripts[0].hosts[1] = {"db.cluster.local", found_at(1), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.resolve(asked, "db.cluster.local").code, status::local_name);
  write(t.files.servers(), "nameserver 127.0.0.1\nsearch cluster.local\n");
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "db.cluster.local"), "192.0.2.1");
  CHECK_EQ(t.scripts[0].queries, 1u);
  // Another list, and the answer that is remembered is given no more.
  write(t.files.servers(), "nameserver 127.0.0.1\nsearch other.local\n");
  t.clock.by = seconds(2);
  CHECK_EQ(t.resolve(asked, "db.cluster.local").code, status::local_name);
  CHECK_EQ(t.scripts[0].queries, 1u);
}

TEST_CASE("dns linux: a name under .local whose suffix leaves the search line during its lookup is "
          "not sent as it was written") {
  lab t("", "nameserver 127.0.0.1\nsearch cluster.local\noptions ndots:5\n");
  t.scripts[0].mode = reply::silent;
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  struct change {
    static task<void> look(dns::system_resolver& asked, std::string_view name,
                           std::optional<dns::system_result>* out) {
      *out = co_await asked.resolve(name, family::ipv4, seconds(20));
    }
    static task<void> run(lab& t, dns::system_resolver& asked,
                          std::optional<dns::system_result>* out) {
      t.loop.spawn(look(asked, "db.cluster.local", out));
      while (t.scripts[0].queries == 0) // db.cluster.local.cluster.local
        co_await t.loop.yield();
      write(t.files.servers(), "nameserver 127.0.0.1\nsearch office.example\n");
      asked.reload();
      t.scripts[0].mode = reply::answer;
      while (!*out)
        co_await t.loop.yield();
    }
  };
  std::optional<dns::system_result> out;
  exec::run(t.loop, change::run(t, asked, &out), t.ring);
  CHECK_EQ(out->code, status::local_name);
  CHECK_EQ(out->full_name(), "db.cluster.local");
}

TEST_CASE("dns linux: a suffix that makes the name too long is passed over") {
  const std::string part(60, 'x');
  const std::string suffix = part + "." + part + "." + part + "." + part;
  lab t("", "nameserver 127.0.0.1\nsearch " + suffix + " lab.example\n");
  const std::string name(20, 'p');
  const std::string whole = name + ".lab.example";
  t.scripts[0].hosts[1] = {whole.c_str(), found_at(4), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  REQUIRE(asked.search().size() == 2);
  CHECK_EQ(t.say_whole(asked, name), whole + ": 192.0.2.4");
}

TEST_CASE("dns linux: a new search line holds from the next look at the file") {
  lab t("", "nameserver 127.0.0.1\n");
  t.scripts[0].hosts[1] = {"printer.lab.example", found_at(2), 300};
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  CHECK_EQ(t.say(asked, "printer"), absent);
  write(t.files.servers(), "nameserver 127.0.0.1\nsearch lab.example\n");
  t.clock.by = seconds(1);
  CHECK_EQ(t.say(asked, "printer"), "192.0.2.2");
}

TEST_CASE("dns linux: dns::connector finds a short name") {
  lab t("", two_suffixes);
  t.scripts[0].hosts[1] = {"door.lab.example", first_address, 300};
  auto listener = uring::legacy::listen(t.ring, io::ipv4_endpoint{first_address, 0});
  REQUIRE(listener);
  dns::system_resolver asked(t.ring, t.loop, t.chance, t.paths());
  uring::legacy::tcp6_stream_source streams{uring::tcp6_stream_source{&t.ring}};
  dns::connector connector(asked, streams, t.loop);
  std::optional<dns::connect_status> ended;
  exec::run(t.loop, connect_to(connector, "door", listener->local_endpoint().port(), &ended),
            t.ring);
  CHECK(ended == dns::connect_status::connected);
}

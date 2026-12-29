// Sessions that are kept in a database, with a copy in memcached: who is signed in is mostly found
// without the database. Both are made up here.
#include <map>
#include <optional>
#include <print>
#include <string>
#include <string_view>
#include <vtr/memcached/cache.hpp>
#include <vtr/memcached/testing/beside.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net/testing/made_up_network.hpp>

using namespace vtr;

struct database {
  std::map<std::string, std::string, std::less<>> sessions = {{"4f1c", "Mia"}};
  int asked = 0;

  std::optional<std::string> name_of(std::string_view id) {
    ++asked;
    const auto at = sessions.find(id);
    return at == sessions.end() ? std::nullopt : std::optional(at->second);
  }
};

// guide: who
task<std::optional<std::string>> who_is(memcached::cache& copies, database& db, std::string id) {
  const std::string key = "session:" + id;
  if (!memcached::good_key(key)) // a visitor can send anything
    co_return std::nullopt;
  const auto copy = co_await copies.get(key); // first here
  if (copy)
    co_return std::string(copy.text());
  const auto name = db.name_of(id); // and then there
  if (name)
    (void)co_await copies.fill(copy, *name, 5_min);
  co_return name;
}

task<void> sign_out(memcached::cache& copies, database& db, std::string id) {
  db.sessions.erase(id); // first there
  const std::string key = "session:" + id;
  if (memcached::good_key(key))
    co_await copies.remove_surely(key); // throws when it may be good here still
}
// guide: end

task<void> day(memcached::cache& copies) {
  database db;
  for (const std::string_view id : {"4f1c", "4f1c", "made-up"}) {
    const auto name = co_await who_is(copies, db, std::string(id));
    std::println("{}: {}, and the database was asked {}x", id, name.value_or("nobody"), db.asked);
  }
  co_await sign_out(copies, db, "4f1c");
  const auto name = co_await who_is(copies, db, "4f1c");
  std::println("signed out: {}", name.value_or("nobody"));
}

int main() {
  net::testing::made_up_network net;
  net::run(net, memcached::testing::beside(
                    [](auto&, memcached::cache& copies, auto&) { return day(copies); }));
}

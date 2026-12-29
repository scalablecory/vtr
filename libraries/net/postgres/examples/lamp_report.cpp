// The report of a shop's day: two questions at once, one that has only a moment, and rows that stay
// when their answer has gone.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <optional>
#include <print>
#include <span>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/core/output.hpp>
#include <vtr/coro/when_all.hpp>
#include <vtr/io/within.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/postgres/database.hpp>

using namespace vtr;
using namespace vtr::literals;

struct sold {
  std::string_view name;
  std::int64_t pieces;
  std::optional<std::string_view> best_customer; // NULL when nobody gave a name
};

// guide: arena
// The names stay for as long as the arena does.
task<std::span<const std::string_view>> sold_out(postgres::database& shop, alloc::arena& notes) {
  co_return co_await shop.all<std::string_view>(
      notes, "select name from lamps where stock = 0 order by name");
}
// guide: end

// guide: report
task<void> report(auto& net, postgres::database_config where) {
  postgres::database shop(net, where);
  alignas(std::max_align_t) std::array<std::byte, 4096> room;
  alloc::arena notes(room); // a web server has one for each request

  // Both are asked before the first is answered.
  const auto [day, gone] = co_await vtr::when_all(
      shop.all<sold>("select name, sum(pieces)::bigint as pieces, max(customer) as best_customer "
                     "from bills join lamps on lamps.id = lamp group by name order by name"),
      sold_out(shop, notes));
  for (const sold& each : day)
    std::println("{:<12}{:>3}  {}", each.name, each.pieces, each.best_customer.value_or("-"));
  for (const std::string_view name : gone)
    std::println("{:<12}sold out", name);

  // The report does not wait for this one longer than a quarter of a second.
  const auto visitors = co_await io::within(net.loop(), 250_ms, [&](auto stop) {
    return shop.one<std::int64_t>("select visitors from slow_count_of_visitors", stop);
  });
  if (visitors && *visitors)
    std::println("{} visitors", **visitors);
  else
    std::println("the number of visitors is not there yet");
}
// guide: end

int main(int argc, char** argv) try {
  const char* const password = std::getenv("LAMP_SHOP_PASSWORD");
  if (argc != 2 || password == nullptr)
    return std::puts("usage: LAMP_SHOP_PASSWORD=... lamp_report USER@HOST/DATABASE"), 1;
  net::run([&](auto& net) { return report(net, {.address = argv[1], .password = password}); });
  return end_of_output();
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}

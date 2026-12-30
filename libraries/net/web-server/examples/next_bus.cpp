// When the next buses leave a stop, for telephones on their way there, whose network loses packets:
//   GET /stops/{id}
#include <array>
#include <cstdint>
#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/h3.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct departure {
  std::uint32_t line, minutes;
  static constexpr auto json = json::members();
};
struct timetable {
  std::array<departure, 3> next{{{4, 2}, {17, 5}, {4, 12}}}; // one for each stop
};

web::result<departure, web::not_found_t> leaves(const timetable& today, std::uint32_t id) {
  if (id >= today.next.size())
    return web::not_found();
  return today.next[id];
}
// guide: serve
struct bus_api : web::routes<web::get<"/stops/{id}", leaves>> {};

int main(int argc, char** argv) try {
  if (argc != 4)
    return std::puts("usage: next_bus NAME fullchain.pem privkey.pem"), 1;
  const timetable today;
  net::run([&](auto& net) {
    return web::serve<bus_api>(net, today, web::h2{}, web::h3{}, web::from_everywhere{},
                               web::called{argv[1]},
                               web::https{.credentials = web::from_files(argv[2], argv[3])});
  });
  // guide: end
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}

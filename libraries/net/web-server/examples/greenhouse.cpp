// How wet the forty beds of a greenhouse are, on a page that asks for all of them at once:
//   GET /    GET /beds/{id}
#include <array>
#include <cstdint>
#include <cstdio>
#include <print>
#include <vtr/net/system_network.hpp>
#include <vtr/web/h2.hpp>
#include <vtr/web/html.hpp>
#include <vtr/web/https.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;

struct bed {
  std::uint32_t id, water; // in percent
  static constexpr auto json = json::members();
};
struct greenhouse {
  std::array<std::uint32_t, 40> water{31, 28, 34}; // from the probes in the beds
};

web::html page() {
  return {R"(<!doctype html><title>Greenhouse</title><ul></ul>
<script type="module">
const ids = [...Array(40).keys()];
const beds = await Promise.all(ids.map(async id => (await fetch('/beds/' + id)).json()));
for (const bed of beds) {
  const line = document.createElement('li');
  line.textContent = `bed ${bed.id}: ${bed.water} %`;
  document.querySelector('ul').append(line);
}
</script>
)"};
}
web::result<bed, web::not_found_t> look(const greenhouse& house, std::uint32_t id) {
  if (id >= house.water.size())
    return web::not_found();
  return bed{id, house.water[id]};
}
// guide: serve
struct greenhouse_api : web::routes<web::get<"/", page>, web::get<"/beds/{id}", look>> {};

int main(int argc, char** argv) try {
  if (argc != 2)
    return std::puts("usage: greenhouse NAME-OR-ADDRESS-OF-THIS-MACHINE"), 1;
  const greenhouse house;
  net::run([&](auto& net) {
    return web::serve<greenhouse_api>(
        net, house, web::h2{}, web::from_everywhere{}, web::called{argv[1]},
        web::https{.credentials = web::kept_in("greenhouse.key")},
        web::limits{.connections = 200, .requests_per_connection = 50});
  });
  // guide: end
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}

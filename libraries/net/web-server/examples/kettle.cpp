// A kettle that warms its water and can be asked and told over the web meanwhile:
//   GET /kettle    PUT /kettle {"wanted": 93}
#include <cstdio>
#include <print>
#include <vtr/exec/when_any.hpp>
#include <vtr/net/system_network.hpp>
#include <vtr/web/json.hpp>
#include <vtr/web/serve.hpp>

using namespace vtr;
using namespace vtr::literals;

struct kettle {
  int celsius = 20;
  int wanted = 20;
};

struct reading {
  int celsius, wanted;
  static constexpr auto json = json::members();
};
struct wish {
  int wanted;
  static constexpr auto json = json::members();
};

reading look(const kettle& it) { return {it.celsius, it.wanted}; }
web::result<reading, web::unprocessable_t> heat_to(kettle& it, const wish& asked) {
  if (asked.wanted < 0 || asked.wanted > 100)
    return web::unprocessable();
  it.wanted = asked.wanted;
  return look(it);
}
struct kettle_api : web::routes<web::get<"/kettle", look>, web::put<"/kettle", heat_to>> {};

// guide: beside
// The program's own work, which a real kettle does with a heater and a thermometer.
task<void> keep_warm(exec::executor& loop, kettle& it, io::cancel_token stop) {
  while (co_await loop.sleep_for(100_ms, stop))
    it.celsius += (it.celsius < it.wanted) - (it.celsius > it.wanted);
}

task<void> run_kettle(auto& net, kettle& it) {
  co_await exec::when_any(
      [&](auto stop) {
        return web::serve<kettle_api>(net, it, web::limits{.connections = 50, .body_bytes = 200},
                                      stop);
      },
      [&](auto stop) { return keep_warm(net.loop(), it, stop); });
}
// guide: end

int main() try {
  kettle it;
  net::run([&](auto& net) { return run_kettle(net, it); });
  std::println("off, at {} degrees", it.celsius);
} catch (const failure& e) {
  std::println(stderr, "{}", e.what());
  return 1;
}

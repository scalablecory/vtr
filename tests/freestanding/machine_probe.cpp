// net::machine for each freestanding target, the 32-bit ones included, on a board whose card is
// broken: it is a template that no library source builds. Built, never run.
#include <cstddef>
#include <optional>
#include <span>
#include <string_view>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/net_config/name_on_machine.hpp>
#include <vtr/net_config/watched_board.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>
#include <vtr/web/found_as.hpp>
#include <vtr/web/serve.hpp>

#if __STDC_HOSTED__
#error "machine_probe must be compiled freestanding"
#endif

namespace machine_freestanding {

using namespace vtr;

struct broken_card : io::testing::failing_packet_device {
  [[nodiscard]] bool link_up() const noexcept { return false; }
  std::optional<bool> link_changed() noexcept { return std::nullopt; }
  [[nodiscard]] bool ready() const noexcept { return false; }
};
struct no_chance {
  static bool fill(std::span<std::byte>) noexcept { return false; }
};
struct bare_board {
  using card_type = broken_card;
  exec::executor* on;
  no_chance chance;
  exec::executor& loop() noexcept { return *on; }
  no_chance& entropy() noexcept { return chance; }
  broken_card make_card(buffer_pool&) { return {}; }
  bool poll() noexcept { return false; }
  void wait(time::instant) noexcept {}
};
using machine_type = net::machine<broken_card>;
static_assert(net::network<machine_type>);

task<bool> visit(machine_type& on) {
  auto names = on.resolver();
  auto line = co_await net::connect(on, names, "lab.example", 80);
  auto door = on.listen({{}, 80});
  auto guest = co_await door.accept();
  auto socket = on.bind({{}, 0});
  auto sent =
      co_await socket.send_to(lease{}, line.valid() ? io::ipv6_endpoint{} : door.local_endpoint());
  auto came = co_await socket.receive_from(lease{});
  co_return guest.has_value() && sent.status.has_value() && came.status.has_value();
}

// A web server with a name under .local.
struct lamp {
  bool on = false;
};
std::string_view porch(const lamp& at) { return at.on ? "on" : "off"; }
struct lamp_api : web::routes<web::get<"/porch", porch>> {};
task<void> serve(machine_type& on, lamp& home) {
  return web::serve<lamp_api>(on, home, web::port{80}, web::found_as{"lamp"});
}

} // namespace machine_freestanding

void machine_serve_probe(machine_freestanding::machine_type& net, machine_freestanding::lamp& home);
void machine_serve_probe(machine_freestanding::machine_type& net,
                         machine_freestanding::lamp& home) {
  vtr::net::run(net, [&](auto& on) { return machine_freestanding::serve(on, home); });
}

vtr::exec::core_use watched_probe(vtr::exec::executor& loop);
vtr::exec::core_use watched_probe(vtr::exec::executor& loop) {
  vtr::net::watched_board<machine_freestanding::bare_board> board(
      machine_freestanding::bare_board{&loop, {}});
  board.wait(loop.now());
  return board.use_of(0);
}

bool machine_probe(machine_freestanding::bare_board& board);
bool machine_probe(machine_freestanding::bare_board& board) {
  vtr::net::machine net(board);
  return vtr::net::run(net, [](auto& on) { return machine_freestanding::visit(on); });
}

// net::machine for each freestanding target, the 32-bit ones included, on a board whose card is
// broken: it is a template that no library source builds. Built, never run.
#include <cstddef>
#include <optional>
#include <span>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/testing/failing.hpp>
#include <vtr/net/connect.hpp>
#include <vtr/net/network.hpp>
#include <vtr/net/run.hpp>
#include <vtr/net_config/machine.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/time/time.hpp>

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

} // namespace machine_freestanding

bool machine_probe(machine_freestanding::bare_board& board);
bool machine_probe(machine_freestanding::bare_board& board) {
  vtr::net::machine net(board);
  return vtr::net::run(net, [](auto& on) { return machine_freestanding::visit(on); });
}

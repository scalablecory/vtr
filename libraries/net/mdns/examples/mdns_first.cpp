// A coffee machine at 192.0.2.2 takes the name coffee.local and offers its web page, until Ctrl-C.
// The others on its network are Linux, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/mdns/responder.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace mdns = vtr::mdns;

// Tells of the name. It becomes ours at `announcing`, and may be another than we asked for.
struct telling {
  void state_changed(mdns::state now, const char* name) noexcept {
    if (now == mdns::state::announcing) {
      std::printf("this machine is %s.local\n", name);
      std::fflush(stdout);
    }
  }
};

// The last number: one service.
using responder = mdns::responder<vtr::net::legacy::udp_socket, vtr::exec::executor, telling,
                                  vtr::alloc::default_pool, 1>;

vtr::task<int> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                            vtr::random::key secret, io::cancel_token stop) {
  auto socket = vtr::net::legacy::udp_bind(machine, mdns::port);
  if (!socket || !machine.join_group(mdns::group)) {
    std::puts("this stack has a responder already, or is full");
    co_return 1;
  }
  vtr::paged_buffer_pool<> buffers{2048};
  const mdns::service web_page[] = {
      {.instance = "Coffee machine", .type = "_http._tcp", .port = 80}};
  responder names(*socket, loop, buffers, &vtr::net::interface_address, &machine,
                  {.seed = secret, .hostname = "coffee", .on_link = &vtr::net::interface_on_link});
  if (!names.set_services(web_page)) {
    std::puts("a text in web_page is not allowed, or too long");
    co_return 1;
  }
  co_await names.run(stop); // and your program beside it, in a vtr::exec::when_all
  co_return 0;
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()),
       .mac = card.mac(),
       .ip = {.address = io::ipv4_address::from_octets(192, 0, 2, 2), .prefix_length = 24}},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  vtr::net::attach_device(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  const int status =
      vtr::exec::run(board.loop(),
                     machine_life(machine, board.loop(), vtr::random::make_key(board.entropy()),
                                  board.off()), // which Ctrl-C and `kill` request
                     board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
  return status;
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}

// A machine that nobody gives an address takes one that is free, and has it until Ctrl-C. The
// others on its cable are Linux, at the other end of the TAP device tap0.
#include <cstdio>
#include <vtr/desk/board.hpp>
#include <vtr/exec/run.hpp>
#include <vtr/linklocal/agent.hpp>
#include <vtr/linklocal/arp.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/host_adapters.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace io = vtr::io;
namespace linklocal = vtr::linklocal;

void tell(const char* what, io::ipv4_address address) {
  std::printf("%s %s\n", what, io::text(address).c_str());
  std::fflush(stdout);
}

// Gives each address to the stack, and tells of it.
struct telling_host : vtr::net::link_local_host_adapter {
  using link_local_host_adapter::link_local_host_adapter;
  void bind(io::ipv4_address address) noexcept {
    link_local_host_adapter::bind(address);
    tell("this machine is", address);
  }
};
using agent = linklocal::agent<vtr::exec::executor, telling_host>;

vtr::task<void> machine_life(vtr::net::stack& machine, vtr::exec::executor& loop,
                             vtr::random::key secret, io::cancel_token stop) {
  telling_host host(machine);
  agent own_address(loop, host, {.seed = secret, .mac = machine.mac()});

  // When another machine takes the address, choose another one.
  machine.set_address_lost_hook([](void* a) noexcept { static_cast<agent*>(a)->lost(); },
                                &own_address);

  co_await own_address.run(stop); // and your program beside it, in a vtr::exec::when_all
  machine.set_address_lost_hook(nullptr, nullptr);
}

int main() try {
  // In an image, your board's card, clock and entropy are in the place of these.
  vtr::desk::board board("tap0");
  vtr::paged_buffer_pool<> frames{2048};
  auto card = board.make_card(frames);

  // The machine: a network stack on the card, and a loop that gives it what the card receives.
  vtr::net::protocol_stack<vtr::net::stack_protocols{.tcp = false}> machine(
      {.secret = vtr::random::make_key(board.entropy()), .mac = card.mac()},
      {.connections = 0, .listeners = 0}, board.loop(), frames, {});
  // Lets all others hear who has the address, and not only who asked for it.
  vtr::net::attach_device<&linklocal::broadcast_link_local_arp>(machine, card);
  io::cancel_source over;
  board.loop().spawn(vtr::net::receive_loop(machine, card, frames, over.token()));

  tell("this machine asks for", linklocal::first_candidate(card.mac()));
  vtr::exec::run(board.loop(),
                 machine_life(machine, board.loop(), vtr::random::make_key(board.entropy()),
                              board.off()), // which Ctrl-C and `kill` request
                 board, machine);
  over.request_cancel();
  vtr::exec::drain(board.loop(), board, machine);
} catch (const vtr::io_failure&) {
  return 1; // there is no such device, or it is not up: the board has said so
}

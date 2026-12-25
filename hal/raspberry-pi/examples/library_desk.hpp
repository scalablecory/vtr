// A desk in a library, for the examples that are a Raspberry Pi with a keyboard and a network
// cable: somebody types the number of a book, and the library's server says where it stands.
#pragma once

#include <array>
#include <cstddef>
#include <string_view>
#include <vtr/arena/arena.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/exec/executor.hpp>
#include <vtr/exec/when_any.hpp>
#include <vtr/http/client.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/io/link_change.hpp>
#include <vtr/net/device.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net_config/leased_address.hpp>
#include <vtr/random/siphash.hpp>
#include <vtr/time/time.hpp>

// guide: ask
namespace net = vtr::net;
using print_function = void (*)(const char*, ...);

// Asks the server for a page, and shows what it says.
vtr::task<void> ask(net::stack& machine, vtr::exec::executor& time, auto& buffers,
                    vtr::io::ipv4_endpoint server, const char* page, print_function print) {
  auto connection = co_await net::legacy::tcp_connect(machine, server); // as http::client wants it
  if (!connection) {
    print("the server does not answer\n");
    co_return;
  }
  const vtr::http::client_config limits{.read_timeout = vtr::time::seconds(5)};
  vtr::http::client_stats counts;
  vtr::http::client question(*connection, time, buffers, limits, counts);
  bool good = question.begin("GET", page, "library.example");
  if (good)
    good = co_await question.finish();
  vtr::alloc::arena_memory heap;
  vtr::alloc::arena arena(heap); // the head of the answer is kept here
  if (good) {
    const auto head = co_await question.receive(arena);
    good = head && (*head)->status == 200;
  }
  if (!good)
    print("the server knows nothing of %s\n", page);
  while (good) {
    const auto piece = co_await question.read();
    if (!piece || piece->empty())
      co_return;
    for (const std::byte letter : *piece)
      print("%c", static_cast<char>(letter));
  }
}
// guide: end

// guide: desk
// Takes the numbers of books, until somebody presses Enter alone.
vtr::task<void> serve_readers(auto& keys, net::stack& machine, net::leased_address& address,
                              vtr::exec::executor& time, auto& buffers,
                              vtr::io::ipv4_endpoint server, print_function print,
                              vtr::io::cancel_token stop) {
  const auto mine = co_await address.wait_for_address(stop);
  if (!mine)
    co_return;
  print("the desk is open, at %s\n", vtr::io::text(*mine).c_str());
  constexpr std::string_view shelf = "/books/";
  std::array<char, 32> page{};
  shelf.copy(page.data(), shelf.size());
  std::size_t end = shelf.size();
  while (const auto key = co_await keys.pressed(stop)) {
    if (key->ascii >= '0' && key->ascii <= '9' && end + 1 < page.size()) {
      page[end++] = key->ascii;
      page[end] = 0;
    } else if (key->ascii == '\n') {
      if (end == shelf.size())
        co_return;
      co_await ask(machine, time, buffers, server, page.data(), print);
      end = shelf.size();
    }
  }
}

// A cable that is put back may lead to another network: the address is asked for again.
vtr::task<void> watch_cable(auto& network, net::leased_address& address, vtr::exec::executor& time,
                            vtr::io::cancel_token stop) {
  while (const auto in = co_await vtr::io::link_change(network, time, stop))
    if (*in)
      address.cable_in();
}

vtr::task<void> open_desk(auto& keys, auto& network, net::stack& machine, vtr::exec::executor& time,
                          auto& buffers, vtr::random::key secret, vtr::io::ipv4_endpoint server,
                          print_function print, vtr::io::cancel_token stop) {
  const bool runs = co_await network.started(stop);
  if (!runs)
    co_return;
  machine.set_mac(network.mac());
  net::attach_device(machine, network); // what the stack sends goes there

  net::leased_address address(machine, time, {.seed = secret, .hostname = "library-desk"});
  vtr::io::linked_cancel_source closed(stop); // or when one of these ends
  const auto until = closed.token();
  co_await vtr::exec::when_any(
      closed.source(), net::receive_loop(machine, network, buffers, until), address.run(until),
      watch_cable(network, address, time, until),
      serve_readers(keys, machine, address, time, buffers, server, print, until));
}

// The Pi's USB, with its network socket and every keyboard on it, and the desk beside them.
vtr::task<void> run_desk(auto& sockets, auto& network, auto& keys, net::stack& machine,
                         vtr::exec::executor& time, auto& buffers, vtr::random::key secret,
                         vtr::io::ipv4_endpoint server, print_function print) {
  vtr::io::cancel_source closed; // the first task that ends stops the others
  const auto until = closed.token();
  co_await vtr::exec::when_any(
      closed, sockets.run(until), network.run(until),
      open_desk(keys, network, machine, time, buffers, secret, server, print, until));
  co_await keys.close(); // every keyboard has a task of its own
}
// guide: end

// A network that exists only in the program, for the examples and for your tests: a machine
// without an address and a laptop, on one cable. A router with a DHCP server can be plugged in
// and pulled out. Its time is a number, so an hour takes none.
#pragma once

#include <cstdint>
#include <cstring>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

struct workshop {
  vtr::net::testing::sim_network net;
  vtr::net::testing::sim_host& host = net.add_host(2, false);
  vtr::net::stack& machine = host.net;
  vtr::sim::packet_port& card = host.port; // the machine's network card
  // A laptop gives itself an address of this kind when there is no server. This one has it.
  vtr::net::stack& laptop =
      net.add_host(9, {vtr::io::ipv4_address::from_octets(169, 254, 9, 9), 0, {}}).net;
  vtr::exec::executor& loop = net.ex;
  bool router = false; // is it plugged in? A program may change this at any time

  workshop() { loop.spawn(serve(net.add_host(1).net, close_.token())); }
  ~workshop() {
    close_.request_cancel();
    (void)net.run_until([this] { return loop.stats().live_tasks == 0; });
  }
  // Runs `program` to its end; false when it is not over after a day of the network's time.
  [[nodiscard]] bool run(vtr::task<void> program) {
    return net.run(std::move(program), vtr::time::seconds(86'400));
  }
  // The time since the workshop opened.
  [[nodiscard]] double seconds() { return static_cast<double>(loop.now().ns) * 1e-9; }

  // Whether the laptop gets an answer from the machine's present address.
  vtr::task<bool> laptop_reaches_machine() {
    vtr::paged_buffer_pool<> buffers{2048};
    auto there = machine.udp_bind(7);
    auto here = laptop.udp_bind(0);
    vtr::io::cancel_source late;
    vtr::exec::executor::deadline timer(loop, late, loop.now() + vtr::time::seconds(3));
    vtr::lease question = buffers.try_acquire();
    question.append(5);
    (void)co_await here.send_to(std::move(question), {machine.interface().address, 7});
    auto heard = co_await there.receive_from(buffers.try_acquire(), late.token());
    if (!heard.status)
      co_return false;
    (void)co_await there.send_to(std::move(heard.buffer), heard.status->source);
    const auto answer = co_await here.receive_from(buffers.try_acquire(), late.token());
    co_return answer.status.has_value();
  }

private:
  // A DHCP server for one machine, which gets 10.0.0.50 for ten minutes.
  vtr::task<void> serve(vtr::net::stack& server, vtr::io::cancel_token stop) {
    using vtr::dhcp::message_type;
    vtr::paged_buffer_pool<> buffers{2048};
    auto socket = server.udp_bind(vtr::dhcp::server_port);
    while (true) {
      const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      const auto asked = vtr::dhcp::parse(got.buffer.bytes());
      if (!router || !asked || !asked->type ||
          (*asked->type != message_type::discover && *asked->type != message_type::request))
        continue;
      vtr::lease reply = buffers.try_acquire();
      write(reply, *asked, server.interface().address);
      (void)co_await socket.send_to(std::move(reply),
                                    {vtr::io::ipv4_address::broadcast(), vtr::dhcp::client_port});
    }
  }

  // The layout is RFC 2131's: fixed fields, a magic number, then options.
  static void write(vtr::lease& out, const vtr::dhcp::message& asked, vtr::io::ipv4_address self) {
    using vtr::dhcp::message_type;
    std::byte* at = out.append(300).data();
    std::memset(at, 0, 300);
    at[0] = std::byte{2}; // a reply, over Ethernet
    at[1] = std::byte{1};
    at[2] = std::byte{6};
    vtr::store_be32(at + 4, asked.xid);
    vtr::store_be32(at + 16, vtr::io::ipv4_address::from_octets(10, 0, 0, 50).value);
    std::memcpy(at + 28, asked.chaddr.bytes.data(), 6);
    vtr::store_be32(at + vtr::dhcp::fixed_size, vtr::dhcp::magic_cookie);
    std::byte* option = at + vtr::dhcp::fixed_size + 4;
    *option++ = std::byte{53};
    *option++ = std::byte{1};
    *option++ = static_cast<std::byte>(*asked.type == message_type::discover ? message_type::offer
                                                                             : message_type::ack);
    const auto number = [&option](std::uint8_t code, std::uint32_t value) {
      *option++ = std::byte{code};
      *option++ = std::byte{4};
      vtr::store_be32(option, value);
      option += 4;
    };
    number(54, self.value); // who answers
    number(51, 600);
    number(1, 0xffffff00); // the network's mask
    number(3, self.value); // the router
    *option = std::byte{255};
  }

  vtr::io::cancel_source close_; // ends the server
};

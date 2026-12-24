// A network that exists only in the program, for the examples and for your tests: a machine
// without an address, and a DHCP server with good or bad manners. Its time is a number, so an
// hour takes none. The server keeps no list of its clients: do not run it in a real office.
#pragma once

#include <cstdint>
#include <cstring>
#include <utility>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

enum class manner {
  honest,
  silent,       // hears everything and answers nothing
  refuses,      // offers an address, then says no to whoever asks for it
  offers_wrong, // offers an address that no machine may have: the network's broadcast address
  stops_short,  // offers an address, then does not answer who asks for it
  forgetful     // has lost its records: does not answer who had an address before
};

struct small_server {
  // What it does. A program may change these at any time.
  manner now = manner::honest;
  std::uint32_t lease_seconds = 3600;
  vtr::io::ipv4_address next = vtr::io::ipv4_address::from_octets(10, 0, 0, 50);

  // What it saw.
  unsigned discovers = 0, requests = 0, declines = 0, releases = 0;

  // Serves on `host` until `stop`.
  vtr::task<void> run(vtr::net::stack& host, vtr::io::cancel_token stop) {
    using vtr::dhcp::message_type;
    vtr::paged_buffer_pool<> buffers{2048};
    auto socket = host.udp_bind(vtr::dhcp::server_port);
    while (true) {
      auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      const auto asked = vtr::dhcp::parse(got.buffer.bytes());
      if (!asked || !asked->type)
        continue;
      message_type answer = message_type::ack;
      vtr::io::ipv4_address address = asked->requested.value_or(asked->ciaddr);
      switch (*asked->type) {
      case message_type::discover:
        ++discovers;
        answer = message_type::offer;
        address = asked->requested.value_or(next); // the one it had before, if it says so
        if (now == manner::offers_wrong)
          address.value |= 0xff;
        break;
      case message_type::request:
        ++requests;
        if (now == manner::stops_short || (now == manner::forgetful && !asked->server_id))
          continue; // who answers an offer names the server that made it
        answer = now == manner::refuses ? message_type::nak : message_type::ack;
        break;
      case message_type::decline: // somebody has it already: offer another
        ++declines;
        ++next.value;
        continue;
      case message_type::release:
        ++releases;
        continue;
      default:
        continue;
      }
      if (now == manner::silent)
        continue;
      vtr::lease reply = buffers.try_acquire();
      write(reply, *asked, answer, address, host.interface().address);
      (void)co_await socket.send_to(std::move(reply),
                                    {vtr::io::ipv4_address::broadcast(), vtr::dhcp::client_port});
    }
  }

private:
  // The layout is RFC 2131's: fixed fields, a magic number, then options.
  void write(vtr::lease& out, const vtr::dhcp::message& asked, vtr::dhcp::message_type type,
             vtr::io::ipv4_address address, vtr::io::ipv4_address self) const {
    std::byte* at = out.append(300).data();
    std::memset(at, 0, 300);
    at[0] = std::byte{2}; // a reply, over Ethernet
    at[1] = std::byte{1};
    at[2] = std::byte{6};
    vtr::store_be32(at + 4, asked.xid);
    vtr::store_be32(at + 16, address.value);
    std::memcpy(at + 28, asked.chaddr.bytes.data(), 6);
    vtr::store_be32(at + vtr::dhcp::fixed_size, vtr::dhcp::magic_cookie);
    std::byte* option = at + vtr::dhcp::fixed_size + 4;
    *option++ = std::byte{53};
    *option++ = std::byte{1};
    *option++ = static_cast<std::byte>(type);
    const auto number = [&option](std::uint8_t code, std::uint32_t value) {
      *option++ = std::byte{code};
      *option++ = std::byte{4};
      vtr::store_be32(option, value);
      option += 4;
    };
    number(54, self.value); // who answers
    if (type != vtr::dhcp::message_type::nak) {
      number(51, lease_seconds);
      number(1, 0xffffff00); // the network's mask
      number(3, self.value); // the router
      number(6, self.value); // the name server
    }
    *option = std::byte{255};
  }
};

struct small_office {
  vtr::net::testing::sim_network net;
  small_server server; // on 10.0.0.1
  vtr::net::stack& machine = net.add_host(2, false).net;
  vtr::exec::executor& loop = net.ex;

  small_office() { loop.spawn(server.run(net.add_host(1).net, close_.token())); }
  ~small_office() {
    close_.request_cancel();
    (void)net.run_until([this] { return loop.stats().live_tasks == 0; });
  }
  // Runs `program` to its end; false when it is not over after a day of the network's time.
  [[nodiscard]] bool run(vtr::task<void> program) {
    return net.run(std::move(program), vtr::time::seconds(86'400));
  }
  // The time since the office began.
  [[nodiscard]] double seconds() { return static_cast<double>(loop.now().ns) * 1e-9; }

private:
  vtr::io::cancel_source close_; // ends the server
};

// A DHCP server for the examples and for your tests: it hands out one address after the other
// and has good or bad manners. It keeps no list of its clients: do not run it in an office.
#pragma once

#include <cstdint>
#include <cstring>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

struct small_server {
  // What it does. A program may change these at any time.
  std::uint32_t lease_seconds = 3600;
  vtr::io::ipv4_address next = vtr::io::ipv4_address::from_octets(10, 0, 0, 50);
  bool silent = false;  // hears everything and answers nothing
  bool refuses = false; // offers an address, then says no to who asks for it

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
        address = next;
        break;
      case message_type::request:
        ++requests;
        answer = refuses ? message_type::nak : message_type::ack;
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
      if (silent)
        continue;
      vtr::lease reply = buffers.try_acquire();
      write(reply, *asked, answer, address, host.interface().address);
      (void)co_await socket.send_to(
          std::move(reply), {vtr::io::ipv4_address::broadcast(), vtr::dhcp::client_port});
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

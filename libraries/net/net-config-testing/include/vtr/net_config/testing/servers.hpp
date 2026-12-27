// A DHCP server and a DHCPv6 server with good or bad manners, for tests on a simulated
// network. They keep no list of what they gave: never run one in a real network, nor in an image.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vector>
#include <vtr/buffer/lease.hpp>
#include <vtr/core/endian.hpp>
#include <vtr/coro/task.hpp>
#include <vtr/dhcp/dhcp.hpp>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/io/address.hpp>
#include <vtr/io/cancel.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

namespace vtr::net::testing {

// How a server behaves. A test may change it at any time.
enum class manner : std::uint8_t {
  honest,
  silent,       // hears everything and answers nothing
  stops_short,  // offers an address, then does not answer who asks for it
  refuses,      // DHCP: offers an address, then says no to whoever asks for it
  offers_wrong, // DHCP: offers an address that no machine may have, the broadcast address
  has_none,     // DHCPv6: answers, but has no address left
  withdraws,    // DHCPv6: takes the address back from who asks to keep it
};

// DHCP: gives 10.0.0.50 first, itself as router and as name server.
struct dhcp_server {
  manner now = manner::honest;
  std::uint32_t lease_seconds = 3600;
  io::ipv4_address next = io::ipv4_address::from_octets(10, 0, 0, 50);
  io::ipv4_address name_server{}; // any(): the server itself

  bool tells_name_server = true;

  // What it saw. `wants_broadcast`: whether the last message asked for an answer to all
  // machines (RFC 2131 4.1). This server always answers so.
  unsigned discovers = 0, requests = 0, declines = 0, releases = 0;
  bool wants_broadcast = false;
  io::mac_address client{}; // the hardware address that the last message named as its sender's

  // Serves on `machine`, which has an address, until `stop`.
  task<void> run(stack& machine, io::cancel_token stop) {
    using dhcp::message_type;
    paged_buffer_pool<> buffers{2048};
    auto socket = machine.udp_bind(dhcp::server_port);
    while (true) {
      const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      const auto asked = dhcp::parse(got.buffer.bytes());
      if (!asked || !asked->type)
        continue;
      wants_broadcast = (got.buffer.bytes()[10] & std::byte{0x80}) != std::byte{0};
      client = asked->chaddr;
      const std::optional<message_type> answer = hear(*asked);
      if (!answer || now == manner::silent)
        continue;
      io::ipv4_address address = asked->requested.value_or(asked->ciaddr);
      if (*answer == message_type::offer)
        address = asked->requested.value_or(next); // the one that it had before, if it says so
      if (*answer == message_type::offer && now == manner::offers_wrong)
        address.value |= 0xff;
      vtr::lease reply = buffers.try_acquire();
      write(reply, *asked, *answer, address, machine.interface().address);
      (void)co_await socket.send_to(std::move(reply),
                                    {io::ipv4_address::broadcast(), dhcp::client_port});
    }
  }

private:
  // Counts the message; the answer to it, if there is one.
  std::optional<dhcp::message_type> hear(const dhcp::message& asked) {
    using dhcp::message_type;
    switch (*asked.type) {
    case message_type::discover:
      ++discovers;
      return message_type::offer;
    case message_type::request:
      ++requests;
      if (now == manner::stops_short)
        return std::nullopt;
      return now == manner::refuses ? message_type::nak : message_type::ack;
    case message_type::decline: // somebody has it already: offer another
      ++declines;
      ++next.value;
      return std::nullopt;
    case message_type::release:
      ++releases;
      return std::nullopt;
    default:
      return std::nullopt;
    }
  }

  // RFC 2131's layout: fixed fields, a magic number, then options.
  void write(vtr::lease& out, const dhcp::message& asked, dhcp::message_type type,
             io::ipv4_address address, io::ipv4_address self) const {
    std::byte* const at = out.append(300).data();
    std::memset(at, 0, 300);
    at[0] = std::byte{2}; // a reply, over Ethernet
    at[1] = std::byte{1};
    at[2] = std::byte{6};
    store_be32(at + 4, asked.xid);
    store_be32(at + 16, address.value);
    std::memcpy(at + 28, asked.chaddr.bytes.data(), 6);
    store_be32(at + dhcp::fixed_size, dhcp::magic_cookie);
    std::byte* option = at + dhcp::fixed_size + 4;
    *option++ = std::byte{53};
    *option++ = std::byte{1};
    *option++ = static_cast<std::byte>(type);
    const auto number = [&option](std::uint8_t code, std::uint32_t value) {
      *option++ = std::byte{code};
      *option++ = std::byte{4};
      store_be32(option, value);
      option += 4;
    };
    number(54, self.value); // who answers
    if (type != dhcp::message_type::nak) {
      number(51, lease_seconds);
      number(1, 0xffffff00); // the network's mask
      number(3, self.value); // the router
      if (tells_name_server)
        number(6, name_server.is_any() ? self.value : name_server.value);
    }
    *option = std::byte{255};
  }
};

// DHCPv6: gives 2001:db8::50 first, and tells of name servers from 2001:db8::53 on.
struct dhcp6_server {
  manner now = manner::honest;
  std::uint32_t valid_seconds = 14'400; // a machine should use the address for half of that
  std::uint16_t next = 0x50;
  std::uint16_t name_servers = 1; // 3 at most

  // What it saw.
  unsigned solicits = 0, requests = 0, declines = 0, releases = 0;
  std::vector<dhcp6::duid> clients; // who sent a Solicit, each once, in their order

  // Serves on `machine`, which has IPv6, until `stop`.
  task<void> run(stack& machine, io::cancel_token stop) {
    paged_buffer_pool<> buffers{2048};
    auto socket = machine.udp6_bind(dhcp6::server_port);
    machine.join_group6(dhcp6::all_servers);
    while (true) {
      const auto got = co_await socket.receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      auto asked = read(got.buffer.bytes());
      if (!asked)
        continue;
      const std::optional<answer> say = hear(*asked);
      if (!say || now == manner::silent)
        continue;
      vtr::lease reply = buffers.try_acquire();
      write(reply, *asked, *say, dhcp6::duid::from_mac(machine.mac()));
      (void)co_await socket.send_to(std::move(reply), got.status->source);
    }
  }

private:
  using bytes = std::span<const std::byte>;
  struct question {
    dhcp6::message_type type;
    bytes id;     // the message's three-byte number, which its answer repeats
    bytes client; // who asks
    bytes ia;     // the client's name for the address that it wants; empty when it wants none
    io::ipv6_address address{};
  };
  struct answer {
    dhcp6::message_type type;
    std::uint32_t valid; // of the address, in seconds
  };

  // Counts the message; the answer to it, if there is one.
  std::optional<answer> hear(question& asked) {
    using dhcp6::message_type;
    switch (asked.type) {
    case message_type::solicit:
      ++solicits;
      remember(asked.client);
      asked.address = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, next);
      return answer{message_type::advertise, valid_seconds};
    case message_type::request:
      ++requests;
      if (now == manner::stops_short)
        return std::nullopt;
      break;
    case message_type::renew:
    case message_type::rebind:
      return answer{message_type::reply, now == manner::withdraws ? 0 : valid_seconds};
    case message_type::decline: // somebody has it already: offer another
      ++declines;
      ++next;
      break;
    case message_type::release:
      ++releases;
      break;
    default: // to ask for the name servers alone, or whether an address is still good
      break;
    }
    return answer{message_type::reply, valid_seconds};
  }

  void remember(bytes client) {
    dhcp6::duid who;
    if (client.empty() || client.size() > who.bytes.size())
      return;
    std::memcpy(who.bytes.data(), client.data(), client.size());
    who.size = static_cast<std::uint8_t>(client.size());
    if (std::ranges::find(clients, who) == clients.end())
      clients.push_back(who);
  }

  // RFC 8415's layout: a type, a number, then options with a code and a length each.
  static std::optional<question> read(bytes message) {
    if (message.size() < 4)
      return std::nullopt;
    question asked{static_cast<dhcp6::message_type>(message[0]), message.subspan(1, 3), {}, {}};
    for (bytes rest = message.subspan(4); rest.size() >= 4;) {
      const std::size_t code = load_be16(rest.data());
      const std::size_t size = load_be16(rest.data() + 2);
      if (rest.size() < 4 + size)
        return std::nullopt;
      const bytes value = rest.subspan(4, size);
      if (code == dhcp6::option::client_id)
        asked.client = value;
      if (code == dhcp6::option::ia_na && size >= 12) {
        asked.ia = value.first(4);
        if (size >= 12 + 4 + 16) // with the address that the client has or was offered
          std::memcpy(asked.address.bytes.data(), value.data() + 16, 16);
      }
      rest = rest.subspan(4 + size);
    }
    return asked;
  }

  static void put16(vtr::lease& out, std::size_t value) {
    store_be16(out.append(2).data(), static_cast<std::uint16_t>(value));
  }
  static void put32(vtr::lease& out, std::uint32_t value) {
    store_be32(out.append(4).data(), value);
  }
  static void put(vtr::lease& out, bytes value) {
    if (!value.empty())
      std::memcpy(out.append(static_cast<std::uint32_t>(value.size())).data(), value.data(),
                  value.size());
  }
  static void option(vtr::lease& out, std::size_t code, bytes value) {
    put16(out, code);
    put16(out, value.size());
    put(out, value);
  }
  static void status(vtr::lease& out, dhcp6::status code) {
    put16(out, dhcp6::option::status_code);
    put16(out, 2);
    put16(out, static_cast<std::size_t>(code));
  }

  void write(vtr::lease& out, const question& asked, const answer& say,
             const dhcp6::duid& self) const {
    namespace codes = dhcp6::option;
    const std::byte kind{static_cast<std::uint8_t>(say.type)};
    put(out, {&kind, 1});
    put(out, asked.id);
    option(out, codes::client_id, asked.client);
    option(out, codes::server_id, self.view());
    if (name_servers != 0) {
      put16(out, codes::dns_servers);
      put16(out, std::size_t{16} * name_servers);
      for (std::uint16_t i = 0; i < name_servers; ++i) {
        const auto each = io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0,
                                                        static_cast<std::uint16_t>(0x53 + i));
        put(out, std::as_bytes(std::span(each.bytes)));
      }
    }
    if (asked.type == dhcp6::message_type::confirm) {
      status(out, dhcp6::status::success);
      return;
    }
    if (asked.ia.empty())
      return;
    const bool none = now == manner::has_none;
    put16(out, codes::ia_na);
    put16(out, 12 + (none ? 6 : 28));
    put(out, asked.ia);
    put32(out, 0); // when to renew: the client may choose
    put32(out, 0);
    if (none) {
      status(out, dhcp6::status::no_addrs_avail);
      return;
    }
    put16(out, codes::ia_addr);
    put16(out, 24);
    put(out, std::as_bytes(std::span(asked.address.bytes)));
    put32(out, say.valid / 2); // to be used for new connections until then
    put32(out, say.valid);
  }
};

} // namespace vtr::net::testing

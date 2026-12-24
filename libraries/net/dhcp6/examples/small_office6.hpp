// An IPv6 network that exists only in the program, for the examples and for your tests: a
// machine, a router that says whether to ask for an address, and a DHCPv6 server with good or
// bad manners. Its time is a number, so an hour takes none. The server keeps no list of its
// clients: do not run it in a real office.
#pragma once

#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include <utility>
#include <vtr/dhcp6/dhcp6.hpp>
#include <vtr/ethernet/ethernet.hpp>
#include <vtr/ip/icmp6.hpp>
#include <vtr/ip/ipv6.hpp>
#include <vtr/net/legacy.hpp>
#include <vtr/net/stack.hpp>
#include <vtr/net/testing/sim_network.hpp>
#include <vtr/pools/buffer_pool.hpp>
#include <vtr/pools/paged_buffer_pool.hpp>

enum class manner {
  honest,
  silent,      // hears everything and answers nothing
  has_none,    // answers, but has no address left
  stops_short, // offers an address, then does not answer who asks for it
  withdraws,   // takes the address back from who asks to keep it
  elsewhere,   // the server of another network: tells a machine that its address is not from here
  tongue_tied  // the same, but it says nothing to a machine that asks whether its address is
};

struct small_server6 {
  // What it does. A program may change these at any time.
  manner now = manner::honest;
  std::uint32_t valid_seconds = 14'400; // the machine should use the address for half of that
  std::uint16_t next = 0x50;            // it gives 2001:db8::50 first
  std::uint16_t name_servers = 1;       // up to 3, from 2001:db8::53 on

  // What it saw.
  unsigned solicits = 0, declines = 0, releases = 0;

  // Serves on `host` until `stop`.
  vtr::task<void> run(vtr::net::stack& host, vtr::io::cancel_token stop) {
    using vtr::dhcp6::message_type;
    vtr::paged_buffer_pool<> buffers{2048};
    auto socket = vtr::net::legacy::udp6_bind(host, vtr::dhcp6::server_port);
    if (!socket || !host.join_group6(vtr::dhcp6::all_servers))
      co_return;
    while (true) {
      auto got = co_await socket->receive_from(buffers.try_acquire(), stop);
      if (!got.status)
        co_return;
      const auto asked = read(got.buffer.bytes());
      if (!asked)
        continue;
      auto answer = message_type::reply;
      auto address = asked->address;
      std::uint32_t valid = valid_seconds;
      switch (asked->type) {
      case message_type::solicit:
        ++solicits;
        answer = message_type::advertise;
        address = vtr::io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, next);
        break;
      case message_type::request:
        if (now == manner::stops_short)
          continue;
        break;
      case message_type::renew:
      case message_type::rebind:
        if (now == manner::withdraws)
          valid = 0;
        break;
      case message_type::decline: // somebody has it already: offer another
        ++declines;
        ++next;
        break;
      case message_type::release:
        ++releases;
        break;
      case message_type::confirm:
        if (now == manner::tongue_tied)
          continue;
        break;
      default: // to ask for the name servers alone
        break;
      }
      if (now == manner::silent)
        continue;
      vtr::lease reply = buffers.try_acquire();
      const auto self = vtr::dhcp6::duid::from_mac(host.mac());
      write(reply, *asked, answer, self, address, now == manner::has_none ? 0 : valid);
      (void)co_await socket->send_to(std::move(reply), got.status->source);
    }
  }

private:
  using bytes = std::span<const std::byte>;
  struct question {
    vtr::dhcp6::message_type type;
    bytes id;     // the message's three-byte number, which its answer repeats
    bytes client; // who asks
    bytes ia;     // the client's name for the address that it wants; empty when it wants none
    vtr::io::ipv6_address address{};
  };

  // The layout is RFC 8415's: a type, a number, then options with a code and a length each.
  static std::optional<question> read(bytes message) {
    if (message.size() < 4)
      return std::nullopt;
    question asked{
        static_cast<vtr::dhcp6::message_type>(message[0]), message.subspan(1, 3), {}, {}};
    for (bytes rest = message.subspan(4); rest.size() >= 4;) {
      const std::size_t code = vtr::load_be16(rest.data());
      const std::size_t size = vtr::load_be16(rest.data() + 2);
      if (rest.size() < 4 + size)
        return std::nullopt;
      const bytes value = rest.subspan(4, size);
      if (code == vtr::dhcp6::option::client_id)
        asked.client = value;
      if (code == vtr::dhcp6::option::ia_na && size >= 12) {
        asked.ia = value.first(4);
        if (size >= 12 + 4 + 16) // with the address that the client has or was offered
          std::memcpy(asked.address.bytes.data(), value.data() + 16, 16);
      }
      rest = rest.subspan(4 + size);
    }
    return asked;
  }

  static void put16(vtr::lease& out, std::size_t value) {
    vtr::store_be16(out.append(2).data(), static_cast<std::uint16_t>(value));
  }
  static void put32(vtr::lease& out, std::uint32_t value) {
    vtr::store_be32(out.append(4).data(), value);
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

  void write(vtr::lease& out, const question& asked, vtr::dhcp6::message_type type,
             const vtr::dhcp6::duid& self, const vtr::io::ipv6_address& address,
             std::uint32_t valid) const {
    namespace codes = vtr::dhcp6::option;
    const std::byte kind{static_cast<std::uint8_t>(type)};
    put(out, {&kind, 1});
    put(out, asked.id);
    option(out, codes::client_id, asked.client);
    option(out, codes::server_id, self.view());
    if (name_servers != 0) {
      put16(out, codes::dns_servers);
      put16(out, 16 * name_servers);
      for (std::uint16_t i = 0; i < name_servers; ++i) {
        const auto each = static_cast<std::uint16_t>(0x53 + i);
        const auto dns = vtr::io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 0, 0, 0, 0, each);
        put(out, std::as_bytes(std::span(dns.bytes)));
      }
    }
    if (asked.type == vtr::dhcp6::message_type::confirm) {
      put16(out, codes::status_code);
      put16(out, 2);
      put16(out, static_cast<std::size_t>(now == manner::elsewhere ? vtr::dhcp6::status::not_on_link
                                                                   : vtr::dhcp6::status::success));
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
      put16(out, codes::status_code);
      put16(out, 2);
      put16(out, static_cast<std::size_t>(vtr::dhcp6::status::no_addrs_avail));
    } else {
      put16(out, codes::ia_addr);
      put16(out, 24);
      put(out, std::as_bytes(std::span(address.bytes)));
      put32(out, valid / 2); // to be used for new connections until then
      put32(out, valid);
    }
  }
};

struct small_office6 {
  vtr::net::testing::basic_sim_network<vtr::net::testing::with_ipv6> net;
  small_server6 server;
  vtr::net::stack& machine = net.add_host(2, false).net;
  vtr::exec::executor& loop = net.ex;

  // What the router says two seconds after the start, when the server is ready.
  bool managed = true, other = false;
  bool own_addresses = false; // and whether machines make their own, from 2001:db8:0:1::

  small_office6() {
    loop.spawn(server.run(net.add_host(1).net, close_.token()));
    net.w.at(net.w.now() + vtr::time::seconds(2), [this] { router_says(managed, other); });
  }
  ~small_office6() {
    close_.request_cancel();
    (void)net.run_until([this] { return loop.stats().live_tasks == 0; });
  }

  // The router's message to all: `for_address`, ask DHCPv6 for an address (the Managed flag);
  // `for_rest`, ask it for the name servers (the Other flag).
  void router_says(bool for_address, bool for_rest) {
    namespace icmp6 = vtr::ip::icmp6;
    namespace v6 = vtr::ip::v6;
    const vtr::io::mac_address mac{{0x02, 0, 0, 0, 0, 0x99}};
    const auto from = vtr::io::ipv6_address::from_groups(0xfe80, 0, 0, 0, 0, 0, 0, 0x99);
    const auto to = vtr::io::ipv6_address::all_nodes();
    std::byte space[48]{}; // 16 bytes, and 32 for the prefix when there is one
    const std::span<std::byte> message = std::span(space).first(own_addresses ? 48 : 16);
    message[0] = std::byte{icmp6::type::router_advertisement};
    message[5] = std::byte(static_cast<std::uint8_t>((for_address ? 0x80 : 0) | //
                                                     (for_rest ? 0x40 : 0)));
    if (own_addresses) {
      message[16] = std::byte{3};    // a prefix,
      message[17] = std::byte{4};    // in four times eight bytes,
      message[18] = std::byte{64};   // of 64 bits,
      message[19] = std::byte{0xc0}; // on this link, to make addresses from
      vtr::store_be32(&message[20], 86'400);
      vtr::store_be32(&message[24], 86'400);
      const auto prefix = vtr::io::ipv6_address::from_groups(0x2001, 0xdb8, 0, 1, 0, 0, 0, 0);
      std::memcpy(&message[32], prefix.bytes.data(), 16);
    }
    icmp6::seal(from, to, message);
    vtr::lease packet = buffers_.try_acquire();
    auto frame = packet.append(
        static_cast<std::uint32_t>(vtr::ethernet::header_size + v6::header_size + message.size()));
    vtr::ethernet::write(
        frame, {vtr::io::mac_address::for_ipv6_multicast(to), mac, vtr::ethernet::type_ipv6});
    v6::header header;
    header.payload_length = static_cast<std::uint16_t>(message.size());
    header.next_header = v6::next::icmp6;
    header.hop_limit = 255;
    header.source = from;
    header.destination = to;
    v6::write(frame.subspan(vtr::ethernet::header_size), header);
    std::memcpy(frame.data() + vtr::ethernet::header_size + v6::header_size, message.data(),
                message.size());
    (void)router_.try_transmit(std::move(packet));
  }

  // Runs `program` to its end; false when it is not over after `limit` of the network's time.
  [[nodiscard]] bool run(vtr::task<void> program,
                         vtr::time::duration limit = vtr::time::seconds(86'400)) {
    return net.run(std::move(program), limit);
  }
  // The time since the office began.
  [[nodiscard]] double seconds() { return static_cast<double>(loop.now().ns) * 1e-9; }

private:
  vtr::fixed_buffer_pool<2048, 4> buffers_;
  vtr::sim::packet_port router_{net.seg, vtr::io::mac_address{{0x02, 0, 0, 0, 0, 0x99}}};
  vtr::io::cancel_source close_; // ends the server
};

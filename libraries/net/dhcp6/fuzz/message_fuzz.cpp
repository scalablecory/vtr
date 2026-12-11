// Fuzzes the DHCPv6 server-message parser (options, IA_NA with nested addresses and status
// codes) with arbitrary input, and checks that a client message built from input-derived
// fields carries them: its options walk to the end, with our Client Identifier and the
// requested address.
#include <cstdint>
#include <cstring>
#include <vtr/dhcp6/dhcp6.hpp>

using namespace vtr;

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static std::byte buf[1500];
  if (size > sizeof buf)
    return 0;
  std::memcpy(buf, data, size);
  auto m = dhcp6::parse(std::span<const std::byte>(buf, size), 1); // the seeds' IAID
  if (m) {
    if (size < 4 || m->dns_count > dhcp6::max_dns_servers || m->client_id.size > dhcp6::max_duid)
      __builtin_trap();
    if (m->has_address && (m->valid == 0 || m->preferred > m->valid))
      __builtin_trap();
    if (m->has_ia && m->t2 != 0 && m->t1 > m->t2)
      __builtin_trap();
  }

  // A client message from the first bytes.
  if (size < 24)
    return 0;
  dhcp6::duid me;
  me.size = static_cast<std::uint8_t>(2 + data[0] % (dhcp6::max_duid - 1));
  for (std::size_t i = 0; i < me.size; ++i)
    me.bytes[i] = static_cast<std::byte>(data[i % size]);
  dhcp6::request_fields f;
  f.type = static_cast<dhcp6::message_type>(1 + data[1] % 11);
  f.xid = (std::uint32_t{data[2]} << 16) | (std::uint32_t{data[3]} << 8) | data[4];
  f.client = &me;
  f.server = data[5] & 1 ? &me : nullptr;
  f.elapsed_cs = static_cast<std::uint16_t>(data[6] << 8 | data[7]);
  f.ia = data[5] & 2;
  f.iaid = data[0];
  std::memcpy(f.address.bytes.data(), data + 8, 16);
  std::byte out[dhcp6::max_request_size];
  const std::size_t len = dhcp6::build(out, f);
  if (len > sizeof out || static_cast<std::uint8_t>(out[0]) != static_cast<std::uint8_t>(f.type))
    __builtin_trap();
  bool client_seen = false, address_seen = false;
  const bool ok = dhcp6::detail::for_each_option(
      std::span<const std::byte>(out + 4, len - 4),
      [&](std::uint16_t code, std::span<const std::byte> v) {
        if (code == dhcp6::option::client_id)
          client_seen = v.size() == me.size && std::memcmp(v.data(), me.bytes.data(), me.size) == 0;
        if (code == dhcp6::option::ia_na && v.size() >= 40)
          address_seen = std::memcmp(v.data() + 16, f.address.bytes.data(), 16) == 0;
      });
  if (!ok || !client_seen || (f.ia && !f.address.is_any() && !address_seen))
    __builtin_trap();
  return 0;
}

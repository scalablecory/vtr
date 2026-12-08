// Fuzzes the DHCP message parser (including option overload into `file` and `sname`) with
// arbitrary server replies, and checks that a client message built from input-derived
// fields parses back to the same fields.
#include <cstdint>
#include <cstring>
#include <vtr/dhcp/dhcp.hpp>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  static std::byte buf[1500];
  if (size > sizeof buf)
    return 0;
  std::memcpy(buf, data, size);
  auto m = vtr::dhcp::parse(std::span<const std::byte>(buf, size));
  if (m && size < vtr::dhcp::fixed_size + 4)
    __builtin_trap();

  // Round trip: a client message built from the first bytes.
  if (size < 16)
    return 0;
  vtr::dhcp::request_fields f;
  f.type = static_cast<vtr::dhcp::message_type>(1 + data[0] % 8);
  std::memcpy(&f.xid, data + 1, 4);
  std::memcpy(f.mac.bytes.data(), data + 5, 6);
  if (data[11] & 1)
    f.requested = vtr::io::ipv4_address{vtr::load_be32(buf + 12)};
  if (data[11] & 2)
    f.server_id = vtr::io::ipv4_address{vtr::load_be32(buf + 8)};
  static char name[64];
  const std::size_t n = std::min<std::size_t>(size - 16, 63);
  for (std::size_t i = 0; i < n; ++i)
    name[i] = static_cast<char>(data[16 + i] | 1); // no NUL inside
  name[n] = 0;
  if (data[11] & 4)
    f.hostname = name;
  std::byte out[600];
  const std::size_t len = vtr::dhcp::build(out, f);
  auto back = vtr::dhcp::parse(std::span<const std::byte>(out, len));
  if (!back || back->xid != f.xid || back->type != f.type || back->requested != f.requested ||
      back->server_id != f.server_id || back->chaddr != f.mac)
    __builtin_trap();
  return 0;
}

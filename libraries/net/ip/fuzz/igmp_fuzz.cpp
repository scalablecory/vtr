// Fuzzes the IGMP query parser a host runs on every query it hears (igmp::parse_query, RFC
// 3376 4.1 and 7.1) and the option walk that looks for Router Alert. The oracle is
// igmp_fuzz_check.hpp's `query_fault`; every source of a parsed query is read.
#include "igmp_fuzz_check.hpp"
#include <cstdint>
#include <cstring>
#include <vector>

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
  namespace igmp = vtr::ip::igmp;
  // Exactly the input's size, so a read past its end is one past the allocation.
  std::vector<std::byte> buf(size);
  if (size != 0)
    std::memcpy(buf.data(), data, size);
  const std::span<const std::byte> in(buf);
  (void)vtr::ip::has_router_alert(in);
  const auto q = igmp::parse_query(in);
  if (!q)
    return 0;
  if (igmp::fuzz::query_fault(in, *q) != nullptr)
    __builtin_trap();
  for (std::size_t i = 0; i < q->source_count(); ++i)
    (void)q->source(i);
  return 0;
}

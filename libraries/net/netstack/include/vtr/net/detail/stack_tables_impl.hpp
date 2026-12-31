// The template bodies of the stack's construction (stack.hpp, included at its end): the
// protocol hooks a stack linking `P` installs, and its tables' run, sized and built. Each
// protocol's layout is reached only from a stack whose `P` links it, so a stack without
// TCP, reassembly or IPv6 links none of that layout (decision 0113 item 15).
#pragma once

#include <vtr/net/stack.hpp>

namespace vtr::net {

template <stack_protocols P>
const stack::protocol_hooks& stack::hooks_for() noexcept {
  static constexpr protocol_hooks hooks = [] {
    protocol_hooks table{};
    if constexpr (P.tcp) {
      table.tcp_input = &hook_tcp_input;
      table.tcp_timers = &hook_tcp_timers;
      table.tcp_retry_output = &hook_tcp_retry_output;
      table.tcp_end_turn = &hook_tcp_end_turn;
      table.tcp_abort_all = &hook_tcp_abort_all;
      table.tcp_icmp_error = &hook_tcp_icmp_error;
      table.tcp_path_mtu = &hook_tcp_path_mtu;
      table.tcp_stats = &hook_tcp_stats;
    }
    if constexpr (P.reassembly) {
      table.reasm_input = &hook_reasm_input;
      table.reasm_expire = &hook_reasm_expire;
    }
    if constexpr (P.ipv6) {
      table.v6_tables = &hook_v6_tables;
      table.v6_input = &hook_v6_input;
      table.v6_service = &hook_v6_service;
      table.v6_deadline = &hook_v6_deadline;
      table.v6_start = &hook_v6_start;
      if constexpr (P.tcp) {
        table.v6_tcp_input = &hook_v6_tcp_input;
        table.v6_tcp_flush = &hook_v6_tcp_flush;
        table.v6_tcp_icmp_error = &hook_v6_tcp_icmp_error;
        table.v6_tcp_path_mtu = &hook_v6_tcp_path_mtu;
        table.v6_tcp_address_removed = &hook_v6_tcp_address_removed;
        table.v6_tcp_path_advice = &hook_v6_tcp_path_advice;
      }
      // RFC 8200 5: an IPv6 node MUST reassemble (1500 octets at least; ipv6_config).
      table.v6_fragment = &hook_v6_fragment;
      table.v6_reasm_expire = &hook_v6_reasm_expire;
    }
    return table;
  }();
  return hooks;
}

template <stack_protocols P>
std::size_t stack::table_bytes(const stack_limits& limits) {
  check_limits(limits, P);
  const stack_limits counts = effective_limits(limits, P);
  std::size_t used = 0;
  if constexpr (P.ipv6)
    used = lay_out_v6(nullptr, counts);
  if constexpr (P.tcp)
    used = lay_out_tcp(nullptr, used, counts, nullptr);
  if constexpr (P.reassembly)
    used = lay_out_reasm(nullptr, used, counts, nullptr);
  used = lay_out_v4(nullptr, used, counts, nullptr);
  return used == 0 ? 1 : used;
}

template <stack_protocols P>
std::size_t stack::bytes_at_limit(const stack_limits& limits,
                                  std::size_t (*held)(std::size_t bytes)) {
  const auto as_held = [held](std::size_t bytes) { return held != nullptr ? held(bytes) : bytes; };
  const std::size_t run = as_held(table_bytes<P>(limits));
  if constexpr (!P.tcp) {
    return run;
  } else {
    // slot_chunks: chunks of chunk_max slots (the limit when smaller), each slot with its
    // IPv6 addresses after the chunk's slots on an IPv6 stack (build_tables' conn_extra).
    const std::size_t connections = limits.connections;
    std::size_t slot = sizeof(conn_slot);
    if constexpr (P.ipv6)
      slot += sizeof(v6::conn_addrs);
    const std::size_t per_chunk = connections < detail::chunk_max ? connections : detail::chunk_max;
    const std::size_t chunks = detail::slot_chunks<conn_slot>::directory_size(connections);
    return run + chunks * as_held(per_chunk * slot);
  }
}

template <stack_protocols P>
stack::tables stack::build_tables(std::byte* run, const stack_limits& limits,
                                  detail::slot_chunk_source chunks) noexcept {
  const stack_limits counts = effective_limits(limits, P);
  std::size_t used = 0;
  if constexpr (P.ipv6)
    used = lay_out_v6(run, counts);
  tables built{};
  built.chunk_source = chunks;
  if constexpr (P.ipv6)
    built.conn_extra = sizeof(v6::conn_addrs); // each connection's IPv6 addresses
  if constexpr (P.tcp)
    used = lay_out_tcp(run, used, counts, &built);
  if constexpr (P.reassembly)
    used = lay_out_reasm(run, used, counts, &built);
  (void)lay_out_v4(run, used, counts, &built);
  return built;
}

} // namespace vtr::net

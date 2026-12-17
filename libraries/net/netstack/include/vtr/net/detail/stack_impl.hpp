// The bodies of stack.hpp's functions. Their declarations and contracts are in
// `../stack.hpp`, which includes this file at its end; included first, it includes
// stack.hpp, which then finishes this file's definitions.
#pragma once

#include <vtr/net/stack.hpp> // IWYU pragma: keep

namespace vtr::net {

inline tcp_stream::read_awaiter tcp_stream::read(vtr::lease lease, io::cancel_token t) noexcept {
  return {s_, id_, std::move(lease), t};
}

inline tcp_stream::write_awaiter tcp_stream::write(vtr::lease lease, io::cancel_token t,
                                                   io::write_option o) noexcept {
  return {s_, id_, std::move(lease), t, false, o};
}

inline tcp_stream::write_awaiter tcp_stream::write_owned(vtr::lease lease, io::cancel_token t,
                                                         io::write_option o) noexcept {
  return {s_, id_, std::move(lease), t, true, o};
}

inline tcp_stream::write_awaiter tcp_stream::write_gather(vtr::lease lease, io::cancel_token t,
                                                          io::write_option o) noexcept {
  return {s_, id_, std::move(lease), t, false, o, true};
}

template <class F>
void stack::for_each_connection(F&& fn) const {
  for (const auto& c : conns_)
    if (c.in_use)
      fn(c.c, c.local, c.remote);
}

namespace detail {

template <alloc::allocator A>
stack_run<A>::stack_run(std::size_t bytes, A source)
    : source_(source), bytes_(bytes),
      run_(static_cast<std::byte*>(source_.allocate(bytes, stack::table_align))) {
  if (run_ == nullptr)
    vtr::raise<vtr::out_of_space>(io::error::no_space);
}

template <alloc::allocator A>
template <bool Tcp>
slot_chunk_source stack_run<A>::chunks() noexcept {
  if constexpr (Tcp) {
    return {this,
            [](void* run, std::size_t bytes) noexcept {
              return static_cast<stack_run*>(run)->source_.allocate(bytes, stack::table_align);
            },
            [](void* run, void* chunk, std::size_t bytes) noexcept {
              static_cast<stack_run*>(run)->source_.deallocate(chunk, bytes, stack::table_align);
            }};
  } else {
    return {};
  }
}

} // namespace detail

template <stack_protocols P, alloc::allocator A>
protocol_stack<P, A>::protocol_stack(const stack_config& cfg, const stack_limits& limits,
                                     const ipv6_config& v6cfg, time::clock_ref clock,
                                     buffer_pool& tx_pool, std::span<std::byte> tcp_memory,
                                     A source)
  requires(P.ipv6)
    : detail::stack_run<A>(stack::table_bytes<P>(limits), source),
      stack(cfg, clock, tx_pool, tcp_memory,
            stack::build_tables<P>(this->run_, limits, this->template chunks<P.tcp>()),
            stack::hooks_for<P>()) {
  set_ipv6(this->run_, v6cfg);
}

template <stack_protocols P, alloc::allocator A>
protocol_stack<P, A>::~protocol_stack() {
  if constexpr (P.ipv6)
    destroy_v6_tables();
  if constexpr (P.tcp)
    destroy_tcp_tables();
  if constexpr (P.reassembly)
    destroy_reasm_table();
}

} // namespace vtr::net

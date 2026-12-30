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

template <tcp_watch W>
watched_awaiter<tcp_stream::write_awaiter, W>
tcp_stream::write(vtr::lease lease, io::cancel_token t, io::write_option o, W& watch) noexcept {
  return watched_awaiter<write_awaiter, W>(watch, s_, id_, std::move(lease), t, false, o);
}

template <tcp_watch W>
watched_awaiter<stack::connect_awaiter, W>
stack::tcp_connect(io::ipv4_endpoint to, io::cancel_token t, W& watch) noexcept {
  return watched_awaiter<connect_awaiter, W>(watch, this, to, t);
}

inline tcp_stream::write_awaiter tcp_stream::write_owned(vtr::lease lease, io::cancel_token t,
                                                         io::write_option o) noexcept {
  return {s_, id_, std::move(lease), t, true, o};
}

inline tcp_stream::write_awaiter tcp_stream::write_gather(vtr::lease lease, io::cancel_token t,
                                                          io::write_option o) noexcept {
  return {s_, id_, std::move(lease), t, false, o, true};
}

template <alloc::allocator A>
bool udp_socket::hold_datagrams(std::size_t most, A source) noexcept {
  auto* const slot = s_ != nullptr ? s_->udp(id_) : nullptr;
  if (slot == nullptr)
    return false;
  if (slot->more == nullptr && most > detail::udp_queue)
    slot->more = detail::paged_queue<A>::make(source);
  if (slot->more == nullptr)
    return most <= detail::udp_queue;
  slot->more->most = most > detail::udp_queue ? most - detail::udp_queue : 0;
  return true;
}

template <class F>
void stack::for_each_connection(F&& fn) const {
  for (const auto& c : conns_)
    if (c.in_use)
      fn(c.c, c.local, c.remote);
}

inline tcp::seq stack::isn_for(io::ipv4_endpoint local, io::ipv4_endpoint remote) noexcept {
  return make_isn(local, remote);
}

inline std::uint16_t stack::next_ephemeral_port(io::ipv4_endpoint to) noexcept {
  return ephemeral_port(to, &tcp_taken, &to);
}

inline std::uint32_t stack::ipv6_flow_label(const io::ipv6_address& src,
                                            const io::ipv6_address& dst, std::uint8_t protocol,
                                            std::uint16_t sport, std::uint16_t dport) noexcept {
  return has_ipv6() ? flow_label6(src, dst, protocol, sport, dport) : 0;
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
                                     buffer_pool& tx_pool, tcp_pools tcp, A source)
  requires(P.ipv6)
    : detail::stack_run<A>(stack::table_bytes<P>(limits), source),
      stack(cfg, clock, tx_pool, tcp,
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

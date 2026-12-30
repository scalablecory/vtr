// Compile-only native stream layouts on the configured freestanding pointer width.
// The retained object records sizes and alignments; it proves no boot execution.
#include <cstddef>
#include <vtr/net/stack.hpp>

// The queue behind hold_datagrams, whose blocks have to fit into a page on this width too.
template class vtr::net::detail::paged_queue<vtr::alloc::pages>;

extern "C" {
// Ordered pairs: pointer, wait node, TCP read node, read awaiter, write awaiter,
// listener accept awaiter, UDP receive awaiter. Kept in the object for inspection.
[[gnu::used]] extern const std::size_t vtr_netstack_layout[] = {
    sizeof(void*),
    alignof(void*),
    sizeof(vtr::net::wait_node),
    alignof(vtr::net::wait_node),
    sizeof(vtr::net::detail::read_wait_node),
    alignof(vtr::net::detail::read_wait_node),
    sizeof(vtr::net::tcp_stream::read_awaiter),
    alignof(vtr::net::tcp_stream::read_awaiter),
    sizeof(vtr::net::tcp_stream::write_awaiter),
    alignof(vtr::net::tcp_stream::write_awaiter),
    sizeof(vtr::net::tcp_listener::accept_awaiter),
    alignof(vtr::net::tcp_listener::accept_awaiter),
    sizeof(vtr::net::udp_socket::receive_awaiter),
    alignof(vtr::net::udp_socket::receive_awaiter)};
}
